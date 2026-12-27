# Ball Fight（电子斗蛐蛐）

两个各有独特攻击方式的球，在正方形场地里按物理规律运动、互相攻击，最后存活者获胜。

## V1.0 玩法（已可玩）

- 场地 `1000 × 1000`：球匀速直线运动，撞墙镜面反弹，两球相撞完全弹性碰撞
- 🔴 红球「狙击」：单发高速高伤子弹，瞄准带随机偏差，有概率被闪避
- 🔵 蓝球「散射」：扇形多发低伤弹幕
- 🌵 地刺球（spike）：球面 12 根尖刺，撞到对手立即触伤（30 伤 / 1.0s 冷却，初速 ×1.15）；
  **普通碰撞不掉血**，只有地刺的尖刺会触伤
- ☠️ 毒气球（poison）：不发射子弹，沿途每 0.45s 留一团毒气（半径 105，持续 3.7s，自己免疫）；
  敌人球心在毒气里按停留时间累计中毒，每累计 0.5s 掉 12 血
- 💣 炸弹球（mine）：不发射子弹，沿途每 1.85s 在脚下放一颗炸弹（一直有效，自己碰不响）；
  敌人碰到即爆炸扣 15 血，炸弹消失
- 对战双方可用 `--vs 红,蓝` 指定（`sniper` / `shotgun` / `spike` / `poison` / `mine`，默认 `sniper,shotgun`）
- 随机性：出生位置 / 初始方向 / 攻击节奏 / 瞄准偏差 / 闪避判定，
  全部由单一 seed 控制，**同 seed 结果完全可复现**
- 音效：程序化合成（无素材文件）——命中按攻击方球种区分（狙击叮 / 散射嗒 / 地刺铛 / 毒气嘶 / 炸弹轰），
  胜利琶音 / 平局音；`M` 键静音
- 胜负：HP ≤ 0 判负；60 秒超时按剩余血量判定；同时阵亡为平局

## 文档

| 文档 | 作用 |
|---|---|
| [docs/DESIGN.md](docs/DESIGN.md) | 设计真相源：规则、物理公式、攻击表、随机性审计表、扩展指南 |
| [docs/HANDOFF.md](docs/HANDOFF.md) | 会话交接：当前进度、验证命令、TODO、决策记录、踩坑 |

## 构建与运行

环境：Windows + MSVC（VS 2022 BuildTools）+ CMake ≥ 3.30，**零第三方依赖**（不需要 vcpkg）。

```powershell
cmake --preset msvc-x64            # 配置
cmake --build --preset release     # 构建
.\build\bin\Release\ball_fight.exe # 打开窗口对战
```

常用命令行：

| 命令 | 作用 |
|---|---|
| `ball_fight.exe` | 打开窗口对战（随机 seed） |
| `ball_fight.exe --seed N` | 指定 seed 开局（可复现） |
| `ball_fight.exe --vs spike,sniper` | 指定对战双方：`sniper` / `shotgun` / `spike` / `poison` / `mine`（默认 `sniper,shotgun`） |
| `ball_fight.exe --record` | 录像：每局存为 `recordings/match_<seed>.mp4`（MP4：1080p H.264 120fps + AAC 游戏音效） |
| `ball_fight.exe --headless --games 1000 --seed 1 [--vs spike,sniper]` | 无画面批跑 1000 局：胜率 / 命中率 + 物理自检 |
| `ball_fight.exe --frames N` | 渲染 N 帧后自动退出（自测用） |

窗口内操作：`R` 重开 / `M` 静音 / `Esc` 退出。

日志：工作目录下的 `ball_fight.log` 记录每局 seed、胜负与录像路径（seed 不显示在画面上）。

## 目录结构

```
src/
├── main.cpp              入口：命令行解析 + 窗口主循环 / 批跑分发
├── core/                 纯模拟层（零平台依赖）：vec2 / rng / config / world
├── app/                  控制层：game（固定步长累加器）/ headless（批跑统计）/ video_recorder（MP4 录像）
├── audio/                音效：程序化合成 PCM（sound_bank）+ waveOut 播放（sound_player），也混入录像音轨
└── render/               renderer 抽象接口 + win32_renderer（GDI 双缓冲）
docs/                     DESIGN.md（设计真相源）/ HANDOFF.md（会话交接）
```
