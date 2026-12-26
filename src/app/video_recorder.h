#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "core/rng.h"

namespace ball_fight {

class Renderer;
class World;

// 对局录像：把渲染帧编码成 JPEG（GDI+）并封装为 MJPEG AVI 文件。
// 只写文件、不改动模拟；GDI+ 是 Windows 自带组件，无第三方依赖。
// 主线程只负责把像素拷入队列，JPEG 编码与写盘在工作线程完成，避免拖慢渲染。
class VideoRecorder {
 public:
  static constexpr int kFps = 60;  // 录像帧率（按对局时间定帧）

  VideoRecorder() = default;
  ~VideoRecorder();
  VideoRecorder(const VideoRecorder&) = delete;
  VideoRecorder& operator=(const VideoRecorder&) = delete;

  bool active() const { return file_ != nullptr; }
  int frame_count() const { return frame_count_; }

  // 创建文件并写入 AVI 头。失败返回 false。
  bool Start(const std::filesystem::path& path, int width, int height);

  // 写入一帧：bgra 为 top-down 的 BGRA 像素，stride 为行字节数。
  bool AddFrame(const void* bgra, int stride);

  // 写索引、回填长度并关闭文件；可重复调用。
  void Finish();

 private:
  struct IndexEntry {
    std::uint32_t offset;  // 相对 'movi' 四字符码的偏移
    std::uint32_t size;
  };

  void WorkerMain();  // 工作线程：JPEG 编码 + 写帧块
  void WriteFrameChunk(const std::vector<std::uint8_t>& jpeg);

  std::FILE* file_ = nullptr;
  int width_ = 0;
  int height_ = 0;

  std::thread worker_;
  std::mutex mutex_;
  std::condition_variable cv_;
  std::deque<std::vector<std::uint8_t>> queue_;
  bool stop_ = false;

  // 以下由工作线程写，Finish() join 之后才由主线程读
  int frame_count_ = 0;
  std::uint32_t max_frame_size_ = 0;
  std::uint64_t total_frame_bytes_ = 0;
  std::vector<IndexEntry> index_;

  // 回填用：AVI 各长度字段在文件中的偏移
  long riff_size_pos_ = 0;
  long avih_max_bytes_pos_ = 0;
  long avih_total_frames_pos_ = 0;
  long avih_suggested_pos_ = 0;
  long strh_length_pos_ = 0;
  long strh_suggested_pos_ = 0;
  long movi_size_pos_ = 0;
  long movi_base_ = 0;
};

// 管理「随对局起止」的录像：开局录到对局结束，再补录 1.5 s 结束画面。
class MatchRecorder {
 public:
  MatchRecorder(Renderer* renderer, bool enabled);

  // 新对局开始（含重开）：启用时创建 recordings/match_<seed>.avi。
  // 返回录像文件路径；未启用或失败返回空串。
  std::string BeginMatch(Rng::Seed seed);

  // 每帧 Draw 之后调用；返回 true 表示录像在本次调用中刚刚收尾。
  bool AfterDraw(const World& world,
                 std::chrono::steady_clock::time_point now);

  // 重开或退出前调用：把当前录像收尾（可重复调用）。
  void Finish();

  bool active() const { return writer_.active(); }
  const std::string& path() const { return path_; }
  int frame_count() const { return writer_.frame_count(); }

 private:
  bool GrabFrame();

  Renderer* renderer_ = nullptr;
  bool enabled_ = false;
  VideoRecorder writer_;
  std::string path_;
  double next_capture_ = 0.0;  // 下一帧对应的对局时间（秒）
  bool end_phase_ = false;
  std::chrono::steady_clock::time_point end_phase_start_{};
  std::chrono::steady_clock::time_point last_end_capture_{};
};

}  // namespace ball_fight
