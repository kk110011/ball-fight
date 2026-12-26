#pragma once

#include "core/rng.h"
#include "core/world.h"

namespace ball_fight {

struct HeadlessOptions {
  int games = 1000;         // 批跑局数
  Rng::Seed base_seed = 1;  // 第 i 局用 base_seed + i
  bool has_base_seed = false;
  AttackKind red_kind = AttackKind::kSniper;    // 红方球种
  AttackKind blue_kind = AttackKind::kShotgun;  // 蓝方球种
};

// 无画面批跑：统计胜率 / 时长 / 命中率，并做物理不变量自检
// （球永不出界、每局都能正常结束）。
// 返回 0 表示全部通过；非 0 表示自检失败或参数错误。
int RunHeadless(const HeadlessOptions& options);

}  // namespace ball_fight
