#pragma once

#include <chrono>
#include <filesystem>
#include <memory>
#include <string>

#include "audio/sound_bank.h"
#include "core/rng.h"

namespace ball_fight {

class Renderer;
class World;

// 对局录像：把渲染帧放大到 1080 宽，经 Media Foundation（SinkWriter）
// 编码为 H.264，同时把游戏音效按时间线混成 AAC 音轨，封装成 MP4。
// Windows 自带组件，零第三方依赖。
// 主线程只负责把像素拷入队列、登记音效；编码与写盘在工作线程完成。
class VideoRecorder {
 public:
  // 录像帧率：与物理步长 kFixedDt=1/120 对齐，每个模拟步录一帧（真 120 fps）
  static constexpr int kFps = 120;
  static constexpr int kOutWidth = 1080; // 输出视频宽（高按比例取偶数）

  VideoRecorder();
  ~VideoRecorder();
  VideoRecorder(const VideoRecorder&) = delete;
  VideoRecorder& operator=(const VideoRecorder&) = delete;

  bool active() const;
  int frame_count() const;

  // 创建 MP4 文件并启动编码线程。src_width/height 为抓到的帧尺寸（如 820×890），
  // 输出会等比放大到 kOutWidth 宽。失败返回 false。
  bool Start(const std::filesystem::path& path, int src_width, int src_height);

  // 提交一帧：bgra 为 top-down 的 BGRA 像素，stride 为行字节数。
  // 只做像素拷贝入队（很快）；队列满（极端卡顿）时返回 false 并丢弃。
  bool AddFrame(const void* bgra, int stride);

  // 登记一个音效：把 samples 叠加到录像时间线 at_seconds 处（越界自动截断）。
  // 音效时间以「录像时间」计（对局中即对局时间 elapsed）。
  void AddSfx(const Pcm& samples, double at_seconds);

  // 等待队列处理完、写完音频与 MP4 尾部并关闭文件；可重复调用。
  void Finish();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
  int last_frame_count_ = 0;  // Finish 之后仍可查询总帧数
};

// 管理「随对局起止」的录像：开局录到对局结束，再补录 1.5 s 结束画面。
// 渲染跟不上 kFps 时用重复帧补齐时间轴，保证录像时长与对局时长一致。
class MatchRecorder {
 public:
  MatchRecorder(Renderer* renderer, bool enabled);

  // 新对局开始（含重开）：启用时创建 recordings/match_<seed>.mp4。
  // 返回录像文件路径；未启用或失败返回空串。
  std::string BeginMatch(Rng::Seed seed);

  // 每帧 Draw 之后调用；返回 true 表示录像在本次调用中刚刚收尾。
  bool AfterDraw(const World& world,
                 std::chrono::steady_clock::time_point now);

  // 登记音效到当前录像（未在录像时为空操作）。
  void AddSfx(const Pcm& samples, double at_seconds);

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
  std::chrono::steady_clock::time_point next_end_capture_{};  // 结束画面下一帧时刻
};

}  // namespace ball_fight
