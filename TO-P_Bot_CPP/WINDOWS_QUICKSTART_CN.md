# TO-P Bot C++ — Windows 10 快速开始

> 当前是第一版原生模块运行时：Input、Movement、Reflex、Lifecycle 四个 DLL 已接入 Host。CI 构建不等于 TO-P 实机验证；先做短局、有人观察的测试，不要删除 Python 参考版本，也不要直接用于长局。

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
- **F8**：手动输出当前截图的棋盘与 Next 诊断，不参与每步动作确认。
- **F10**：退出并释放输入。

日志写入 EXE 同目录的 topbot_live.log。

## 4. 运行方式与日志含义

- 首块使用颜色引导识别；之后的当前方块由可信 Next 队列推演。
- Next 预览在后台低频读取，用来补充未来队列。移动、旋转和落锁不需要每一步等待截图。
- Input DLL 的完成事件只表示按键注入和释放序列完成；它不等于游戏已经确认落锁。
- Host 会记录 predicted_lock_committed，而不是伪称 lock_confirmed。内部棋盘按规则模型推进，出现输入漏接时仍可能与真实游戏分离。
- planner_score 是内部落点评价；predicted_game_points 才是模型推算的游戏得分，不是游戏 HUD 的实际读取值。

先观察前几块，重点看移动、I 旋转、HOLD 和硬降是否准确。出现不一致时保留完整的 topbot_live.log，不要连续强行按 F9 恢复。
