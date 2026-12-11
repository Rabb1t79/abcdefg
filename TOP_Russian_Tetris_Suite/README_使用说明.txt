# TOP 俄罗斯方块 AI 套件 — Windows 10/11

本套件提供一个统一启动入口和两条互相独立的控制路线。它不会把 32 位 TOP 原生接管器硬塞进 64 位视觉程序；两个后端仍按各自位数单独编译、运行。

## 目录结构

- TOP_Russian_Tetris_Suite.exe：统一启动器（x64）。
- VisualAI/TetrisVisionPilot.exe：视觉识别、策略学习和纯数学穷举程序（x64）。
- VisualAI/tessdata/eng.traineddata：SCORE / GAME OVER OCR 英文识别模型。
- OfficialAI/TOP_Official_AI_Takeover.exe：TOP 官方 Lua AI 接管器（x86）。
- OfficialAI/TOP_Client_Inspector.exe：离线 PE / RTTI 检查器（x86）。
- OfficialAI/ 中的文档：官方 AI 的结构、限制和验证说明。

不要把 EXE、tessdata 或子目录中的文件单独移动。

## 1. 启动器

解压完整 ZIP，双击 TOP_Russian_Tetris_Suite.exe。启动器可分别打开视觉 AI 或 TOP 原生 AI，并显示它们是否正在运行。

为避免两个程序同时发送按键，启动器会检查 TetrisVisionPilot.exe、TOP_Official_AI_Takeover.exe 和旧的 topbot_gui.exe / topbot_live.exe。发现另一个控制器运行时会阻止启动。离线检查器只读用户选择的 EXE 文件，不参与游戏控制。

关闭启动器不会强制终止后端进程。请先在后端自身窗口中停止控制，再关闭它；视觉程序也可使用 F8 紧急停止。

## 2. 视觉 AI：两种算法模式

先打开 Tetris Online 游戏，并保持窗口可见（不要最小化）。在启动器中点击“启动视觉 AI”。

### 首次设置
1. 刷新窗口列表并选择游戏窗口。
2. 框选棋盘内部完整的 10×20 区域。
3. 单独框选 NEXT 预览列并测试识别。
4. 在进行中的一局中框选 SCORE 数字区域，执行 SCORE OCR 测试。
5. 首次使用自动重开前，先手动打完一局；在 Game Over 界面框选 Again 按钮，再手动点击 Again 回到新局。也可以关闭自动重开选项。
6. 确认识别预览正确后再开始自动控制。不要同时运行其他按键控制器。

### 算法选择
- 模拟智能（学习）：规则教师生成基础偏好样本，结合 NEXT Beam Search、Softmax 探索和整局真实分数反馈。高于历史基准的对局提供正向更新；低分对局仍记录数据，但不进行反向权重惩罚。
- 纯数学穷举：在当前方块和可见 NEXT 前缀范围内，对合法放置进行穷举比较，不读取学习权重、随机探索或成功经验库。它对当前可见序列及既定目标函数求最优，不代表对未知后续方块的整局全局最优。

WGC（Windows Graphics Capture）优先从目标窗口 HWND 捕获画面，正常窗口被其他窗口遮挡时不会把前景窗口混入图像；窗口最小化或 WGC 不可用时仍可能无法捕获，桌面 BitBlt 回退模式受遮挡影响。当前输入校准和旋转 / 踢墙行为仍需在你的游戏版本中验证。

## 3. TOP 原生 AI：官方 Lua AI

该后端针对已核验的 TO-P_CHS_05 x86 客户端：
- SHA-256：9951c928f15f71839ce97ccdfa29cf040eb6699c8ca54f82c7b31b0561784c42
- 只允许在已获准的本地 / 私人 Marathon 环境中启用。
- CGameStateMarathon 的官方 CTetrisLuaAI 创建、绑定与调度门控链已通过静态分析；Windows 实机完整对局仍需验证。
- CGameStateMulti（Multiplayer）接管被明确阻止。
- Premium 与 VSMode 目前仅识别、只读，不能启用 AI。

使用前先启动匹配的 TOP 客户端并进入获准的单人 Marathon，再点击“启动 TOP 原生 AI”。接管器会自行校验客户端指纹与 Marathon 对象；不符合条件时应拒绝启用。退出或切换模式前，先在接管器中停止 AI。

## 4. 离线检查器

“离线检查 tetris.exe”只读取你选择的文件，生成静态 PE / RTTI 报告。它不会打开游戏进程、读取内存表、联网或上传客户端文件。受许可限制的独立内存表不需要提供给本工程。

## 5. 诊断文件

视觉 AI 的模型、参数、日志及 CSV 训练记录保存在 VisualAI 同目录；官方接管器和检查器的报告位于 OfficialAI 同目录。发生识别错误或异常停止时，保留日志和 CSV，不要同时启动两个控制器。

## 6. 验证边界

GitHub Actions 成功表示对应架构的程序已通过编译和打包，不等于已在 Windows 10、指定缩放比例和实际 TOP 客户端里完成整局验证。首次请短局、有人观察。重点确认棋盘 / NEXT / SCORE / Again 框选、按键点按校准、Ghost / 动画干扰、Game Over 分数冻结、自动重开，以及官方 AI 停止后的门控恢复。

TOP_Russian_Tetris_Suite.exe 是启动器，不会接管或绕过游戏服务器规则。
