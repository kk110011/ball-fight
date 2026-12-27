#pragma once

#include <vector>

#include "core/config.h"
#include "core/rng.h"
#include "core/vec2.h"

namespace ball_fight {

enum class Team { kRed, kBlue };

// ★ 球种一览：当前共 5 种（球的「种类」= 它的攻击方式）。
// 新增球种要同步改 4 处：① 本枚举 ② config.h 加参数结构体
// ③ world.cpp 加发射 / 伤害逻辑与名字映射 ④ docs/DESIGN.md §2.3 / §5 登记数值。
enum class AttackKind {
  // 狙击（--vs 写 sniper，画面显示「狙击」）：远程单发
  // 每 1.0 s 朝目标射 1 发高速子弹：10 伤 / ±6° 瞄准偏差 / 15% 概率被闪避
  kSniper,
  // 散射（--vs 写 shotgun，画面显示「散射」）：扇形 5 连发
  // 每 1.63 s 射 5 发扇形子弹：每发 4 伤 / 弹速慢 / 不会闪避 / ±20° 扇面 + ±3° 抖动
  kShotgun,
  // 地刺（--vs 写 spike，画面显示「地刺」）：近战，不发射子弹
  // 与对手相撞时用尖刺扎伤它：每次 30 伤（冷却 1.0 s），初速 ×1.15 略快（更容易撞到人）
  kSpike,
  // 毒气（--vs 写 poison，画面显示「毒气」）：沿途留下毒气云，不发射子弹
  // 每 0.45 s 在当前位置留一团毒气（半径 105，持续 3.7 s，自己免疫）；
  // 敌人球心在毒气内时按「暴露时间」累计中毒，每满 0.5 s 受 12 伤（与球速无关）
  kPoison,
  // 地雷（--vs 写 mine，画面显示「地雷」）：沿途往地下埋雷，不发射子弹
  // 每 1.85 s 在当前位置埋 1 颗雷（半径 18，一直埋着直到被踩，自己免疫）；
  // 敌人球体碰到地雷立刻受 15 伤，地雷随即消失
  kMine,
};

enum class MatchState { kOngoing, kRedWin, kBlueWin, kDraw };

// 球的种类显示名（画面用）与命令行键名（--vs 参数用）
const char* AttackKindName(AttackKind kind);           // "狙击" / "散射" / "地刺" / "毒气" / "地雷"
const wchar_t* AttackKindWideName(AttackKind kind);    // 宽字符版（窗口渲染用）
bool ParseAttackKind(const char* text, AttackKind* out);  // sniper / shotgun / spike / poison / mine

// 一只「蛐蛐」（球）。
struct Ball {
  Team team = Team::kRed;
  AttackKind attack = AttackKind::kSniper;
  Vec2 pos;
  Vec2 vel;
  double radius = kBallRadius;
  double hp = kBallHp;
  double attack_cooldown = 0.0;  // 距下次攻击剩余秒数
  double poison_meter = 0.0;     // 中毒累积：身处毒气中按时间累加，满 tick_interval 就掉一次血
  double hit_flash = 0.0;        // 受击反馈（1→0 衰减），渲染用
};

// 子弹。
struct Projectile {
  Team owner = Team::kRed;
  Vec2 pos;
  Vec2 vel;
  double radius = kBulletRadius;
  double damage = 0.0;
  double dodge_chance = 0.0;  // 目标闪避概率（0 = 必中）
  bool dead = false;          // 本步内待移除（撞墙 / 命中）
};

// 毒气球留下的毒气云：不动的圆形区域，存在一段时间后消散。
// 只伤害 owner 的对手（放毒气的一方免疫）。
struct PoisonCloud {
  Team owner = Team::kRed;             // 谁放的毒气
  Vec2 pos;
  double radius = kPoison.cloud_radius;    // 毒气半径
  double time_left = kPoison.cloud_lifetime;  // 剩余存在时间（秒），≤ 0 即消散
};

// 地雷球埋下的地雷：不动、一直埋在「地下」，敌人碰到即引爆并消失。
// 只伤害 owner 的对手（埋雷方免疫）。
struct Mine {
  Team owner = Team::kRed;        // 谁埋的雷
  Vec2 pos;
  double radius = kMine.mine_radius;  // 地雷半径（触发距离 = 球半径 + 它）
  bool dead = false;              // 本步内已引爆，待移除
};

// 命中特效（纯视觉，不影响模拟结果；随机数用独立的 fx RNG）。
enum class EffectKind { kRing, kSpark, kDamageNumber };

struct Effect {
  EffectKind kind = EffectKind::kRing;
  Team owner = Team::kRed;  // 决定颜色：来自哪一方的子弹
  Vec2 pos;
  Vec2 vel;                 // 火花 / 伤害数字的位移速度
  double age = 0.0;
  double lifetime = 0.3;
  double value = 0.0;       // 圆环：起始半径；火花：半径；数字：伤害值
};

// 一局比赛的完整模拟（纯逻辑、零平台依赖）。
// 固定步长推进；所有行为只取决于构造时的 seed。
class World {
 public:
  // 对战场双方种类默认：狙击（红） vs 散射（蓝）
  explicit World(Rng::Seed seed, AttackKind red_kind = AttackKind::kSniper,
                 AttackKind blue_kind = AttackKind::kShotgun);

  // 推进一个固定步长 kFixedDt（对局结束后调用无效果）。
  void Step();

  const Ball& red() const { return red_; }
  const Ball& blue() const { return blue_; }
  const std::vector<Projectile>& projectiles() const { return projectiles_; }
  const std::vector<PoisonCloud>& poison_clouds() const {
    return poison_clouds_;
  }
  const std::vector<Mine>& mines() const { return mines_; }
  const std::vector<Effect>& effects() const { return effects_; }
  double elapsed_time() const { return elapsed_; }
  MatchState state() const { return state_; }
  Rng::Seed seed() const { return seed_; }
  int shots(Team team) const;
  int hits(Team team) const;

 private:
  void SpawnBalls();
  void InitMotion(Ball& ball);
  void MoveBall(Ball& ball, double dt);
  void ResolveBallCollision();
  void TrySpikeDamage(Ball& spike, Ball& victim);
  void UpdateAttack(Ball& shooter, const Ball& target, double dt);
  void FireSniper(const Ball& shooter, const Ball& target);
  void FireShotgun(const Ball& shooter, const Ball& target);
  void DropPoisonCloud(const Ball& owner);
  void UpdatePoisonClouds(double dt);
  void DropMine(const Ball& owner);
  void UpdateMines();
  void MoveProjectiles(double dt);
  void ResolveProjectileHits();
  void SpawnHitEffects(Team owner, Vec2 impact_pos, const Ball& victim,
                       double damage);
  void UpdateEffects(double dt);
  void UpdateResult();

  Rng rng_;
  Rng fx_rng_;  // 纯视觉特效专用（seed 派生），不扰动主随机流
  Rng::Seed seed_;
  Ball red_;
  Ball blue_;
  std::vector<Projectile> projectiles_;
  std::vector<PoisonCloud> poison_clouds_;
  std::vector<Mine> mines_;
  std::vector<Effect> effects_;
  double elapsed_ = 0.0;
  MatchState state_ = MatchState::kOngoing;
  int red_shots_ = 0;
  int red_hits_ = 0;
  int blue_shots_ = 0;
  int blue_hits_ = 0;
};

}  // namespace ball_fight
