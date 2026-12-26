// Ball Fight（电子斗蛐蛐）入口：命令行解析 + 窗口主循环 / 无画面批跑。

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>

#include "app/game.h"
#include "app/headless.h"
#include "app/video_recorder.h"
#include "core/rng.h"
#include "core/world.h"
#include "render/renderer.h"

namespace {

using ball_fight::AttackKind;
using ball_fight::AttackKindName;
using ball_fight::Game;
using ball_fight::HeadlessOptions;
using ball_fight::MatchRecorder;
using ball_fight::MatchState;
using ball_fight::ParseAttackKind;
using ball_fight::Renderer;
using ball_fight::Rng;

void PrintUsage() {
  std::printf(
      "用法:\n"
      "  ball_fight.exe                             打开窗口对战（随机 seed）\n"
      "  ball_fight.exe --seed N                    指定 seed 打开窗口\n"
      "  ball_fight.exe --vs 红,蓝                   指定对战双方：sniper / shotgun / spike（默认 sniper,shotgun）\n"
      "  ball_fight.exe --record                    录像：每局存为 recordings/match_<seed>.avi\n"
      "  ball_fight.exe --headless [--games N] [--seed S]\n"
      "                                             无画面批跑（默认 1000 局）\n"
      "  ball_fight.exe --frames N                  渲染 N 帧后自动退出（自测）\n");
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

const char* ResultText(MatchState state) {
  switch (state) {
    case MatchState::kRedWin:
      return "红·狙击 获胜";
    case MatchState::kBlueWin:
      return "蓝·散射 获胜";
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
      if (const std::string path = recorder.BeginMatch(game.seed());
          !path.empty()) {
        LogLine("开始录像: " + path);
      }
    }

    game.Advance(dt);
    renderer->Draw(game.world());

    // 录像：对局中按 30 fps 抓帧；结束后补录结束画面并自动收尾
    if (recorder.AfterDraw(game.world(), now)) {
      LogLine(SavedRecordingMessage(recorder));
    }

    // 对局结果写入日志（控制台 + ball_fight.log）
    const MatchState state = game.world().state();
    if (state != MatchState::kOngoing && !result_logged) {
      result_logged = true;
      char line[160];
      std::snprintf(line, sizeof(line), "对局结束: %s，用时 %.1f s，seed=%llu",
                    ResultText(state), game.world().elapsed_time(),
                    static_cast<unsigned long long>(game.seed()));
      LogLine(line);
    }

    ++frames;
    if (max_frames > 0 && frames >= max_frames) break;

    Sleep(1);  // 让出 CPU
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
