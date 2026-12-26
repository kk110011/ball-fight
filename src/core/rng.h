#pragma once

#include <cstdint>
#include <random>

namespace ball_fight {

// 全局唯一随机源。约定：所有随机行为都必须经过这里（见 docs/DESIGN.md §4）。
class Rng {
 public:
  using Seed = std::uint64_t;

  // 用给定种子构造：同 seed 产生完全相同的随机序列。
  explicit Rng(Seed seed);

  // 生成一个新的随机种子（每局开局用）。
  static Seed RandomSeed();

  // [lo, hi) 均匀分布。
  double Uniform(double lo, double hi);

  // [0, 2π) 均匀角度（弧度）。
  double Angle();

  // 以概率 p 返回 true。
  bool Chance(double p);

 private:
  std::mt19937_64 engine_;
};

}  // namespace ball_fight
