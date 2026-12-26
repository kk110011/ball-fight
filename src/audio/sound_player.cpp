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

#include <cstring>
#include <vector>

namespace ball_fight {
namespace {

constexpr int kVoiceCount = 16;  // 可同时发声的声道数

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

SoundPlayer::SoundPlayer(SoundBank bank) : bank_(std::move(bank)) {}

SoundPlayer::~SoundPlayer() { Shutdown(); }

bool SoundPlayer::Init() {
  Shutdown();
  impl_ = std::make_unique<Impl>();

  WAVEFORMATEX format{};
  format.wFormatTag = WAVE_FORMAT_PCM;
  format.nChannels = 1;
  format.nSamplesPerSec = kAudioSampleRate;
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
  impl_->Play(HitSample(bank_, attacker));
}

void SoundPlayer::PlayEnd(MatchState state) {
  if (!impl_) return;
  impl_->Play(EndSample(bank_, state));
}

void SoundPlayer::Update() {
  if (impl_) impl_->ReclaimFinished();
}

}  // namespace ball_fight
