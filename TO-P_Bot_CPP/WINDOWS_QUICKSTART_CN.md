# TO-P Bot C++ — Windows 10 快速开始

> 当前版本是 Phase 2 原生运行层的首个 Windows 集成版。必须先通过 GitHub Actions 的 MSVC 构建，再在 TO-P 中小范围测试。不要删除 Python 版本，也不要直接用于长局。

## 1. 从仓库构建

1. 打开 `Rabb1t79/abcdefg` 仓库的 **Actions** 页面。
2. 选择 **TO-P Bot C++ Windows build** 工作流。
3. 点击 **Run workflow**；修改 `TO-P_Bot_CPP/` 后也会自动触发。
4. 等待 `windows-msvc` 构建成功，在该次运行的 Artifacts 中下载 `TO-P_Bot_CPP_Windows_x64`。

Artifact 包含：

- `topbot_live.exe`：Windows 实机入口。
- `topbot_cli.exe`：离线演示工具。
- `README.txt`：项目说明。

## 2. 首次实机测试前提

- 使用新开单人局，棋盘为空。
- HOLD 框为空；程序默认如此。
- 游戏窗口保持可见，不要最小化。
- 保持与旧 Python 程序相同的窗口布局；识别参数基于 Python v4 的 800×600 参考布局并按客户区尺寸缩放。
- 游戏窗口标题需要包含 `tetris`。
- 当前不支持中途接管，也不会自动读取 HOLD 框。

## 3. 启动与热键

在 `topbot_live.exe` 所在目录打开 PowerShell：

```powershell
.\topbot_live.exe
```

可选参数：

```powershell
.\topbot_live.exe --depth 2 --beam 2
.\topbot_live.exe --hold I
```

`--hold I` 仅用于启动前已知 HOLD 中有 I 的情况，不是中途接管功能。

- F9：开始 / 普通暂停。
- F8：输出截图识别到的棋盘和 Next 诊断。
- F10：退出。

日志写入 EXE 同目录的 `topbot_live.log`。

## 4. 安全行为与已知限制

- Next 第一格以 Next[0] 作为方块类型依据；颜色只确认可见格，不覆盖预览类型。
- 内部预测棋盘是权威状态。视觉差异只用于校验，不会直接覆盖模拟棋盘。
- 当前块发送路线后，只有确认下一块出生且棋盘差异在阈值内，才提交上一块锁定状态。
- 输入失败、锁定超时、棋盘偏差过大或规划无路时会进入故障锁存；F9 不会让程序使用旧棋盘继续。按 F10 退出后，从新局重新启动。
- 当前只执行经过验证的横移/旋转后直接硬降路线。复杂软降路线会安全暂停。
- T-Spin 自然锁定仍需实机验证；Ghost 和动画过滤尚不完整，可能触发安全暂停。
- HOLD 框尚未自动读取；请从 HOLD 为空的新局测试。
- 先观察前 5–10 块，确认输入、日志和棋盘对照正常后再延长测试。

发生暂停时保留 `topbot_live.log`，不要反复按 F9 强行继续。
