#pragma once

#include <vector>

#include "core/config.h"
#include "core/rng.h"
#include "core/vec2.h"

namespace ball_fight {

enum class Team { kRed, kBlue };
enum class AttackKind { kSniper, kShotgun };
enum class MatchState { kOngoing, kRedWin, kBlueWin, kDraw };

// 一只「蛐蛐」（球）。
struct Ball {
  Team team = Team::kRed;
  AttackKind attack = AttackKind::kSniper;
  Vec2 pos;
  Vec2 vel;
  double radius = kBallRadius;
  double hp = kBallHp;
  double attack_cooldown = 0.0;  // 距下次攻击剩余秒数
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
  explicit World(Rng::Seed seed);

  // 推进一个固定步长 kFixedDt（对局结束后调用无效果）。
  void Step();

  const Ball& red() const { return red_; }
  const Ball& blue() const { return blue_; }
  const std::vector<Projectile>& projectiles() const { return projectiles_; }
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
  void UpdateAttack(Ball& shooter, const Ball& target, double dt);
  void FireSniper(const Ball& shooter, const Ball& target);
  void FireShotgun(const Ball& shooter, const Ball& target);
  void MoveProjectiles(double dt);
  void ResolveProjectileHits();
  void SpawnHitEffects(const Projectile& bullet, const Ball& victim);
  void UpdateEffects(double dt);
  void UpdateResult();

  Rng rng_;
  Rng fx_rng_;  // 纯视觉特效专用（seed 派生），不扰动主随机流
  Rng::Seed seed_;
  Ball red_;
  Ball blue_;
  std::vector<Projectile> projectiles_;
  std::vector<Effect> effects_;
  double elapsed_ = 0.0;
  MatchState state_ = MatchState::kOngoing;
  int red_shots_ = 0;
  int red_hits_ = 0;
  int blue_shots_ = 0;
  int blue_hits_ = 0;
};

}  // namespace ball_fight
