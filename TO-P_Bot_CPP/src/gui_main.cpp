#include "topbot/live_runtime.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <CommCtrl.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <exception>
#include <iterator>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {
constexpr int kIdWindowToken = 1001;
constexpr int kIdSpeed = 1002;
constexpr int kIdDepth = 1003;
constexpr int kIdMode = 1004;
constexpr int kIdToggle = 1005;
constexpr int kIdExit = 1006;
constexpr int kIdStatus = 1007;
constexpr int kIdLog = 1008;
constexpr int kIdStop = 1009;
constexpr int kTimerRefresh = 1;

constexpr int kHotkeyToggle = 1;
constexpr int kHotkeySnapshot = 2;
constexpr int kHotkeyExit = 3;
constexpr int kHotkeyEmergency = 4;

struct AppState {
    HWND window{};
    HWND titleEdit{};
    HWND speedCombo{};
    HWND depthCombo{};
    HWND modeCombo{};
    HWND toggleButton{};
    HWND stopButton{};
    HWND exitButton{};
    HWND statusLabel{};
    HWND logEdit{};
    std::shared_ptr<topbot::LiveControl> control{std::make_shared<topbot::LiveControl>()};
    topbot::LiveConfig config{};
    std::thread worker;
    bool closing{false};
    bool config_locked{false};
    UINT fallback_hotkey_mask{};
    HHOOK keyboard_hook{};
    std::array<bool, 256> hook_key_down{};
};

AppState* g_keyboard_hook_state = nullptr;
constexpr UINT kMessageFallbackHotkey = WM_APP + 0x31;
constexpr UINT kFallbackToggle = 1u << 0;
constexpr UINT kFallbackSnapshot = 1u << 1;
constexpr UINT kFallbackExit = 1u << 2;
constexpr UINT kFallbackEmergency = 1u << 3;

std::wstring utf8_to_wide(const std::string& input) {
    if (input.empty()) return {};
    int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                                    input.data(), static_cast<int>(input.size()),
                                    nullptr, 0);
    UINT code_page = CP_UTF8;
    if (count <= 0) {
        code_page = CP_ACP;
        count = MultiByteToWideChar(code_page, 0, input.data(),
                                    static_cast<int>(input.size()), nullptr, 0);
    }
    if (count <= 0) return L"[log conversion failed]";
    std::wstring result(static_cast<std::size_t>(count), L'\0');
    MultiByteToWideChar(code_page, 0, input.data(),
                        static_cast<int>(input.size()), result.data(), count);
    return result;
}

void append_log(AppState* state, const std::string& line) {
    std::wstring wide = utf8_to_wide(line);
    if (wide.empty()) return;
    if (wide.back() != L'\n') wide += L"\r\n";
    else if (wide.size() < 2 || wide[wide.size() - 2] != L'\r')
        wide.insert(wide.size() - 1, 1, L'\r');

    const int length = GetWindowTextLengthW(state->logEdit);
    SendMessageW(state->logEdit, EM_SETSEL, static_cast<WPARAM>(length),
                 static_cast<LPARAM>(length));
    SendMessageW(state->logEdit, EM_REPLACESEL, FALSE,
                 reinterpret_cast<LPARAM>(wide.c_str()));
    SendMessageW(state->logEdit, EM_SCROLLCARET, 0, 0);

    const int new_length = GetWindowTextLengthW(state->logEdit);
    if (new_length > 160000) {
        SendMessageW(state->logEdit, EM_SETSEL, 0, 60000);
        SendMessageW(state->logEdit, EM_REPLACESEL, FALSE,
                     reinterpret_cast<LPARAM>(L"[较早日志已折叠；完整内容保存在程序目录的日志文件中]\r\n"));
    }
}

void refresh_ui(AppState* state) {
    std::deque<std::string> lines;
    {
        std::lock_guard<std::mutex> lock(state->control->log_mutex);
        lines.swap(state->control->log_lines);
    }
    for (const auto& line : lines) append_log(state, line);

    const auto status = state->control->status.load();
    const bool terminal = status == topbot::LiveStatus::Stopped ||
                          status == topbot::LiveStatus::Failed;
    if (terminal && state->config_locked) {
        if (state->worker.joinable()) state->worker.join();
        state->config_locked = false;
    }
    const wchar_t* label = L"状态：正在初始化";
    const wchar_t* button = L"开始";
    switch (status) {
    case topbot::LiveStatus::Starting: label = L"状态：正在初始化"; break;
    case topbot::LiveStatus::Paused: label = L"状态：已暂停（F9 开始/继续）"; button = L"开始 / 继续"; break;
    case topbot::LiveStatus::Running: label = L"状态：运行中（F9 在当前块结束后暂停）"; button = L"暂停"; break;
    case topbot::LiveStatus::PausePending: label = L"状态：正在完成当前方块，随后安全暂停"; button = L"暂停中…"; break;
    case topbot::LiveStatus::Recovering: label = L"状态：保护性停止，需要重开新局"; button = L"已保护停止"; break;
    case topbot::LiveStatus::Stopped: label = L"状态：已退出"; button = L"重新启动"; break;
    case topbot::LiveStatus::Failed: label = L"状态：启动失败"; button = L"重新启动"; break;
    case topbot::LiveStatus::Scanning: label = L"状态：正在重新识别当前棋盘"; button = L"扫描中…"; break;
    case topbot::LiveStatus::Stopping: label = L"状态：正在终止运行并释放按键"; button = L"终止中…"; break;
    }
    SetWindowTextW(state->statusLabel, label);
    SetWindowTextW(state->toggleButton, button);
    EnableWindow(state->toggleButton,
        !state->closing && status != topbot::LiveStatus::Recovering &&
        status != topbot::LiveStatus::Scanning && status != topbot::LiveStatus::Stopping &&
        status != topbot::LiveStatus::PausePending);
    EnableWindow(state->stopButton,
        !state->closing && state->worker.joinable() && !terminal &&
        status != topbot::LiveStatus::Stopping);

    // Runtime settings are captured when the worker launches. Keep them editable
    // before launch and after exit; mid-session edits would not affect the live config.
    const bool can_edit = !state->closing && !state->config_locked;
    EnableWindow(state->titleEdit, can_edit);
    EnableWindow(state->speedCombo, can_edit);
    EnableWindow(state->depthCombo, can_edit);
    EnableWindow(state->modeCombo, can_edit);
}

void join_finished_worker(AppState* state) {
    if (state->worker.joinable()) {
        const auto status = state->control->status.load();
        if (status == topbot::LiveStatus::Stopped || status == topbot::LiveStatus::Failed) {
            state->worker.join();
            state->config_locked = false;
        }
    }
}

void start_or_toggle(AppState* state) {
    if (state->closing) return;
    join_finished_worker(state);
    if (!state->worker.joinable()) {
        wchar_t title[256]{};
        GetWindowTextW(state->titleEdit, title, static_cast<int>(std::size(title)));
        state->config.window_title_token = title[0] ? title : L"tetris";
        const int speed_index = static_cast<int>(SendMessageW(state->speedCombo, CB_GETCURSEL, 0, 0));
        constexpr int speeds[]{100, 125, 150, 175, 200, 250};
        state->control->speed_percent.store(speeds[std::clamp(speed_index, 0, 5)]);
        const int depth_index = static_cast<int>(SendMessageW(state->depthCombo, CB_GETCURSEL, 0, 0));
        state->config.search_depth = depth_index == 1 ? 3 : 2;
        // Group at most four same-direction horizontal cells, then verify the
        // observed endpoint. Rotations, HOLD and hard-drop remain isolated.
        state->config.batch_execution = true;
        state->config.beam_width = 8;
        state->config.control = state->control;
        state->control->command.store(static_cast<int>(topbot::LiveCommand::Toggle));
        state->control->status.store(topbot::LiveStatus::Starting);
        state->config_locked = true;
        state->worker = std::thread([control = state->control, config = state->config] {
            try {
                const int result = topbot::run_live_bot(config);
                if (result != 0) {
                    control->status.store(topbot::LiveStatus::Failed);
                    std::lock_guard<std::mutex> lock(control->log_mutex);
                    control->log_lines.push_back("[GUI] Runtime exited with code " + std::to_string(result));
                }
            } catch (const std::exception& ex) {
                control->status.store(topbot::LiveStatus::Failed);
                std::lock_guard<std::mutex> lock(control->log_mutex);
                control->log_lines.push_back(std::string("[GUI] Exception: ") + ex.what());
            } catch (...) {
                control->status.store(topbot::LiveStatus::Failed);
                std::lock_guard<std::mutex> lock(control->log_mutex);
                control->log_lines.push_back("[GUI] Unknown runtime exception.");
            }
        });
        append_log(state, "[GUI] 已启动运行线程。请确认 TO-P 游戏窗口已经打开。");
    } else {
        state->control->command.store(static_cast<int>(topbot::LiveCommand::Toggle));
    }
}

void request_stop_runtime(AppState* state) {
    if (state->closing) return;
    join_finished_worker(state);
    if (!state->worker.joinable()) {
        append_log(state, "[GUI] 当前没有正在运行的 runtime。控制面板保持打开。");
        return;
    }
    state->control->command.store(static_cast<int>(topbot::LiveCommand::StopRuntime));
    state->control->status.store(topbot::LiveStatus::Stopping);
    SetWindowTextW(state->statusLabel, L"状态：正在终止运行并释放按键");
}

void request_exit(AppState* state) {
    if (state->closing) return;
    state->closing = true;
    if (state->worker.joinable()) {
        state->control->command.store(static_cast<int>(topbot::LiveCommand::StopRuntime));
        SetWindowTextW(state->statusLabel, L"状态：正在关闭控制面板并释放按键");
        state->worker.join();
    }
    DestroyWindow(state->window);
}

HWND make_control(HWND parent, HINSTANCE instance, const wchar_t* klass,
                  const wchar_t* text, DWORD style, int x, int y, int width,
                  int height, int id) {
    HWND control = CreateWindowExW(0, klass, text, WS_CHILD | WS_VISIBLE | style,
        x, y, width, height, parent,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance, nullptr);
    if (control) {
        HFONT font = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
        SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    }
    return control;
}

void create_ui(AppState* state) {
    HINSTANCE instance = reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(state->window, GWLP_HINSTANCE));
    make_control(state->window, instance, L"STATIC", L"游戏窗口标题关键词：",
                 SS_LEFT, 18, 18, 150, 24, 0);
    state->titleEdit = make_control(state->window, instance, L"EDIT", L"tetris",
        WS_BORDER | ES_AUTOHSCROLL | WS_TABSTOP, 170, 14, 170, 26, kIdWindowToken);

    make_control(state->window, instance, L"STATIC", L"速度：", SS_LEFT, 360, 18, 55, 24, 0);
    state->speedCombo = make_control(state->window, instance, L"COMBOBOX", L"",
        CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 410, 14, 95, 180, kIdSpeed);
    const wchar_t* speed_text[]{L"100%", L"125%", L"150%", L"175%", L"200%", L"250%"};
    for (const auto* item : speed_text)
        SendMessageW(state->speedCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(item));
    SendMessageW(state->speedCombo, CB_SETCURSEL, 2, 0);

    make_control(state->window, instance, L"STATIC", L"搜索深度：", SS_LEFT, 520, 18, 80, 24, 0);
    state->depthCombo = make_control(state->window, instance, L"COMBOBOX", L"",
        CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 600, 14, 75, 130, kIdDepth);
    SendMessageW(state->depthCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"2 层"));
    SendMessageW(state->depthCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"3 层"));
    SendMessageW(state->depthCombo, CB_SETCURSEL, 0, 0);

    make_control(state->window, instance, L"STATIC", L"执行模式：", SS_LEFT, 690, 18, 75, 24, 0);
    state->modeCombo = make_control(state->window, instance, L"COMBOBOX", L"",
        CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 765, 14, 160, 130, kIdMode);
    SendMessageW(state->modeCombo, CB_ADDSTRING, 0,
        reinterpret_cast<LPARAM>(L"连续分段（最多4格后核验）"));
    SendMessageW(state->modeCombo, CB_SETCURSEL, 0, 0);
    EnableWindow(state->modeCombo, FALSE);

    state->toggleButton = make_control(state->window, instance, L"BUTTON", L"开始 / 继续",
        BS_PUSHBUTTON | WS_TABSTOP, 18, 58, 130, 34, kIdToggle);
    state->stopButton = make_control(state->window, instance, L"BUTTON", L"终止运行",
        BS_PUSHBUTTON | WS_TABSTOP, 158, 58, 110, 34, kIdStop);
    state->exitButton = make_control(state->window, instance, L"BUTTON", L"关闭窗口",
        BS_PUSHBUTTON | WS_TABSTOP, 278, 58, 100, 34, kIdExit);
    state->statusLabel = make_control(state->window, instance, L"STATIC", L"状态：待启动",
        SS_LEFT, 395, 64, 530, 24, kIdStatus);

    make_control(state->window, instance, L"STATIC",
        L"快捷键：F9 开始/安全暂停　F8 视觉诊断　Ctrl+F8 紧急停止　F10 终止运行（保留窗口）",
        SS_LEFT, 18, 105, 900, 24, 0);
    make_control(state->window, instance, L"STATIC", L"运行控制台（单独日志框）",
        SS_LEFT, 18, 140, 500, 22, 0);
    state->logEdit = make_control(state->window, instance, L"EDIT", L"",
        WS_BORDER | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL |
        ES_NOHIDESEL | WS_TABSTOP, 18, 166, 910, 430, kIdLog);
    append_log(state, "[GUI] TO-P Bot 控制面板已就绪。");
    append_log(state, "[GUI] 已启用连续分段：同方向横移最多4格一组，每组后视觉核验。");
    append_log(state, "[GUI] 旋转、HOLD、强降仍单独核查；HOLD最多60帧，强降锁定最多180帧。");
    append_log(state, "[GUI] 校准时限从输入完成后开始；无法确认时保护性停止，不盲目继续。");
}

void dispatch_hotkey(AppState* state, WPARAM hotkey_id) {
    if (!state || state->closing) return;
    if (hotkey_id == kHotkeyToggle) {
        start_or_toggle(state);
    } else if (hotkey_id == kHotkeySnapshot) {
        state->control->command.store(static_cast<int>(topbot::LiveCommand::VisionDump));
        append_log(state, "[Hotkey] F8：已请求视觉诊断。");
    } else if (hotkey_id == kHotkeyExit) {
        append_log(state, "[Hotkey] F10：已请求终止运行。");
        request_stop_runtime(state);
    } else if (hotkey_id == kHotkeyEmergency) {
        append_log(state, "[Hotkey] Ctrl+F8：已请求紧急停止。");
        state->control->command.store(static_cast<int>(topbot::LiveCommand::EmergencyStop));
    }
}

LRESULT CALLBACK low_level_keyboard_proc(int code, WPARAM message, LPARAM data) {
    if (code == HC_ACTION && g_keyboard_hook_state &&
        g_keyboard_hook_state->window) {
        auto* state = g_keyboard_hook_state;
        const auto* key = reinterpret_cast<const KBDLLHOOKSTRUCT*>(data);
        const UINT vk = key->vkCode;
        const bool is_down = message == WM_KEYDOWN || message == WM_SYSKEYDOWN;
        const bool is_up = message == WM_KEYUP || message == WM_SYSKEYUP;
        if (vk < state->hook_key_down.size() && (is_down || is_up)) {
            const bool was_down = state->hook_key_down[vk];
            state->hook_key_down[vk] = is_down;
            if (is_down && !was_down) {
                const auto& keys = state->hook_key_down;
                const bool ctrl = keys[VK_CONTROL] || keys[VK_LCONTROL] || keys[VK_RCONTROL];
                const bool shift = keys[VK_SHIFT] || keys[VK_LSHIFT] || keys[VK_RSHIFT];
                const bool alt = keys[VK_MENU] || keys[VK_LMENU] || keys[VK_RMENU];
                const bool win = keys[VK_LWIN] || keys[VK_RWIN];
                WPARAM fallback_id = 0;
                if (!shift && !alt && !win && vk == VK_F8) {
                    if (ctrl && (state->fallback_hotkey_mask & kFallbackEmergency))
                        fallback_id = kHotkeyEmergency;
                    else if (!ctrl && (state->fallback_hotkey_mask & kFallbackSnapshot))
                        fallback_id = kHotkeySnapshot;
                } else if (!ctrl && !shift && !alt && !win && vk == VK_F9 &&
                           (state->fallback_hotkey_mask & kFallbackToggle)) {
                    fallback_id = kHotkeyToggle;
                } else if (!ctrl && !shift && !alt && !win && vk == VK_F10 &&
                           (state->fallback_hotkey_mask & kFallbackExit)) {
                    fallback_id = kHotkeyExit;
                }
                if (fallback_id != 0)
                    PostMessageW(state->window, kMessageFallbackHotkey, fallback_id, 0);
            }
        }
    }
    return CallNextHookEx(nullptr, code, message, data);
}

void register_hotkey_or_fallback(AppState* state, int id, UINT modifiers,
                                 UINT key, UINT fallback_bit, const char* label) {
    if (RegisterHotKey(state->window, id, modifiers, key)) {
        append_log(state, std::string("[Hotkey] 已注册：") + label);
        return;
    }
    const DWORD error = GetLastError();
    state->fallback_hotkey_mask |= fallback_bit;
    append_log(state, std::string("[Hotkey] 注册失败：") + label +
        "，Win32 错误码=" + std::to_string(error) + "；将尝试键盘钩子兜底。");
}

LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    auto* state = reinterpret_cast<AppState*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
        state = static_cast<AppState*>(create->lpCreateParams);
        state->window = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
    }
    if (!state) return DefWindowProcW(window, message, wparam, lparam);

    switch (message) {
    case WM_CREATE:
        create_ui(state);
        register_hotkey_or_fallback(state, kHotkeyToggle, MOD_NOREPEAT, VK_F9,
                                    kFallbackToggle, "F9");
        register_hotkey_or_fallback(state, kHotkeySnapshot, MOD_NOREPEAT, VK_F8,
                                    kFallbackSnapshot, "F8");
        register_hotkey_or_fallback(state, kHotkeyExit, MOD_NOREPEAT, VK_F10,
                                    kFallbackExit, "F10");
        register_hotkey_or_fallback(state, kHotkeyEmergency,
                                    MOD_CONTROL | MOD_NOREPEAT, VK_F8,
                                    kFallbackEmergency, "Ctrl+F8");
        if (state->fallback_hotkey_mask != 0) {
            g_keyboard_hook_state = state;
            state->keyboard_hook = SetWindowsHookExW(
                WH_KEYBOARD_LL, low_level_keyboard_proc,
                GetModuleHandleW(nullptr), 0);
            if (state->keyboard_hook) {
                append_log(state, "[Hotkey] 全局键盘钩子兜底已启用（仅处理注册失败的组合）。");
            } else {
                const DWORD error = GetLastError();
                g_keyboard_hook_state = nullptr;
                append_log(state, "[Hotkey] 键盘钩子安装失败，Win32 错误码=" +
                    std::to_string(error) + "；请关闭占用快捷键的旧程序后重试。");
            }
        }
        SetTimer(window, kTimerRefresh, 100, nullptr);
        return 0;
    case WM_COMMAND:
        switch (LOWORD(wparam)) {
        case kIdToggle:
            start_or_toggle(state);
            return 0;
        case kIdStop:
            request_stop_runtime(state);
            return 0;
        case kIdExit:
            request_exit(state);
            return 0;
        }
        break;
    case WM_HOTKEY:
    case kMessageFallbackHotkey:
        dispatch_hotkey(state, wparam);
        return 0;
    case WM_TIMER:
        if (wparam == kTimerRefresh) refresh_ui(state);
        return 0;
    case WM_CLOSE:
        request_exit(state);
        return 0;
    case WM_DESTROY:
        KillTimer(window, kTimerRefresh);
        UnregisterHotKey(window, kHotkeyToggle);
        UnregisterHotKey(window, kHotkeySnapshot);
        UnregisterHotKey(window, kHotkeyExit);
        UnregisterHotKey(window, kHotkeyEmergency);
        if (state->keyboard_hook) {
            UnhookWindowsHookEx(state->keyboard_hook);
            state->keyboard_hook = nullptr;
        }
        if (g_keyboard_hook_state == state) g_keyboard_hook_state = nullptr;
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}
} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    SetProcessDPIAware();
    INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&controls);

    WNDCLASSEXW window_class{sizeof(WNDCLASSEXW)};
    window_class.lpfnWndProc = window_proc;
    window_class.hInstance = instance;
    window_class.lpszClassName = L"TopBotControlPanel";
    window_class.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    window_class.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
    window_class.hIcon = LoadIconW(nullptr, MAKEINTRESOURCEW(32512));
    RegisterClassExW(&window_class);

    AppState state;
    state.config.control = state.control;
    HWND window = CreateWindowExW(0, window_class.lpszClassName,
        L"TO-P Bot - 控制面板", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT, 970, 660, nullptr, nullptr, instance, &state);
    if (!window) return 1;
    ShowWindow(window, show);
    UpdateWindow(window);

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return static_cast<int>(message.wParam);
}

#endif // _WIN32
