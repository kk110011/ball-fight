#pragma once

#include <cstdint>
#include <vector>

#include "core/world.h"

namespace ball_fight {

// 一路 PCM 音频（44.1 kHz / 16-bit 单声道）
using Pcm = std::vector<std::int16_t>;

inline constexpr int kAudioSampleRate = 44100;

// 程序化合成的全部音效（确定性；不需要素材文件）。
// 播放（SoundPlayer）与录像混音（VideoRecorder）共用同一份数据。
struct SoundBank {
  Pcm hit_sniper;
  Pcm hit_shotgun;
  Pcm hit_spike;
  Pcm hit_poison;
  Pcm hit_mine;
  Pcm win;
  Pcm draw;
};

// 合成全部音效
SoundBank MakeSoundBank();

// 按事件取对应音效（EndSample 对 kOngoing 返回空 PCM）
const Pcm& HitSample(const SoundBank& bank, AttackKind attacker);
const Pcm& EndSample(const SoundBank& bank, MatchState state);

}  // namespace ball_fight
