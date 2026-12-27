#include "app/headless.h"

#include <algorithm>
#include <cstdio>

#include "core/config.h"
#include "core/world.h"

namespace ball_fight {
namespace {

constexpr double kInBoundEps = 1e-6;
constexpr double kBalancedLo = 0.45;  // 胜率合理区间下限
constexpr double kBalancedHi = 0.55;  // 胜率合理区间上限

struct Stats {
  int red_wins = 0;
  int blue_wins = 0;
  int draws = 0;
  int timeouts = 0;  // 超时按血量判定的局数
  double total_duration = 0.0;
  double total_red_hp = 0.0;
  double total_blue_hp = 0.0;
  long long red_shots = 0;
  long long red_hits = 0;
  long long blue_shots = 0;
  long long blue_hits = 0;
};

bool BallInsideArena(const Ball& ball) {
  const double lo = ball.radius - kInBoundEps;
  const double hi = kArenaSize - ball.radius + kInBoundEps;
  return ball.pos.x >= lo && ball.pos.x <= hi && ball.pos.y >= lo &&
         ball.pos.y <= hi;
}

double HitRate(long long hits, long long shots) {
  return shots > 0 ? 100.0 * static_cast<double>(hits) / shots : 0.0;
}

}  // namespace

int RunHeadless(const HeadlessOptions& options) {
  if (options.games <= 0) {
    std::printf("--games 必须为正整数\n");
    return 2;
  }

  const Rng::Seed base_seed =
      options.has_base_seed ? options.base_seed : Rng::RandomSeed();
  std::printf("Ball Fight 无画面批跑：%d 局，种子 %llu .. %llu\n", options.games,
              static_cast<unsigned long long>(base_seed),
              static_cast<unsigned long long>(base_seed + options.games - 1));

  Stats stats;
  const int max_steps = static_cast<int>(kMaxMatchTime / kFixedDt) + 10;

  for (int game_index = 0; game_index < options.games; ++game_index) {
    const Rng::Seed seed =
        base_seed + static_cast<Rng::Seed>(game_index);
    World world(seed, options.red_kind, options.blue_kind);

    int steps = 0;
    while (world.state() == MatchState::kOngoing && steps < max_steps) {
      world.Step();
      ++steps;
      if (!BallInsideArena(world.red()) || !BallInsideArena(world.blue())) {
        std::printf("[自检失败] seed=%llu 第 %d 步有球出界\n",
                    static_cast<unsigned long long>(seed), steps);
        return 1;
      }
    }
    if (world.state() == MatchState::kOngoing) {
      std::printf("[自检失败] seed=%llu 超过最大步数仍未结束\n",
                  static_cast<unsigned long long>(seed));
      return 1;
    }
    if (world.elapsed_time() > kMaxMatchTime + 1e-6) {
      std::printf("[自检失败] seed=%llu 时长 %.3f s 超过时限\n",
                  static_cast<unsigned long long>(seed),
                  world.elapsed_time());
      return 1;
    }

    switch (world.state()) {
      case MatchState::kRedWin:
        ++stats.red_wins;
        break;
      case MatchState::kBlueWin:
        ++stats.blue_wins;
        break;
      case MatchState::kDraw:
        ++stats.draws;
        break;
      case MatchState::kOngoing:
        break;
    }
    if (world.elapsed_time() >= kMaxMatchTime - 1e-6) {
      ++stats.timeouts;
    }
    stats.total_duration += world.elapsed_time();
    stats.total_red_hp += std::max(0.0, world.red().hp);
    stats.total_blue_hp += std::max(0.0, world.blue().hp);
    stats.red_shots += world.shots(Team::kRed);
    stats.red_hits += world.hits(Team::kRed);
    stats.blue_shots += world.shots(Team::kBlue);
    stats.blue_hits += world.hits(Team::kBlue);
  }

  const double games = static_cast<double>(options.games);
  const auto pct = [games](int count) { return 100.0 * count / games; };
  const char* red_name = AttackKindName(options.red_kind);
  const char* blue_name = AttackKindName(options.blue_kind);

  std::printf("\n=== 统计（%d 局：红·%s vs 蓝·%s）===\n", options.games,
              red_name, blue_name);
  std::printf("红·%s 胜: %4d (%5.1f%%)\n", red_name, stats.red_wins,
              pct(stats.red_wins));
  std::printf("蓝·%s 胜: %4d (%5.1f%%)\n", blue_name, stats.blue_wins,
              pct(stats.blue_wins));
  std::printf("平局      : %4d (%5.1f%%)\n", stats.draws, pct(stats.draws));
  std::printf("其中超时结束: %d 局（%.1f%%）\n", stats.timeouts,
              pct(stats.timeouts));
  std::printf("平均时长  : %.2f s（时限 %.0f s）\n",
              stats.total_duration / games, kMaxMatchTime);
  std::printf("平均剩余血量: 红 %.1f / 蓝 %.1f\n",
              stats.total_red_hp / games, stats.total_blue_hp / games);
  const auto print_attack_stats = [games](const char* who, AttackKind kind,
                                          long long hits, long long shots) {
    if (kind == AttackKind::kSpike) {
      std::printf("%s·%s 触伤: 共 %lld 次（平均每局 %.1f 次）\n", who,
                  AttackKindName(kind), hits, hits / games);
    } else if (kind == AttackKind::kPoison) {
      std::printf("%s·%s 中毒: 共 %lld 次（平均每局 %.1f 次）\n", who,
                  AttackKindName(kind), hits, hits / games);
    } else if (kind == AttackKind::kMine) {
      std::printf("%s·%s 引爆: 共 %lld 次（平均每局 %.1f 次）\n", who,
                  AttackKindName(kind), hits, hits / games);
    } else {
      std::printf("%s·%s 命中率: %5.1f%%（%lld 命中 / %lld 发射）\n", who,
                  AttackKindName(kind), HitRate(hits, shots), hits, shots);
    }
  };
  print_attack_stats("红", options.red_kind, stats.red_hits, stats.red_shots);
  print_attack_stats("蓝", options.blue_kind, stats.blue_hits,
                     stats.blue_shots);
  std::printf("自检: 通过（球未出界，%d 局全部正常结束）\n", options.games);

  const double red_win_rate = static_cast<double>(stats.red_wins) / games;
  if (red_win_rate < kBalancedLo || red_win_rate > kBalancedHi) {
    std::printf(
        "提示: 红·%s 胜率 %.1f%% 超出 %.0f%%~%.0f%%，可调 core/config.h 后重跑批跑\n",
        red_name, red_win_rate * 100.0, kBalancedLo * 100.0,
        kBalancedHi * 100.0);
  }
  return 0;
}

}  // namespace ball_fight
