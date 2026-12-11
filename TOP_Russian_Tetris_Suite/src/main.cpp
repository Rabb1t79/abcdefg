#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <array>
#include <string>
#include <vector>

namespace {
constexpr wchar_t kWindowClass[] = L"TOPRussianTetrisSuiteLauncher";
constexpr wchar_t kMutexName[] = L"Local\\TOPRussianTetrisSuiteLauncher";
constexpr int ID_LAUNCH_VISION=1001, ID_LAUNCH_NATIVE=1002, ID_INSPECTOR=1003, ID_QUICKSTART=1004, ID_STATUS=1005, ID_LOG=1006;
constexpr UINT_PTR TIMER_ID=1;
HINSTANCE g_instance{};
HWND g_window{}, g_status{}, g_log{};
HFONT g_font{};
HANDLE g_single_instance{}, g_backend_process{};
DWORD g_backend_pid{};

struct ProcessWindowSearch { DWORD pid{}; HWND window{}; };
BOOL CALLBACK FindProcessWindow(HWND hwnd, LPARAM parameter) {
    auto* search=reinterpret_cast<ProcessWindowSearch*>(parameter);
    DWORD pid=0; GetWindowThreadProcessId(hwnd,&pid);
    if(pid==search->pid && IsWindowVisible(hwnd) && GetWindow(hwnd,GW_OWNER)==nullptr) {
        search->window=hwnd; return FALSE;
    }
    return TRUE;
}
std::wstring ExecutableDirectory() {
    std::array<wchar_t,32768> path{};
    const DWORD size=GetModuleFileNameW(nullptr,path.data(),static_cast<DWORD>(path.size()));
    if(size==0 || size>=path.size()) return L".";
    std::wstring value(path.data(),size);
    const auto slash=value.find_last_of(L"\\/");
    if(slash==std::wstring::npos) return L".";
    value.resize(slash); return value;
}
std::wstring JoinPath(const std::wstring& a,const std::wstring& b) {
    if(a.empty()) return b;
    return (a.back()==L'\\'||a.back()==L'/')?a+b:a+L"\\"+b;
}
bool FileExists(const std::wstring& path) {
    const DWORD attributes=GetFileAttributesW(path.c_str());
    return attributes!=INVALID_FILE_ATTRIBUTES && (attributes&FILE_ATTRIBUTE_DIRECTORY)==0;
}
std::wstring Win32ErrorText(DWORD error) {
    wchar_t* buffer=nullptr;
    const DWORD n=FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER|FORMAT_MESSAGE_FROM_SYSTEM|FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr,error,0,reinterpret_cast<LPWSTR>(&buffer),0,nullptr);
    std::wstring result=(n&&buffer)?std::wstring(buffer,n):L"未知错误";
    if(buffer) LocalFree(buffer);
    while(!result.empty()&&(result.back()==L'\r'||result.back()==L'\n'||result.back()==L' ')) result.pop_back();
    return result;
}
void AppendLog(const std::wstring& message) {
    if(!g_log) return;
    SYSTEMTIME t{}; GetLocalTime(&t);
    std::wstring line=L"["+std::to_wstring(t.wHour)+L":"+(t.wMinute<10?L"0":L"")+std::to_wstring(t.wMinute)+L"] "+message+L"\r\n";
    const int n=GetWindowTextLengthW(g_log);
    SendMessageW(g_log,EM_SETSEL,n,n);
    SendMessageW(g_log,EM_REPLACESEL,FALSE,reinterpret_cast<LPARAM>(line.c_str()));
    SendMessageW(g_log,EM_SCROLLCARET,0,0);
}
DWORD FindProcessByName(const wchar_t* name) {
    HANDLE snapshot=CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0);
    if(snapshot==INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W e{}; e.dwSize=sizeof(e); DWORD result=0;
    if(Process32FirstW(snapshot,&e)) do {
        if(_wcsicmp(e.szExeFile,name)==0) { result=e.th32ProcessID; break; }
    } while(Process32NextW(snapshot,&e));
    CloseHandle(snapshot); return result;
}
void BringProcessToFront(DWORD pid) {
    ProcessWindowSearch s{pid,nullptr}; EnumWindows(FindProcessWindow,reinterpret_cast<LPARAM>(&s));
    if(s.window) { ShowWindow(s.window,SW_RESTORE); SetForegroundWindow(s.window); }
}
bool IsControllerRunning(DWORD* pidOut,std::wstring* nameOut) {
    static constexpr std::array<const wchar_t*,4> names{{
        L"TetrisVisionPilot.exe",L"TOP_Official_AI_Takeover.exe",L"topbot_gui.exe",L"topbot_live.exe"}};
    for(const auto* name:names) {
        const DWORD pid=FindProcessByName(name);
        if(pid) { if(pidOut)*pidOut=pid; if(nameOut)*nameOut=name; return true; }
    }
    return false;
}
bool CreateChild(const std::wstring& exe,PROCESS_INFORMATION& pi) {
    const auto slash=exe.find_last_of(L"\\/");
    const std::wstring cwd=(slash==std::wstring::npos)?ExecutableDirectory():exe.substr(0,slash);
    std::wstring command=L"\""+exe+L"\"";
    std::vector<wchar_t> mutableCommand(command.begin(),command.end()); mutableCommand.push_back(L'\0');
    STARTUPINFOW si{}; si.cb=sizeof(si); pi={};
    return CreateProcessW(exe.c_str(),mutableCommand.data(),nullptr,nullptr,FALSE,
        CREATE_UNICODE_ENVIRONMENT,nullptr,cwd.c_str(),&si,&pi)!=FALSE;
}
void LaunchController(const wchar_t* relative,const wchar_t* processName) {
    DWORD pid=0; std::wstring runningName;
    if(IsControllerRunning(&pid,&runningName)) {
        if(_wcsicmp(runningName.c_str(),processName)==0) {
            BringProcessToFront(pid); AppendLog(L"该控制程序已经运行，已尝试切回其窗口。"); return;
        }
        const std::wstring warning=L"检测到另一个控制程序正在运行："+runningName+
            L"（PID "+std::to_wstring(pid)+L"）。为避免两个程序同时发送按键，本次启动已阻止。";
        AppendLog(warning); MessageBoxW(g_window,warning.c_str(),L"控制程序互斥保护",MB_OK|MB_ICONWARNING); return;
    }
    const std::wstring exe=JoinPath(ExecutableDirectory(),relative);
    if(!FileExists(exe)) {
        const std::wstring error=L"没有找到程序文件：\r\n"+exe+
            L"\r\n请确认整个套件 ZIP 已完整解压，且没有单独移动子目录。";
        AppendLog(error); MessageBoxW(g_window,error.c_str(),L"程序文件缺失",MB_OK|MB_ICONERROR); return;
    }
    PROCESS_INFORMATION pi{};
    if(!CreateChild(exe,pi)) {
        const auto error=L"启动失败：\r\n"+exe+L"\r\n"+Win32ErrorText(GetLastError());
        AppendLog(error); MessageBoxW(g_window,error.c_str(),L"启动失败",MB_OK|MB_ICONERROR); return;
    }
    g_backend_process=pi.hProcess; g_backend_pid=pi.dwProcessId; CloseHandle(pi.hThread);
    AppendLog(L"已启动 "+std::wstring(processName)+L"（PID "+std::to_wstring(g_backend_pid)+L"）。");
}
void LaunchInspector() {
    const auto exe=JoinPath(ExecutableDirectory(),L"OfficialAI\\TOP_Client_Inspector.exe");
    if(!FileExists(exe)) {
        const auto error=L"没有找到离线检查器：\r\n"+exe;
        AppendLog(error); MessageBoxW(g_window,error.c_str(),L"程序文件缺失",MB_OK|MB_ICONERROR); return;
    }
    PROCESS_INFORMATION pi{};
    if(!CreateChild(exe,pi)) {
        const auto error=L"启动离线检查器失败：\r\n"+Win32ErrorText(GetLastError());
        AppendLog(error); MessageBoxW(g_window,error.c_str(),L"启动失败",MB_OK|MB_ICONERROR); return;
    }
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    AppendLog(L"已启动离线客户端检查器。它只读取你选择的 tetris.exe 文件。");
}
void OpenQuickstart() {
    const auto path=JoinPath(ExecutableDirectory(),L"README_使用说明.txt");
    if(!FileExists(path)) { MessageBoxW(g_window,L"未找到 README_使用说明.txt。",L"说明文件缺失",MB_OK|MB_ICONINFORMATION); return; }
    ShellExecuteW(g_window,L"open",path.c_str(),nullptr,nullptr,SW_SHOWNORMAL);
}
void UpdateStatus() {
    if(g_backend_process && WaitForSingleObject(g_backend_process,0)==WAIT_OBJECT_0) {
        DWORD code=0; GetExitCodeProcess(g_backend_process,&code);
        AppendLog(L"后端程序退出，进程返回码："+std::to_wstring(code)+L"。");
        CloseHandle(g_backend_process); g_backend_process=nullptr; g_backend_pid=0;
    }
    const DWORD vision=FindProcessByName(L"TetrisVisionPilot.exe");
    const DWORD native=FindProcessByName(L"TOP_Official_AI_Takeover.exe");
    const DWORD botGui=FindProcessByName(L"topbot_gui.exe");
    const DWORD botLive=FindProcessByName(L"topbot_live.exe");
    std::wstring text=L"视觉 AI："+(vision?L"运行中 (PID "+std::to_wstring(vision)+L")":L"未运行");
    text+=L"\r\nTOP 原生 AI："+(native?L"运行中 (PID "+std::to_wstring(native)+L")":L"未运行");
    if(botGui||botLive) {
        text+=L"\r\n检测到独立 TO-P Bot：";
        text+=botGui?L"GUI":L""; if(botLive) text+=botGui?L" / Live":L"Live";
        text+=L"（请勿与本套件后端并行控制）";
    }
    if(g_status) SetWindowTextW(g_status,text.c_str());
}
HWND AddControl(HWND parent,const wchar_t* cls,const wchar_t* text,DWORD style,
                int x,int y,int w,int h,int id) {
    HWND c=CreateWindowExW(0,cls,text,WS_CHILD|WS_VISIBLE|style,x,y,w,h,parent,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),g_instance,nullptr);
    if(c&&g_font) SendMessageW(c,WM_SETFONT,reinterpret_cast<WPARAM>(g_font),TRUE);
    return c;
}
void CreateControls(HWND hwnd) {
    g_font=static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
    AddControl(hwnd,L"STATIC",L"TOP 俄罗斯方块 AI 套件",SS_LEFT,28,20,700,38,0);
    AddControl(hwnd,L"STATIC",L"一个启动入口，两条独立路线。请一次只运行一个控制器。",SS_LEFT,28,58,720,26,0);
    AddControl(hwnd,L"BUTTON",L"视觉 AI（Windows x64）",BS_GROUPBOX,24,96,730,164,0);
    AddControl(hwnd,L"STATIC",L"窗口捕获、棋盘 / NEXT 识别、SCORE OCR。\r\n程序内可切换“模拟智能（学习）”与“纯数学穷举”。",
        SS_LEFT,48,128,480,58,0);
    AddControl(hwnd,L"BUTTON",L"启动视觉 AI",BS_PUSHBUTTON|WS_TABSTOP,570,145,145,36,ID_LAUNCH_VISION);
    AddControl(hwnd,L"BUTTON",L"TOP 原生 AI（Windows x86）",BS_GROUPBOX,24,276,730,164,0);
    AddControl(hwnd,L"STATIC",L"调用已验证客户端的官方 Lua AI。仅限获准的本地 / 私人 Marathon。\r\nMultiplayer 接管被阻止；Premium / VSMode 当前只读。",
        SS_LEFT,48,310,480,58,0);
    AddControl(hwnd,L"BUTTON",L"启动 TOP 原生 AI",BS_PUSHBUTTON|WS_TABSTOP,570,322,145,36,ID_LAUNCH_NATIVE);
    AddControl(hwnd,L"BUTTON",L"离线检查 tetris.exe",BS_PUSHBUTTON|WS_TABSTOP,570,368,145,30,ID_INSPECTOR);
    AddControl(hwnd,L"BUTTON",L"运行状态",BS_GROUPBOX,24,454,730,86,0);
    g_status=AddControl(hwnd,L"STATIC",L"正在读取状态……",SS_LEFT,48,480,680,48,ID_STATUS);
    AddControl(hwnd,L"BUTTON",L"使用说明",BS_PUSHBUTTON|WS_TABSTOP,28,550,110,30,ID_QUICKSTART);
    AddControl(hwnd,L"STATIC",L"关闭启动器不会强制结束后端；请先在后端自身界面停止控制。",
        SS_LEFT,154,556,590,24,0);
    g_log=AddControl(hwnd,L"EDIT",L"",ES_MULTILINE|ES_READONLY|ES_AUTOVSCROLL|WS_VSCROLL,28,590,726,90,ID_LOG);
    UpdateStatus(); AppendLog(L"启动器就绪。首次使用请先阅读“使用说明”。");
}
LRESULT CALLBACK WindowProcedure(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp) {
    switch(msg) {
    case WM_CREATE: g_window=hwnd; CreateControls(hwnd); SetTimer(hwnd,TIMER_ID,750,nullptr); return 0;
    case WM_COMMAND:
        switch(LOWORD(wp)) {
        case ID_LAUNCH_VISION: LaunchController(L"VisualAI\\TetrisVisionPilot.exe",L"TetrisVisionPilot.exe"); return 0;
        case ID_LAUNCH_NATIVE: LaunchController(L"OfficialAI\\TOP_Official_AI_Takeover.exe",L"TOP_Official_AI_Takeover.exe"); return 0;
        case ID_INSPECTOR: LaunchInspector(); return 0;
        case ID_QUICKSTART: OpenQuickstart(); return 0;
        default: break;
        } break;
    case WM_TIMER: if(wp==TIMER_ID) UpdateStatus(); return 0;
    case WM_CLOSE:
        if(g_backend_process) { CloseHandle(g_backend_process); g_backend_process=nullptr; g_backend_pid=0; }
        DestroyWindow(hwnd); return 0;
    case WM_DESTROY: KillTimer(hwnd,TIMER_ID); PostQuitMessage(0); return 0;
    default: break;
    }
    return DefWindowProcW(hwnd,msg,wp,lp);
}
} // namespace

int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,PWSTR,int show) {
    SetProcessDPIAware(); g_instance=instance;
    g_single_instance=CreateMutexW(nullptr,FALSE,kMutexName);
    if(!g_single_instance || GetLastError()==ERROR_ALREADY_EXISTS) {
        MessageBoxW(nullptr,L"套件启动器已经运行。请使用已打开的窗口。",L"TOP 俄罗斯方块 AI 套件",MB_OK|MB_ICONINFORMATION);
        if(g_single_instance) CloseHandle(g_single_instance);
        return 0;
    }
    INITCOMMONCONTROLSEX cc{sizeof(cc),ICC_STANDARD_CLASSES}; InitCommonControlsEx(&cc);
    WNDCLASSEXW wc{}; wc.cbSize=sizeof(wc); wc.lpfnWndProc=WindowProcedure; wc.hInstance=instance;
    wc.hCursor=LoadCursorW(nullptr,IDC_ARROW); wc.hIcon=LoadIconW(nullptr,IDI_APPLICATION);
    wc.hbrBackground=reinterpret_cast<HBRUSH>(COLOR_BTNFACE+1); wc.lpszClassName=kWindowClass;
    if(!RegisterClassExW(&wc)) {
        MessageBoxW(nullptr,L"无法注册启动器窗口类。",L"启动失败",MB_OK|MB_ICONERROR);
        CloseHandle(g_single_instance); return 1;
    }
    HWND window=CreateWindowExW(0,kWindowClass,L"TOP 俄罗斯方块 AI 套件",
        WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX,CW_USEDEFAULT,CW_USEDEFAULT,
        790,735,nullptr,nullptr,instance,nullptr);
    if(!window) {
        MessageBoxW(nullptr,L"无法创建启动器窗口。",L"启动失败",MB_OK|MB_ICONERROR);
        CloseHandle(g_single_instance); return 1;
    }
    ShowWindow(window,show); UpdateWindow(window);
    MSG msg{}; while(GetMessageW(&msg,nullptr,0,0)>0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    CloseHandle(g_single_instance); return static_cast<int>(msg.wParam);
}
