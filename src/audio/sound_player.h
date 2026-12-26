#pragma once

#include <memory>

#include "audio/sound_bank.h"
#include "core/world.h"

namespace ball_fight {

// 音效播放：waveOut 实时播放（零第三方依赖、无需音频素材文件）。
// 音效数据来自 SoundBank（与录像混音共用同一份合成结果）。
// 只在窗口模式使用；初始化失败（无音频设备等）时所有播放为空操作。
class SoundPlayer {
 public:
  explicit SoundPlayer(SoundBank bank);
  ~SoundPlayer();
  SoundPlayer(const SoundPlayer&) = delete;
  SoundPlayer& operator=(const SoundPlayer&) = delete;

  // 初始化音频设备；失败返回 false（之后静默运行）。
  bool Init();
  void Shutdown();

  void SetMuted(bool muted);
  bool muted() const;

  // 命中音效：按攻击方球种区分（狙击 / 散射 / 地刺 三种音色）
  void PlayHit(AttackKind attacker);
  // 结束音效：胜利 / 平局
  void PlayEnd(MatchState state);

  // 每帧调用一次：回收已播完的声道
  void Update();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
  SoundBank bank_;
};

}  // namespace ball_fight
