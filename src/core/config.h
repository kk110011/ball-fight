#pragma once

// V1.0 全部可调参数（对应 docs/DESIGN.md §5 参数表）。
// 球种一览见 world.h 的 AttackKind；下面五个结构体就是全部球种（共 5 种）的数值。
// 改数值后跑 `--headless --games 1000` 看胜率是否仍接近 50%。

namespace ball_fight {

// —— 场地与时间 ——
inline constexpr double kArenaSize = 1000.0;    // 场地边长（逻辑单位）
inline constexpr double kFixedDt = 1.0 / 120.0; // 物理固定步长（秒）
inline constexpr double kMaxMatchTime = 60.0;   // 单局时限（秒）

// —— 球 ——
inline constexpr double kBallRadius = 55.0;
inline constexpr double kBallHp = 100.0;
inline constexpr double kBallBaseSpeed = 450.0;
inline constexpr double kBallSpeedJitter = 0.10;  // 初速 × U(0.9, 1.1)
inline constexpr double kSpawnMargin = 80.0;      // 出生点（球心）距墙 ≥ 80
inline constexpr double kSpawnMinGap = 150.0;     // 两球出生最小间距

// —— 子弹与攻击节奏 ——
inline constexpr double kBulletRadius = 10.0;
inline constexpr double kAttackIntervalJitter = 0.15;  // 间隔 × U(0.85, 1.15)
inline constexpr double kInitialCooldownLo = 0.5;      // 首次冷却 = 间隔 × U(0.5, 1.0)

// —— 球种 1/5 · 狙击 sniper（远程单发；默认红球）——
// 每 interval 秒朝目标射 1 发高速子弹：命中扣 damage，但有 dodge_chance 概率被闪避
struct SniperConfig {
  double interval = 1.0;        // 基础攻击间隔（秒）
  double damage = 10.0;         // 单发伤害
  double bullet_speed = 1150.0;  // 子弹速度
  double spread_deg = 6.0;      // 瞄准偏差 ±(度)
  double dodge_chance = 0.15;   // 被闪避概率
};
inline constexpr SniperConfig kSniper{};

// —— 球种 2/5 · 散射 shotgun（扇形连发；默认蓝球）——
// 每 interval 秒朝目标扇形射 fan_count 发子弹（单发伤害低、弹速慢、不会闪避）
struct ShotgunConfig {
  double interval = 1.63;       // 基础攻击间隔（秒）
  double damage = 4.0;          // 每发伤害
  double bullet_speed = 770.0;  // 子弹速度
  double fan_deg = 20.0;        // 扇形半张角（度）
  int fan_count = 5;            // 每次发射弹数
  double jitter_deg = 3.0;      // 每发额外随机抖动 ±(度)
};
inline constexpr ShotgunConfig kShotgun{};

// —— 球种 3/5 · 地刺 spike（近战：不射子弹，靠相撞的尖刺扎伤对手）——
struct SpikeConfig {
  double contact_damage = 30.0;    // 尖刺接触一次的伤害
  double cooldown = 1.0;           // 两次触伤之间的冷却（秒）
  double speed_multiplier = 1.15;  // 初速倍率（撞得更勤，接触机会更多）
};
inline constexpr SpikeConfig kSpike{};

// —— 球种 4/5 · 毒气 poison（沿途留下毒气云：敌人钻进去会持续中毒）——
// 不发射子弹；每 drop_interval 秒在当前位置留一团毒气（自己免疫），
// 敌人球心在毒气圈内时按时间累计中毒，每满 tick_interval 秒受 damage 伤害
struct PoisonConfig {
  double drop_interval = 0.45;    // 每隔多少秒留下一团毒气（基础值，带间隔抖动）
  double cloud_radius = 105.0;    // 毒气云半径（球心进入圈内才算中毒）
  double cloud_lifetime = 3.7;    // 每团毒气的存在时长（秒）
  double tick_interval = 0.5;     // 在毒气里累计满这么多秒就掉一次血
  double damage = 12.0;           // 每次中毒伤害
  double speed_multiplier = 1.0;  // 初速倍率（调大可加快移动 / 拉疏毒气轨迹）
};
inline constexpr PoisonConfig kPoison{};

// —— 球种 5/5 · 炸弹 mine（沿途放炸弹：敌人碰到就炸）——
// 不发射子弹；每 drop_interval 秒在当前位置放一颗炸弹（自己免疫、一直有效直到被碰）；
// 敌人球体碰到炸弹（球心距 ≤ 球半径 + mine_radius）立刻受 damage 伤害，炸弹随即消失
struct MineConfig {
  double drop_interval = 1.85;    // 每隔多少秒放一颗炸弹（基础值，带间隔抖动）
  double mine_radius = 18.0;      // 炸弹半径（触发距离 = 球半径 + 炸弹半径）
  double damage = 15.0;           // 碰到炸弹的伤害
  double speed_multiplier = 1.0;  // 初速倍率（调大可加快移动 / 拉硫炸弹轨迹）
};
inline constexpr MineConfig kMine{};

}  // namespace ball_fight
