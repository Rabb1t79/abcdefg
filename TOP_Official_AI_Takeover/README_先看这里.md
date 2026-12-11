# TOP 官方 AI 接管器与客户端离线检查工具（Windows x86）

本项目针对 TO-P_CHS_05 测试客户端。当前已逆向确认的官方 AI 接管路径是单人 Marathon 的 `CGameStateMarathon`；其他模式必须分别完成结构验证，不能套用 Marathon 偏移。

## 本次新增：本地离线检查器

`TOP_Client_Inspector.exe` 用于在你的电脑上直接分析本地 `tetris.exe`，帮助我们在不上传客户端、不提供内存表的情况下补齐多模式逆向信息。

1. 双击 `TOP_Client_Inspector.exe`。
2. 在文件选择窗口中选择测试端的 `tetris.exe`。
3. 等待扫描结束。报告会保存为 `tetris.exe.rtti-report.txt`，位于客户端同一目录。
4. 打开报告，把以下部分的文本复制到聊天里即可：`RTTI SUMMARY`、`CLASS / VTABLE INVENTORY`、`AI / MODE STRING REFERENCES`、`FILTERED MODE-RELATED RTTI NAMES`。

**隐私与边界：** 检查器只读取你主动选择的 EXE 文件，不打开游戏进程、不读取运行时内存、不需要内存表，也不会联网或上传任何文件。报告会包含客户端 SHA-256、PE 节区、RTTI 类名及静态代码引用；请先确认邮件规则允许分享这些静态元数据。若规则连静态客户端信息也不允许外发，就不要复制报告，我们会保持在现有证据范围内。

检查器识别的是静态 RTTI / 虚表候选。某个类出现在报告里，并不等于该模式实际创建了该对象，更不等于它已经绑定官方 AI。

## 当前已确认：Marathon

- 主虚表：`0x533338`
- 初始化子虚表：`0x533314`
- 更新子虚表：`0x533308`
- AI 指针：object + `0x70`
- 游戏上下文：object + `0x54`
- 调度门控：object + `0x80`
- 逐帧更新：`0x431AA0`
- `CTetrisLuaAI` 虚表：`0x535C7C`

## 官方 AI 接管器

`TOP_Official_AI_Takeover.exe` 当前仍只开放已核验的单人 Marathon：

1. 使用已核验的 CHS 05 测试客户端。程序会核对 tetris.exe SHA-256，不匹配就拒绝操作。
2. 确认 Marathon 配置启用了官方 AI 脚本，例如 `AI_FILE_NAME = AI\\TEST_TETRIS.LUA`。
3. 启动 TOP，进入本地单人 Marathon 对局。
4. 运行接管器，勾选许可确认，点击“扫描 TOP 并识别官方 AI”。
5. 候选对象必须通过完整结构校验；启用前会再次验证。
6. 停止时点击“停止并恢复原值”，或按 Ctrl+F12。

## 安全边界与状态

- 仅用于用户获准的本地/私人单人测试；不用于公共联网对战。
- 多人会话不开放接管。
- 接管器扫描只读；启用时只写入已核验状态对象的单个 gate DWORD，并在停止时谨慎恢复。
- 未验证模式保持禁用，不猜测偏移。
- 已通过 GitHub Actions 编译不等于完成用户实机整局验收；必须继续验证模式切换、AI 落块和停止恢复。
- 现有 `TO-P_Bot_CPP` 工程没有被修改。
