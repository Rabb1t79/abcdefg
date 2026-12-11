# TOP 官方 AI 接管器（Windows x86）

这是针对 TO-P_CHS_05.zip 中原版 tetris.exe 制作的实验控制器。它不实现新的 Tetris 算法，而是启用 TOP 在单人 Marathon 状态中已经创建并绑定的官方 CTetrisLuaAI。

## 下载

从 GitHub 仓库的 feat/top-official-ai-takeover 分支下载源代码；编译后的 Windows 包由该分支的 GitHub Actions 工作流生成，Artifact 名称为 TOP-Official-AI-Takeover-Win32。

## 使用步骤

1. 使用已核验的 TOP CHS 05 原版客户端。程序会核对 tetris.exe SHA-256，不匹配就拒绝操作。
2. 确认 Marathon 配置启用了官方 AI 脚本，例如 AI_FILE_NAME = AI\TEST_TETRIS.LUA。
3. 启动 TOP，进入本地单人 Marathon 对局。
4. 双击 TOP_Official_AI_Takeover.exe。如果 TOP 以管理员身份运行，请用同等或更高权限运行工具。
5. 勾选许可确认，点击“扫描 TOP 并识别官方 AI”。
6. 扫描日志会显示 Marathon 对象及 CTetrisLuaAI 各阶段命中数。若找到多个候选，必须确认哪个属于当前单人 Marathon，不要猜选。
7. 点击“启用官方 AI”。
8. 需要停止时点“停止并恢复原值”，或按 Ctrl+F12。

## 本版修正

之前 v1.0 扫描器错误地使用了 CGameStatePremium 的虚表和门控偏移，因此无法找到 Marathon 对象。本版已改为真正的 CGameStateMarathon：

- 主虚表：0x533338
- 初始化子虚表：0x533314
- 更新子虚表：0x533308
- AI 指针：object + 0x70
- 游戏上下文：object + 0x54
- 调度门控：object + 0x80
- 逐帧更新：0x431AA0
- CTetrisLuaAI 虚表：0x535C7C

## 安全边界

- 只针对本项目锁定的 CHS 05 客户端；其他版本一律拒绝。
- 只适用于加载了官方 Lua AI 的本地/私人单人 Marathon。不要用于公共联网对战。
- 扫描为只读；启用时只写入单个 gate DWORD，并在停止时谨慎恢复。
- 这是基于静态反汇编与对象结构校验的实验控制器，尚未经过用户 Windows 实机整局验收。发现对象不等于已证明 AI 能稳定完成整局。
- 如果停止时提示对象失效或门控值被外部修改，工具不会强行写入。请保存日志并关闭 TOP，让进程自行回收内部状态。

现有 TO-P_Bot_CPP 工程没有被修改。
