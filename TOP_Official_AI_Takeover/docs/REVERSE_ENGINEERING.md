# TO-P CHS 05：Marathon 官方 AI 接管路径

## 二进制身份

- 可执行文件：tetris.exe
- PE：PE32 / i386
- ImageBase：0x00400000
- SizeOfImage：0x0019D000
- SHA-256：9951c928f15f71839ce97ccdfa29cf040eb6699c8ca54f82c7b31b0561784c42

## Marathon 状态对象

CGameStateMarathon 构造函数位于 0x00433600，构造时设置：

| 对象偏移 | 值 | 含义 |
|---:|---:|---|
| +0x00 | 0x00533338 | Marathon 主虚表 |
| +0x04 | 0x00533314 | 初始化子对象虚表 |
| +0x34 | 0x00533308 | 逐帧更新子对象虚表 |
| +0x80 | 0 | AI 调度门控初值 |

0x00533320（初始化子虚表 +0x0C）指向 0x004343B0。该初始化函数通过 AI_FILE_NAME 配置加载 Lua AI，创建 CTetrisLuaAI（调用构造函数 0x0045B6A0），并将返回指针写入 [ESI+0x6C]。此处 ESI = MarathonObject + 0x04，因此真正的 AI 指针位于：

MarathonObject + 0x70

初始化随后调用 0x00432110，其中 ECX = MarathonObject。其内部读取 [object+0x70]，并将 [object+0x54] 作为参数传给 0x0045A3D0。这个绑定函数执行：

- AI + 0x114 = context
- AI + 0xDC = *(context+4) + 8（棋盘宽度）
- AI + 0xE0 = *(context+4) + 0xC（棋盘高度）

由此得到 Marathon 运行时对象关系：

| 偏移 | 含义 |
|---:|---|
| object + 0x54 | 游戏上下文 |
| object + 0x70 | 已加载并绑定的 CTetrisLuaAI |
| object + 0x80 | 官方 AI 逐帧调度门控 |

## 逐帧调度函数

更新子虚表 0x0053330C 指向 0x00431AA0。该方法的 this 是 MarathonObject + 0x34，其关键读取等价于：

    mov eax, [esi+0x20]        ; MarathonObject + 0x54：context
    mov ecx, [esi+0x3C]        ; MarathonObject + 0x70：CTetrisLuaAI
    test ecx, ecx
    je   skip_ai
    cmp  dword ptr [esi+0x4C], 0 ; MarathonObject + 0x80：gate
    je   skip_ai
    push 0
    call 0x0045A740            ; CTetrisLuaAI per-frame scheduler

因此，Marathon 的门控是 object + 0x80，不是 +0x7C。旧控制器误用了 CGameStatePremium 的虚表（0x532D68 / 0x532D38）及更新入口（0x42D090），这就是之前扫描不到 Marathon 对象的原因。

## 控制器扫描校验

扫描只读可提交的私有/映射内存区域，并按以下顺序进行结构验证：

1. 精确匹配磁盘 tetris.exe SHA-256 与 PE 映像大小。
2. 加载后 0x00431AA0 的前 16 字节与已知机器码一致。
3. 0x0053330C 指向 0x00431AA0。
4. 0x00533320 指向 0x004343B0。
5. 候选对象 [object]、[object+4]、[object+0x34] 分别匹配三个 Marathon 虚表。
6. object+0x54 和 object+0x70 是有效指针。
7. AI 虚表为 0x00535C7C。
8. AI+0x114 == object+0x54。
9. AI 与绑定棋盘尺寸都为 10×20。
10. object+0x80 只接受 0 或 1。

扫描日志还会显示每个阶段的匹配计数，以及独立发现的 CTetrisLuaAI 虚表命中数，便于区分“未加载 AI”与“状态对象验证不匹配”。

## 写入与恢复

- 启用前再次完整验证候选对象，且要求 object+0x80 == 0。
- 用户明确确认后，只把 object+0x80 这个对齐 DWORD 从 0 写为 1，并回读确认。
- 停止时重新验证对象。仅当 gate 仍为 1 时恢复原值；若对象失效或门控出现意外值，则拒绝盲目写入。
- 紧急停止：Ctrl+F12。

## 范围与未验证事项

- 只针对本报告记录的 CHS 05 精确客户端。
- 只在用户已获许可的本地/私人 Marathon 环境使用；不要用于公共联网对战。
- 这份二进制分析确认了 Marathon 对象结构、AI 绑定及逐帧门控路径，但还需要用户在 Windows 上验证启动后能否正常持续落块。结构扫描通过不等于完整对局已验收。
- 接管期间不要切换模式或结束当前 Marathon；退出前先停止门控。
- 现有 TO-P_Bot_CPP 工程未被修改。
