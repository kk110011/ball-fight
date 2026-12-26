#include "core/rng.h"

#include <numbers>

namespace ball_fight {
namespace {

constexpr double kTwoPi = 2.0 * std::numbers::pi;

}  // namespace

Rng::Rng(Seed seed) : engine_(seed) {}

Rng::Seed Rng::RandomSeed() {
  std::random_device device;
  const std::uint64_t hi = device();
  const std::uint64_t lo = device();
  return (hi << 32) ^ lo;
}

double Rng::Uniform(double lo, double hi) {
  std::uniform_real_distribution<double> dist(lo, hi);
  return dist(engine_);
}

double Rng::Angle() { return Uniform(0.0, kTwoPi); }

bool Rng::Chance(double p) { return Uniform(0.0, 1.0) < p; }

}  // namespace ball_fight
