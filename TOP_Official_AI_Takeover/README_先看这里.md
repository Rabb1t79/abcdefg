# TOP 官方 AI 接管器与客户端离线检查工具（Windows x86）

本项目针对用户获准使用的 TO-P_CHS_05 测试客户端。它复用 TOP 自带的 AI，不实现另一套方块算法。

## 当前版本的模式识别

接管器会自动扫描四种已从本地客户端 RTTI 确认的状态类：

- `CGameStatePremium`：已识别，AI 路径尚未验证，只读。
- `CGameStateMarathon`：官方 `CTetrisLuaAI` 的创建、绑定、调度门控已经验证，可在许可的本地/私人 Marathon 启用。
- `CGameStateVSMode`：已识别；报告还发现 `InitAIEntry` / `InitAILevelMgr` 线索，但其本地/联网属性与官方 AI 调用链尚未确认，只读。
- `CGameStateMulti`：多人状态，明确禁止接管。

扫描会匹配对象主虚表，以及对象偏移 +0x04、+0x34、+0x38、+0x3C 的四个子虚表。检测到状态类不等于证明它是当前活动栈顶状态；多个状态对象可能同时分配。AI 启用仍只对完整通过 Marathon 对象、上下文、AI 虚表、10×20 棋盘尺寸和门控验证的候选开放。

## 本地离线检查器

`TOP_Client_Inspector.exe` 读取用户主动选择的 `tetris.exe` 文件，不打开游戏进程、不读内存表、不联网、不上传文件。报告包含 PE 身份、RTTI、虚表和 AI/模式相关字符串。

新版还输出 `FOCUSED MODE / AI CODE WINDOWS`：对游戏状态类和 AI 初始化相关类的代码引用，附带引用前 12 字节、4 字节引用值及后 20 字节原始机器码，以便确定构造函数和调用路径。此窗口是反汇编线索，不是运行时证明。

1. 双击 `TOP_Client_Inspector.exe`。
2. 选择测试端 `tetris.exe`。
3. 报告生成在同目录：`tetris.exe.rtti-report.txt`。
4. 只有在邮件规则允许分享静态 PE 元数据时，才分享相关报告内容。不要提供受限制的内存表。

## 已确认的 Marathon 结构

- 主虚表：`0x533338`
- 初始化子虚表：`0x533314`
- 更新子虚表：`0x533308`
- AI 指针：object + `0x70`
- 游戏上下文：object + `0x54`
- 调度门控：object + `0x80`
- 逐帧更新函数：`0x431AA0`
- `CTetrisLuaAI` 虚表：`0x535C7C`

## 使用限制

- 仅用于已获许可的本地/私人训练。
- Multi 状态不开放。
- Premium 和 VSMode 在完整 AI 链路验证前保持只读。
- 不切换模式或结束对局后继续写入；停止时需要重新验证对象并恢复原门控值。
- CI 编译成功不等于真实整局验收。还需在用户 Windows 环境验证 AI 实际控制、模式识别准确度及停止恢复。
- `TO-P_Bot_CPP` 工程保持不变。


## 状态已识别但不能启用时

最新版诊断版会区分“找到 Marathon 状态对象”和“完整验证官方 Lua AI 已绑定”两件事。扫描汇总中的 `Marathon=1` 只代表状态对象骨架匹配；“AI 虚表命中 1”只代表进程可读内存中出现过该虚表地址，不代表它已经绑定在该 Marathon 对象的 `+0x70` 字段。

只有列表显示“官方 CTetrisLuaAI 已完整验证”、日志显示“Marathon 完整 AI 绑定=1”时，“启用官方 AI”按钮才会开放。若未通过，诊断版会指出失败阶段及实际读取值（Context、AI 指针、AI 虚表、Context 绑定、10×20 尺寸、Geometry 和 gate）。在此之前不要尝试强制写入门控，也不要手动修改游戏内存。
