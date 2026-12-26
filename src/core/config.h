#pragma once

// V1.0 全部可调参数（对应 docs/DESIGN.md §5 参数表）。
// 改数值后跑 `--headless --games 1000` 看胜率是否仍接近 50%。

namespace ball_fight {

// —— 场地与时间 ——
inline constexpr double kArenaSize = 1000.0;    // 场地边长（逻辑单位）
inline constexpr double kFixedDt = 1.0 / 120.0; // 物理固定步长（秒）
inline constexpr double kMaxMatchTime = 60.0;   // 单局时限（秒）

// —— 球 ——
inline constexpr double kBallRadius = 55.0;
inline constexpr double kBallHp = 100.0;
inline constexpr double kBallBaseSpeed = 350.0;
inline constexpr double kBallSpeedJitter = 0.10;  // 初速 × U(0.9, 1.1)
inline constexpr double kSpawnMargin = 80.0;      // 出生点（球心）距墙 ≥ 80
inline constexpr double kSpawnMinGap = 150.0;     // 两球出生最小间距

// —— 子弹与攻击节奏 ——
inline constexpr double kBulletRadius = 10.0;
inline constexpr double kAttackIntervalJitter = 0.15;  // 间隔 × U(0.85, 1.15)
inline constexpr double kInitialCooldownLo = 0.5;      // 首次冷却 = 间隔 × U(0.5, 1.0)

// —— 红球 · 狙击 ——
struct SniperConfig {
  double interval = 1.0;        // 基础攻击间隔（秒）
  double damage = 10.0;         // 单发伤害
  double bullet_speed = 900.0;  // 子弹速度
  double spread_deg = 6.0;      // 瞄准偏差 ±(度)
  double dodge_chance = 0.15;   // 被闪避概率
};
inline constexpr SniperConfig kSniper{};

// —— 蓝球 · 散射 ——
struct ShotgunConfig {
  double interval = 1.63;       // 基础攻击间隔（秒）
  double damage = 4.0;          // 每发伤害
  double bullet_speed = 600.0;  // 子弹速度
  double fan_deg = 20.0;        // 扇形半张角（度）
  int fan_count = 5;            // 每次发射弹数
  double jitter_deg = 3.0;      // 每发额外随机抖动 ±(度)
};
inline constexpr ShotgunConfig kShotgun{};

// —— 地刺球（近战：接触时用尖刺伤害对手）——
struct SpikeConfig {
  double contact_damage = 30.0;    // 尖刺接触一次的伤害
  double cooldown = 1.0;           // 两次触伤之间的冷却（秒）
  double speed_multiplier = 1.46;  // 初速倍率（撞得更勤，接触机会更多）
};
inline constexpr SpikeConfig kSpike{};

}  // namespace ball_fight
