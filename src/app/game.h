#pragma once

#include "core/rng.h"
#include "core/world.h"

namespace ball_fight {

// 控制层：把真实时间换算成固定步长，推进 World。
class Game {
 public:
  explicit Game(Rng::Seed seed);

  // 传入两帧之间的真实秒数；内部用累加器换算成 kFixedDt 的整数倍步数。
  void Advance(double real_seconds);

  // 用新 seed 重开一局。
  void Restart(Rng::Seed seed);

  const World& world() const { return world_; }
  Rng::Seed seed() const { return world_.seed(); }

 private:
  World world_;
  double accumulator_ = 0.0;
};

}  // namespace ball_fight
