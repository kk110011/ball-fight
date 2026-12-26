#include "app/game.h"

#include <algorithm>

#include "core/config.h"

namespace ball_fight {
namespace {

// 单帧最多补算的模拟时间，防止窗口拖动/卡顿后一次补太多步（死亡螺旋）。
constexpr double kMaxFrameTime = 0.25;

}  // namespace

Game::Game(Rng::Seed seed, AttackKind red_kind, AttackKind blue_kind)
    : red_kind_(red_kind),
      blue_kind_(blue_kind),
      world_(seed, red_kind, blue_kind) {}

void Game::Advance(double real_seconds) {
  accumulator_ += std::min(real_seconds, kMaxFrameTime);
  while (accumulator_ >= kFixedDt) {
    world_.Step();
    accumulator_ -= kFixedDt;
  }
}

void Game::Restart(Rng::Seed seed) {
  world_ = World(seed, red_kind_, blue_kind_);
  accumulator_ = 0.0;
}

}  // namespace ball_fight
