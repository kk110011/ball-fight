#include "app/video_recorder.h"

// Windows 头文件的固定前置（见 docs/HANDOFF.md 复现注意）
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// GDI+（JPEG 编码器）
#include <objidl.h>
#include <gdiplus.h>

#include <algorithm>
#include <cstring>
#include <cwchar>

#include "core/world.h"
#include "render/renderer.h"

namespace ball_fight {
namespace {

// —— AVI 常量 ——
constexpr std::uint32_t kAvifHasIndex = 0x10;
constexpr std::uint32_t kAviifKeyFrame = 0x10;
constexpr std::uint32_t kMicroSecPerFrame = 1000000 / VideoRecorder::kFps;
constexpr ULONG kJpegQuality = 80;
constexpr double kEndCaptureSeconds = 1.5;  // 对局结束后补录的结束画面时长

void WriteTag(std::FILE* file, const char tag[4]) {
  std::fwrite(tag, 1, 4, file);
}

void WriteU16(std::FILE* file, std::uint16_t value) {
  std::fwrite(&value, 2, 1, file);
}

void WriteU32(std::FILE* file, std::uint32_t value) {
  std::fwrite(&value, 4, 1, file);
}

// 跳回指定位置改写一个 32 位字段，改完恢复文件末尾
void PatchU32(std::FILE* file, long pos, std::uint32_t value) {
  const long end = std::ftell(file);
  std::fseek(file, pos, SEEK_SET);
  WriteU32(file, value);
  std::fseek(file, end, SEEK_SET);
}

}  // namespace

VideoRecorder::~VideoRecorder() { Finish(); }

bool VideoRecorder::Start(const std::filesystem::path& path, int width,
                          int height) {
  Finish();  // 保险：确保上一个文件已写完
  if (width <= 0 || height <= 0) return false;

  width_ = width;
  height_ = height;
  frame_count_ = 0;
  max_frame_size_ = 0;
  total_frame_bytes_ = 0;
  index_.clear();

  file_ = std::fopen(path.string().c_str(), "wb+");
  if (!file_) return false;
  if (!InitEncoder()) {
    std::fclose(file_);
    file_ = nullptr;
    return false;
  }

  // —— RIFF('AVI ') ——
  WriteTag(file_, "RIFF");
  riff_size_pos_ = std::ftell(file_);
  WriteU32(file_, 0);  // 结束时回填
  WriteTag(file_, "AVI ");

  // —— LIST('hdrl') ——
  WriteTag(file_, "LIST");
  const long hdrl_size_pos = std::ftell(file_);
  WriteU32(file_, 0);  // 结束时回填
  WriteTag(file_, "hdrl");

  // avih：主头（56 字节）
  WriteTag(file_, "avih");
  WriteU32(file_, 56);
  WriteU32(file_, kMicroSecPerFrame);
  avih_max_bytes_pos_ = std::ftell(file_);
  WriteU32(file_, 0);  // dwMaxBytesPerSec（回填）
  WriteU32(file_, 0);  // dwPaddingGranularity
  WriteU32(file_, kAvifHasIndex);
  avih_total_frames_pos_ = std::ftell(file_);
  WriteU32(file_, 0);  // dwTotalFrames（回填）
  WriteU32(file_, 0);  // dwInitialFrames
  WriteU32(file_, 1);  // dwStreams
  avih_suggested_pos_ = std::ftell(file_);
  WriteU32(file_, 0);  // dwSuggestedBufferSize（回填）
  WriteU32(file_, static_cast<std::uint32_t>(width_));
  WriteU32(file_, static_cast<std::uint32_t>(height_));
  for (int i = 0; i < 4; ++i) WriteU32(file_, 0);  // dwReserved[4]

  // —— LIST('strl') ——
  WriteTag(file_, "LIST");
  const long strl_size_pos = std::ftell(file_);
  WriteU32(file_, 0);  // 结束时回填
  WriteTag(file_, "strl");

  // strh：流头（56 字节）
  WriteTag(file_, "strh");
  WriteU32(file_, 56);
  WriteTag(file_, "vids");
  WriteTag(file_, "MJPG");
  WriteU32(file_, 0);                               // dwFlags
  WriteU16(file_, 0);                               // wPriority
  WriteU16(file_, 0);                               // wLanguage
  WriteU32(file_, 0);                               // dwInitialFrames
  WriteU32(file_, 1);                               // dwScale
  WriteU32(file_, static_cast<std::uint32_t>(VideoRecorder::kFps));
  WriteU32(file_, 0);                               // dwStart
  strh_length_pos_ = std::ftell(file_);
  WriteU32(file_, 0);                               // dwLength（回填）
  strh_suggested_pos_ = std::ftell(file_);
  WriteU32(file_, 0);                               // dwSuggestedBufferSize（回填）
  WriteU32(file_, 0xFFFFFFFFu);                     // dwQuality
  WriteU32(file_, 0);                               // dwSampleSize
  WriteU16(file_, 0);                               // rcFrame.left
  WriteU16(file_, 0);                               // rcFrame.top
  WriteU16(file_, static_cast<std::uint16_t>(width_));
  WriteU16(file_, static_cast<std::uint16_t>(height_));

  // strf：BITMAPINFOHEADER（MJPG）
  WriteTag(file_, "strf");
  WriteU32(file_, 40);
  WriteU32(file_, 40);
  WriteU32(file_, static_cast<std::uint32_t>(width_));
  WriteU32(file_, static_cast<std::uint32_t>(height_));
  WriteU16(file_, 1);  // biPlanes
  WriteU16(file_, 24); // biBitCount
  WriteTag(file_, "MJPG");
  WriteU32(file_, static_cast<std::uint32_t>(width_) *
                      static_cast<std::uint32_t>(height_) * 3);
  WriteU32(file_, 0);
  WriteU32(file_, 0);
  WriteU32(file_, 0);
  WriteU32(file_, 0);

  // 回填 strl / hdrl 两个 LIST 的大小
  const long after_strl = std::ftell(file_);
  PatchU32(file_, strl_size_pos,
           static_cast<std::uint32_t>(after_strl - (strl_size_pos + 4)));
  PatchU32(file_, hdrl_size_pos,
           static_cast<std::uint32_t>(after_strl - (hdrl_size_pos + 4)));

  // —— LIST('movi')：帧数据从这里开始 ——
  WriteTag(file_, "LIST");
  movi_size_pos_ = std::ftell(file_);
  WriteU32(file_, 0);  // 结束时回填
  WriteTag(file_, "movi");
  movi_base_ = std::ftell(file_) - 4;  // "movi" 四字符码所在偏移（idx1 基准）
  return true;
}

bool VideoRecorder::AddFrame(const void* bgra, int stride) {
  if (!file_) return false;

  std::vector<std::uint8_t> jpeg;
  if (!EncodeJpeg(bgra, stride, &jpeg)) return false;

  const long chunk_pos = std::ftell(file_);
  WriteTag(file_, "00dc");
  WriteU32(file_, static_cast<std::uint32_t>(jpeg.size()));
  std::fwrite(jpeg.data(), 1, jpeg.size(), file_);
  if (jpeg.size() & 1) {
    const std::uint8_t pad = 0;
    std::fwrite(&pad, 1, 1, file_);  // 块按偶数字节对齐
  }

  IndexEntry entry;
  entry.offset = static_cast<std::uint32_t>(chunk_pos - movi_base_);
  entry.size = static_cast<std::uint32_t>(jpeg.size());
  index_.push_back(entry);

  max_frame_size_ = std::max(max_frame_size_, entry.size);
  total_frame_bytes_ += jpeg.size();
  ++frame_count_;
  return true;
}

void VideoRecorder::Finish() {
  if (!file_) return;

  // idx1：索引表
  WriteTag(file_, "idx1");
  WriteU32(file_, static_cast<std::uint32_t>(index_.size() * 16));
  for (const IndexEntry& entry : index_) {
    WriteTag(file_, "00dc");
    WriteU32(file_, kAviifKeyFrame);
    WriteU32(file_, entry.offset);
    WriteU32(file_, entry.size);
  }

  const long end_pos = std::ftell(file_);
  const long idx1_start =
      end_pos - static_cast<long>(index_.size() * 16) - 8;
  const std::uint32_t frames = static_cast<std::uint32_t>(frame_count_);

  // 回填各处长度
  PatchU32(file_, riff_size_pos_, static_cast<std::uint32_t>(end_pos - 8));
  PatchU32(file_, movi_size_pos_,
           static_cast<std::uint32_t>(idx1_start - (movi_size_pos_ + 4)));
  PatchU32(file_, avih_total_frames_pos_, frames);
  PatchU32(file_, strh_length_pos_, frames);
  PatchU32(file_, avih_suggested_pos_, max_frame_size_);
  PatchU32(file_, strh_suggested_pos_, max_frame_size_);
  const std::uint32_t max_bytes_per_sec =
      frames > 0
          ? static_cast<std::uint32_t>(total_frame_bytes_ * kFps / frames)
          : 0;
  PatchU32(file_, avih_max_bytes_pos_, max_bytes_per_sec);

  std::fclose(file_);
  file_ = nullptr;
  ShutdownEncoder();
}

bool VideoRecorder::InitEncoder() {
  Gdiplus::GdiplusStartupInput input;
  ULONG_PTR token = 0;
  if (Gdiplus::GdiplusStartup(&token, &input, nullptr) != Gdiplus::Ok) {
    return false;
  }
  gdiplus_token_ = static_cast<unsigned long long>(token);
  gdiplus_ready_ = true;

  UINT count = 0;
  UINT bytes = 0;
  Gdiplus::GetImageEncodersSize(&count, &bytes);
  if (bytes == 0) return false;
  std::vector<std::uint8_t> buffer(bytes);
  auto* codecs = reinterpret_cast<Gdiplus::ImageCodecInfo*>(buffer.data());
  if (Gdiplus::GetImageEncoders(count, bytes, codecs) != Gdiplus::Ok) {
    return false;
  }
  for (UINT i = 0; i < count; ++i) {
    if (std::wcscmp(codecs[i].MimeType, L"image/jpeg") == 0) {
      std::memcpy(jpeg_clsid_, &codecs[i].Clsid, 16);
      return true;
    }
  }
  return false;
}

void VideoRecorder::ShutdownEncoder() {
  if (gdiplus_ready_) {
    Gdiplus::GdiplusShutdown(static_cast<ULONG_PTR>(gdiplus_token_));
    gdiplus_ready_ = false;
    gdiplus_token_ = 0;
  }
}

bool VideoRecorder::EncodeJpeg(const void* bgra, int stride,
                               std::vector<std::uint8_t>* out) {
  if (!gdiplus_ready_) return false;

  // GDI+ 只读包装像素：32bppRGB（BGRA 字节序，无 alpha 语义）
  Gdiplus::Bitmap bmp(width_, height_, stride, PixelFormat32bppRGB,
                      static_cast<BYTE*>(const_cast<void*>(bgra)));
  if (bmp.GetLastStatus() != Gdiplus::Ok) return false;

  IStream* stream = nullptr;
  if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream))) return false;

  ULONG quality = kJpegQuality;
  Gdiplus::EncoderParameters params;
  params.Count = 1;
  params.Parameter[0].Guid = Gdiplus::EncoderQuality;
  params.Parameter[0].Type = Gdiplus::EncoderParameterValueTypeLong;
  params.Parameter[0].NumberOfValues = 1;
  params.Parameter[0].Value = &quality;

  const Gdiplus::Status status =
      bmp.Save(stream, reinterpret_cast<const CLSID*>(jpeg_clsid_), &params);
  if (status != Gdiplus::Ok) {
    stream->Release();
    return false;
  }

  STATSTG stat{};
  stream->Stat(&stat, STATFLAG_NONAME);
  const std::uint64_t size = stat.cbSize.QuadPart;
  HGLOBAL global = nullptr;
  GetHGlobalFromStream(stream, &global);
  const void* data = GlobalLock(global);
  if (!data || size == 0) {
    if (data) GlobalUnlock(global);
    stream->Release();
    return false;
  }
  out->resize(static_cast<std::size_t>(size));
  std::memcpy(out->data(), data, out->size());
  GlobalUnlock(global);
  stream->Release();
  return true;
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
  path_ = "recordings/match_" + std::to_string(seed) + ".avi";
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
    if (world.elapsed_time() + 1e-9 >= next_capture_) {
      GrabFrame();
      next_capture_ += 1.0 / VideoRecorder::kFps;
      if (next_capture_ <= world.elapsed_time()) {
        // 卡顿导致掉帧时直接跳过错过的时刻，避免连录同一帧
        next_capture_ = world.elapsed_time() + 1.0 / VideoRecorder::kFps;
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
