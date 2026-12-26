#include "audio/sound_player.h"

// Windows 头文件的固定前置（见 docs/HANDOFF.md 复现注意）
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mmsystem.h>  // waveOut

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace ball_fight {
namespace {

constexpr int kSampleRate = 44100;
constexpr int kVoiceCount = 16;  // 可同时发声的声道数
constexpr double kTwoPi = 6.283185307179586;

using Pcm = std::vector<std::int16_t>;
using Wave = std::vector<double>;  // 合成时的浮点样本（值域约 [-1, 1]）

// —— 合成小工具 ——

// 叠加一段正弦扫频音（频率 f0 → f1；指数衰减 + 结尾线性渐隐，避免爆音）
void AddTone(Wave* wave, double start_sec, double dur, double f0, double f1,
             double decay_sec, double gain) {
  const std::size_t start = static_cast<std::size_t>(start_sec * kSampleRate);
  const std::size_t count = static_cast<std::size_t>(dur * kSampleRate);
  if (wave->size() < start + count) wave->resize(start + count, 0.0);
  double phase = 0.0;
  for (std::size_t i = 0; i < count; ++i) {
    const double frac = static_cast<double>(i) / static_cast<double>(count);
    const double freq = f0 + (f1 - f0) * frac;
    phase += kTwoPi * freq / kSampleRate;
    const double t = static_cast<double>(i) / kSampleRate;
    const double env = std::exp(-t / decay_sec) * (1.0 - frac);
    (*wave)[start + i] += std::sin(phase) * env * gain;
  }
}

// 叠加一段白噪声（xorshift32 生成，确定性；让撞击声更有质感）
void AddNoise(Wave* wave, double start_sec, double dur, double decay_sec,
              double gain, std::uint32_t seed) {
  const std::size_t start = static_cast<std::size_t>(start_sec * kSampleRate);
  const std::size_t count = static_cast<std::size_t>(dur * kSampleRate);
  if (wave->size() < start + count) wave->resize(start + count, 0.0);
  std::uint32_t state = seed | 1u;
  for (std::size_t i = 0; i < count; ++i) {
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    const double noise =
        static_cast<double>(state & 0xFFFFu) / 32768.0 - 1.0;  // [-1, 1)
    const double t = static_cast<double>(i) / kSampleRate;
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

// —— 各音效的音色 ——

Pcm MakeSniperHit() {  // 狙击命中：清脆的「叮」（高频下滑）
  Wave w(static_cast<std::size_t>(0.22 * kSampleRate), 0.0);
  AddTone(&w, 0.0, 0.20, 1250.0, 620.0, 0.05, 0.50);
  AddNoise(&w, 0.0, 0.015, 0.006, 0.35, 0x1234u);
  return ToPcm(w);
}

Pcm MakeShotgunHit() {  // 散射命中：短促轻柔的「嗒」
  Wave w(static_cast<std::size_t>(0.10 * kSampleRate), 0.0);
  AddTone(&w, 0.0, 0.085, 360.0, 230.0, 0.028, 0.34);
  AddNoise(&w, 0.0, 0.010, 0.005, 0.22, 0x5678u);
  return ToPcm(w);
}

Pcm MakeSpikeHit() {  // 地刺触伤：低沉的金属「铛」+ 噪声
  Wave w(static_cast<std::size_t>(0.26 * kSampleRate), 0.0);
  AddTone(&w, 0.0, 0.24, 190.0, 105.0, 0.06, 0.60);
  AddTone(&w, 0.0, 0.05, 940.0, 900.0, 0.02, 0.18);
  AddNoise(&w, 0.0, 0.06, 0.02, 0.42, 0x9ABCu);
  return ToPcm(w);
}

Pcm MakeWinJingle() {  // 胜利：上行 C5-E5-G5-C6 琶音
  Wave w(static_cast<std::size_t>(0.72 * kSampleRate), 0.0);
  AddTone(&w, 0.00, 0.14, 523.25, 523.25, 0.25, 0.36);
  AddTone(&w, 0.09, 0.14, 659.25, 659.25, 0.25, 0.36);
  AddTone(&w, 0.18, 0.14, 783.99, 783.99, 0.25, 0.36);
  AddTone(&w, 0.27, 0.42, 1046.50, 1046.50, 0.30, 0.42);
  return ToPcm(w);
}

Pcm MakeDrawJingle() {  // 平局：平和的两音 G4 → E4
  Wave w(static_cast<std::size_t>(0.52 * kSampleRate), 0.0);
  AddTone(&w, 0.00, 0.20, 392.00, 392.00, 0.20, 0.34);
  AddTone(&w, 0.17, 0.32, 329.63, 329.63, 0.22, 0.34);
  return ToPcm(w);
}

}  // namespace

struct SoundPlayer::Impl {
  struct Voice {
    WAVEHDR header{};
    Pcm buffer;  // 播放期间必须保持存活且地址不变
    bool in_use = false;
  };

  HWAVEOUT device = nullptr;
  bool muted = false;
  std::vector<Voice> voices;

  Pcm hit_sniper;
  Pcm hit_shotgun;
  Pcm hit_spike;
  Pcm win;
  Pcm draw;

  // 回收已经播完的声道（轮询 WHDR_DONE，不用回调线程）
  void ReclaimFinished() {
    for (Voice& v : voices) {
      if (v.in_use && (v.header.dwFlags & WHDR_DONE)) {
        waveOutUnprepareHeader(device, &v.header, sizeof(WAVEHDR));
        v.in_use = false;
      }
    }
  }

  // 找一个空闲声道并播放一段 PCM（声道全忙则丢弃本次音效）
  void Play(const Pcm& samples) {
    if (!device || muted || samples.empty()) return;
    ReclaimFinished();
    Voice* voice = nullptr;
    for (Voice& v : voices) {
      if (!v.in_use) {
        voice = &v;
        break;
      }
    }
    if (!voice) return;

    voice->buffer = samples;
    WAVEHDR& header = voice->header;
    std::memset(&header, 0, sizeof(header));
    header.lpData = reinterpret_cast<LPSTR>(voice->buffer.data());
    header.dwBufferLength =
        static_cast<DWORD>(voice->buffer.size() * sizeof(std::int16_t));
    if (waveOutPrepareHeader(device, &header, sizeof(WAVEHDR)) !=
        MMSYSERR_NOERROR) {
      return;
    }
    if (waveOutWrite(device, &header, sizeof(WAVEHDR)) != MMSYSERR_NOERROR) {
      waveOutUnprepareHeader(device, &header, sizeof(WAVEHDR));
      return;
    }
    voice->in_use = true;
  }
};

SoundPlayer::SoundPlayer() = default;

SoundPlayer::~SoundPlayer() { Shutdown(); }

bool SoundPlayer::Init() {
  Shutdown();
  impl_ = std::make_unique<Impl>();

  WAVEFORMATEX format{};
  format.wFormatTag = WAVE_FORMAT_PCM;
  format.nChannels = 1;
  format.nSamplesPerSec = kSampleRate;
  format.wBitsPerSample = 16;
  format.nBlockAlign = format.nChannels * format.wBitsPerSample / 8;
  format.nAvgBytesPerSec = format.nSamplesPerSec * format.nBlockAlign;
  format.cbSize = 0;
  if (waveOutOpen(&impl_->device, WAVE_MAPPER, &format, 0, 0, CALLBACK_NULL) !=
      MMSYSERR_NOERROR) {
    impl_.reset();
    return false;
  }

  impl_->voices.resize(kVoiceCount);  // 之后不再扩容，保证声道地址稳定
  impl_->hit_sniper = MakeSniperHit();
  impl_->hit_shotgun = MakeShotgunHit();
  impl_->hit_spike = MakeSpikeHit();
  impl_->win = MakeWinJingle();
  impl_->draw = MakeDrawJingle();
  return true;
}

void SoundPlayer::Shutdown() {
  if (!impl_) return;
  if (impl_->device) {
    waveOutReset(impl_->device);  // 停止所有正在播的声道（它们会变成 DONE）
    for (Impl::Voice& v : impl_->voices) {
      if (v.in_use) {
        waveOutUnprepareHeader(impl_->device, &v.header, sizeof(WAVEHDR));
        v.in_use = false;
      }
    }
    waveOutClose(impl_->device);
  }
  impl_.reset();
}

void SoundPlayer::SetMuted(bool muted) {
  if (impl_) impl_->muted = muted;
}

bool SoundPlayer::muted() const { return impl_ && impl_->muted; }

void SoundPlayer::PlayHit(AttackKind attacker) {
  if (!impl_) return;
  switch (attacker) {
    case AttackKind::kSniper:
      impl_->Play(impl_->hit_sniper);
      break;
    case AttackKind::kShotgun:
      impl_->Play(impl_->hit_shotgun);
      break;
    case AttackKind::kSpike:
      impl_->Play(impl_->hit_spike);
      break;
  }
}

void SoundPlayer::PlayEnd(MatchState state) {
  if (!impl_) return;
  if (state == MatchState::kDraw) {
    impl_->Play(impl_->draw);
  } else if (state != MatchState::kOngoing) {
    impl_->Play(impl_->win);
  }
}

void SoundPlayer::Update() {
  if (impl_) impl_->ReclaimFinished();
}

}  // namespace ball_fight
