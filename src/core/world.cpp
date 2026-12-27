#include "core/world.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>

#include "core/config.h"

namespace ball_fight {
namespace {

constexpr double kDegToRad = std::numbers::pi / 180.0;

// 视觉特效 RNG 的种子扰动（与主随机流隔离，保证特效不影响对局结果）
constexpr Rng::Seed kFxSeedSalt = 0x9e3779b97f4a7c15ULL;

double BaseInterval(AttackKind kind) {
  switch (kind) {
    case AttackKind::kSniper:
      return kSniper.interval;
    case AttackKind::kShotgun:
      return kShotgun.interval;
    case AttackKind::kSpike:
      return kSpike.cooldown;
    case AttackKind::kPoison:
      return kPoison.drop_interval;
    case AttackKind::kMine:
      return kMine.drop_interval;
  }
  return 0.0;
}

void ClampBallInsideArena(Ball& ball) {
  const double lo = ball.radius;
  const double hi = kArenaSize - ball.radius;
  ball.pos.x = std::clamp(ball.pos.x, lo, hi);
  ball.pos.y = std::clamp(ball.pos.y, lo, hi);
}

}  // namespace

// 球的种类 → 画面 / 日志显示的中文名（新增球种时这里要同步加 case）
const char* AttackKindName(AttackKind kind) {
  switch (kind) {
    case AttackKind::kSniper:
      return "狙击";
    case AttackKind::kShotgun:
      return "散射";
    case AttackKind::kSpike:
      return "地刺";
    case AttackKind::kPoison:
      return "毒气";
    case AttackKind::kMine:
      return "炸弹";
  }
  return "?";
}

const wchar_t* AttackKindWideName(AttackKind kind) {
  switch (kind) {
    case AttackKind::kSniper:
      return L"狙击";
    case AttackKind::kShotgun:
      return L"散射";
    case AttackKind::kSpike:
      return L"地刺";
    case AttackKind::kPoison:
      return L"毒气";
    case AttackKind::kMine:
      return L"炸弹";
  }
  return L"?";
}

bool ParseAttackKind(const char* text, AttackKind* out) {
  if (std::strcmp(text, "sniper") == 0) {
    *out = AttackKind::kSniper;
  } else if (std::strcmp(text, "shotgun") == 0) {
    *out = AttackKind::kShotgun;
  } else if (std::strcmp(text, "spike") == 0) {
    *out = AttackKind::kSpike;
  } else if (std::strcmp(text, "poison") == 0) {
    *out = AttackKind::kPoison;
  } else if (std::strcmp(text, "mine") == 0) {
    *out = AttackKind::kMine;
  } else {
    return false;
  }
  return true;
}

World::World(Rng::Seed seed, AttackKind red_kind, AttackKind blue_kind)
    : rng_(seed), fx_rng_(seed ^ kFxSeedSalt), seed_(seed) {
  red_.team = Team::kRed;
  red_.attack = red_kind;
  blue_.team = Team::kBlue;
  blue_.attack = blue_kind;
  SpawnBalls();
}

void World::SpawnBalls() {
  // #1 随机项：抛硬币决定谁在左半区
  const bool red_left = rng_.Chance(0.5);
  const auto sample_half = [this](bool left_half) {
    const double x_lo =
        left_half ? kSpawnMargin : kArenaSize / 2.0 + kSpawnMargin;
    const double x_hi =
        left_half ? kArenaSize / 2.0 - kSpawnMargin : kArenaSize - kSpawnMargin;
    return Vec2{rng_.Uniform(x_lo, x_hi),
                rng_.Uniform(kSpawnMargin, kArenaSize - kSpawnMargin)};
  };

  // #2 随机项：各自半区内均匀随机，重试直到两球间距达标
  for (int attempt = 0; attempt < 100; ++attempt) {
    red_.pos = sample_half(red_left);
    blue_.pos = sample_half(!red_left);
    if (Length(blue_.pos - red_.pos) >= kSpawnMinGap) break;
  }
  if (Length(blue_.pos - red_.pos) < kSpawnMinGap) {
    // 兜底（概率极低）：固定在左右两侧
    red_.pos = red_left ? Vec2{200.0, 500.0} : Vec2{800.0, 500.0};
    blue_.pos = red_left ? Vec2{800.0, 500.0} : Vec2{200.0, 500.0};
  }

  InitMotion(red_);
  InitMotion(blue_);
}

void World::InitMotion(Ball& ball) {
  // #3 初始方向、#4 初始速度（地刺 / 毒气 / 炸弹球按 speed_multiplier 变速）
  const double speed_factor =
      ball.attack == AttackKind::kSpike    ? kSpike.speed_multiplier
      : ball.attack == AttackKind::kPoison ? kPoison.speed_multiplier
      : ball.attack == AttackKind::kMine   ? kMine.speed_multiplier
                                           : 1.0;
  ball.vel = FromAngle(rng_.Angle()) *
             (kBallBaseSpeed * speed_factor *
              rng_.Uniform(1.0 - kBallSpeedJitter, 1.0 + kBallSpeedJitter));
  ball.radius = kBallRadius;
  ball.hp = kBallHp;
  ball.hit_flash = 0.0;
  ball.poison_meter = 0.0;
  if (ball.attack == AttackKind::kSpike) {
    ball.attack_cooldown = 0.0;  // 地刺球无首发冷却，接触即可能触伤
  } else {
    // 首次攻击冷却：避免两球开局同步出手
    ball.attack_cooldown =
        BaseInterval(ball.attack) * rng_.Uniform(kInitialCooldownLo, 1.0);
  }
}

void World::Step() {
  if (state_ != MatchState::kOngoing) return;
  constexpr double dt = kFixedDt;
  elapsed_ += dt;

  MoveBall(red_, dt);
  MoveBall(blue_, dt);
  ResolveBallCollision();

  UpdateAttack(red_, blue_, dt);
  UpdateAttack(blue_, red_, dt);
  UpdatePoisonClouds(dt);
  UpdateMines();

  MoveProjectiles(dt);
  ResolveProjectileHits();
  UpdateEffects(dt);

  red_.hit_flash = std::max(0.0, red_.hit_flash - dt * 2.2);
  blue_.hit_flash = std::max(0.0, blue_.hit_flash - dt * 2.2);

  UpdateResult();
}

void World::MoveBall(Ball& ball, double dt) {
  ball.pos = ball.pos + ball.vel * dt;

  const double lo = ball.radius;
  const double hi = kArenaSize - ball.radius;
  // 撞墙镜面反弹：位置按对称点折回，速度分量反向（见 DESIGN §3.1）
  if (ball.pos.x < lo) {
    ball.pos.x = 2.0 * lo - ball.pos.x;
    ball.vel.x = -ball.vel.x;
  }
  if (ball.pos.x > hi) {
    ball.pos.x = 2.0 * hi - ball.pos.x;
    ball.vel.x = -ball.vel.x;
  }
  if (ball.pos.y < lo) {
    ball.pos.y = 2.0 * lo - ball.pos.y;
    ball.vel.y = -ball.vel.y;
  }
  if (ball.pos.y > hi) {
    ball.pos.y = 2.0 * hi - ball.pos.y;
    ball.vel.y = -ball.vel.y;
  }
  ClampBallInsideArena(ball);  // 兜底：极端情况下反射一次仍越界
}

void World::ResolveBallCollision() {
  const Vec2 delta = blue_.pos - red_.pos;
  const double dist = Length(delta);
  const double min_dist = red_.radius + blue_.radius;
  if (dist >= min_dist) return;

  // 法向 n：从红球指向蓝球
  const Vec2 n = dist > 1e-9 ? delta * (1.0 / dist) : Vec2{1.0, 0.0};

  // 先分离重叠，再交换法向速度分量（等质量完全弹性，见 DESIGN §3.2）
  const double half_overlap = (min_dist - dist) * 0.5;
  red_.pos = red_.pos - n * half_overlap;
  blue_.pos = blue_.pos + n * half_overlap;

  const double approach = Dot(red_.vel - blue_.vel, n);
  if (approach > 0.0) {
    red_.vel = red_.vel - n * approach;
    blue_.vel = blue_.vel + n * approach;
  }

  // 地刺球：接触瞬间用尖刺伤害对手（其他球碰撞不造成伤害）
  TrySpikeDamage(red_, blue_);
  TrySpikeDamage(blue_, red_);

  ClampBallInsideArena(red_);
  ClampBallInsideArena(blue_);
}

// 地刺（kSpike）的接触伤害：两球相撞时由 ResolveBallCollision 调用。
// 自己是地刺且冷却已好才生效（每次 30 伤、冷却 1.0 s）；其他球直接返回。
void World::TrySpikeDamage(Ball& spike, Ball& victim) {
  if (spike.attack != AttackKind::kSpike) return;
  if (spike.attack_cooldown > 0.0) return;  // 冷却中
  spike.attack_cooldown = kSpike.cooldown;

  victim.hp -= kSpike.contact_damage;
  victim.hit_flash = 1.0;
  if (spike.team == Team::kRed) {
    ++red_hits_;
  } else {
    ++blue_hits_;
  }
  SpawnHitEffects(spike.team, victim.pos, victim, kSpike.contact_damage);
}

void World::UpdateAttack(Ball& shooter, const Ball& target, double dt) {
  shooter.attack_cooldown -= dt;
  if (shooter.attack == AttackKind::kSpike) return;  // 靠碰撞，不发射子弹
  if (shooter.attack_cooldown > 0.0) return;

  if (shooter.attack == AttackKind::kSniper) {
    FireSniper(shooter, target);
  } else if (shooter.attack == AttackKind::kShotgun) {
    FireShotgun(shooter, target);
  } else if (shooter.attack == AttackKind::kPoison) {
    DropPoisonCloud(shooter);  // 毒气球：不发射子弹，在当前位置留一团毒气
  } else {
    DropMine(shooter);  // 炸弹球：不发射子弹，在当前位置放一颗炸弹
  }

  // #5 随机项：下一次攻击（或下一次留毒气 / 放炸弹）的间隔带随机抖动
  shooter.attack_cooldown =
      BaseInterval(shooter.attack) *
      rng_.Uniform(1.0 - kAttackIntervalJitter, 1.0 + kAttackIntervalJitter);
}

// 狙击（kSniper）的攻击：朝目标方向发射 1 发高速子弹
// （带 ±spread_deg 随机瞄准偏差，命中判定时可能被闪避）。
void World::FireSniper(const Ball& shooter, const Ball& target) {
  const double base_angle = std::atan2(target.pos.y - shooter.pos.y,
                                       target.pos.x - shooter.pos.x);
  // #7 随机项：瞄准偏差
  const double spread = kSniper.spread_deg * kDegToRad;
  const Vec2 dir = FromAngle(base_angle + rng_.Uniform(-spread, spread));

  Projectile bullet;
  bullet.owner = shooter.team;
  bullet.pos = shooter.pos + dir * (shooter.radius + 2.0);
  bullet.vel = dir * kSniper.bullet_speed;
  bullet.radius = kBulletRadius;
  bullet.damage = kSniper.damage;
  bullet.dodge_chance = kSniper.dodge_chance;
  projectiles_.push_back(bullet);

  if (shooter.team == Team::kRed) {
    ++red_shots_;
  } else {
    ++blue_shots_;
  }
}

// 散射（kShotgun）的攻击：朝目标方向扇形发射 fan_count 发慢速子弹
// （扇面等分 ±fan_deg，每发再叠加 ±jitter_deg 抖动；不设闪避）。
void World::FireShotgun(const Ball& shooter, const Ball& target) {
  const double base_angle = std::atan2(target.pos.y - shooter.pos.y,
                                       target.pos.x - shooter.pos.x);
  const int count = kShotgun.fan_count;
  for (int i = 0; i < count; ++i) {
    // #6 随机项：扇形等分 + 每发额外随机抖动
    const double frac =
        count > 1 ? static_cast<double>(i) / (count - 1) - 0.5 : 0.0;
    double offset_deg = frac * 2.0 * kShotgun.fan_deg;
    offset_deg +=
        rng_.Uniform(-kShotgun.jitter_deg, kShotgun.jitter_deg);
    const Vec2 dir = FromAngle(base_angle + offset_deg * kDegToRad);

    Projectile bullet;
    bullet.owner = shooter.team;
    bullet.pos = shooter.pos + dir * (shooter.radius + 2.0);
    bullet.vel = dir * kShotgun.bullet_speed;
    bullet.radius = kBulletRadius;
    bullet.damage = kShotgun.damage;
    bullet.dodge_chance = 0.0;
    projectiles_.push_back(bullet);
  }

  if (shooter.team == Team::kRed) {
    red_shots_ += count;
  } else {
    blue_shots_ += count;
  }
}

// 毒气（kPoison）的「攻击」：在当前位置留下一团毒气云（不发射子弹）。
// 何时调由 UpdateAttack 的冷却控制（间隔 = drop_interval × 抖动）。
void World::DropPoisonCloud(const Ball& owner) {
  PoisonCloud cloud;
  cloud.owner = owner.team;
  cloud.pos = owner.pos;
  cloud.radius = kPoison.cloud_radius;
  cloud.time_left = kPoison.cloud_lifetime;
  poison_clouds_.push_back(cloud);
}

// 毒气云：寿命衰减 + 对身处其中的敌人累加中毒伤害。
// 中毒量按「在毒气里的时间」累加（与球速无关，快球不会多掉血），
// 每累计满 tick_interval 秒结算一次 damage；多团毒气重叠不叠加伤害；
// 离开毒气后累积量保留（下次再进接着累计）。
void World::UpdatePoisonClouds(double dt) {
  for (PoisonCloud& cloud : poison_clouds_) cloud.time_left -= dt;
  std::erase_if(poison_clouds_, [](const PoisonCloud& cloud) {
    return cloud.time_left <= 0.0;
  });

  // 对 victim 结算 gas_owner 的毒气：球心在任一对方毒气团内才累计
  const auto poison_tick = [this, dt](Ball& victim, Team gas_owner) {
    bool in_gas = false;
    for (const PoisonCloud& cloud : poison_clouds_) {
      if (cloud.owner == gas_owner &&
          Length(victim.pos - cloud.pos) <= cloud.radius) {
        in_gas = true;
        break;
      }
    }
    if (!in_gas) return;

    victim.poison_meter += dt;
    if (victim.poison_meter + 1e-9 < kPoison.tick_interval) return;
    victim.poison_meter -= kPoison.tick_interval;

    victim.hp -= kPoison.damage;
    victim.hit_flash = 1.0;
    if (gas_owner == Team::kRed) {
      ++red_hits_;
    } else {
      ++blue_hits_;
    }
    SpawnHitEffects(gas_owner, victim.pos, victim, kPoison.damage);
  };
  poison_tick(blue_, Team::kRed);  // 红方的毒气伤蓝球
  poison_tick(red_, Team::kBlue);  // 蓝方的毒气伤红球
}

// 炸弹（kMine）的「攻击」：在当前位置放一颗炸弹（不发射子弹）。
// 何时调用由 UpdateAttack 的冷却控制（间隔 = drop_interval × 抖动）。
void World::DropMine(const Ball& owner) {
  Mine mine;
  mine.owner = owner.team;
  mine.pos = owner.pos;
  mine.radius = kMine.mine_radius;
  mines_.push_back(mine);
}

// 炸弹：敌人球体碰到（球心距 ≤ 球半径 + 炸弹半径）立即爆炸：
// 敌人受 damage 伤害、炸弹消失；同一步可炸多颗；放炸弹方自己碰不响。
void World::UpdateMines() {
  for (Mine& mine : mines_) {
    Ball& victim = mine.owner == Team::kRed ? blue_ : red_;
    if (Length(victim.pos - mine.pos) > victim.radius + mine.radius) {
      continue;  // 还没碰到
    }

    victim.hp -= kMine.damage;
    victim.hit_flash = 1.0;
    if (mine.owner == Team::kRed) {
      ++red_hits_;
    } else {
      ++blue_hits_;
    }
    SpawnHitEffects(mine.owner, mine.pos, victim, kMine.damage);
    mine.dead = true;
  }
  std::erase_if(mines_, [](const Mine& mine) { return mine.dead; });
}

void World::MoveProjectiles(double dt) {
  for (Projectile& p : projectiles_) {
    p.pos = p.pos + p.vel * dt;
    // 撞墙即消失（子弹圆边缘碰到墙）
    if (p.pos.x < p.radius || p.pos.x > kArenaSize - p.radius ||
        p.pos.y < p.radius || p.pos.y > kArenaSize - p.radius) {
      p.dead = true;
    }
  }
  std::erase_if(projectiles_,
                [](const Projectile& p) { return p.dead; });
}

void World::ResolveProjectileHits() {
  for (Projectile& p : projectiles_) {
    const Team victim_team = p.owner == Team::kRed ? Team::kBlue : Team::kRed;
    Ball& victim = victim_team == Team::kRed ? red_ : blue_;

    // 圆-圆相交（DESIGN §3.3）
    if (Length(victim.pos - p.pos) >= victim.radius + p.radius) continue;

    p.dead = true;
    // #8 随机项：命中判定（闪避）
    if (rng_.Chance(p.dodge_chance)) continue;

    victim.hp -= p.damage;
    victim.hit_flash = 1.0;
    if (p.owner == Team::kRed) {
      ++red_hits_;
    } else {
      ++blue_hits_;
    }
    SpawnHitEffects(p.owner, p.pos, victim, p.damage);
  }
  std::erase_if(projectiles_,
                [](const Projectile& p) { return p.dead; });
}

void World::SpawnHitEffects(Team owner, Vec2 impact_pos, const Ball& victim,
                            double damage) {
  constexpr int kSparkCount = 8;

  // 扩散圆环：以受击球心为圆心向外扩散
  Effect ring;
  ring.kind = EffectKind::kRing;
  ring.owner = owner;
  ring.pos = victim.pos;
  ring.lifetime = 0.35;
  ring.value = victim.radius;  // 起始半径
  effects_.push_back(ring);

  // 飞溅火花：从命中点向外飞（方向 / 速度 / 寿命只用 fx_rng_）
  for (int i = 0; i < kSparkCount; ++i) {
    Effect spark;
    spark.kind = EffectKind::kSpark;
    spark.owner = owner;
    spark.pos = impact_pos;
    spark.vel = FromAngle(fx_rng_.Angle()) * fx_rng_.Uniform(120.0, 320.0);
    spark.lifetime = fx_rng_.Uniform(0.18, 0.32);
    spark.value = fx_rng_.Uniform(2.5, 4.5);  // 火花半径
    effects_.push_back(spark);
  }

  // 上浮伤害数字：从受击球上方飘起
  Effect number;
  number.kind = EffectKind::kDamageNumber;
  number.owner = owner;
  number.pos = {victim.pos.x, victim.pos.y - victim.radius - 4.0};
  number.vel = {0.0, -80.0};
  number.lifetime = 0.7;
  number.value = damage;
  effects_.push_back(number);
}

void World::UpdateEffects(double dt) {
  for (Effect& e : effects_) {
    e.age += dt;
    e.pos = e.pos + e.vel * dt;
  }
  std::erase_if(effects_,
                [](const Effect& e) { return e.age >= e.lifetime; });
}

void World::UpdateResult() {
  const bool red_dead = red_.hp <= 0.0;
  const bool blue_dead = blue_.hp <= 0.0;
  if (red_dead && blue_dead) {
    state_ = MatchState::kDraw;
  } else if (red_dead) {
    state_ = MatchState::kBlueWin;
  } else if (blue_dead) {
    state_ = MatchState::kRedWin;
  } else if (elapsed_ + 1e-9 >= kMaxMatchTime) {
    // 超时：血量高者胜，相等平局（1e-9 为浮点累加误差留余量）
    if (red_.hp > blue_.hp) {
      state_ = MatchState::kRedWin;
    } else if (blue_.hp > red_.hp) {
      state_ = MatchState::kBlueWin;
    } else {
      state_ = MatchState::kDraw;
    }
  }
}

int World::shots(Team team) const {
  return team == Team::kRed ? red_shots_ : blue_shots_;
}

int World::hits(Team team) const {
  return team == Team::kRed ? red_hits_ : blue_hits_;
}

}  // namespace ball_fight
