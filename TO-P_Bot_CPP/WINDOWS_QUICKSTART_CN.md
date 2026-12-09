# TO-P Bot C++ — Windows 10 快速开始

> 当前为多线程异步闭环版本：输入、视觉、规划和日志分别运行，只有物理按键流保持单路串行。异常时协调器冻结规划逻辑时钟，视觉继续采样，校正后统一同步。CI 构建不等于 TO-P 实机验证；先做短局、有人观察的测试，保留 Python 参考版本。

## 1. 下载与文件摆放

在仓库 Actions 中运行 **TO-P Bot C++ Windows build**，下载 Artifact：**TO-P_Bot_CPP_Windows_x64**。

解压后请把下列文件放在同一个目录，不要单独移动 EXE 或 DLL：

- topbot_live.exe
- TopBot.Input.dll
- TopBot.Movement.dll
- TopBot.Reflex.dll
- TopBot.Lifecycle.dll
- topbot_cli.exe（离线演示工具）
- README.txt

## 2. 首次测试条件

- 使用新开的单人局，棋盘为空。
- HOLD 框为空；程序默认如此。如果开局 HOLD 已经有方块，启动参数用 --hold I（把 I 换成实际类型）。
- 游戏窗口保持可见，不要最小化，标题需要包含 tetris。
- 开始前不要在游戏中途启动 Bot；当前不支持中途接管。
- 不要同时运行 Python 版 Bot，避免两个程序争用键盘输入。

## 3. 启动

在 topbot_live.exe 所在目录打开 PowerShell：

    .\topbot_live.exe

可选参数：

    .\topbot_live.exe --depth 2 --beam 2
    .\topbot_live.exe --hold I

热键：

- **F9**：开始 / 暂停。若在动作序列中途暂停，程序会锁存恢复状态，不允许拿不确定的棋盘继续运行；退出后从新局重启。
- **F8**：手动输出当前截图的棋盘与 Next 诊断；后台视觉线程持续采样。
- **F10**：退出并释放输入。

日志写入 EXE 同目录：
- topbot_live.log：规划、状态与故障事件。
- topbot_live_calibration.log：动作、棋盘快照、实际坐标、采样/识别/路线耗时、epoch 冻结与同步事件。

## 4. 运行方式与日志含义

- 首块通过颜色识别定位；之后视觉线程持续取帧，动作完成后从新帧定位活动方块并计算纠正路线。
- 规划线程有两个工作线程：当前目标确定后，会在当前方块移动期间预规划下一块；视觉核实不需要等规划线程空闲。
- 物理键盘仍由唯一 Input worker 串行执行，避免同时按键互相覆盖；但视觉采集和下一块规划与输入并行。
- 每个方块周期内 HOLD 最多发送一次；若画面确认 HOLD 没切换，会保留原方块并禁用该方块再次 HOLD。
- 硬降后识别下一块，从实际画面提取落定棋盘。预测和实际不同则采用实际棋盘并废弃旧预规划。
- 发生无位移、横移过量/方向异常、旋转异常或视觉超时，会进入校正态：暂停规划逻辑时钟、丢弃旧 epoch 结果；视觉继续观察，只执行校正动作。确认位置后统一同步恢复。
- planner_score 是内部落点评价；predicted_game_points 才是模型推算的游戏得分，不是游戏 HUD 的实际读取值。

每次视觉计算样本的 10ms 范围包括截图、棋盘识别、活动方块匹配和纠正路线搜索。超过 10ms 的样本会被丢弃，不会据此发送下一步；等待游戏刷新新画面的时间单独计算。Windows 桌面系统不是硬实时系统，无法保证按键到画面呈现一定在 10ms 内。

控制台会显示 [InputLane]、[VisionLane]、[PlannerLane]、[Coordinator]、[Verified] 和 [Correct]。测试时重点观察路线是否持续推进，以及异常发生后是否看到 FREEZE → 校正 → SYNC，而不是无输出地卡住。
