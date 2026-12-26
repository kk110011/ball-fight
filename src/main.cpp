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

#include "app/game.h"
#include "app/headless.h"
#include "core/rng.h"
#include "render/renderer.h"

namespace {

using ball_fight::Game;
using ball_fight::HeadlessOptions;
using ball_fight::Renderer;
using ball_fight::Rng;

void PrintUsage() {
  std::printf(
      "用法:\n"
      "  ball_fight.exe                             打开窗口对战（随机 seed）\n"
      "  ball_fight.exe --seed N                    指定 seed 打开窗口\n"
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

int RunWindow(Rng::Seed seed, bool has_seed, int max_frames) {
  std::unique_ptr<Renderer> renderer = ball_fight::CreateWin32Renderer();
  if (!renderer) {
    std::fprintf(stderr, "窗口创建失败\n");
    return 1;
  }

  Game game(has_seed ? seed : Rng::RandomSeed());
  std::printf("本局 seed: %llu（按 R 重开会换新 seed，Esc 退出）\n",
              static_cast<unsigned long long>(game.seed()));

  using Clock = std::chrono::steady_clock;
  auto last_time = Clock::now();
  int frames = 0;

  while (renderer->PumpMessages()) {
    const auto now = Clock::now();
    const double dt = std::chrono::duration<double>(now - last_time).count();
    last_time = now;

    if (renderer->TakeRestartRequest()) {
      game.Restart(Rng::RandomSeed());
      std::printf("重开，新 seed: %llu\n",
                  static_cast<unsigned long long>(game.seed()));
    }

    game.Advance(dt);
    renderer->Draw(game.world());
    ++frames;
    if (max_frames > 0 && frames >= max_frames) break;

    Sleep(1);  // 让出 CPU
  }
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  SetConsoleOutputCP(CP_UTF8);  // 控制台中文输出不乱码

  bool headless = false;
  int games = 1000;
  Rng::Seed seed = 0;
  bool has_seed = false;
  int max_frames = 0;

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
    } else if (std::strcmp(arg, "--frames") == 0 && i + 1 < argc) {
      max_frames = std::atoi(argv[++i]);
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
    return ball_fight::RunHeadless(options);
  }
  return RunWindow(seed, has_seed, max_frames);
}
