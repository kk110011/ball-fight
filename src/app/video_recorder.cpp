#include "app/video_recorder.h"

// Windows 头文件的固定前置（见 docs/HANDOFF.md 复现注意）
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// Media Foundation：SinkWriter 编码 H.264 → MP4
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <objbase.h>

#include <algorithm>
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
// 视频码率（bps）：820×890@60 的文字/线条画面 8 Mbps 足够清晰
constexpr std::uint32_t kBitrate = 8000000;
constexpr std::int64_t kHundredNsPerSecond = 10000000;  // 1 秒 = 1e7 个 100ns

template <typename T>
void SafeRelease(T** ptr) {
  if (*ptr) {
    (*ptr)->Release();
    *ptr = nullptr;
  }
}

// BGRA（top-down）→ NV12（BT.601 视频范围：上半 Y 平面 + 下半 UV 交错平面）。
// 由我们自己转 NV12 而不是喂 RGB32：NV12 没有行序歧义，也不依赖系统装颜色转换器。
// 宽高必须为偶数（窗口客户区 820×890 满足）。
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
  int width = 0;
  int height = 0;
  std::filesystem::path path;  // 宽字符路径直接用
  int frame_count = 0;

  // 线程同步（主线程：入队 / 工作线程：出队编码）
  std::thread worker;
  std::mutex mutex;
  std::condition_variable cv;
  std::deque<std::vector<std::uint8_t>> queue;
  bool stop = false;
  bool setup_done = false;
  bool setup_ok = false;

  // Media Foundation 对象（仅工作线程使用）
  IMFSinkWriter* writer = nullptr;
  DWORD stream_index = 0;

  // 第 index 帧的时间戳（100ns 单位）
  static std::int64_t SampleTime(int index) {
    return static_cast<std::int64_t>(index) * kHundredNsPerSecond /
           VideoRecorder::kFps;
  }

  bool CreateWriter() {
    IMFAttributes* attrs = nullptr;
    if (FAILED(MFCreateAttributes(&attrs, 1))) return false;
    attrs->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
    const HRESULT create_hr =
        MFCreateSinkWriterFromURL(path.c_str(), nullptr, attrs, &writer);
    attrs->Release();
    if (FAILED(create_hr) || !writer) return false;

    // 输出：H.264 视频流
    IMFMediaType* out_type = nullptr;
    if (FAILED(MFCreateMediaType(&out_type))) return false;
    out_type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    out_type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
    out_type->SetUINT32(MF_MT_AVG_BITRATE, kBitrate);
    out_type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    MFSetAttributeSize(out_type, MF_MT_FRAME_SIZE,
                       static_cast<UINT32>(width),
                       static_cast<UINT32>(height));
    MFSetAttributeRatio(out_type, MF_MT_FRAME_RATE, VideoRecorder::kFps, 1);
    MFSetAttributeRatio(out_type, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    const HRESULT add_hr = writer->AddStream(out_type, &stream_index);
    out_type->Release();
    if (FAILED(add_hr)) return false;

    // 输入：NV12（由 ConvertBgraToNv12 自行转换）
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
    const HRESULT set_hr =
        writer->SetInputMediaType(stream_index, in_type, nullptr);
    in_type->Release();
    if (FAILED(set_hr)) return false;

    return SUCCEEDED(writer->BeginWriting());
  }

  bool WriteOneFrame(const std::uint8_t* bgra, std::uint8_t* nv12,
                     int index) {
    ConvertBgraToNv12(bgra, width * 4, width, height, nv12);

    const DWORD buffer_size = static_cast<DWORD>(nv12_buffer_size());
    IMFMediaBuffer* buffer = nullptr;
    if (FAILED(MFCreateMemoryBuffer(buffer_size, &buffer))) return false;
    BYTE* dst = nullptr;
    if (FAILED(buffer->Lock(&dst, nullptr, nullptr))) {
      buffer->Release();
      return false;
    }
    std::memcpy(dst, nv12, buffer_size);
    buffer->Unlock();
    buffer->SetCurrentLength(buffer_size);

    IMFSample* sample = nullptr;
    if (FAILED(MFCreateSample(&sample))) {
      buffer->Release();
      return false;
    }
    sample->AddBuffer(buffer);
    buffer->Release();

    sample->SetSampleTime(SampleTime(index));
    sample->SetSampleDuration(SampleTime(index + 1) - SampleTime(index));

    const HRESULT hr = writer->WriteSample(stream_index, sample);
    sample->Release();
    return SUCCEEDED(hr);
  }

  std::size_t nv12_buffer_size() const {
    return static_cast<std::size_t>(width) * height * 3 / 2;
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
        WriteOneFrame(pixels.data(), nv12.data(), frame_count);
        ++frame_count;
      }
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

bool VideoRecorder::Start(const std::filesystem::path& path, int width,
                          int height) {
  Finish();  // 保险：确保上一个文件已写完
  last_frame_count_ = 0;
  // NV12 要求偶数宽高
  if (width <= 0 || height <= 0 || (width & 1) != 0 || (height & 1) != 0) {
    return false;
  }

  auto impl = std::make_unique<Impl>();
  impl->width = width;
  impl->height = height;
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

  // 只拷贝像素入队（很快）；NV12 转换与 H.264 编码在 WorkerMain 里做
  const int row_bytes = m.width * 4;
  std::vector<std::uint8_t> pixels(static_cast<std::size_t>(row_bytes) *
                                   static_cast<std::size_t>(m.height));
  const auto* src = static_cast<const std::uint8_t*>(bgra);
  for (int y = 0; y < m.height; ++y) {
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

  // 对局结束：补录一段结束画面（显示胜负与操作提示）
  const auto frame_interval =
      std::chrono::duration<double>(1.0 / VideoRecorder::kFps);
  const auto frame_interval_ticks =
      std::chrono::duration_cast<std::chrono::steady_clock::duration>(
          frame_interval);
  if (!end_phase_) {
    end_phase_ = true;
    end_phase_start_ = now;
    last_end_capture_ = now - frame_interval_ticks;  // 结束画面立即抓一帧
  }
  if (now - last_end_capture_ >= frame_interval_ticks) {
    GrabFrame();
    last_end_capture_ = now;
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
