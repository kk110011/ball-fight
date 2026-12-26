# Ball Fight · 设计文档（DESIGN）

> 本文档是项目的**设计真相源**。改机制 / 改参数前先改这里；
> 代码与文档不一致时，以本文档为准并修正代码。
> 当前状态：V1.0 已实现，并通过 3000 局批跑校准（见 `docs/HANDOFF.md`）。

## 1. 项目目标与原则

电子斗蛐蛐：两个各有独特攻击方式的球在正方形场地内持续运动、互相攻击，
最后存活者获胜。

| 原则 | 说明 |
|---|---|
| 语言 | C++20，**零第三方依赖**（不引 vcpkg / 游戏库，避开 GitHub 下载慢） |
| 平台 | Windows；渲染计划用 Win32 GDI 双缓冲窗口 |
| 分层 | `core/` 纯模拟、零平台依赖；`render/` 只管画；`app/` 管主循环 |
| 可复现 | 所有随机性走**同一个**带 seed 的 RNG；同 seed ⇒ 结果完全一致 |
| 可调 | 全部数值集中在 `core/config.h`，平衡性用无画面批跑校准 |

## 2. V1.0 规则（草案）

### 2.1 场地与时间

| 项 | 值 | 备注 |
|---|---|---|
| 场地 | $[0, 1000] \times [0, 1000]$ | 逻辑单位，渲染时等比映射到窗口 |
| 物理步长 $\Delta t$ | $1/120\ \text{s}$ | 固定步长，保证同 seed 结果确定 |
| 渲染帧率 | 60 fps | 累加器驱动固定步长物理，渲染与物理解耦 |
| 单局时限 | 60 s | 超时按剩余 HP 判定，防止无限循环 |

### 2.2 球（蛐蛐）

| 项 | 值 |
|---|---|
| 半径 | 40 |
| HP | 160 |
| 初速 | 350 单位/s × $U(0.9, 1.1)$ |
| 运动 | 匀速直线、无摩擦；撞墙镜面反弹（位置钳制，见 §3.1） |

- **球-球碰撞**：等质量完全弹性碰撞（沿法线交换速度分量，见 §3.2）
- 球本身不因碰撞掉血（V1.0）

### 2.3 攻击方式 / 球种（V1.0 已实现；`--vs 红,蓝` 可选对战双方）

三种球种（命令行键名）：`sniper` 狙击、`shotgun` 散射、`spike` 地刺。默认对战 `sniper,shotgun`。

**远程攻击**（狙击 / 散射）：

| 球种 | 间隔 | 弹数 | 弹速 | 伤害/发 | 散布 | 闪避率 |
|---|---|---|---|---|---|---|
| 狙击 sniper | 1.0 s × $U(0.85, 1.15)$ | 1 | 900 | 20 | ±6° 均匀 | 15% |
| 散射 shotgun | 1.4 s × $U(0.85, 1.15)$ | 5 | 600 | 7 | 扇形 ±20°，每发再 ±3° | 0% |

**近战攻击**（地刺 spike）：

| 项 | 值 |
|---|---|
| 触发方式 | 与对手球体相撞的瞬间，尖刺对**对手**造成伤害（自身不掉血） |
| 接触伤害 | 60 / 次 |
| 冷却 | 1.0 s（两次触伤的最小间隔，无随机抖动） |
| 初速 | 350 × 1.45 ≈ 508 单位/s（更快，增加接触机会） |
| 特点 | 无首发冷却；不发射子弹；不走闪避判定；无反射伤害 |

- 子弹：圆形，半径 10，直线运动；**撞墙即消失**；只伤害非发射者
- **普通球体碰撞本身不造成伤害**（狙击/散射互撞不掉血）；只有地刺的尖刺会触伤
- 两个地刺球相撞：双方各自结算触伤 → 完全对称时同 tick 阵亡（平局）
- 命中判定：碰撞后按闪避率掷骰，闪避则不造成伤害（不计入命中统计）
- 平衡目标：批跑 1000 局，胜率 50% ± 5%（验证命令见 HANDOFF）
- 校准结果（球半径 40 / 子弹半径 10 / HP 160；种子段 1 / 100000 / 500000）：
  - 狙击 vs 散射：红胜率 49.9% / 47.5% / 47.9%，平均约 22.7 s（无超时）；
    命中率 狙击约 29% / 散射约 25%
  - 地刺 vs 狙击：红胜率 54.9% / 52.3% / 51.7%；地刺 vs 散射：红胜率 49.0% / 50.4% / 46.6%；
    平均约 24.4 s，地刺约 2.3 次触伤/局，超时率 < 1%
  - 地刺 vs 地刺：对称 → 100% 平局

### 2.4 胜负与流程

- HP ≤ 0 判负；**同一 tick 双亡 → 平局**
- 60 s 超时：HP 高者胜，相等平局
- 结束画面显示赢家；`R` 重开 / `Esc` 退出
- seed 用 `random_device` 生成，或用 `--seed N` 指定；**seed 不显示在画面**，写入日志（控制台 + `ball_fight.log`）
- 渲染：球体中央居中显示当前 HP 数字；顶部 HUD 有血条、计时
- 受击特效：球闪白 + 白色描边、扩散圆环、飞溅火花、上浮伤害数字

### 2.5 录像（`--record`）

- 每局（含重开后的下一局）录制为 `recordings/match_<seed>.avi`
- 容器：AVI（`MJPG`），每帧为 GDI+ 编码的 JPEG（质量 80，Windows 自带组件，零第三方依赖）
- 帧率 30 fps，按**对局时间**定帧（与渲染帧率解耦）；对局结束后补录 1.5 s 结束画面再收尾
- 帧源是渲染器的 DIB 后台缓冲（820×890，与窗口客户区一致，不含窗口边框）
- 中途退出 / 重开时已录内容也会补写索引并保存；录像不改变模拟与随机流

## 3. 物理公式

记球心 $\vec p$、速度 $\vec v$、半径 $r$、场地边长 $L = 1000$。

### 3.1 撞墙反弹（镜面反射）

$$x < r \;\Rightarrow\; x \leftarrow 2r - x,\quad v_x \leftarrow -v_x$$
$$x > L - r \;\Rightarrow\; x \leftarrow 2(L-r) - x,\quad v_x \leftarrow -v_x$$

$y$ 方向同理；角点同时处理两轴。速度大小始终守恒。

### 3.2 球-球完全弹性碰撞（等质量）

法向 $\vec n = (\vec p_2 - \vec p_1) / |\vec p_2 - \vec p_1|$。
若穿透（$|\vec p_1 - \vec p_2| < 2r$）：先各沿 $\vec n$ 推出重叠量的一半；
若相互接近（$(\vec v_1 - \vec v_2)\cdot \vec n > 0$），交换法向分量：

$$\vec v_1' = \vec v_1 - [(\vec v_1 - \vec v_2)\cdot \vec n]\,\vec n,\qquad
  \vec v_2' = \vec v_2 + [(\vec v_1 - \vec v_2)\cdot \vec n]\,\vec n$$

### 3.3 圆-圆相交（子弹命中）

$$|\vec p_{\text{子弹}} - \vec p_{\text{球}}| < r_{\text{子弹}} + r_{\text{球}}$$

子弹每步位移 $\le 900/120 = 7.5$ 单位，远小于球半径，无需连续碰撞检测。

### 3.4 瞄准偏差

目标角 $\theta_0 = \operatorname{atan2}(y_b - y_a,\ x_b - x_a)$，
实际发射角 $\theta = \theta_0 + \Delta\theta,\ \Delta\theta \sim U(-\sigma, +\sigma)$。

## 4. 随机性审计表

> 新增任何随机行为必须在此登记：模拟随机走主 `Rng`；
> 纯视觉特效可用独立的 `fx_rng_`（seed 派生，不扰动主随机流，不影响胜负）。

| # | 随机项 | 分布 | 参数 | 发生时机 |
|---|---|---|---|---|
| 1 | 左右半区分配 | 抛硬币 50/50 | — | 开局 |
| 2 | 出生位置 | 各自半区内均匀随机 | 距墙 ≥ 60、两球间距 ≥ 150 | 开局 |
| 3 | 初始方向 | 角度 $U(0, 2\pi)$ | — | 开局 |
| 4 | 初始速度 | $350 \times U(0.9, 1.1)$ | — | 开局 |
| 5 | 攻击间隔 | 基准 × $U(0.85, 1.15)$；首次冷却 × $U(0.5, 1.0)$ | 首次 / 每次攻击后各掷一次 | 攻击 |
| 6 | 散射扇形 | 5 发等分 ±20° 后每发再 ±3° 抖动 | — | 发射 |
| 7 | 瞄准偏差 | 角度 $U(-\sigma, +\sigma)$ | 狙击 σ=6° | 发射 |
| 8 | 闪避判定 | $\text{Bernoulli}(p)$，$r < p$ 判 MISS | 狙击 p=15% | 命中瞬间 |
| 9 | 每局 seed | `random_device` 或 `--seed N` | — | 开局 |
| 10 | 命中火花（纯视觉） | 角度 $U(0,2\pi)$、速度 $U(120,320)$、寿命 $U(0.18,0.32)$、半径 $U(2.5,4.5)$ | 独立 `fx_rng_`（seed 异或常量派生） | 命中瞬间 |

> 地刺球：不发射子弹、触伤冷却固定，无新增随机项（初速沿用 #3/#4）。

## 5. 参数表（以 `core/config.h` 为准）

| 参数 | 默认值 | 说明 |
|---|---|---|
| `kArenaSize` | 1000.0 | 场地边长（逻辑单位） |
| `kFixedDt` | 1/120 | 物理步长（秒） |
| `kMaxMatchTime` | 60.0 | 单局时限（秒） |
| `kBallRadius` | 40.0 | 球半径 |
| `kBallHp` | 160.0 | 球血量 |
| `kBallBaseSpeed` | 350.0 | 球基础速度 |
| `kBallSpeedJitter` | 0.10 | 初速抖动比例：× $U(0.9, 1.1)$ |
| `kSpawnMargin` | 60.0 | 出生点（球心）距墙最小距离 |
| `kSpawnMinGap` | 150.0 | 两球出生最小间距 |
| `kBulletRadius` | 10.0 | 子弹半径 |
| `kAttackIntervalJitter` | 0.15 | 攻击间隔抖动比例 |
| `kInitialCooldownLo` | 0.5 | 首次冷却 = 间隔 × $U(0.5, 1.0)$ |
| `kSniper`（struct） | interval 1.0 / damage 20 / bullet_speed 900 / spread_deg 6 / dodge_chance 0.15 | 红球·狙击 |
| `kShotgun`（struct） | interval 1.4 / damage 7 / bullet_speed 600 / fan_deg 20 / fan_count 5 / jitter_deg 3 | 散射 |
| `kSpike`（struct） | contact_damage 60 / cooldown 1.0 / speed_multiplier 1.45 | 地刺（近战） |

> 调参流程：改 `config.h` → `cmake --build --preset release` →
> `ball_fight.exe --headless --games 1000 --seed 1`（可加 `--vs 红,蓝`），直到红球胜率落在 45%~55%。
> ⚠️ 伤害有「击杀阈值效应」：HP=160 时狙击 20×8 发、散射 7×23 发、地刺 60×3 次触伤击杀；
> 微调优先动间隔 / 闪避率 / 弹速 / 血量，而不是伤害。

## 6. 架构

```
src/
├── main.cpp              入口：命令行（--seed/--vs/--record/--headless/--games/--frames）+ 日志 + 主循环
├── core/                 纯模拟层，零平台依赖（可无画面批跑）
│   ├── vec2.h            二维向量（+ - * 点积 长度 FromAngle）
│   ├── rng.h/.cpp        mt19937_64 封装：Uniform / Angle / Chance
│   ├── config.h          §5 参数表
│   └── world.h/.cpp      实体（Ball / Projectile / Effect）+ 物理 + 攻击 + 胜负 + 命中特效
├── app/
│   ├── game.h/.cpp       控制层：真实时间 → 固定步长累加器推进 World
│   ├── headless.h/.cpp   批跑：胜率 / 时长 / 命中率统计 + 不变量自检
│   └── video_recorder.h/.cpp  录像：VideoRecorder（MJPEG AVI 封装）+ MatchRecorder（随对局起止）
└── render/
    ├── renderer.h        渲染抽象接口（PumpMessages / TakeRestartRequest / Draw）
    └── win32_renderer.cpp  Win32 GDI 双缓冲窗口实现
```

依赖方向：`app → core`、`app → render`、`render → core 的只读数据`；
**`core` 不 include 任何 Windows 头文件**。

## 7. 扩展指南：如何加第 3 种球

1. `core/config.h` 加该球种参数结构体 + 默认值，更新本文档 §5
2. `world.h` 的 `AttackKind` 加枚举值，并补 `AttackKindName` / `AttackKindWideName` / `ParseAttackKind`
   （加了它 `--vs` 就能直接选这个球种）
3. `world.cpp`：`BaseInterval`、`InitMotion`、`UpdateAttack` 分发新攻击；新随机项登记到 §4
4. `render`：需特殊外观时在 `DrawBall` 里加画法（HUD 标题自动显示 `AttackKindWideName`）
5. 更新 §2.3 攻击表，跑 `--headless --vs 新球,sniper` 与 `--vs 新球,shotgun` 校准到 ≈ 50%

## 8. 路线图

| 版本 | 内容 |
|---|---|
| V1.0 | 两个球（狙击 vs 散射）+ GDI 窗口 + headless 批跑校准 |
| V1.1 | ✅ 地刺球（近战）、`--vs` 选定对战双方、60 fps 录像；待做：追踪弹 / 回旋弹、参数外置 |
| V1.2 | 技能（护盾/加速）与多球乱斗 |
| V1.3 | 录像回放（记录 seed + 输入）、音效 |
