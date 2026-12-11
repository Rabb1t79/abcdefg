#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <tlhelp32.h>
#include <bcrypt.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <iomanip>
#include <sstream>
#include <string>
#include <vector>

#pragma comment(lib, "bcrypt.lib")

namespace {
constexpr wchar_t kExe[] = L"tetris.exe";
constexpr char kSha256[] = "9951c928f15f71839ce97ccdfa29cf040eb6699c8ca54f82c7b31b0561784c42";
constexpr uint32_t kImageBase = 0x00400000, kImageSize = 0x0019D000;
constexpr uint32_t kObjectVtable = 0x00533338, kInitVtable = 0x00533314, kSubVtable = 0x00533308;
constexpr uint32_t kUpdate = 0x00431AA0, kInit = 0x004343B0, kAiVtable = 0x00535C7C;
constexpr uint32_t kContextOff = 0x54, kAiOff = 0x70, kGateOff = 0x80;
constexpr uint32_t kAiContextOff = 0x114, kAiWidthOff = 0xDC, kAiHeightOff = 0xE0;
constexpr int ID_AUTH=1001, ID_SCAN=1002, ID_LIST=1003, ID_START=1004, ID_STOP=1005, ID_LOG=1006;
constexpr int HOTKEY_ID=88;

struct Candidate { uint32_t object{}, context{}, ai{}, gate{}, phase{}; };
struct ScanStats { uint64_t regions{}, bytes{}, stateVtableHits{}, initVtablePass{}, secondaryVtablePass{}, contextPointerPass{}, aiPointerPass{}, aiVtablePass{}, contextBoundPass{}, dimensionsPass{}, geometryPass{}, gatePass{}, aiVtableHits{}; };
struct Target { DWORD pid{}; uintptr_t base{}; DWORD size{}; };
HWND gMain{}, gAuth{}, gList{}, gStart{}, gStop{}, gLog{};
HANDLE gProcess{};
uintptr_t gBase{};
std::vector<Candidate> gCandidates;
Candidate gActive{};
bool gActiveValid=false;
uint32_t gOriginalGate=0;

void Log(const std::wstring& s) {
    if (!gLog) return;
    int n=GetWindowTextLengthW(gLog);
    SendMessageW(gLog,EM_SETSEL,n,n);
    std::wstring line=s+L"\r\n";
    SendMessageW(gLog,EM_REPLACESEL,FALSE,reinterpret_cast<LPARAM>(line.c_str()));
}
std::wstring Hex(uint32_t x) { std::wstringstream s; s<<L"0x"<<std::uppercase<<std::hex<<std::setw(8)<<std::setfill(L'0')<<x; return s.str(); }
std::wstring ErrorText(DWORD e=GetLastError()) {
    wchar_t* p=nullptr; FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER|FORMAT_MESSAGE_FROM_SYSTEM|FORMAT_MESSAGE_IGNORE_INSERTS,nullptr,e,0,reinterpret_cast<LPWSTR>(&p),0,nullptr);
    std::wstring s=p?p:L"未知错误"; if(p) LocalFree(p); while(!s.empty()&&(s.back()==L'\r'||s.back()==L'\n'||s.back()==L' '))s.pop_back(); return s;
}

bool HashFile(const std::wstring& path,std::string& out) {
    HANDLE f=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL|FILE_FLAG_SEQUENTIAL_SCAN,nullptr);
    if(f==INVALID_HANDLE_VALUE) return false;
    BCRYPT_ALG_HANDLE alg{}; BCRYPT_HASH_HANDLE hash{}; DWORD objLen=0,got=0; NTSTATUS st=BCryptOpenAlgorithmProvider(&alg,BCRYPT_SHA256_ALGORITHM,nullptr,0);
    if(st>=0) st=BCryptGetProperty(alg,BCRYPT_OBJECT_LENGTH,reinterpret_cast<PUCHAR>(&objLen),sizeof(objLen),&got,0);
    std::vector<UCHAR> obj;
    if(st>=0){obj.resize(objLen);st=BCryptCreateHash(alg,&hash,obj.data(),objLen,nullptr,0,0);}
    std::array<UCHAR,32> digest{};
    if(st>=0){std::array<UCHAR,65536> buf{};for(;;){DWORD n=0;if(!ReadFile(f,buf.data(),static_cast<DWORD>(buf.size()),&n,nullptr)){st=static_cast<NTSTATUS>(0xC0000001L);break;}if(!n)break;st=BCryptHashData(hash,buf.data(),n,0);if(st<0)break;}if(st>=0)st=BCryptFinishHash(hash,digest.data(),static_cast<ULONG>(digest.size()),0);}
    if(hash)BCryptDestroyHash(hash);if(alg)BCryptCloseAlgorithmProvider(alg,0);CloseHandle(f);if(st<0)return false;
    static constexpr char h[]="0123456789abcdef";out.clear();for(UCHAR b:digest){out.push_back(h[b>>4]);out.push_back(h[b&15]);}return true;
}
bool ReadMem(HANDLE p,uint32_t a,void* b,SIZE_T n){SIZE_T r=0;return ReadProcessMemory(p,reinterpret_cast<LPCVOID>(static_cast<uintptr_t>(a)),b,n,&r)&&r==n;}
bool Read32(HANDLE p,uint32_t a,uint32_t& v){return ReadMem(p,a,&v,4);}
bool Write32(HANDLE p,uint32_t a,uint32_t v){SIZE_T n=0;if(!WriteProcessMemory(p,reinterpret_cast<LPVOID>(static_cast<uintptr_t>(a)),&v,4,&n)||n!=4)return false;uint32_t q=0;return Read32(p,a,q)&&q==v;}
bool Ptr(uint32_t p){return p>=0x10000&&p<0x7FFE0000&&(p&3)==0;}

bool FindTarget(Target& out,std::wstring& err){
    HANDLE snap=CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0);if(snap==INVALID_HANDLE_VALUE){err=L"枚举进程失败："+ErrorText();return false;}
    std::vector<Target> found; PROCESSENTRY32W pe{};pe.dwSize=sizeof(pe);
    if(Process32FirstW(snap,&pe)) do {
        if(_wcsicmp(pe.szExeFile,kExe))continue;
        HANDLE q=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pe.th32ProcessID);if(!q)continue;
        std::array<wchar_t,32768> path{};DWORD len=static_cast<DWORD>(path.size());BOOL ok=QueryFullProcessImageNameW(q,0,path.data(),&len);CloseHandle(q);if(!ok)continue;
        std::string h;if(!HashFile(path.data(),h)||_stricmp(h.c_str(),kSha256))continue;
        HANDLE ms=CreateToolhelp32Snapshot(TH32CS_SNAPMODULE|TH32CS_SNAPMODULE32,pe.th32ProcessID);if(ms==INVALID_HANDLE_VALUE)continue;
        MODULEENTRY32W me{};me.dwSize=sizeof(me);if(Module32FirstW(ms,&me))do{if(!_wcsicmp(me.szModule,kExe)){found.push_back({pe.th32ProcessID,reinterpret_cast<uintptr_t>(me.modBaseAddr),me.modBaseSize});break;}}while(Module32NextW(ms,&me));CloseHandle(ms);
    }while(Process32NextW(snap,&pe));
    CloseHandle(snap);
    if(found.empty()){err=L"没有找到 SHA-256 匹配的 TO-P_CHS_05 tetris.exe。";return false;}
    if(found.size()!=1){err=L"发现多个匹配实例。请关闭多余的 tetris.exe，只保留一个本地 Marathon。";return false;}
    out=found.front();if(out.size!=kImageSize){err=L"PE 映像大小不匹配，拒绝写入。";return false;}return true;
}

bool VerifyImage(HANDLE p,uintptr_t base,std::wstring& err){
    constexpr std::array<uint8_t,16> sig={0x53,0x8B,0x5C,0x24,0x08,0x56,0x8B,0xF1,0x8B,0x46,0x20,0x83,0x78,0x28,0x00,0x0F};
    std::array<uint8_t,16> got{};
    uint32_t update=static_cast<uint32_t>(base+(kUpdate-kImageBase));
    uint32_t init=static_cast<uint32_t>(base+(kInit-kImageBase));
    uint32_t u=0;
    if(!ReadMem(p,update,got.data(),got.size())||got!=sig){
        err=L"Marathon 更新函数 0x431AA0 机器码不匹配，拒绝接管。";return false;
    }
    if(!Read32(p,static_cast<uint32_t>(base+(kSubVtable-kImageBase)+4),u)||u!=update){
        err=L"Marathon 更新虚表 0x533308+4 不匹配，拒绝接管。";return false;
    }
    if(!Read32(p,static_cast<uint32_t>(base+(kInitVtable-kImageBase)+0x0C),u)||u!=init){
        err=L"Marathon 初始化虚表 0x533314+0x0C 不匹配，拒绝接管。";return false;
    }
    return true;
}
bool Validate(HANDLE p,uintptr_t base,uint32_t obj,Candidate& c,ScanStats& stats){
    auto addr=[&](uint32_t va){return static_cast<uint32_t>(base+(va-kImageBase));};
    uint32_t vt=0,iv=0,sv=0,ctx=0,ai=0,gate=0,av=0,ac=0,w=0,h=0,geo=0,gw=0,gh=0,phase=0;
    if(!Read32(p,obj,vt)||vt!=addr(kObjectVtable))return false;
    ++stats.stateVtableHits;
    if(!Read32(p,obj+0x04,iv)||iv!=addr(kInitVtable))return false;
    ++stats.initVtablePass;
    if(!Read32(p,obj+0x34,sv)||sv!=addr(kSubVtable))return false;
    ++stats.secondaryVtablePass;
    if(!Read32(p,obj+kContextOff,ctx)||!Ptr(ctx))return false;
    ++stats.contextPointerPass;
    if(!Read32(p,obj+kAiOff,ai)||!Ptr(ai))return false;
    ++stats.aiPointerPass;
    if(!Read32(p,ai,av)||av!=addr(kAiVtable))return false;
    ++stats.aiVtablePass;
    if(!Read32(p,ai+kAiContextOff,ac)||ac!=ctx)return false;
    ++stats.contextBoundPass;
    if(!Read32(p,ai+kAiWidthOff,w)||w!=10||!Read32(p,ai+kAiHeightOff,h)||h!=20)return false;
    ++stats.dimensionsPass;
    if(!Read32(p,ctx+4,geo)||!Ptr(geo))return false;
    if(!Read32(p,geo+8,gw)||gw!=10||!Read32(p,geo+0xC,gh)||gh!=20)return false;
    ++stats.geometryPass;
    if(!Read32(p,obj+kGateOff,gate)||gate>1)return false;
    ++stats.gatePass;
    Read32(p,ai+0xE4,phase);
    c={obj,ctx,ai,gate,phase};
    return true;
}

bool ReadableProcessRegion(const MEMORY_BASIC_INFORMATION& m){
    if(m.State!=MEM_COMMIT||(m.Protect&PAGE_GUARD)||(m.Protect&PAGE_NOACCESS))return false;
    if(m.Type!=MEM_PRIVATE&&m.Type!=MEM_MAPPED)return false;
    DWORD p=m.Protect&0xFF;
    return p==PAGE_READONLY||p==PAGE_READWRITE||p==PAGE_WRITECOPY||
           p==PAGE_EXECUTE_READ||p==PAGE_EXECUTE_READWRITE||p==PAGE_EXECUTE_WRITECOPY;
}

bool Scan(HANDLE p,uintptr_t base,std::vector<Candidate>& out,ScanStats& stats,std::wstring& err){
    out.clear();
    SYSTEM_INFO si{};GetSystemInfo(&si);
    uintptr_t cur=reinterpret_cast<uintptr_t>(si.lpMinimumApplicationAddress);
    uintptr_t end=reinterpret_cast<uintptr_t>(si.lpMaximumApplicationAddress);
    constexpr SIZE_T chunk=1<<20;
    std::vector<uint8_t> buf(chunk);
    const uint32_t stateVtable=static_cast<uint32_t>(base+(kObjectVtable-kImageBase));
    const uint32_t aiVtable=static_cast<uint32_t>(base+(kAiVtable-kImageBase));
    while(cur<end){
        MEMORY_BASIC_INFORMATION m{};
        if(!VirtualQueryEx(p,reinterpret_cast<LPCVOID>(cur),&m,sizeof(m)))break;
        uintptr_t rb=reinterpret_cast<uintptr_t>(m.BaseAddress),re=rb+m.RegionSize;
        if(re<=cur)break;
        if(ReadableProcessRegion(m)){
            ++stats.regions;
            uintptr_t b=rb;
            while(b<re){
                SIZE_T ask=static_cast<SIZE_T>(std::min<uintptr_t>(chunk,re-b)),n=0;
                if(ReadProcessMemory(p,reinterpret_cast<LPCVOID>(b),buf.data(),ask,&n)&&n>=4){
                    stats.bytes+=n;
                    for(SIZE_T i=0;i+4<=n;i+=4){
                        uint32_t x=0;std::memcpy(&x,buf.data()+i,4);
                        if(x==aiVtable)++stats.aiVtableHits;
                        if(x!=stateVtable)continue;
                        uintptr_t a=b+i;
                        if(a>0x7FF00000u)continue;
                        Candidate c{};
                        if(Validate(p,base,static_cast<uint32_t>(a),c,stats)&&
                           std::none_of(out.begin(),out.end(),[&](const Candidate& z){return z.object==c.object;}))
                            out.push_back(c);
                    }
                }
                b+=ask;
            }
        }
        cur=re;
    }
    if(out.empty()){
        std::wstringstream s;
        s<<L"没有发现已加载并绑定的官方 Marathon CTetrisLuaAI 对象。只读扫描统计：区域 "<<stats.regions
         <<L"，读取 "<<(stats.bytes/1024)<<L" KiB，Marathon 主虚表命中 "<<stats.stateVtableHits
         <<L"，初始化虚表验证 "<<stats.initVtablePass
         <<L"，更新虚表验证 "<<stats.secondaryVtablePass
         <<L"，上下文指针 "<<stats.contextPointerPass
         <<L"，AI 指针 "<<stats.aiPointerPass
         <<L"，AI 虚表验证 "<<stats.aiVtablePass
         <<L"，上下文绑定 "<<stats.contextBoundPass
         <<L"，10×20 维度 "<<stats.dimensionsPass
         <<L"，几何验证 "<<stats.geometryPass
         <<L"，门控验证 "<<stats.gatePass
         <<L"，独立 AI 虚表命中 "<<stats.aiVtableHits<<L"。";
        err=s.str();return false;
    }
    return true;
}
bool Revalidate(const Candidate& c){
    Candidate q{};ScanStats stats{};
    return gProcess&&Validate(gProcess,gBase,c.object,q,stats)&&q.context==c.context&&q.ai==c.ai;
}
void Buttons(){if(gStart)EnableWindow(gStart,!gActiveValid&&!gCandidates.empty());if(gStop)EnableWindow(gStop,gActiveValid);}
void Stop(const wchar_t* why){
    if(!gActiveValid||!gProcess)return;
    if(WaitForSingleObject(gProcess,0)==WAIT_OBJECT_0){Log(L"TOP 已退出，进程状态由系统回收。停止完成。");gActiveValid=false;Buttons();return;}
    if(!Revalidate(gActive)){Log(L"原 Marathon/AI 对象已失效；未向失效地址写入。已解除本工具连接。");gActiveValid=false;Buttons();return;}
    uint32_t now=0,addr=gActive.object+kGateOff;if(!Read32(gProcess,addr,now)){Log(L"读取门控失败："+ErrorText());return;}
    if(now==1&&!Write32(gProcess,addr,gOriginalGate)){Log(L"恢复原门控值失败，请保持 TOP 和工具运行后重试："+ErrorText());return;}
    if(now!=1&&now!=gOriginalGate){Log(L"门控值已被其他逻辑修改，拒绝覆盖。请重新扫描。");return;}
    Log(std::wstring(L"官方 AI 调度已关闭，原值恢复为 ")+std::to_wstring(gOriginalGate)+L"。原因："+why);gActiveValid=false;Buttons();
}
void ScanClicked(){
    if(gActiveValid){Log(L"请先停止接管再扫描。");return;}
    if(gProcess){CloseHandle(gProcess);gProcess=nullptr;}
    gCandidates.clear();SendMessageW(gList,LB_RESETCONTENT,0,0);Buttons();
    Target t{};std::wstring e;
    Log(L"查找并核验 TOP 客户端……");
    if(!FindTarget(t,e)){Log(e);return;}
    HANDLE p=OpenProcess(PROCESS_QUERY_INFORMATION|PROCESS_VM_READ|PROCESS_VM_WRITE|PROCESS_VM_OPERATION|SYNCHRONIZE,FALSE,t.pid);
    if(!p){Log(L"打开进程失败："+ErrorText());return;}
    if(!VerifyImage(p,t.base,e)){CloseHandle(p);Log(e);return;}
    Log(L"客户端指纹匹配。正在只读扫描 CGameStateMarathon / CTetrisLuaAI……");
    ScanStats stats{};
    std::vector<Candidate> found;
    if(!Scan(p,t.base,found,stats,e)){
        CloseHandle(p);Log(e);return;
    }
    gProcess=p;gBase=t.base;gCandidates=std::move(found);
    for(size_t i=0;i<gCandidates.size();++i){
        auto& c=gCandidates[i];std::wstringstream s;
        s<<L"Marathon #"<<(i+1)<<L" | "<<Hex(c.object)<<L" | AI "<<Hex(c.ai)
         <<L" | gate +0x80="<<c.gate<<L" | AI 阶段 "<<c.phase;
        LRESULT n=SendMessageW(gList,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(s.str().c_str()));
        SendMessageW(gList,LB_SETITEMDATA,n,static_cast<LPARAM>(i));
    }
    if(gCandidates.size()==1)SendMessageW(gList,LB_SETCURSEL,0,0);
    std::wstringstream d;
    d<<L"扫描找到 "<<gCandidates.size()<<L" 个完整匹配对象；读取 "<<(stats.bytes/1024)
     <<L" KiB，独立 CTetrisLuaAI 虚表命中 "<<stats.aiVtableHits<<L"。";
    Log(d.str());Buttons();
}
void StartClicked(){
    if(gActiveValid)return;
    if(SendMessageW(gAuth,BM_GETCHECK,0,0)!=BST_CHECKED){
        MessageBoxW(gMain,L"请确认已获许可且只在本地/私人训练 Marathon 中使用。",L"使用范围确认",MB_OK|MB_ICONWARNING);return;
    }
    if(!gProcess||gCandidates.empty()){Log(L"先扫描客户端和 AI 对象。");return;}
    LRESULT sel=SendMessageW(gList,LB_GETCURSEL,0,0);
    if(sel==LB_ERR){Log(L"请选择候选对象。");return;}
    size_t idx=static_cast<size_t>(SendMessageW(gList,LB_GETITEMDATA,static_cast<WPARAM>(sel),0));
    if(idx>=gCandidates.size())return;
    Candidate c=gCandidates[idx];
    if(!Revalidate(c)){Log(L"候选对象已变化，请重新扫描。");return;}
    uint32_t old=0;
    if(!Read32(gProcess,c.object+kGateOff,old)||old!=0){
        Log(L"Marathon gate +0x80 不是预期的 0；为避免覆盖其他状态，拒绝启用。");return;
    }
    if(MessageBoxW(gMain,L"将把 CGameStateMarathon 对象 +0x80 的 AI 调度门控从 0 改为 1。TOP 随后会在自己的逐帧更新 0x431AA0 中调用已绑定的官方 CTetrisLuaAI。\\n\\n只在本地/私人训练模式继续；不要用于公共联网对战。\\n\\n是否启用？",L"启用 TOP 官方 AI",MB_YESNO|MB_ICONWARNING|MB_DEFBUTTON2)!=IDYES)return;
    if(!Write32(gProcess,c.object+kGateOff,1)){Log(L"写入或回读验证失败："+ErrorText());return;}
    gActive=c;gOriginalGate=old;gActiveValid=true;
    Log(L"官方 AI 调度门控 +0x80 已开启。紧急停止：Ctrl+F12；退出训练局前请先停止。");Buttons();
}
void CreateUi(HWND w){HFONT f=static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));auto font=[&](HWND h){SendMessageW(h,WM_SETFONT,reinterpret_cast<WPARAM>(f),TRUE);};
    CreateWindowW(L"STATIC",L"TOP 官方 AI 接管器 · 仅限已核验的 CHS_05 客户端 / 单人 Marathon",WS_CHILD|WS_VISIBLE,16,12,720,24,w,nullptr,nullptr,nullptr);
    gAuth=CreateWindowW(L"BUTTON",L"我已获得社区许可，且只在本地/私人训练 Marathon 使用",WS_CHILD|WS_VISIBLE|BS_AUTOCHECKBOX,18,42,700,24,w,reinterpret_cast<HMENU>(ID_AUTH),nullptr,nullptr);
    CreateWindowW(L"BUTTON",L"扫描 TOP 并识别官方 AI",WS_CHILD|WS_VISIBLE|BS_PUSHBUTTON,18,76,240,32,w,reinterpret_cast<HMENU>(ID_SCAN),nullptr,nullptr);gList=CreateWindowW(L"LISTBOX",L"",WS_CHILD|WS_VISIBLE|WS_BORDER|LBS_NOTIFY|WS_VSCROLL,18,118,700,118,w,reinterpret_cast<HMENU>(ID_LIST),nullptr,nullptr);
    gStart=CreateWindowW(L"BUTTON",L"启用官方 AI",WS_CHILD|WS_VISIBLE|BS_PUSHBUTTON,18,248,150,34,w,reinterpret_cast<HMENU>(ID_START),nullptr,nullptr);gStop=CreateWindowW(L"BUTTON",L"停止并恢复原值",WS_CHILD|WS_VISIBLE|BS_PUSHBUTTON,182,248,180,34,w,reinterpret_cast<HMENU>(ID_STOP),nullptr,nullptr);
    gLog=CreateWindowExW(WS_EX_CLIENTEDGE,L"EDIT",L"就绪。启动 TOP 并进入本地单人 Marathon。\\r\\n",WS_CHILD|WS_VISIBLE|ES_MULTILINE|ES_AUTOVSCROLL|ES_READONLY|WS_VSCROLL,18,294,700,220,w,reinterpret_cast<HMENU>(ID_LOG),nullptr,nullptr);
    font(gAuth);font(gStart);font(gStop);font(gList);font(gLog);EnableWindow(gStart,FALSE);EnableWindow(gStop,FALSE);
}
LRESULT CALLBACK WndProc(HWND w,UINT m,WPARAM a,LPARAM b){switch(m){case WM_CREATE:CreateUi(w);RegisterHotKey(w,HOTKEY_ID,MOD_CONTROL|MOD_NOREPEAT,VK_F12);return 0;
case WM_COMMAND:switch(LOWORD(a)){case ID_SCAN:ScanClicked();return 0;case ID_START:StartClicked();return 0;case ID_STOP:Stop(L"用户停止");return 0;}break;
case WM_HOTKEY:if(a==HOTKEY_ID)Stop(L"Ctrl+F12 紧急停止");return 0;
case WM_CLOSE:if(gActiveValid)Stop(L"关闭工具窗口");if(gActiveValid){MessageBoxW(w,L"尚未恢复原门控值。请不要关闭 TOP，重试停止。",L"停止未完成",MB_OK|MB_ICONERROR);return 0;}DestroyWindow(w);return 0;
case WM_DESTROY:UnregisterHotKey(w,HOTKEY_ID);if(gProcess)CloseHandle(gProcess);PostQuitMessage(0);return 0;}return DefWindowProcW(w,m,a,b);}
}
int WINAPI wWinMain(HINSTANCE h,HINSTANCE,PWSTR,int show){WNDCLASSEXW c{};c.cbSize=sizeof(c);c.lpfnWndProc=WndProc;c.hInstance=h;c.hCursor=LoadCursorW(nullptr,IDC_ARROW);c.hIcon=LoadIconW(nullptr,IDI_APPLICATION);c.hbrBackground=reinterpret_cast<HBRUSH>(COLOR_WINDOW+1);c.lpszClassName=L"TOPOfficialAITakeover";if(!RegisterClassExW(&c))return 1;gMain=CreateWindowExW(0,c.lpszClassName,L"TOP Official AI Takeover · x86",WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX,CW_USEDEFAULT,CW_USEDEFAULT,760,570,nullptr,nullptr,h,nullptr);if(!gMain)return 2;ShowWindow(gMain,show);UpdateWindow(gMain);MSG msg{};while(GetMessageW(&msg,nullptr,0,0)>0){TranslateMessage(&msg);DispatchMessageW(&msg);}return static_cast<int>(msg.wParam);}