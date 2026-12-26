#include "app/video_recorder.h"

// Windows 头文件的固定前置（见 docs/HANDOFF.md 复现注意）
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// Media Foundation：SinkWriter 编码 H.264 视频 + AAC 音频 → MP4
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <objbase.h>

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

#include "core/world.h"
#include "render/renderer.h"

namespace ball_fight {
namespace {

constexpr double kEndCaptureSeconds = 1.5;  // 对局结束后补录的结束画面时长
// 编码队列上限：队列满时丢新帧（正常机器上队列仅 0~2 帧）
constexpr std::size_t kMaxQueuedFrames = 24;
// 视频码率上限（bps）：1080×1172@120 的文字/线条画面 12 Mbps 足够清晰
constexpr std::uint32_t kVideoBitrate = 12000000;
// AAC 音频码率（bytes/s，96 kbps 单声道）
constexpr std::uint32_t kAudioBytesPerSec = 12000;
// 音频每个采样块长度（0.1 s）
constexpr std::size_t kAudioChunkSamples =
    static_cast<std::size_t>(kAudioSampleRate / 10);
constexpr std::int64_t kHundredNsPerSecond = 10000000;  // 1 秒 = 1e7 个 100ns

template <typename T>
void SafeRelease(T** ptr) {
  if (*ptr) {
    (*ptr)->Release();
    *ptr = nullptr;
  }
}

// 双线性缩放的坐标映射表（定点：权重 0~256；录制参数固定，构建一次复用）
struct ScaleMap {
  int dst_w = 0;
  int dst_h = 0;
  std::vector<int> x0, x1, wx;
  std::vector<int> y0, y1, wy;
};

ScaleMap BuildScaleMap(int src_w, int src_h, int dst_w, int dst_h) {
  ScaleMap map;
  map.dst_w = dst_w;
  map.dst_h = dst_h;
  map.x0.resize(dst_w);
  map.x1.resize(dst_w);
  map.wx.resize(dst_w);
  map.y0.resize(dst_h);
  map.y1.resize(dst_h);
  map.wy.resize(dst_h);
  for (int x = 0; x < dst_w; ++x) {
    const double fx = (x + 0.5) * src_w / dst_w - 0.5;
    int x0 = static_cast<int>(std::floor(fx));
    map.wx[x] = static_cast<int>((fx - x0) * 256.0 + 0.5);
    if (map.wx[x] >= 256) {
      x0 += 1;
      map.wx[x] = 0;
    }
    map.x0[x] = std::clamp(x0, 0, src_w - 1);
    map.x1[x] = std::clamp(x0 + 1, 0, src_w - 1);
  }
  for (int y = 0; y < dst_h; ++y) {
    const double fy = (y + 0.5) * src_h / dst_h - 0.5;
    int y0 = static_cast<int>(std::floor(fy));
    map.wy[y] = static_cast<int>((fy - y0) * 256.0 + 0.5);
    if (map.wy[y] >= 256) {
      y0 += 1;
      map.wy[y] = 0;
    }
    map.y0[y] = std::clamp(y0, 0, src_h - 1);
    map.y1[y] = std::clamp(y0 + 1, 0, src_h - 1);
  }
  return map;
}

// BGRA（top-down）双线性缩放（源行跨度 = src_w*4；权重用定点 int 算，比浮点快）
void ScaleBgraBilinear(const std::uint8_t* src, int src_w, const ScaleMap& map,
                       std::uint8_t* dst) {
  for (int y = 0; y < map.dst_h; ++y) {
    const std::uint8_t* row0 =
        src + static_cast<std::size_t>(map.y0[y]) * src_w * 4;
    const std::uint8_t* row1 =
        src + static_cast<std::size_t>(map.y1[y]) * src_w * 4;
    const int wy = map.wy[y];
    std::uint8_t* out =
        dst + static_cast<std::size_t>(y) * map.dst_w * 4;

    for (int x = 0; x < map.dst_w; ++x) {
      const int x0 = map.x0[x];
      const int x1 = map.x1[x];
      const int wx = map.wx[x];
      const std::uint8_t* p00 = row0 + static_cast<std::size_t>(x0) * 4;
      const std::uint8_t* p01 = row0 + static_cast<std::size_t>(x1) * 4;
      const std::uint8_t* p10 = row1 + static_cast<std::size_t>(x0) * 4;
      const std::uint8_t* p11 = row1 + static_cast<std::size_t>(x1) * 4;
      for (int c = 0; c < 3; ++c) {
        const int top = p00[c] * (256 - wx) + p01[c] * wx;
        const int bottom = p10[c] * (256 - wx) + p11[c] * wx;
        out[x * 4 + c] = static_cast<std::uint8_t>(
            (top * (256 - wy) + bottom * wy + 32768) >> 16);
      }
      out[x * 4 + 3] = 255;
    }
  }
}

// BGRA（top-down）→ NV12（BT.601 视频范围：上半 Y 平面 + 下半 UV 交错平面）。
// 由我们自己转 NV12 而不是喂 RGB32：NV12 没有行序歧义，也不依赖系统装颜色转换器。
// 宽高必须为偶数。
void ConvertBgraToNv12(const std::uint8_t* bgra, int stride, int width,
                       int height, std::uint8_t* nv12) {
  std::uint8_t* y_plane = nv12;
  std::uint8_t* uv_plane = nv12 + static_cast<std::size_t>(width) * height;

  for (int y = 0; y < height; y += 2) {
    const std::uint8_t* row0 = bgra + static_cast<std::size_t>(y) * stride;
    const std::uint8_t* row1 = row0 + stride;
    std::uint8_t* y_row0 = y_plane + static_cast<std::size_t>(y) * width;
    std::uint8_t* y_row1 = y_row0 + width;
    std::uint8_t* uv_row =
        uv_plane + static_cast<std::size_t>(y / 2) * width;

    for (int x = 0; x < width; x += 2) {
      const std::uint8_t* p00 = row0 + static_cast<std::size_t>(x) * 4;
      const std::uint8_t* p01 = p00 + 4;
      const std::uint8_t* p10 = row1 + static_cast<std::size_t>(x) * 4;
      const std::uint8_t* p11 = p10 + 4;

      // 亮度 Y = 0.257R + 0.504G + 0.098B + 16（BGRA 内存序：B G R A）
      const auto luma = [](const std::uint8_t* p) {
        const int value =
            (66 * p[2] + 129 * p[1] + 25 * p[0] + 128) / 256 + 16;
        return static_cast<std::uint8_t>(value > 255 ? 255 : value);
      };
      y_row0[x] = luma(p00);
      y_row0[x + 1] = luma(p01);
      y_row1[x] = luma(p10);
      y_row1[x + 1] = luma(p11);

      // 2×2 平均后算 U / V：U = -0.148R - 0.291G + 0.439B + 128；
      // V = 0.439R - 0.368G - 0.071B + 128
      const int r = (p00[2] + p01[2] + p10[2] + p11[2] + 2) / 4;
      const int g = (p00[1] + p01[1] + p10[1] + p11[1] + 2) / 4;
      const int b = (p00[0] + p01[0] + p10[0] + p11[0] + 2) / 4;
      const int u = (-38 * r - 74 * g + 112 * b + 128) / 256 + 128;
      const int v = (112 * r - 94 * g - 18 * b + 128) / 256 + 128;
      uv_row[x] = static_cast<std::uint8_t>(std::clamp(u, 0, 255));
      uv_row[x + 1] = static_cast<std::uint8_t>(std::clamp(v, 0, 255));
    }
  }
}

}  // namespace

struct VideoRecorder::Impl {
  int src_width = 0;   // 抓到的帧尺寸（窗口客户区）
  int src_height = 0;
  int width = 0;       // 输出尺寸（放大到 kOutWidth 宽，偶数高）
  int height = 0;
  std::filesystem::path path;  // 宽字符路径直接用
  int frame_count = 0;

  // 线程同步（主线程：入队 / 登记音效；工作线程：出队编码）
  std::thread worker;
  std::mutex mutex;
  std::condition_variable cv;
  std::deque<std::vector<std::uint8_t>> queue;
  std::vector<std::int32_t> mix;  // 音效时间线混音缓冲（累加，防削波）
  bool stop = false;
  bool setup_done = false;
  bool setup_ok = false;

  // Media Foundation 对象（仅工作线程使用）
  IMFSinkWriter* writer = nullptr;
  DWORD video_stream = 0;
  DWORD audio_stream = 0;
  ScaleMap scale_map;  // 源尺寸 → 输出尺寸的缩放映射
  std::size_t audio_written = 0;  // 已写到音轨的采样数

  // 第 index 帧视频的时间戳（100ns 单位）
  static std::int64_t VideoTime(int index) {
    return static_cast<std::int64_t>(index) * kHundredNsPerSecond /
           VideoRecorder::kFps;
  }

  // 第 sample 个音频采样的时间戳（100ns 单位）
  static std::int64_t AudioTime(std::size_t sample) {
    return static_cast<std::int64_t>(sample) * kHundredNsPerSecond /
           kAudioSampleRate;
  }

  bool CreateWriter() {
    IMFAttributes* attrs = nullptr;
    if (FAILED(MFCreateAttributes(&attrs, 1))) return false;
    attrs->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
    const HRESULT create_hr =
        MFCreateSinkWriterFromURL(path.c_str(), nullptr, attrs, &writer);
    attrs->Release();
    if (FAILED(create_hr) || !writer) return false;

    // —— 视频输出：H.264 ——
    IMFMediaType* out_type = nullptr;
    if (FAILED(MFCreateMediaType(&out_type))) return false;
    out_type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    out_type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
    out_type->SetUINT32(MF_MT_AVG_BITRATE, kVideoBitrate);
    out_type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    MFSetAttributeSize(out_type, MF_MT_FRAME_SIZE,
                       static_cast<UINT32>(width),
                       static_cast<UINT32>(height));
    MFSetAttributeRatio(out_type, MF_MT_FRAME_RATE, VideoRecorder::kFps, 1);
    MFSetAttributeRatio(out_type, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    HRESULT hr = writer->AddStream(out_type, &video_stream);
    out_type->Release();
    if (FAILED(hr)) return false;

    // —— 音频输出：AAC（44.1 kHz 单声道）——
    IMFMediaType* audio_out = nullptr;
    if (FAILED(MFCreateMediaType(&audio_out))) return false;
    audio_out->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    audio_out->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
    audio_out->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    audio_out->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, kAudioSampleRate);
    audio_out->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 1);
    audio_out->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, kAudioBytesPerSec);
    hr = writer->AddStream(audio_out, &audio_stream);
    audio_out->Release();
    if (FAILED(hr)) return false;

    // —— 视频输入：NV12（由 ConvertBgraToNv12 自行转换）——
    IMFMediaType* in_type = nullptr;
    if (FAILED(MFCreateMediaType(&in_type))) return false;
    in_type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    in_type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
    in_type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    in_type->SetUINT32(MF_MT_DEFAULT_STRIDE, static_cast<UINT32>(width));
    MFSetAttributeSize(in_type, MF_MT_FRAME_SIZE,
                       static_cast<UINT32>(width),
                       static_cast<UINT32>(height));
    MFSetAttributeRatio(in_type, MF_MT_FRAME_RATE, VideoRecorder::kFps, 1);
    MFSetAttributeRatio(in_type, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    hr = writer->SetInputMediaType(video_stream, in_type, nullptr);
    in_type->Release();
    if (FAILED(hr)) return false;

    // —— 音频输入：16bit PCM ——
    IMFMediaType* audio_in = nullptr;
    if (FAILED(MFCreateMediaType(&audio_in))) return false;
    audio_in->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    audio_in->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
    audio_in->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    audio_in->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, kAudioSampleRate);
    audio_in->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 1);
    audio_in->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 2);
    audio_in->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND,
                        kAudioSampleRate * 2);
    hr = writer->SetInputMediaType(audio_stream, audio_in, nullptr);
    audio_in->Release();
    if (FAILED(hr)) return false;

    return SUCCEEDED(writer->BeginWriting());
  }

  std::size_t nv12_buffer_size() const {
    return static_cast<std::size_t>(width) * height * 3 / 2;
  }

  bool WriteOneFrame(const std::uint8_t* src_bgra,
                     std::vector<std::uint8_t>* scaled,
                     std::vector<std::uint8_t>* nv12, int index) {
    ScaleBgraBilinear(src_bgra, src_width, scale_map, scaled->data());
    ConvertBgraToNv12(scaled->data(), width * 4, width, height, nv12->data());

    const DWORD buffer_size = static_cast<DWORD>(nv12->size());
    IMFMediaBuffer* buffer = nullptr;
    if (FAILED(MFCreateMemoryBuffer(buffer_size, &buffer))) return false;
    BYTE* dst = nullptr;
    if (FAILED(buffer->Lock(&dst, nullptr, nullptr))) {
      buffer->Release();
      return false;
    }
    std::memcpy(dst, nv12->data(), buffer_size);
    buffer->Unlock();
    buffer->SetCurrentLength(buffer_size);

    IMFSample* sample = nullptr;
    if (FAILED(MFCreateSample(&sample))) {
      buffer->Release();
      return false;
    }
    sample->AddBuffer(buffer);
    buffer->Release();

    sample->SetSampleTime(VideoTime(index));
    sample->SetSampleDuration(VideoTime(index + 1) - VideoTime(index));

    const HRESULT hr = writer->WriteSample(video_stream, sample);
    sample->Release();
    return SUCCEEDED(hr);
  }

  // 把混好的音效轨按时间线写到 end_sample（不含）为止，与视频交错调用。
  // SinkWriter 要求各流的时间戳大致同步推进，否则 WriteSample 会阻塞。
  void WriteAudioUpTo(std::size_t end_sample) {
    while (audio_written < end_sample) {
      const std::size_t count =
          std::min(kAudioChunkSamples, end_sample - audio_written);
      const DWORD bytes =
          static_cast<DWORD>(count * sizeof(std::int16_t));

      IMFMediaBuffer* buffer = nullptr;
      if (FAILED(MFCreateMemoryBuffer(bytes, &buffer))) return;
      BYTE* dst = nullptr;
      if (FAILED(buffer->Lock(&dst, nullptr, nullptr))) {
        buffer->Release();
        return;
      }
      auto* pcm = reinterpret_cast<std::int16_t*>(dst);
      {
        std::lock_guard<std::mutex> lock(mutex);
        for (std::size_t i = 0; i < count; ++i) {
          const std::size_t index = audio_written + i;
          const std::int32_t value =
              index < mix.size() ? mix[index] : 0;  // 尚未发生的时段为静音
          pcm[i] = static_cast<std::int16_t>(std::clamp(value, -32768, 32767));
        }
      }
      buffer->Unlock();
      buffer->SetCurrentLength(bytes);

      IMFSample* sample = nullptr;
      if (FAILED(MFCreateSample(&sample))) {
        buffer->Release();
        return;
      }
      sample->AddBuffer(buffer);
      buffer->Release();

      const std::int64_t t0 = AudioTime(audio_written);
      sample->SetSampleTime(t0);
      sample->SetSampleDuration(AudioTime(audio_written + count) - t0);
      writer->WriteSample(audio_stream, sample);
      sample->Release();
      audio_written += count;
    }
  }

  void WorkerMain() {
    // 工作线程自行初始化 COM / Media Foundation
    const HRESULT com_hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool mf_ok = SUCCEEDED(MFStartup(MF_VERSION));
    const bool ok = SUCCEEDED(com_hr) && mf_ok && CreateWriter();
    {
      std::lock_guard<std::mutex> lock(mutex);
      setup_ok = ok;
      setup_done = true;
    }
    cv.notify_all();

    if (ok) {
      scale_map = BuildScaleMap(src_width, src_height, width, height);
      std::vector<std::uint8_t> scaled(
          static_cast<std::size_t>(width) * height * 4);
      std::vector<std::uint8_t> nv12(nv12_buffer_size());
      for (;;) {
        std::vector<std::uint8_t> pixels;
        {
          std::unique_lock<std::mutex> lock(mutex);
          cv.wait(lock, [this] { return stop || !queue.empty(); });
          if (queue.empty()) break;  // stop 且队列已清空 → 退出
          pixels = std::move(queue.front());
          queue.pop_front();
        }
        WriteOneFrame(pixels.data(), &scaled, &nv12, frame_count);
        ++frame_count;
        // 音频与视频交错写入（时间戳同步推进；SinkWriter 不等的话会阻塞）
        WriteAudioUpTo(static_cast<std::size_t>(frame_count) *
                       kAudioSampleRate / VideoRecorder::kFps);
      }
      // 收尾：把剩余音频（若有）写到视频结尾
      WriteAudioUpTo(static_cast<std::size_t>(frame_count) *
                     kAudioSampleRate / VideoRecorder::kFps);
      writer->Finalize();  // 写 MP4 尾部索引
    }

    SafeRelease(&writer);
    if (mf_ok) MFShutdown();
    if (SUCCEEDED(com_hr)) CoUninitialize();
  }
};

VideoRecorder::VideoRecorder() = default;

VideoRecorder::~VideoRecorder() { Finish(); }

bool VideoRecorder::active() const { return impl_ != nullptr; }

int VideoRecorder::frame_count() const {
  return impl_ ? impl_->frame_count : last_frame_count_;
}

bool VideoRecorder::Start(const std::filesystem::path& path, int src_width,
                          int src_height) {
  Finish();  // 保险：确保上一个文件已写完
  last_frame_count_ = 0;
  if (src_width <= 0 || src_height <= 0) return false;

  auto impl = std::make_unique<Impl>();
  impl->src_width = src_width;
  impl->src_height = src_height;
  // 输出：等比放大到 kOutWidth 宽，高度取偶数（NV12 要求）
  impl->width = kOutWidth;
  impl->height = static_cast<int>(std::lround(
      static_cast<double>(src_height) * impl->width / src_width));
  if ((impl->height & 1) != 0) ++impl->height;
  impl->path = path;
  impl->worker = std::thread(&Impl::WorkerMain, impl.get());

  // 等工作线程完成 Media Foundation 初始化（成功 / 失败）
  {
    std::unique_lock<std::mutex> lock(impl->mutex);
    impl->cv.wait(lock, [&impl] { return impl->setup_done; });
  }
  if (!impl->setup_ok) {
    impl->worker.join();
    return false;
  }
  impl_ = std::move(impl);
  return true;
}

bool VideoRecorder::AddFrame(const void* bgra, int stride) {
  if (!impl_) return false;
  Impl& m = *impl_;

  // 只拷贝像素入队（很快）；放大、NV12 转换与 H.264 编码在 WorkerMain 里做
  const int row_bytes = m.src_width * 4;
  std::vector<std::uint8_t> pixels(static_cast<std::size_t>(row_bytes) *
                                   static_cast<std::size_t>(m.src_height));
  const auto* src = static_cast<const std::uint8_t*>(bgra);
  for (int y = 0; y < m.src_height; ++y) {
    std::memcpy(pixels.data() + static_cast<std::size_t>(y) * row_bytes,
                src + static_cast<std::size_t>(y) * stride,
                static_cast<std::size_t>(row_bytes));
  }

  {
    std::lock_guard<std::mutex> lock(m.mutex);
    if (m.queue.size() >= kMaxQueuedFrames) return false;  // 极端卡顿：丢帧保实时
    m.queue.push_back(std::move(pixels));
  }
  m.cv.notify_one();
  return true;
}

void VideoRecorder::AddSfx(const Pcm& samples, double at_seconds) {
  if (!impl_ || samples.empty()) return;
  Impl& m = *impl_;
  const std::size_t start = static_cast<std::size_t>(
      std::max(0.0, at_seconds) * kAudioSampleRate);
  std::lock_guard<std::mutex> lock(m.mutex);
  if (m.mix.size() < start + samples.size()) {
    m.mix.resize(start + samples.size(), 0);
  }
  for (std::size_t i = 0; i < samples.size(); ++i) {
    m.mix[start + i] += samples[i];  // 叠加混音（int32 存放，写 PCM 时再限幅）
  }
}

void VideoRecorder::Finish() {
  if (!impl_) return;
  {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->stop = true;
  }
  impl_->cv.notify_all();
  if (impl_->worker.joinable()) impl_->worker.join();  // 处理完剩余帧并 Finalize
  last_frame_count_ = impl_->frame_count;
  impl_.reset();
}

// —— MatchRecorder ——

MatchRecorder::MatchRecorder(Renderer* renderer, bool enabled)
    : renderer_(renderer), enabled_(enabled) {}

std::string MatchRecorder::BeginMatch(Rng::Seed seed) {
  writer_.Finish();
  path_.clear();
  next_capture_ = 0.0;
  end_phase_ = false;
  if (!enabled_ || !renderer_) return path_;

  int width = 0;
  int height = 0;
  int stride = 0;
  if (!renderer_->FrameBits(&width, &height, &stride) || width <= 0) {
    return path_;
  }

  std::error_code ec;
  std::filesystem::create_directories("recordings", ec);
  path_ = "recordings/match_" + std::to_string(seed) + ".mp4";
  if (!writer_.Start(path_, width, height)) {
    path_.clear();
  }
  return path_;
}

bool MatchRecorder::GrabFrame() {
  int width = 0;
  int height = 0;
  int stride = 0;
  const void* bits = renderer_->FrameBits(&width, &height, &stride);
  if (!bits) return false;
  return writer_.AddFrame(bits, stride);
}

void MatchRecorder::AddSfx(const Pcm& samples, double at_seconds) {
  writer_.AddSfx(samples, at_seconds);
}

bool MatchRecorder::AfterDraw(const World& world,
                              std::chrono::steady_clock::time_point now) {
  if (!writer_.active()) return false;

  if (world.state() == MatchState::kOngoing) {
    // 按对局时间每 1/kFps 秒抓一帧（与渲染帧率解耦）
    const double elapsed = world.elapsed_time();
    const double frame_interval = 1.0 / VideoRecorder::kFps;
    if (elapsed + 1e-9 >= next_capture_) {
      GrabFrame();
      next_capture_ += frame_interval;
      // 渲染跟不上时用重复帧补齐时间轴（最多补 8 帧，防极端卡顿）
      for (int extra = 0; extra < 8 && next_capture_ <= elapsed + 1e-9;
           ++extra) {
        GrabFrame();
        next_capture_ += frame_interval;
      }
      if (next_capture_ <= elapsed) {
        next_capture_ = elapsed + frame_interval;
      }
    }
    return false;
  }

  // 对局结束：按 kFps 时间轴补录一段结束画面（显示胜负与操作提示）；
  // 渲染跟不上时同战斗阶段一样用重复帧补齐时间轴
  const auto interval =
      std::chrono::duration_cast<std::chrono::steady_clock::duration>(
          std::chrono::duration<double>(1.0 / VideoRecorder::kFps));
  if (!end_phase_) {
    end_phase_ = true;
    end_phase_start_ = now;
    next_end_capture_ = now;  // 结束画面立即抓一帧
  }
  for (int extra = 0; extra < 8 && now >= next_end_capture_; ++extra) {
    GrabFrame();
    next_end_capture_ += interval;
  }
  if (next_end_capture_ < now) {
    next_end_capture_ = now + interval;  // 极端卡顿：跳过中间帧
  }
  if (now - end_phase_start_ >=
      std::chrono::duration_cast<std::chrono::steady_clock::duration>(
          std::chrono::duration<double>(kEndCaptureSeconds))) {
    writer_.Finish();
    return true;
  }
  return false;
}

void MatchRecorder::Finish() { writer_.Finish(); }

}  // namespace ball_fight
