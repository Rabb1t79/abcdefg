# TOP 俄罗斯方块套件 — 跨对话恢复记录

最后整理：2026-12-11（Asia/Tokyo）

## 用户目标

交付一个 Windows 可运行的统一入口，包含两条相互独立的控制后端：

1. **视觉 AI**：自行读取游戏窗口画面、识别棋盘 / NEXT / Ghost / SCORE，运行学习策略或纯数学穷举策略，并执行输入。
2. **TOP 官方 Lua AI**：在已核验的 TOP 客户端中启用游戏自带 Lua AI，只允许已获准的本地 / 私人 Marathon。

两种控制后端不能同时操作游戏。统一启动器只负责选择、启动、检测互斥进程和显示状态；底层程序仍保持独立，避免 64 位与 32 位 ABI 混用。

## 分支与来源

- 当前整合分支：`feat/top-russian-tetris-suite-release`
- 整合提交：`8c99c421c4dfb16b4846f39f2ebc6f327f86dbcb`
- 整合基线：`main`，提交 `cb0b4be684c5be0aa7fe6c4a88811746e2e21670`
- 视觉 AI 源码来源：`feat/tetris-top-reachability-20261117` 的 `tools/TetrisVisionPilot/`
- 官方 AI 源码来源：`feat/top-official-ai-takeover` 的 `TOP_Official_AI_Takeover/`
- 另一条模块化 Bot：`fix/topbot-lpm-lock-hold-dec10` 的 `TO-P_Bot_CPP/`，保持为独立工程，没有合并进本次用户套件；不要用它覆盖 Tetris Vision Pilot。
- `TetrisPilotNext` 仍是独立开发 / 诊断线。它的 README 明确说明 BFS reachability 组件还未接入 live capture/input，不应误称为已集成运行后端。

## 程序结构与位数

- `TOP_Russian_Tetris_Suite.exe`：统一启动器，Windows x64。
- `VisualAI/TetrisVisionPilot.exe`：视觉 AI，Windows x64。
- `OfficialAI/TOP_Official_AI_Takeover.exe`：TOP 原生 Lua AI 接管器，Windows x86。
- `OfficialAI/TOP_Client_Inspector.exe`：离线 PE / RTTI 检查器，Windows x86。
- `VisualAI/tessdata/eng.traineddata`：OCR 英文模型。

启动器检测以下进程并阻止多个控制器并行：
- `TetrisVisionPilot.exe`
- `TOP_Official_AI_Takeover.exe`
- 旧的 `topbot_gui.exe` / `topbot_live.exe`

关闭启动器不会终止子程序；用户必须先在实际后端界面停止控制。

## 视觉 AI 已有功能（以源码为准）

源码位于 `tools/TetrisVisionPilot/`，入口 `src/main.cpp` 由 `src/parts/*.inc` 组成。

- 优先用 Windows Graphics Capture (WGC) 捕获指定 HWND；正常窗口遮挡不会把其他窗口混入捕获画面。窗口最小化或 WGC 不可用时可能无法捕获，BitBlt 回退会受遮挡影响。
- 10×20 棋盘、当前方块和 NEXT 预览识别。
- **Ghost 落点轮廓读取已在代码中实现**：按 Ghost 颜色提取候选形状，并要求三帧中至少两帧对形状 / 旋转 / 位置达成一致；它会参与活动方块识别交叉确认，并可用于落点列读取。这不是“未来计划”，但仍需在用户实际客户端和缩放下验证识别稳定性。
- SCORE 先匹配游戏数字精灵模板，无法可靠匹配时回退 Tesseract；GAME OVER 由 OCR 识别。
- 保留分数清零前最后可信成绩；检测 GAME OVER 后可自动点击 Again 重开。
- 两种决策模式：`模拟智能（学习）` 与 `纯数学穷举`。
- 学习模式具有规则教师生成的基础比较样本、NEXT Beam Search 和高于成绩基准时的正向更新；低分局记录但不进行反向权重惩罚。
- 输入包含每局安全区左右点按校准；F8 紧急停止，失去前台焦点时停止输入。

视觉 AI 使用前需要在 UI 中框选棋盘、NEXT、SCORE、Again 区域。移动窗口或缩放后要重新校准区域。

边界：
- 数学穷举只对当前方块及有限可见 NEXT 前缀、既定字典序目标求最优，不代表未知未来方块下整局全局最优。
- 踢墙行为是有限实测 / 学习模型，不是已证明完整的 SRS 表。
- 尚未实现自动 HOLD、垃圾行和所有特殊模式。
- Windows 输入时序、实际客户端旋转 / 踢墙和长局稳定性仍需用户实机验证。

## TOP 官方 AI 限制

目标客户端：
- TO-P_CHS_05
- SHA-256：`9951c928f15f71839ce97ccdfa29cf040eb6699c8ca54f82c7b31b0561784c42`
- PE32 / i386

当前已核验：
- Marathon：官方 `CTetrisLuaAI` 的创建、绑定和调度门控路径已通过静态分析，接管器支持严格校验后启用。
- Multi：多人状态，接管明确阻止。
- Premium / VSMode：只读，AI 链尚未独立确认。
- 离线检查器仅读取所选磁盘 EXE 文件，不打开游戏进程、不读内存表、不联网、不上传客户端文件。

用户已经明确：不提供独立内存表；本工程不需要那张表。只在已获准的本地 / 私人 Marathon 使用，不对 Multiplayer 开放。CI 编译成功不等于游戏内完整对局验收。

## 用户环境与交付习惯

- Windows 10 22H2，build 19045.2846，i7-9700。
- 没有 VS2022 / Windows SDK；优先 GitHub Actions 构建并下载 ZIP。
- 用户不擅长处理复杂技术细节；沟通时用清晰、具体步骤，不要要求重新复述已知背景。
- 不要让用户上传已提交过的游戏 EXE；不要求上传受限制的内存表。
- 不要把 CI 通过说成实机验证通过。

## 构建工作流

- 工作流：`.github/workflows/top-russian-tetris-suite.yml`
- Run：`48734605505`
- 该工作流分别构建视觉 x64、官方 AI x86、启动器 x64，之后组装一个便携 ZIP：`TOP_Russian_Tetris_Suite_Windows.zip`
- 第一次检查时：官方 AI x86 与启动器 x64 已成功；视觉端正在安装静态 Tesseract；组合包尚未完成。
- 恢复工作时先检查此工作流最新状态及 artifact。最终 ZIP 应检查文件结构和 PE 架构后才交付。

## 下一步

1. 确认视觉 AI x64 / Tesseract / OCR 数据模型构建成功。
2. 确认 package-suite job 成功，下载并检查 ZIP 内容。
3. 若构建失败，读取对应 job logs 并修复；不要用旧 artifact 冒充新版本。
4. 向用户提供已验证的 ZIP 下载链接和最简启动说明。
5. 实际游戏验证只能由用户在 Windows 10 上完成；先短局监督测试，再考虑长局。


## 最终便携包（2026-12-11）

- ZIP：`/mnt/data/TOP_Russian_Tetris_Suite_Windows.zip`（当前 ChatGPT 会话已生成并验证）
- ZIP SHA-256：`95c7378d234577e0164209463e40e91c247f5e33e6279e068a0626c4d1166610`
- 内含启动器 x64、视觉 AI x64、TOP 官方 AI x86、离线检查器 x86、OCR 英文模型、快速使用说明、各后端技术说明和 SHA256SUMS。
- 三个可执行程序来自 CI run `48734605505` 的成功构建产物；已检查它们的 PE 架构、Windows 导入表、ZIP 目录和所有 SHA256SUMS，均通过。
- 整合提交 `8c99c421c4dfb16b4846f39f2ebc6f327f86dbcb` 与当前 release branch head `7d8413c7406021b8ba8c6a5e3c596e12397df88e` 的差异仅为组合 workflow 的 checkout 修复及本交接文档；程序源码无差异。
- 另一轮带修复的 CI run `48735133922` 正在验证自动组包步骤。即使该 run 尚未结束，本会话生成的 ZIP 已从成功构建的三个独立产物手动组装并完成校验。
- 仍未做用户 Windows 10 / TO-P 客户端实机整局验证；不要将 PE/CI 通过表述为游戏内行为已验收。

首次使用从 ZIP 解压整个 `TOP_Russian_Tetris_Suite` 文件夹，然后运行根目录 `TOP_Russian_Tetris_Suite.exe`。不要把子目录内程序单独移动。


## 2026-12-11 — Marathon 识别但未开放启用的诊断更新

用户报告扫描输出：
`识别到 1 个状态实例；读取约 872048–885012 KiB，AI 虚表命中 1。Premium=0 Marathon=1 VSMode=0 Multi=0`，但界面没有启用。

代码确认原因不一定是“识别失败”，旧版日志把两个不同层级的计数放在一起：
- `Marathon=1` 计数的是完整 `CGameStateMarathon` 虚表骨架。
- `AI 虚表命中 1` 是全进程只读扫描中出现过一次 `CTetrisLuaAI` vtable 值，不证明该 AI 指针已绑定在 Marathon 对象的 `+0x70`。
- 启用按钮只在 `Candidate.aiReady==true` 时开放；该值必须通过对象 `+0x54` Context、`+0x70` AI 指针、AI vtable、AI `+0x114` Context 一致、AI 10×20 尺寸、Context Geometry 10×20，以及 state `+0x80` gate 的严格检查后才置真。
- 扫描本身是只读的，不会自动启用。用户仍需勾选许可确认、选择候选、点击“启用官方 AI”并确认弹窗。

已修改：
- `TOP_Official_AI_Takeover/src/main.cpp`：保留严格启用门槛；增加首次失败阶段、读取值、期望值、state/context/AI 地址输出；扫描摘要增加 `Marathon 完整 AI 绑定=N`。
- `.github/workflows/top-official-ai-diagnostic.yml`：新增专用 Win32 诊断构建，不必等待 Tesseract 视觉端。
- `TOP_Official_AI_Takeover/README_先看这里.md`：解释状态扫描和完整 AI 绑定的区别。

诊断版 CI：
- Run `48736968957`：成功。
- Artifact `16496953638`：`TOP-Official-AI-Takeover-Diagnostic-Win32`。
- 新 EXE SHA-256：`2fb675f6b8e37f103625012dcd90586fe640f85030422ea6f0f4964069a0c1c6`。
- EXE 与 Inspector 均确认为 PE x86。
- 当前会话已生成 `/mnt/data/TOP_Official_AI_Takeover_Diagnostic_Patch.zip`（含更新 EXE、Inspector、README_CN.md 和 SHA256SUMS.txt），ZIP SHA-256 `4a2193e7762fc7cb05bbe0576fa7c9eecb77695b2bace09b5c272a87fe20dcb6`。

下一步：用户替换 OfficialAI 目录中的 `TOP_Official_AI_Takeover.exe`，重扫一次。若 `Marathon 完整 AI 绑定=0`，请用户把新诊断日志（阶段、actual、expected、state/context/AI 地址）贴回；根据实际失败字段再修正对象偏移或验证假设，不得跳过验证直接写 gate。若显示完整绑定=1，则检查许可复选框、候选选择、按钮点击及确认弹窗。


## 2026-12-11 — AI 高度字段 40 的诊断与修正

用户使用诊断版扫描得到：Marathon 状态骨架 1 个；完整 AI 绑定 0；阶段 9 的 `AI +0xE0` 读取成功，实际值 `0x28`（40），旧程序期望 `0x14`（20）；阶段 6 的 AI 虚表、阶段 7 的 AI Context 绑定、阶段 8 的 AI 宽度校验均已通过。此前把 AI 内部高度字段固定为 20 的假设过窄。

已更新 `TOP_Official_AI_Takeover/src/main.cpp`：
- AI 内部高度字段 `+0xE0` 允许 20 或 40；日志保留实际值与双候选期望值。
- AI 所属 Context Geometry 仍必须严格为 10×20（宽度 10、高度 20），未放宽。
- gate `+0x80` 检查、用户许可复选框、候选选择、二次校验、手动确认及停止恢复逻辑不变。
- 若 40 是正确的 AI 内部高度字段，扫描将继续检查 Geometry 和 gate；只有全部通过才会开放启用。若后续检查失败，应根据新阶段继续定位，不得绕过。

代码提交：`c8229d6deac30e9889bea6e57e8d1e8909472779`。该修改并不宣称 40 的语义已由静态 Dump 证明；它把用户实测的 40 纳入候选，并用独立 10×20 Geometry 进行交叉约束。CI 成功仅证明构建通过，实际启用及玩法仍需用户在获准的本地/私人 Marathon 中验证。


## 2026-12-11 — Geometry 高度 40 与 AI 高度配对核验

用户使用上一版 r4 得到：阶段 12（Geometry 高度 +0x0C）实际 `0x28`（40），期望 `0x14`（20）；AI 内部高度字段同样为 40。阶段 11 的 Geometry 宽度校验已通过。也就是说 AI 内部字段和 Geometry 两处独立高度读数一致为 40，先前把 Geometry 固定为 20 的假设过窄。

已更新 `TOP_Official_AI_Takeover/src/main.cpp`：
- `CTetrisLuaAI +0xE0` 允许 20 或 40。
- `Context Geometry +0x0C` 不再固定为 20，而是必须与已验证的 AI 内部高度字段完全相同。
- Geometry 宽度与 AI 宽度仍必须分别为 10。
- 因而仅接受成对的 10×20 / 10×20 或 10×40 / 10×40；拒绝 10×20 与 10×40 不一致、任何其他高度、任何宽度不一致。
- Context 绑定、AI 虚表、gate +0x80、用户许可、手动确认、停止时恢复门控的逻辑保持不变。

代码提交：`0af16034bd591680e2883774ddae81b7566de57b`。修改只根据当前运行时读数调整结构一致性检查，并不声称 40 行在游戏内部如何分配；必须等新诊断跑到阶段 13 / 14 才能确认 gate 与完整绑定。CI 构建成功仍不等同于实机游玩验收。


## 2026-12-11 — 用户明确授权单服端运行时内存分析与修改

用户再次明确：当前提供的 `TO-P_CHS_05` 是已解密后的单服专用授权端，与实际 ONLINE 端隔离；在该端的授权范围内，允许对进程进行实时内存读取、对象/指针/虚表追踪，以及受控实时内存写入和状态修改。用户不会提供官方私人内存表和密钥，也不要求其自行执行复杂技术操作。

后续工程约定：
- 不再仅因需要 `ReadProcessMemory` / `WriteProcessMemory` 而回避运行时研究；可以开发本机诊断器来执行结构观测和受控修改。
- 私人内存表和密钥留在用户机器上，不要求上传；优先让工具在本地读取并仅输出必要、非敏感的结构诊断。
- 读写功能应保留进程指纹和模式校验，记录写入前值、写入后回读结果、对象生命周期/状态变化，并提供停止和回滚路径；不能把未经验证的偏移直接变成无条件写入。
- 用户授权范围只针对这份隔离的单服授权端，不据此扩展到实际 ONLINE 端或公共 Multiplayer。
- ChatGPT 当前执行环境不能直接跨网络或跨进程连接用户 Windows 上的实时客户端；应通过交付给用户本机运行的诊断器/接管器执行实际读取与写入，再分析返回的日志或快照。


## 2026-12-11 — 一键运行时结构快照工具

用户希望由助手完成工具，不要求用户手动操作内存或编写代码。已在 `TOP_Official_AI_Takeover/src/main.cpp` 加入主界面按钮“导出运行时结构快照”，待 Win32 CI 验证。

功能：
- 扫描成功后，用户选中 Marathon 候选即可一键导出到接管器 EXE 同目录，输出名 `TOP_Runtime_Structure_YYYYMMDD_HHMMSS.txt`。
- 对 State、CTetrisLuaAI、AI Context、Board Geometry 的已定位地址采集有限大小原始内存窗口，逐 DWORD 标出候选指针与已知字段。
- 连续 5 次采样、间隔 200ms，报告对象窗口内发生变化的 DWORD。
- 只读扫描进程私有/映射内存中对四个对象地址的反向引用，输出命中数及最多 48 个引用地址，不输出其他内存区域的原始内容。
- 记录 PID、模块基址、对象地址与当前校验阶段；没有密钥/内存表要求。

此版本的快照按钮是只读的；原有启用按钮继续在完整验证后受控写入 gate，停止时恢复原值。新版本的目标是用实机结构快照确认字段和对象关系，而不是继续猜测偏移。代码变更位于 `TOP_Official_AI_Takeover/src/main.cpp`，提交链从 `2cffa92fe3ba4481252b961d5afefc3c19dfd9f8` 至 `70d01cbcdae5813d2c3d3a5e5a7bc00da2598958`。


## 2026-12-11 — 扩展到全部四种模式的运行时结构诊断

用户明确要求 Premium、Marathon、VSMode、Multi 均纳入分析范围。已在 `TOP_Official_AI_Takeover/src/main.cpp` 将诊断按钮升级为 **导出全部模式运行时快照**，不再依赖选中单个候选。

每个被扫描识别的状态对象均采集：State 前 `0x200` 字节；遍历 State 内每个 DWORD 指针槽，只跟随满足以下约束的一级对象：目标地址位于已提交可读区域、目标首 DWORD 是当前指纹匹配客户端映像范围内的 vtable。最多 32 个一级对象、每个 `0x80` 字节。所有窗口做 5 帧、200ms 间隔的变化采样，并对已定位 State / 一级对象及 Marathon 的 AI、Context、Geometry 做反向指针引用计数。

Marathon 仍单独输出此前已知的 CTetrisLuaAI / Context / Geometry 结构窗口。Premium、VSMode、Multi 不套用 Marathon 偏移，也不自动探测或写入 gate；当前阶段进行只读结构发现。Multi 只读取本进程中已存在的状态实例，不尝试进入服务器多人或绕过服务器限制。其余模式只有在独立确认自己的 AI 绑定和调度链后才评估受控写入。

诊断文件名：`TOP_AllModes_Runtime_Structure_YYYYMMDD_HHMMSS.txt`，保存在接管器 exe 同目录。用户只需启动接管器、扫描、点一次导出按钮，再将该 txt 上传；不需要操作内存编辑器或提供私人内存表/密钥。

当前源码最后一笔代码提交：`6432d0c63e3c3e74ebb8be76ec4f0fbf1112b2be`；需要检查后续 Win32 workflow 是否通过，CI 编译通过不等于真实内存布局已验证。


## 2026-12-11 — 共享耦合风险分析基线

用户补充：官方技术人员提示该客户端属于临时改制端，内部可能存在较强耦合。四个 RTTI 模式类不代表实现独立；不能按原版架构经验拆分，也不能在未确认公共依赖前删除、改写或 Hook 共享代码。

已新增分析文件：
- `TOP_Official_AI_Takeover/docs/SHARED_COUPLING_ANALYSIS_PLAN_CN.md`
- 提交：`e996320202d6821ebaed2251be2801a7e197fe5a`

初步基线：
- 四模式分别拥有不同 RTTI / 虚表 / Init / Update 入口，但均表现为 object +0x00、+0x04、+0x34、+0x38、+0x3C 五个子对象槽位；该布局相似性尚不足以证明相同成员语义。
- 离线检查器已搜索公共状态管理线索：`CGameStateManage` 全局指针候选 VA `0x591D7C`、`CGameStateManage` 虚表 `0x53AA54`、`CStateStackMachine<IGameState>` 虚表 `0x53AA4C`。这些是下一步优先调查对象，不是已确认的完整调用链。
- Marathon AI 路径目前唯一已完整记录创建、绑定和逐帧调度。
- VSMode 附近有 `InitAIEntry` / `InitAILevelMgr` 相关 RTTI 线索，但尚未证明它在运行时走哪条 AI 路径。
- 离线检查器当前的 `FindCodeReferences` 是原始 4 字节立即值搜索，不是 x86 反汇编；命中只能做候选，不能直接当成函数调用。
- All-Modes Snapshot 的一级对象引用亦为候选，不可直接认定为合法 UObject/虚表；需要进一步验证区段、虚表槽和运行时生命周期。

下一步按以下顺序推进：公共状态管理器 / StateStackMachine → AI 管理器与 InitAILevelMgr → 四种模式 Init/Update 的直接调用及共享字段 → 四模式运行时对象关系与活动栈顶识别 → 逐模式确认 AI 链。未完成前不进行跨模式批量写入或大规模重构。Multi 继续只读，不尝试服务器多人入口。
