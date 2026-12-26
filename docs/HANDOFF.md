# Ball Fight · 会话交接文档（HANDOFF）

> **新 session 开始：先读本文档，再读 `README.md` 与 `docs/DESIGN.md`。**
> **每个 session 结束前：更新本文档（进度 / 验证命令 / TODO / 踩坑）。**

## 当前状态（2026-12-27）

- 版本：**V1.0 已完成**（核心模拟 + 批跑 + Win32 GDI 窗口渲染）
- 已完成：
  - CMake 预设脚手架（`msvc-x64` / `debug` / `release`，零第三方依赖）
  - `src/core/`：Vec2、Rng、config、World（物理 / 两种攻击 / 胜负）
  - `src/app/headless`：胜率 / 时长 / 命中率统计 + 出界 / 超时自检
  - `src/render/win32_renderer`：双缓冲 + HUD（血条 / 时间 / seed）+ 结束画面 + R / Esc
  - 观感：球内居中显示 HP 数字（font_ball_）；球/子弹尺寸见下方「持久度」行
  - 命中特效：受击闪白 + 白描边、扩散圆环、8 粒飞溅火花、上浮伤害数字（`fx_rng_` 独立随机流）
  - 日志：`ball_fight.log`（开局/重开 seed、对局结果、录像路径）；画面上不再显示 seed
  - 录像：`--record` → `recordings/match_<seed>.mp4`（MP4：H.264 **1080×1172**@**120fps** + **AAC 音轨**（游戏音效混入），
    Media Foundation SinkWriter；帧率与物理步长 1/120 对齐（每模拟步一帧）；工作线程定点双线性放大 + 转 NV12、
    音视频交错写入；对局结束按时间轴补录 1.5 s；约 1 MB/s（24s ≈ 24 MB）；
    主循环 `timeBeginPeriod(1)` 提精度 → `Sleep(1)` 后达数百 Hz，避免 120 fps 补重复帧）
  - 地刺球 spike：撞到对手即触伤（数值见下方「持久度」行），普通球碰撞不掉血
  - 毒气球 poison：沿途每 0.45s 留一团毒气（半径 105 / 持续 4.2s），敌人球心在毒气内按暴露时间累计、
    每满 0.5s 掉 12 伤（与球速无关）；不发射子弹、不走闪避；自己免疫；
    渲染：噪声柔边贴图（每色 3 变体，预乘 alpha + AlphaBlend），前 0.25s 淡入 / 尾 1.2s 淡出；音效：毒气嘶
  - `--vs 红,蓝` 可选对战双方：sniper / shotgun / spike / poison（默认 sniper,shotgun）
  - 音效：程序化合成 PCM + waveOut（winmm）；命中按攻击方球种（狙击叮 / 散射嗒 / 地刺铛），
    胜利琶音 / 平局两音；`M` 键静音（写日志）；初始化失败时静音运行
  - 持久度：HP 统一 100；球半径 55（原 40，改善棋盘比例）+ 出生边距 80；
    攻击力：狙击 10 / 散射 4@1.63s / 地刺 30（×1.46）；平均对局 22.4 s
  - 平衡（1000 局 × 3 组种子：1 / 100000 / 500000）：默认狙击 vs 散射 50.7/51.1/52.5%；
    地刺 vs 狙击 51.3/50.5/50.0%；地刺 vs 散射 47.5/46.3/46.4%；地刺内战 100% 平局
  - 毒气平衡（同上 3 组种子）：毒气 vs 狙击 47.1/45.7/45.7%；毒气 vs 散射 46.7/46.3/46.5%；
    毒气 vs 地刺 62.7/62.5/62.8%（设计克制：毒气禁近战）；毒气 vs 毒气 50.5/49.3/0.2% 平；
    加入毒气后原三组对局结果逐局不变
  - 参数校准（球 40 / 子弹 10）：3000 局红胜率 54.8% / 50.5% / 52.2%（种子段 1 / 100000 / 500000），
    平均时长约 14.5 s，命中率红约 28% / 蓝约 24%
  - 已验证：同 seed 输出一致；窗口截图检查（HUD / 球 / 子弹 / 球内血量正常）
- 已提交并推送到 GitHub（origin/main）

## 构建与运行

```powershell
Set-Location 'd:\Projects\电子蛐蛐\Ball Fight'
cmake --preset msvc-x64
cmake --build --preset release
.\build\bin\Release\ball_fight.exe            # 窗口对战（R 重开 / Esc 退出）
```

## 验证命令

```powershell
# 1000 局批跑：胜率应落在 45%~55%，自检必须通过
.\build\bin\Release\ball_fight.exe --headless --games 1000 --seed 1
# 可复现性：同一 seed 跑两次，输出应完全一致
# 窗口冒烟：渲染 150 帧后自动退出，退出码应为 0
.\build\bin\Release\ball_fight.exe --seed 7 --frames 150
# 录像冒烟：跑 240 帧后退出，应生成 recordings/match_7.mp4 并写入 ball_fight.log
.\build\bin\Release\ball_fight.exe --seed 7 --record --frames 240
# 指定对战组合批跑（地刺球平衡）；不写 --vs 时为默认 sniper,shotgun
.\build\bin\Release\ball_fight.exe --headless --games 1000 --seed 1 --vs spike,sniper
```

## TODO / 下一步（V1.1 候选，按兴趣挑）

- [ ] 新攻击方式：追踪弹 / 回旋弹（撞墙反弹）/ 近战冲撞（新随机项要登记 DESIGN §4）
- [ ] 参数外置（命令行覆盖或配置文件），改平衡不用重编译
- [ ] 观感提升：子弹拖尾、命中特效、音效
- [ ] 多球乱斗（> 2 球）与淘汰赛制
- [ ] 录像回放（记录 seed + 帧号）
- [ ] 用户自己加第 3 种球（按 DESIGN §7 练习）

## 决策记录

| 日期 | 决策 | 理由 |
|---|---|---|
| 2026-12-27 | 零第三方依赖（不用 vcpkg / 游戏库） | 本机 GitHub 下载慢；Win32 GDI 够用 |
| 2026-12-27 | `core/` 与 `render/` 分离 | 可无画面批跑、好测试、换渲染器不动逻辑 |
| 2026-12-27 | 固定步长 1/120 s + 单一 RNG(seed) | 同 seed 完全可复现，便于调试与统计 |
| 2026-12-27 | 文档驱动交接（DESIGN + HANDOFF） | 跨 session 可无缝续做 |
| 2026-12-27 | 平衡参数：狙击 1.0s/20 伤/900 速/±6°/闪避 15%；散射 1.4s/7 伤/600 速/±20°×5 发 | 批跑调出 ≈50% 胜率（见 DESIGN §5） |
| 2026-12-27 | 球半径 40、子弹半径 10 + 球内显示 HP | 用户需求：更大更醒目；改后重跑批跑仍 ≈50% |
| 2026-12-27 | 命中特效加强 | 纯视觉 Effect 实体 + 独立 fx RNG，不扰动模拟随机流与胜率校准 |
| 2026-12-27 | seed 不显示在画面，只写日志 | 用户需求；录屏/观战画面更干净 |
| 2026-12-27 | 录像用自写 AVI(MJPEG) + GDI+ 编 JPEG | 零第三方依赖；帧可直接抽 JPEG 验证；兼容性广 |
| 2026-12-27 | 地刺球：被动尖刺，接触伤害 60 / 冷却 1.0s / 初速 ×1.4 | 被动近战；批跑把地刺对狙击、对散射都校准到 ≈52% |
| 2026-12-27 | 录像 30→60 fps；抓帧入队（主线程）与编码写盘（工作线程）分离 | 帧率更高且渲染不被编码拖慢（240 帧：3.76s→3.78s） |
| 2026-12-27 | 对局更持久：HP 100→160；地刺 speed_multiplier 1.4→1.45 重校 | 平均 14.5→22.7 s；三组合仍 ≈50% |
| 2026-12-27 | 用户要求血量统一 100：HP 160→100，等比例降伤——狙击 20→13、散射 7→5 且间隔 1.4→1.6、地刺 60→40；地刺倍率 1.45→1.44 重校 | 击杀阈值不变（8 发 / 20 发 / 3 次触伤），时长仍 ~22.6 s |
| 2026-12-27 | 录像容器 AVI(MJPEG) → **MP4(H.264)**：Media Foundation SinkWriter + 自转 NV12 | 用户要 mp4；Win 自带编码器仍零依赖，体积约 1/5（24s≈6~7MB） |
| 2026-12-27 | 录像升级：1080 宽（双线性放大）+ 音效混入 AAC 音轨 | 用户需求（发抖音有声音、更清晰）；仍零第三方依赖；24s≈13MB |
| 2026-12-27 | 录像 60 → **120 fps**（码率上限 8→12 Mbps）+ 主循环 `timeBeginPeriod(1)` | 用户嫌帧率低；物理本昁 120 Hz 定步长，但默认 `Sleep(1)`=15.6 ms → 主循环仅 ~60 Hz 且抖；对齐后每模拟步一帧真帧（验证：3153 帧 = 对局 2972 + 补录 181 无丢帧；属性 120000=120fps，~7.8 Mbps，26s≈25.7MB） |
| 2026-12-27 | 音效：代码内合成 PCM + waveOut（无素材文件）；命中音色按攻击方球种区分；M 静音 | 零第三方依赖；用户需求（受击音效分角色 + 结束音效） |
| 2026-12-27 | 结束标题改为球种名（「狙击球 获胜！」等），不再用红/蓝阵营 | 用户需求 |
| 2026-12-27 | 新增第 4 球种「毒气 poison」：沿途留毒气云（0.45s/团、半径 105、4.2s），敌人按暴露时间累计每 0.5s 掉 12 伤（与球速无关） | 用户需求；初版「进圈立刻掉血 + 冷却」会让快球（地刺 ×1.46）多中毒 18%，改按暴露时间累计后速度无关；与狙击/散射 46~47% 达标 |
| 2026-12-27 | 毒气云观感升级：实心圆 → 程序化噪声柔边贴图（3 变体/色）+ AlphaBlend 淡入淡出；顺修日志结果写死「蓝·散射 获胜」 | 用户嫌大圆圈劣质；贴图 Init 时生成一次，每云 1 次 AlphaBlend（毒气内战录像 2715 帧无丢帧）；日志改为按实际球种命名 |
| 2026-12-27 | 毒气 vs 地刺 63/37 保留为设计克制，不为它特制削弱 | 地刺必须贴近对手而毒气留满整条路径，近战结构性吃亏；其余五组对局均 ≈50% |
| 2026-12-27 | 观感：球半径 40→55、出生边距 60→80（球/场直径比 8%→11%）；命中率↑后重校：狙击 10、散射 4@1.63s、地刺 30、倍率 1.46 | 用户觉得棋盘太空；子弹半径试过 12 会使地刺对散射跌到 43.7% → 保持 10 |

## 踩坑记录

1. `IDC_ARROW` 未定义 `UNICODE` 时展开成 `LPSTR`，`LoadCursorW` 编译报 C2664
   → CMake 加 `target_compile_definitions(... PRIVATE UNICODE _UNICODE)`
2. 超时判定 `elapsed_ >= kMaxMatchTime` 会因浮点累加恰好差一点没触发、
   下一步又直接超时限 → 比较时留 epsilon（`elapsed_ + 1e-9`）
3. 伤害有「击杀阈值效应」：20 伤 5 发杀 vs 19 伤 6 发杀，胜率 59.5% ↔ 45.0% 跳变；
   微调平衡优先动间隔 / 闪避率 / 弹速，而不是伤害
4. PowerShell 5.1 管道过滤 exe 的 UTF-8 中文输出会乱码（按 GBK 解码）→ 直接看完整输出
5. run_in_terminal 跑 >20s 的长命令会先返回 "Command produced no output"，
   命令其实还在后台跑 —— 此时**别在同一终端再发命令**，等它结束
6. 改球 / 子弹半径等物理尺寸会显著改变命中率（球 25→40 后命中率 18%→28%），
   必须重跑批跑确认胜率仍在 45%~55%
7. GDI+ 编 JPEG 需链接 `gdiplus` + `ole32`（CreateStreamOnHGlobal），先 `GdiplusStartup`；
   MSVC 对 `fopen` 报 C4996 → CMake 加 `_CRT_SECURE_NO_WARNINGS`
8. 录像线程化：GDI+ 需在工作线程内自行 GdiplusStartup/Shutdown；主线程只 memcpy 像素入队
   （队列上限 24 帧）；渲染跟不上 kFps 时用重复帧补齐时间轴
9. 用户开着游戏窗口时 `cmake --build --preset release` 会 LNK1104（exe 被占用）
   → 先在旁边用 `--preset debug` 产物做校准，关窗口后再构建 release
10. `WIN32_LEAN_AND_MEAN` 下 `mmsystem.h` 不随 windows.h 自动包含 → 显式 `#include <mmsystem.h>`
    并链接 `winmm`；waveOut 声道用固定大小 vector（Init 时 resize，之后不扩容，保证 WAVEHDR 地址稳定）
11. Media Foundation 录像：工作线程内 `CoInitializeEx` + `MFStartup/MFShutdown`；NV12 输入要求
    偶数宽高；必须 `Finalize()` 才写 moov（不调用则播放器打不开）；链接 mfplat/mfreadwrite/mfuuid
12. SinkWriter 多流必须按时间戳**交错写**：把音频全留到最后写会让视频 WriteSample 阻塞
    （实测 164 ms/帧 → 交错后 0.2 ms/帧，丢帧 161→225）；放大用预计算映射表 + 定点整数（~3.9 ms/帧）
13. 默认系统定时器精度 15.6 ms：主循环 `Sleep(1)` 实际只 ~60 Hz 且有抖（录像发顿）
    → `timeBeginPeriod(1)` / `timeEndPeriod(1)` 成对调用（需显式 `#include <mmsystem.h>`，winmm 已链）
    → 循环达数百 Hz，120 fps 每模拟步都能抓真帧
14. 毒气「按暴露时间累计」仍有击杀阈值悬崖：12 伤 9 次杀而 11 伤需 10 次，1 点伤害胜率跳 8~10 点；
    调毒气优先动 damage / 覆盖，注意阈值；另：毒气球初速倍率 0.8 会被狙击打崩（狙击命中率 38.7→42.6%）
15. GDI 半透明只能靠 `AlphaBlend`（要链 `msimg32.lib`）：贴图需 32bpp DIB 且颜色预乘 alpha
    （`AC_SRC_ALPHA`），整体淡入淡出用 `BLENDFUNCTION.SourceConstantAlpha`；毒气贴图 Init 时生成一次，
    绘制每云只做 1 次 AlphaBlend，成本远低于逐像素混合

## 复现注意

- 模拟随机只能从主 `rng_` 取数，新增随机项要登记到 `DESIGN.md` §4
- 视觉特效的随机数必须用独立的 `fx_rng_`：用主 `rng_` 会改变后续模拟流，令已有校准失效
- `windows.h` 前必须 `#define WIN32_LEAN_AND_MEAN` + `#define NOMINMAX`
- 中文注释需编译期 `/utf-8`（MSVC）；窗口文字用宽字符 API
- 改 `core/config.h` 后：同步 `DESIGN.md` §5 并重跑 1000 局批跑确认胜率
