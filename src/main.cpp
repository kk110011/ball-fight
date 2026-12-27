// Ball Fight（电子斗蛐蛐）入口：命令行解析 + 窗口主循环 / 无画面批跑。

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mmsystem.h>  // timeBeginPeriod（WIN32_LEAN_AND_MEAN 下不在 windows.h 里）

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>

#include "app/game.h"
#include "app/headless.h"
#include "app/video_recorder.h"
#include "audio/sound_bank.h"
#include "audio/sound_player.h"
#include "core/rng.h"
#include "core/world.h"
#include "render/renderer.h"

namespace {

using ball_fight::AttackKind;
using ball_fight::AttackKindName;
using ball_fight::EndSample;
using ball_fight::Game;
using ball_fight::HeadlessOptions;
using ball_fight::HitSample;
using ball_fight::MakeSoundBank;
using ball_fight::MatchRecorder;
using ball_fight::MatchState;
using ball_fight::ParseAttackKind;
using ball_fight::Renderer;
using ball_fight::Rng;
using ball_fight::SoundBank;
using ball_fight::SoundPlayer;
using ball_fight::Team;

// 把系统定时器精度提到 1 ms。默认 Sleep(1) 实际睡约 15.6 ms，
// 渲染循环只能跑到 ~60 Hz，跟不上 120 fps 录像（会补大量重复帧）。
// 构造时提升、析构时还原。
class TimerResolutionGuard {
 public:
  TimerResolutionGuard() { timeBeginPeriod(1); }
  ~TimerResolutionGuard() { timeEndPeriod(1); }
  TimerResolutionGuard(const TimerResolutionGuard&) = delete;
  TimerResolutionGuard& operator=(const TimerResolutionGuard&) = delete;
};

void PrintUsage() {
  std::printf(
      "用法:\n"
      "  ball_fight.exe                             打开窗口对战（随机 seed）\n"
      "  ball_fight.exe --seed N                    指定 seed 打开窗口\n"
      "  ball_fight.exe --vs 红,蓝                   指定对战双方（默认 sniper,shotgun）：\n"
      "      sniper=狙击（远程单发）  shotgun=散射（扇形五连发）\n"
      "      spike=地刺（近战触伤）  poison=毒气（沿途留毒气，敌人中毒）\n"
      "      mine=炸弹（沿途放炸弹，敌人碰到爆炸）\n"
      "  ball_fight.exe --record                    录像：每局存为 recordings/match_<seed>.mp4（H.264 120 fps + AAC 音效）\n"
      "  ball_fight.exe --headless [--games N] [--seed S]\n"
      "                                             无画面批跑（默认 1000 局）\n"
      "  ball_fight.exe --frames N                  渲染 N 帧后自动退出（自测）\n"
      "  （窗口内按键：R 重开 · M 静音 · Esc 退出）\n");
}

bool ParseSeed(const char* text, Rng::Seed* out) {
  char* end = nullptr;
  const unsigned long long value = std::strtoull(text, &end, 10);
  if (end == text || *end != '\0') return false;
  *out = static_cast<Rng::Seed>(value);
  return true;
}

// 解析 "红,蓝" 形式的对战双方，如 sniper,shotgun / spike,sniper
bool ParseVs(const char* text, AttackKind* red, AttackKind* blue) {
  const char* comma = std::strchr(text, ',');
  if (!comma) return false;
  const std::string left(text, static_cast<std::size_t>(comma - text));
  const std::string right(comma + 1);
  return ParseAttackKind(left.c_str(), red) &&
         ParseAttackKind(right.c_str(), blue);
}

// 同时打印到控制台并追加到工作目录下的 ball_fight.log
void LogLine(const std::string& text) {
  std::printf("%s\n", text.c_str());
  std::FILE* file = std::fopen("ball_fight.log", "a");
  if (file) {
    std::fprintf(file, "%s\n", text.c_str());
    std::fclose(file);
  }
}

// 日志里的对局结果文字（按实际球种命名，如「蓝·毒气 获胜」）
std::string ResultText(const ball_fight::World& world) {
  switch (world.state()) {
    case MatchState::kRedWin:
      return std::string("红·") + AttackKindName(world.red().attack) +
             " 获胜";
    case MatchState::kBlueWin:
      return std::string("蓝·") + AttackKindName(world.blue().attack) +
             " 获胜";
    case MatchState::kDraw:
      return "平局";
    case MatchState::kOngoing:
      break;
  }
  return "";
}

std::string SavedRecordingMessage(const MatchRecorder& recorder) {
  return "录像已保存: " + recorder.path() + "（" +
         std::to_string(recorder.frame_count()) + " 帧）";
}

int RunWindow(Rng::Seed seed, bool has_seed, int max_frames, bool record,
              AttackKind red_kind, AttackKind blue_kind) {
  // 主循环靠 Sleep(1) 限速：提精度后才能跑到数百 Hz，每步模拟都有新帧可录
  TimerResolutionGuard timer_guard;

  std::unique_ptr<Renderer> renderer = ball_fight::CreateWin32Renderer();
  if (!renderer) {
    std::fprintf(stderr, "窗口创建失败\n");
    return 1;
  }

  Game game(has_seed ? seed : Rng::RandomSeed(), red_kind, blue_kind);
  LogLine("开局 seed=" + std::to_string(game.seed()) + " 对战=" +
          AttackKindName(red_kind) + " vs " + AttackKindName(blue_kind));

  MatchRecorder recorder(renderer.get(), record);
  if (const std::string path = recorder.BeginMatch(game.seed());
      !path.empty()) {
    LogLine("开始录像: " + path);
  }

  const SoundBank sound_bank = MakeSoundBank();
  SoundPlayer sound(sound_bank);
  if (sound.Init()) {
    LogLine("音效已开启（按 M 静音）");
  } else {
    LogLine("音效初始化失败，静音运行");
  }
  int prev_red_hits = 0;
  int prev_blue_hits = 0;
  MatchState prev_state = MatchState::kOngoing;

  using Clock = std::chrono::steady_clock;
  auto last_time = Clock::now();
  int frames = 0;
  bool result_logged = false;

  while (renderer->PumpMessages()) {
    const auto now = Clock::now();
    const double dt = std::chrono::duration<double>(now - last_time).count();
    last_time = now;

    if (renderer->TakeRestartRequest()) {
      if (recorder.active()) {
        recorder.Finish();
        LogLine(SavedRecordingMessage(recorder));
      }
      game.Restart(Rng::RandomSeed());
      LogLine("重开 seed=" + std::to_string(game.seed()));
      result_logged = false;
      prev_red_hits = 0;
      prev_blue_hits = 0;
      prev_state = MatchState::kOngoing;
      if (const std::string path = recorder.BeginMatch(game.seed());
          !path.empty()) {
        LogLine("开始录像: " + path);
      }
    }

    if (renderer->TakeMuteToggle()) {
      sound.SetMuted(!sound.muted());
      LogLine(sound.muted() ? "音效已静音（按 M 恢复）"
                            : "音效已开启（按 M 静音）");
    }

    game.Advance(dt);
    renderer->Draw(game.world());

    // 录像：对局中按 120 fps 抓帧；结束后补录结束画面并自动收尾
    if (recorder.AfterDraw(game.world(), now)) {
      LogLine(SavedRecordingMessage(recorder));
    }

    // 音效：命中（按攻击方球种选音色）与结束（胜利 / 平局）；
    // 同时按对局时间登记进录像（若在录像），这样导出的 MP4 里也有声音
    {
      const ball_fight::World& world = game.world();
      const int red_hits = world.hits(Team::kRed);
      const int blue_hits = world.hits(Team::kBlue);
      const double game_time = world.elapsed_time();
      if (red_hits > prev_red_hits) {
        sound.PlayHit(world.red().attack);
        recorder.AddSfx(HitSample(sound_bank, world.red().attack), game_time);
      }
      if (blue_hits > prev_blue_hits) {
        sound.PlayHit(world.blue().attack);
        recorder.AddSfx(HitSample(sound_bank, world.blue().attack), game_time);
      }
      prev_red_hits = red_hits;
      prev_blue_hits = blue_hits;
      const MatchState now_state = world.state();
      if (now_state != prev_state) {
        if (now_state != MatchState::kOngoing) {
          sound.PlayEnd(now_state);
          recorder.AddSfx(EndSample(sound_bank, now_state), game_time);
        }
        prev_state = now_state;
      }
      sound.Update();
    }

    // 对局结果写入日志（控制台 + ball_fight.log）
    const MatchState state = game.world().state();
    if (state != MatchState::kOngoing && !result_logged) {
      result_logged = true;
      char line[160];
      std::snprintf(line, sizeof(line), "对局结束: %s，用时 %.1f s，seed=%llu",
                    ResultText(game.world()).c_str(),
                    game.world().elapsed_time(),
                    static_cast<unsigned long long>(game.seed()));
      LogLine(line);
    }

    ++frames;
    if (max_frames > 0 && frames >= max_frames) break;

    Sleep(1);  // 让出 CPU（定时器已提至 1 ms，循环约数百 Hz）
  }

  if (recorder.active()) {
    recorder.Finish();
    LogLine(SavedRecordingMessage(recorder));
  }
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  SetConsoleOutputCP(CP_UTF8);  // 控制台中文输出不乱码

  bool headless = false;
  bool record = false;
  int games = 1000;
  Rng::Seed seed = 0;
  bool has_seed = false;
  int max_frames = 0;
  AttackKind red_kind = AttackKind::kSniper;
  AttackKind blue_kind = AttackKind::kShotgun;

  for (int i = 1; i < argc; ++i) {
    const char* arg = argv[i];
    if (std::strcmp(arg, "--headless") == 0) {
      headless = true;
    } else if (std::strcmp(arg, "--games") == 0 && i + 1 < argc) {
      games = std::atoi(argv[++i]);
    } else if (std::strcmp(arg, "--seed") == 0 && i + 1 < argc) {
      if (!ParseSeed(argv[++i], &seed)) {
        std::fprintf(stderr, "--seed 需要一个非负整数\n");
        return 2;
      }
      has_seed = true;
    } else if (std::strcmp(arg, "--vs") == 0 && i + 1 < argc) {
      if (!ParseVs(argv[++i], &red_kind, &blue_kind)) {
        std::fprintf(stderr,
                     "--vs 格式应为 红,蓝（sniper / shotgun / spike），"
                     "如 sniper,shotgun 或 spike,sniper\n");
        return 2;
      }
    } else if (std::strcmp(arg, "--frames") == 0 && i + 1 < argc) {
      max_frames = std::atoi(argv[++i]);
    } else if (std::strcmp(arg, "--record") == 0) {
      record = true;
    } else if (std::strcmp(arg, "--help") == 0 ||
               std::strcmp(arg, "-h") == 0) {
      PrintUsage();
      return 0;
    } else {
      std::fprintf(stderr, "未知参数: %s\n\n", arg);
      PrintUsage();
      return 2;
    }
  }

  if (headless) {
    HeadlessOptions options;
    options.games = games;
    options.base_seed = seed;
    options.has_base_seed = has_seed;
    options.red_kind = red_kind;
    options.blue_kind = blue_kind;
    return ball_fight::RunHeadless(options);
  }
  return RunWindow(seed, has_seed, max_frames, record, red_kind, blue_kind);
}
