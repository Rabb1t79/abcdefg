# TO-P Bot C++ — Windows 10 快速开始

> 当前为逐动作闭环校准版本：每次只发送一个按键动作，取样识别实际方块坐标后再决定下一步。CI 构建不等于 TO-P 实机验证；先做短局、有人观察的测试，保留 Python 参考版本。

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
- **F8**：手动输出当前截图的棋盘与 Next 诊断；自动校准也会在每个动作后取样。
- **F10**：退出并释放输入。

日志写入 EXE 同目录：\n\n- topbot_live.log：规划、状态与故障事件。\n- topbot_live_calibration.log：每次动作后的棋盘快照、实际坐标、核实耗时与结果。

## 4. 运行方式与日志含义

- 首块通过颜色识别定位；之后每次移动、旋转和 HOLD 后都会重新定位活动方块。
- 每个动作独立发送。识别到实际坐标后，控制器从真实位置重新计算下一步；横移不足或过量会按新位置修正。
- 每个方块周期内 HOLD 最多发送一次；等待切换识别期间不会再次按 HOLD。
- 硬降后，只有识别到下一块并提取实际落定棋盘，才会推进模型。棋盘和计划结果不一致时记录差异，并以观察到的棋盘为准。
- planner_score 是内部落点评价；predicted_game_points 才是模型推算的游戏得分，不是游戏 HUD 的实际读取值。

核实计时目标为每次 10ms，范围包括截图、棋盘识别、活动方块匹配和决策。超过 10ms 的样本会被丢弃，不会基于过期位置发送下一步；请同时保留两个日志。Windows 桌面系统不是硬实时系统，若画面更新本身延迟，等候新画面的时间可能超过 10ms。\n\n先观察前几块，重点看横移是否每次只走一格、旋转是否准确、HOLD 是否只触发一次，以及硬降后棋盘是否对得上。
