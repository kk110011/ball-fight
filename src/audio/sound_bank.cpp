#include "audio/sound_bank.h"

#include <algorithm>
#include <cmath>

namespace ball_fight {
namespace {

constexpr double kTwoPi = 6.283185307179586;

using Wave = std::vector<double>;  // 合成时的浮点样本（值域约 [-1, 1]）

// 叠加一段正弦扫频音（频率 f0 → f1；指数衰减 + 结尾线性渐隐，避免爆音）
void AddTone(Wave* wave, double start_sec, double dur, double f0, double f1,
             double decay_sec, double gain) {
  const std::size_t start =
      static_cast<std::size_t>(start_sec * kAudioSampleRate);
  const std::size_t count =
      static_cast<std::size_t>(dur * kAudioSampleRate);
  if (wave->size() < start + count) wave->resize(start + count, 0.0);
  double phase = 0.0;
  for (std::size_t i = 0; i < count; ++i) {
    const double frac = static_cast<double>(i) / static_cast<double>(count);
    const double freq = f0 + (f1 - f0) * frac;
    phase += kTwoPi * freq / kAudioSampleRate;
    const double t = static_cast<double>(i) / kAudioSampleRate;
    const double env = std::exp(-t / decay_sec) * (1.0 - frac);
    (*wave)[start + i] += std::sin(phase) * env * gain;
  }
}

// 叠加一段白噪声（xorshift32 生成，确定性；让撞击声更有质感）
void AddNoise(Wave* wave, double start_sec, double dur, double decay_sec,
              double gain, std::uint32_t seed) {
  const std::size_t start =
      static_cast<std::size_t>(start_sec * kAudioSampleRate);
  const std::size_t count =
      static_cast<std::size_t>(dur * kAudioSampleRate);
  if (wave->size() < start + count) wave->resize(start + count, 0.0);
  std::uint32_t state = seed | 1u;
  for (std::size_t i = 0; i < count; ++i) {
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    const double noise =
        static_cast<double>(state & 0xFFFFu) / 32768.0 - 1.0;  // [-1, 1)
    const double t = static_cast<double>(i) / kAudioSampleRate;
    const double env = std::exp(-t / decay_sec);
    (*wave)[start + i] += noise * env * gain;
  }
}

// 浮点样本 → 16bit PCM（限制在 [-1, 1] 防破音）
Pcm ToPcm(const Wave& wave) {
  Pcm pcm(wave.size());
  for (std::size_t i = 0; i < wave.size(); ++i) {
    const double v = std::clamp(wave[i], -1.0, 1.0);
    pcm[i] = static_cast<std::int16_t>(std::lround(v * 32767.0));
  }
  return pcm;
}

Pcm MakeSniperHit() {  // 狙击命中：清脆的「叮」（高频下滑）
  Wave w(static_cast<std::size_t>(0.22 * kAudioSampleRate), 0.0);
  AddTone(&w, 0.0, 0.20, 1250.0, 620.0, 0.05, 0.50);
  AddNoise(&w, 0.0, 0.015, 0.006, 0.35, 0x1234u);
  return ToPcm(w);
}

Pcm MakeShotgunHit() {  // 散射命中：短促轻柔的「嗒」
  Wave w(static_cast<std::size_t>(0.10 * kAudioSampleRate), 0.0);
  AddTone(&w, 0.0, 0.085, 360.0, 230.0, 0.028, 0.34);
  AddNoise(&w, 0.0, 0.010, 0.005, 0.22, 0x5678u);
  return ToPcm(w);
}

Pcm MakeSpikeHit() {  // 地刺触伤：低沉的金属「铛」+ 噪声
  Wave w(static_cast<std::size_t>(0.26 * kAudioSampleRate), 0.0);
  AddTone(&w, 0.0, 0.24, 190.0, 105.0, 0.06, 0.60);
  AddTone(&w, 0.0, 0.05, 940.0, 900.0, 0.02, 0.18);
  AddNoise(&w, 0.0, 0.06, 0.02, 0.42, 0x9ABCu);
  return ToPcm(w);
}

Pcm MakePoisonHit() {  // 毒气中毒：低闷的「嘶——」+ 气泡音
  Wave w(static_cast<std::size_t>(0.20 * kAudioSampleRate), 0.0);
  AddTone(&w, 0.0, 0.18, 230.0, 140.0, 0.05, 0.42);
  AddTone(&w, 0.02, 0.12, 520.0, 360.0, 0.04, 0.16);
  AddNoise(&w, 0.0, 0.14, 0.055, 0.22, 0x2468u);
  return ToPcm(w);
}

Pcm MakeMineHit() {  // 地雷爆炸：低沉「轰」+ 碎屑噪声
  Wave w(static_cast<std::size_t>(0.34 * kAudioSampleRate), 0.0);
  AddTone(&w, 0.0, 0.32, 120.0, 45.0, 0.09, 0.65);
  AddTone(&w, 0.0, 0.10, 320.0, 110.0, 0.04, 0.25);
  AddNoise(&w, 0.0, 0.28, 0.07, 0.48, 0x1357u);
  return ToPcm(w);
}

Pcm MakeWinJingle() {  // 胜利：上行 C5-E5-G5-C6 琶音
  Wave w(static_cast<std::size_t>(0.72 * kAudioSampleRate), 0.0);
  AddTone(&w, 0.00, 0.14, 523.25, 523.25, 0.25, 0.36);
  AddTone(&w, 0.09, 0.14, 659.25, 659.25, 0.25, 0.36);
  AddTone(&w, 0.18, 0.14, 783.99, 783.99, 0.25, 0.36);
  AddTone(&w, 0.27, 0.42, 1046.50, 1046.50, 0.30, 0.42);
  return ToPcm(w);
}

Pcm MakeDrawJingle() {  // 平局：平和的两音 G4 → E4
  Wave w(static_cast<std::size_t>(0.52 * kAudioSampleRate), 0.0);
  AddTone(&w, 0.00, 0.20, 392.00, 392.00, 0.20, 0.34);
  AddTone(&w, 0.17, 0.32, 329.63, 329.63, 0.22, 0.34);
  return ToPcm(w);
}

}  // namespace

SoundBank MakeSoundBank() {
  SoundBank bank;
  bank.hit_sniper = MakeSniperHit();
  bank.hit_shotgun = MakeShotgunHit();
  bank.hit_spike = MakeSpikeHit();
  bank.hit_poison = MakePoisonHit();
  bank.hit_mine = MakeMineHit();
  bank.win = MakeWinJingle();
  bank.draw = MakeDrawJingle();
  return bank;
}

const Pcm& HitSample(const SoundBank& bank, AttackKind attacker) {
  switch (attacker) {
    case AttackKind::kSniper:
      return bank.hit_sniper;
    case AttackKind::kShotgun:
      return bank.hit_shotgun;
    case AttackKind::kSpike:
      return bank.hit_spike;
    case AttackKind::kPoison:
      return bank.hit_poison;
    case AttackKind::kMine:
      return bank.hit_mine;
  }
  return bank.hit_sniper;
}

const Pcm& EndSample(const SoundBank& bank, MatchState state) {
  static const Pcm kEmpty;
  if (state == MatchState::kDraw) return bank.draw;
  if (state == MatchState::kRedWin || state == MatchState::kBlueWin) {
    return bank.win;
  }
  return kEmpty;
}

}  // namespace ball_fight
