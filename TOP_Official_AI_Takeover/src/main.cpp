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
#include <ctime>
#include <sstream>
#include <string>
#include <utility>
#include <unordered_map>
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

struct ModeProfile {
    const wchar_t* name;
    uint32_t primaryVtable, initVtable, updateVtable, extra38Vtable, extra3CVtable;
    uint32_t initFunction, updateFunction;
    bool multiplayer;
};

// These four independent CGameState layouts were found in the user's local PE RTTI report.
// Only Marathon has a fully verified CTetrisLuaAI binding and scheduler gate.
constexpr std::array<ModeProfile,4> kModes={{
    {L"Premium", 0x00532D68,0x00532D44,0x00532D38,0x00532D2C,0x00532D1C,0x0042E5C0,0x0042D090,false},
    {L"Marathon",0x00533338,0x00533314,0x00533308,0x005332FC,0x005332EC,0x004343B0,0x00431AA0,false},
    {L"VSMode",  0x0053378C,0x00533768,0x0053375C,0x00533750,0x00533740,0x00438260,0x00436B60,false},
    {L"Multi",   0x0053562C,0x00535608,0x005355FC,0x005355F0,0x005355E0,0x00454F10,0x00455710,true}
}};
constexpr uint32_t kMarathonMode = 1;
constexpr int ID_AUTH=1001, ID_SCAN=1002, ID_LIST=1003, ID_START=1004, ID_STOP=1005, ID_LOG=1006, ID_DUMP=1007;
constexpr int HOTKEY_ID=88;

struct Candidate {
    uint32_t object{}, context{}, ai{}, geometry{}, gate{}, phase{};
    uint32_t modeIndex{kMarathonMode};
    bool aiReady{};
    // First failing read/compare in the strict Marathon AI binding validation.
    uint32_t validationStage{}, validationActual{}, validationExpected{}, validationExpectedAlt{}, aiHeight{};
    bool validationReadOk{};
};
struct ScanStats {
    uint64_t regions{}, bytes{}, stateVtableHits{}, initVtablePass{}, secondaryVtablePass{},
        contextPointerPass{}, aiPointerPass{}, aiVtablePass{}, contextBoundPass{},
        dimensionsPass{}, geometryPass{}, gatePass{}, aiVtableHits{};
    std::array<uint64_t,4> modeSkeletonPass{};
};
struct Target { DWORD pid{}; uintptr_t base{}; DWORD size{}; };
HWND gMain{}, gAuth{}, gList{}, gStart{}, gStop{}, gLog{}, gDump{};
HANDLE gProcess{};
uintptr_t gBase{};
DWORD gPid{};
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
    if(found.size()!=1){err=L"发现多个匹配客户端实例。请关闭多余的 tetris.exe，只保留一个测试端进程。";return false;}
    out=found.front();if(out.size!=kImageSize){err=L"PE 映像大小不匹配，拒绝写入。";return false;}return true;
}

bool VerifyImage(HANDLE p,uintptr_t base,std::wstring& err){
    constexpr std::array<uint8_t,16> marathonSig={0x53,0x8B,0x5C,0x24,0x08,0x56,0x8B,0xF1,0x8B,0x46,0x20,0x83,0x78,0x28,0x00,0x0F};
    std::array<uint8_t,16> got{};
    uint32_t update=static_cast<uint32_t>(base+(kUpdate-kImageBase));
    if(!ReadMem(p,update,got.data(),got.size())||got!=marathonSig){
        err=L"Marathon 更新函数 0x431AA0 机器码不匹配，拒绝接管。";return false;
    }
    for (const auto& mode : kModes) {
        uint32_t value=0;
        const uint32_t expectedUpdate=static_cast<uint32_t>(base+(mode.updateFunction-kImageBase));
        const uint32_t expectedInit=static_cast<uint32_t>(base+(mode.initFunction-kImageBase));
        const uint32_t updateSlot=static_cast<uint32_t>(base+(mode.updateVtable-kImageBase)+4);
        const uint32_t initSlot=static_cast<uint32_t>(base+(mode.initVtable-kImageBase)+0x0C);
        if(!Read32(p,updateSlot,value)||value!=expectedUpdate){
            err=std::wstring(mode.name)+L" 更新虚表入口不匹配，拒绝扫描。";return false;
        }
        if(!Read32(p,initSlot,value)||value!=expectedInit){
            err=std::wstring(mode.name)+L" 初始化虚表入口不匹配，拒绝扫描。";return false;
        }
    }
    return true;
}
bool Validate(HANDLE p,uintptr_t base,uint32_t obj,Candidate& c,ScanStats& stats){
    auto addr=[&](uint32_t va){return static_cast<uint32_t>(base+(va-kImageBase));};
    c=Candidate{};
    c.object=obj;
    c.modeIndex=kMarathonMode;
    auto check=[&](uint32_t address,uint32_t expected,uint32_t stage,uint32_t& value)->bool{
        c.validationStage=stage;
        c.validationExpected=expected;
        c.validationExpectedAlt=0;
        c.validationReadOk=Read32(p,address,value);
        c.validationActual=value;
        return c.validationReadOk && value==expected;
    };
    uint32_t vt=0,iv=0,sv=0,ctx=0,ai=0,gate=0,av=0,ac=0,w=0,h=0,geo=0,gw=0,gh=0,phase=0;
    if(!check(obj,addr(kObjectVtable),1,vt))return false;
    ++stats.stateVtableHits;
    if(!check(obj+0x04,addr(kInitVtable),2,iv))return false;
    ++stats.initVtablePass;
    if(!check(obj+0x34,addr(kSubVtable),3,sv))return false;
    ++stats.secondaryVtablePass;

    c.validationStage=4; c.validationExpected=0x10000;
    c.validationReadOk=Read32(p,obj+kContextOff,ctx); c.validationActual=ctx;
    if(!c.validationReadOk||!Ptr(ctx))return false;
    c.context=ctx; ++stats.contextPointerPass;

    c.validationStage=5; c.validationExpected=0x10000;
    c.validationReadOk=Read32(p,obj+kAiOff,ai); c.validationActual=ai;
    if(!c.validationReadOk||!Ptr(ai))return false;
    c.ai=ai; ++stats.aiPointerPass;

    if(!check(ai,addr(kAiVtable),6,av))return false;
    ++stats.aiVtablePass;
    if(!check(ai+kAiContextOff,ctx,7,ac))return false;
    ++stats.contextBoundPass;
    if(!check(ai+kAiWidthOff,10,8,w))return false;
    // AI and Context Geometry represent the same internal board dimensions.
    // Accept only the paired 10x20 or 10x40 layouts; reject mismatched dimensions.
    c.validationStage=9; c.validationExpected=20; c.validationExpectedAlt=40;
    c.validationReadOk=Read32(p,ai+kAiHeightOff,h); c.validationActual=h;
    if(!c.validationReadOk || (h!=20 && h!=40))return false;
    c.aiHeight=h;
    ++stats.dimensionsPass;

    c.validationStage=10; c.validationExpected=0x10000; c.validationExpectedAlt=0;
    c.validationReadOk=Read32(p,ctx+4,geo); c.validationActual=geo;
    if(!c.validationReadOk||!Ptr(geo))return false;
    c.geometry=geo;
    if(!check(geo+8,10,11,gw))return false;
    if(!check(geo+0xC,h,12,gh))return false;
    ++stats.geometryPass;

    c.validationStage=13; c.validationExpected=1; c.validationExpectedAlt=0;
    c.validationReadOk=Read32(p,obj+kGateOff,gate); c.validationActual=gate;
    if(!c.validationReadOk||gate>1)return false;
    ++stats.gatePass;
    c.context=ctx; c.ai=ai; c.gate=gate; c.phase=0;
    Read32(p,ai+0xE4,phase); c.phase=phase;
    c.aiReady=true;
    c.validationStage=14; c.validationReadOk=true;
    return true;
}
const wchar_t* ValidationStageName(uint32_t stage){
    switch(stage){
    case 1:return L"状态主虚表";
    case 2:return L"初始化子虚表";
    case 3:return L"更新子虚表";
    case 4:return L"状态 Context 指针 +0x54";
    case 5:return L"Lua AI 指针 +0x70";
    case 6:return L"CTetrisLuaAI 虚表";
    case 7:return L"AI Context 绑定 +0x114";
    case 8:return L"AI 宽度 +0xDC";
    case 9:return L"AI 内部高度字段 +0xE0";
    case 10:return L"Context Geometry 指针";
    case 11:return L"Geometry 宽度 +0x08";
    case 12:return L"Geometry 高度与 AI 内部高度一致 +0x0C";
    case 13:return L"Marathon 调度门控 +0x80";
    case 14:return L"完整通过";
    default:return L"未知阶段";
    }
}
std::wstring ValidationDetail(const Candidate& c){
    std::wstringstream s;
    s<<L"阶段 "<<c.validationStage<<L"（"<<ValidationStageName(c.validationStage)<<L"）"
     <<L"；读取 "<<(c.validationReadOk?L"成功":L"失败")
     <<L"；实际值 "<<Hex(c.validationActual)
     <<L"；期望值 "<<Hex(c.validationExpected);
    if(c.validationExpectedAlt) s<<L" 或 "<<Hex(c.validationExpectedAlt);
    if(c.aiHeight) s<<L"；AI 内部高度字段="<<c.aiHeight;
    s<<L"；state="<<Hex(c.object)
     <<L" context="<<Hex(c.context)
     <<L" AI="<<Hex(c.ai);
    return s.str();
}

bool ValidateModeSkeleton(HANDLE p,uintptr_t base,uint32_t obj,const ModeProfile& mode) {
    auto addr=[&](uint32_t va){return static_cast<uint32_t>(base+(va-kImageBase));};
    uint32_t primary=0,init=0,update=0,extra38=0,extra3C=0;
    return Read32(p,obj,primary)&&primary==addr(mode.primaryVtable)&&
           Read32(p,obj+0x04,init)&&init==addr(mode.initVtable)&&
           Read32(p,obj+0x34,update)&&update==addr(mode.updateVtable)&&
           Read32(p,obj+0x38,extra38)&&extra38==addr(mode.extra38Vtable)&&
           Read32(p,obj+0x3C,extra3C)&&extra3C==addr(mode.extra3CVtable);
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
    const uint32_t aiVtable=static_cast<uint32_t>(base+(kAiVtable-kImageBase));
    std::array<uint32_t,kModes.size()> modeVtables{};
    for(size_t m=0;m<kModes.size();++m)
        modeVtables[m]=static_cast<uint32_t>(base+(kModes[m].primaryVtable-kImageBase));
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
                        for(size_t modeIndex=0;modeIndex<kModes.size();++modeIndex){
                            if(x!=modeVtables[modeIndex])continue;
                            uintptr_t a=b+i;
                            if(a>0x7FF00000u)continue;
                            const uint32_t object=static_cast<uint32_t>(a);
                            if(!ValidateModeSkeleton(p,base,object,kModes[modeIndex]))continue;
                            ++stats.modeSkeletonPass[modeIndex];
                            Candidate c{};
                            c.object=object;
                            c.modeIndex=static_cast<uint32_t>(modeIndex);
                            c.aiReady=false;
                            if(modeIndex==kMarathonMode){
                                Candidate checked{};
                                if(Validate(p,base,object,checked,stats))c=checked;
                                else {
                                    c.validationStage=checked.validationStage;
                                    c.validationActual=checked.validationActual;
                                    c.validationExpected=checked.validationExpected;
                                    c.validationExpectedAlt=checked.validationExpectedAlt;
                                    c.aiHeight=checked.aiHeight;
                                    c.validationReadOk=checked.validationReadOk;
                                    c.context=checked.context;
                                    c.ai=checked.ai;
                                    c.geometry=checked.geometry;
                                    c.gate=checked.gate;
                                }
                            }
                            if(std::none_of(out.begin(),out.end(),[&](const Candidate& z){
                                return z.object==c.object && z.modeIndex==c.modeIndex;
                            })) out.push_back(c);
                        }
                    }
                }
                b+=ask;
            }
        }
        cur=re;
    }
    if(out.empty()){
        std::wstringstream s;
        s<<L"没有发现四种已知 CGameState 对象的完整虚表布局。只读扫描统计：区域 "<<stats.regions
         <<L"，读取 "<<(stats.bytes/1024)<<L" KiB，AI 虚表命中 "<<stats.aiVtableHits<<L"。";
        for(size_t i=0;i<kModes.size();++i)
            s<<L" "<<kModes[i].name<<L" 骨架匹配 "<<stats.modeSkeletonPass[i]<<L"。";
        err=s.str();return false;
    }
    return true;
}

std::wstring FieldLabel(uint32_t kind,uint32_t off){
    if(kind==0){
        if(off==0x54)return L" [Marathon Context 指针]";
        if(off==0x70)return L" [CTetrisLuaAI 指针]";
        if(off==0x80)return L" [AI 调度 gate]";
    }else if(kind==1){
        if(off==0x114)return L" [绑定 Context]";
        if(off==0xDC)return L" [AI 宽度]";
        if(off==0xE0)return L" [AI 内部高度]";
        if(off==0xE4)return L" [AI 状态/阶段候选字段]";
    }else if(kind==2){
        if(off==0x04)return L" [Geometry 指针]";
    }else if(kind==3){
        if(off==0x08)return L" [Geometry 宽度]";
        if(off==0x0C)return L" [Geometry 高度]";
    }
    return L"";
}
bool WriteUtf8Line(HANDLE file,const std::wstring& line){
    std::wstring text=line+L"\r\n";
    int need=WideCharToMultiByte(CP_UTF8,0,text.data(),static_cast<int>(text.size()),nullptr,0,nullptr,nullptr);
    if(need<=0)return false;
    std::vector<char> bytes(static_cast<size_t>(need));
    if(WideCharToMultiByte(CP_UTF8,0,text.data(),static_cast<int>(text.size()),bytes.data(),need,nullptr,nullptr)!=need)return false;
    DWORD written=0;
    return WriteFile(file,bytes.data(),static_cast<DWORD>(bytes.size()),&written,nullptr)&&written==bytes.size();
}
void DumpWindow(HANDLE file,HANDLE process,const wchar_t* name,uint32_t address,uint32_t size,uint32_t kind){
    if(!WriteUtf8Line(file,L"")||!WriteUtf8Line(file,std::wstring(L"========== ")+name+L" @ "+Hex(address)+L" size="+Hex(size)+L" =========="))return;
    if(!address){WriteUtf8Line(file,L"对象地址为空，跳过。");return;}
    MEMORY_BASIC_INFORMATION mbi{};
    if(VirtualQueryEx(process,reinterpret_cast<LPCVOID>(static_cast<uintptr_t>(address)),&mbi,sizeof(mbi))){
        std::wstringstream region;
        region<<L"MemoryRegion base="<<Hex(static_cast<uint32_t>(reinterpret_cast<uintptr_t>(mbi.BaseAddress)))
              <<L" size="<<Hex(static_cast<uint32_t>(mbi.RegionSize))
              <<L" state="<<Hex(static_cast<uint32_t>(mbi.State))
              <<L" type="<<Hex(static_cast<uint32_t>(mbi.Type))
              <<L" protect="<<Hex(static_cast<uint32_t>(mbi.Protect));
        WriteUtf8Line(file,region.str());
    }
    for(uint32_t off=0;off<size;off+=16){
        std::array<uint8_t,16> row{};
        const SIZE_T count=static_cast<SIZE_T>(std::min<uint32_t>(16,size-off));
        if(!ReadMem(process,address+off,row.data(),count)){
            WriteUtf8Line(file,L" +"+Hex(off)+L"  <ReadProcessMemory failed>");
            continue;
        }
        std::wstringstream line;
        line<<L" +"<<Hex(off)<<L" @"<<Hex(address+off)<<L" bytes";
        for(SIZE_T i=0;i<count;++i)line<<L' '<<std::uppercase<<std::hex<<std::setw(2)<<std::setfill(L'0')<<static_cast<unsigned>(row[i]);
        line<<L" | dword";
        for(SIZE_T i=0;i+4<=count;i+=4){
            uint32_t value=0;std::memcpy(&value,row.data()+i,4);
            line<<L" +"<<Hex(off+static_cast<uint32_t>(i))<<L'='<<Hex(value);
            if(Ptr(value))line<<L"(ptr?)";
            line<<FieldLabel(kind,off+static_cast<uint32_t>(i));
        }
        WriteUtf8Line(file,line.str());
    }
}
struct SnapshotWindow{
    std::wstring name;
    uint32_t address{},size{},kind{};
};
struct ReferencedObject {
    uint32_t offset{}, address{}, vtable{};
};

bool ReadableTargetRegion(HANDLE process,uint32_t address){
    if(!Ptr(address))return false;
    MEMORY_BASIC_INFORMATION mbi{};
    if(!VirtualQueryEx(process,reinterpret_cast<LPCVOID>(static_cast<uintptr_t>(address)),&mbi,sizeof(mbi)))return false;
    if(mbi.State!=MEM_COMMIT||(mbi.Protect&PAGE_GUARD)||(mbi.Protect&PAGE_NOACCESS))return false;
    const DWORD protection=mbi.Protect&0xFF;
    return protection==PAGE_READONLY||protection==PAGE_READWRITE||protection==PAGE_WRITECOPY||
           protection==PAGE_EXECUTE_READ||protection==PAGE_EXECUTE_READWRITE||protection==PAGE_EXECUTE_WRITECOPY;
}
std::vector<ReferencedObject> CollectReferencedObjects(HANDLE process,uint32_t state,uintptr_t moduleBase){
    std::vector<ReferencedObject> found;
    constexpr uint32_t scanSize=0x200;
    const uint32_t imageBegin=static_cast<uint32_t>(moduleBase);
    const uint32_t imageEnd=static_cast<uint32_t>(moduleBase+kImageSize);
    for(uint32_t off=0;off+4<=scanSize;off+=4){
        uint32_t target=0;
        if(!Read32(process,state+off,target)||!ReadableTargetRegion(process,target))continue;
        if(target==state)continue;
        uint32_t first=0;
        if(!Read32(process,target,first))continue;
        // Follow only pointers whose target begins with a vtable inside this exact client image.
        // This avoids dumping arbitrary strings, buffers, network state, or unrelated heap data.
        if(first<imageBegin||first>=imageEnd)continue;
        if(std::none_of(found.begin(),found.end(),[&](const ReferencedObject& x){return x.address==target;}))
            found.push_back({off,target,first});
        if(found.size()>=32)break;
    }
    return found;
}
void DumpChangedWords(HANDLE file,HANDLE process,const std::vector<SnapshotWindow>& windows){
    constexpr unsigned samplesCount=5;
    std::vector<std::vector<std::vector<uint8_t>>> samples(samplesCount);
    for(auto& sample:samples)sample.resize(windows.size());
    WriteUtf8Line(file,L"");
    WriteUtf8Line(file,L"========== 约 1 秒运行时变化采样（间隔 200ms） ==========");
    for(unsigned n=0;n<samplesCount;++n){
        for(size_t i=0;i<windows.size();++i){
            samples[n][i].resize(windows[i].size);
            if(!windows[i].address||!ReadMem(process,windows[i].address,samples[n][i].data(),windows[i].size))
                samples[n][i].clear();
        }
        if(n+1<samplesCount)Sleep(200);
    }
    for(size_t i=0;i<windows.size();++i){
        WriteUtf8Line(file,std::wstring(L"-- ")+windows[i].name+L" --");
        unsigned reported=0;
        if(samples[0][i].empty()){
            WriteUtf8Line(file,L"首帧读取失败；对象可能在采样期间变化或不可读。");
            continue;
        }
        for(uint32_t off=0;off+4<=windows[i].size;off+=4){
            uint32_t first=0;std::memcpy(&first,samples[0][i].data()+off,4);
            bool changed=false;uint32_t last=first;
            for(unsigned n=1;n<samplesCount;++n){
                if(samples[n][i].empty())continue;
                std::memcpy(&last,samples[n][i].data()+off,4);
                if(last!=first)changed=true;
            }
            if(!changed)continue;
            std::wstringstream line;
            line<<L" +"<<Hex(off)<<L" first="<<Hex(first)<<L" last="<<Hex(last)<<L" samples=";
            for(unsigned n=0;n<samplesCount;++n){
                uint32_t value=0;
                if(samples[n][i].empty())line<<L" unreadable";
                else {std::memcpy(&value,samples[n][i].data()+off,4);line<<L' '<<Hex(value);}
            }
            WriteUtf8Line(file,line.str());
            if(++reported>=64){WriteUtf8Line(file,L"变化字段超过 64 项，已截断。");break;}
        }
        if(!reported)WriteUtf8Line(file,L"本次采样窗口内未发现变化的 DWORD。");
    }
}
void DumpReverseReferences(HANDLE file,HANDLE process,const std::vector<std::pair<std::wstring,uint32_t>>& targets){
    WriteUtf8Line(file,L"");
    WriteUtf8Line(file,L"========== 进程内反向指针引用扫描（只读） ==========");
    struct RefInfo{std::wstring name;uint32_t value;uint64_t count{};std::vector<uint32_t> locations;};
    std::vector<RefInfo> refs;
    std::unordered_map<uint32_t,size_t> lookup;
    for(const auto& t:targets)if(t.second){
        auto [it,inserted]=lookup.emplace(t.second,refs.size());
        if(inserted)refs.push_back({t.first,t.second,0,{}});
    }
    SYSTEM_INFO si{};GetSystemInfo(&si);
    uintptr_t cur=reinterpret_cast<uintptr_t>(si.lpMinimumApplicationAddress);
    uintptr_t end=reinterpret_cast<uintptr_t>(si.lpMaximumApplicationAddress);
    constexpr SIZE_T chunk=1<<20;
    std::vector<uint8_t> buffer(chunk);
    uint64_t bytes=0,regions=0;
    while(cur<end&&WaitForSingleObject(process,0)==WAIT_TIMEOUT){
        MEMORY_BASIC_INFORMATION mbi{};
        if(!VirtualQueryEx(process,reinterpret_cast<LPCVOID>(cur),&mbi,sizeof(mbi)))break;
        uintptr_t rb=reinterpret_cast<uintptr_t>(mbi.BaseAddress),re=rb+mbi.RegionSize;
        if(re<=cur)break;
        if(ReadableProcessRegion(mbi)){
            ++regions;
            for(uintptr_t pos=rb;pos<re;){
                SIZE_T ask=static_cast<SIZE_T>(std::min<uintptr_t>(chunk,re-pos)),got=0;
                if(ReadProcessMemory(process,reinterpret_cast<LPCVOID>(pos),buffer.data(),ask,&got)&&got>=4){
                    bytes+=got;
                    for(SIZE_T i=0;i+4<=got;i+=4){
                        uint32_t value=0;std::memcpy(&value,buffer.data()+i,4);
                        const auto match=lookup.find(value);
                        if(match!=lookup.end()){
                            auto& ref=refs[match->second];
                            ++ref.count;
                            if(ref.locations.size()<48)ref.locations.push_back(static_cast<uint32_t>(pos+i));
                        }
                    }
                }
                pos+=ask;
            }
        }
        cur=re;
    }
    std::wstringstream summary;
    summary<<L"扫描区域="<<regions<<L"；读取="<<(bytes/1024)<<L" KiB";
    WriteUtf8Line(file,summary.str());
    for(const auto& ref:refs){
        std::wstringstream line;
        line<<ref.name<<L" target="<<Hex(ref.value)<<L" references="<<ref.count;
        WriteUtf8Line(file,line.str());
        for(uint32_t location:ref.locations){
            std::wstringstream item;
            item<<L"  ref @"<<Hex(location)<<L" -> "<<Hex(ref.value);
            WriteUtf8Line(file,item.str());
        }
    }
}
void DumpClicked(){
    if(!gProcess||gCandidates.empty()){
        Log(L"请先点击扫描并识别游戏状态，再导出运行时快照。");
        return;
    }
    if(WaitForSingleObject(gProcess,0)==WAIT_OBJECT_0){
        Log(L"TOP 客户端已经退出，无法采集内存快照。");
        return;
    }
    wchar_t modulePath[MAX_PATH]{};
    DWORD pathLen=GetModuleFileNameW(nullptr,modulePath,MAX_PATH);
    if(!pathLen||pathLen>=MAX_PATH){Log(L"无法确定接管器所在目录："+ErrorText());return;}
    std::wstring folder(modulePath,pathLen);
    size_t slash=folder.find_last_of(L"\\/");
    if(slash==std::wstring::npos)folder=L".\\";
    else folder.resize(slash+1);
    SYSTEMTIME now{};GetLocalTime(&now);
    std::wstringstream filename;
    filename<<L"TOP_AllModes_Runtime_Structure_"<<now.wYear
            <<std::setw(2)<<std::setfill(L'0')<<now.wMonth
            <<std::setw(2)<<now.wDay<<L"_"
            <<std::setw(2)<<now.wHour
            <<std::setw(2)<<now.wMinute
            <<std::setw(2)<<now.wSecond<<L".txt";
    const std::wstring fullPath=folder+filename.str();
    HANDLE file=CreateFileW(fullPath.c_str(),GENERIC_WRITE,FILE_SHARE_READ,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(file==INVALID_HANDLE_VALUE){Log(L"创建快照文件失败："+ErrorText());return;}
    const auto line=[&](const std::wstring& value){return WriteUtf8Line(file,value);};
    line(L"TOP All-Modes Runtime Structure Snapshot v2");
    line(L"目标：已核验 TO-P_CHS_05 单服专用客户端。只读采样；不包含密钥或外部内存表。");
    line(L"PID="+std::to_wstring(gPid)+L" moduleBase="+Hex(static_cast<uint32_t>(gBase)));
    line(L"识别到状态实例数="+std::to_wstring(gCandidates.size()));
    line(L"范围：Premium / Marathon / VSMode / Multi 的所有已识别状态对象；不会尝试进入或解锁任何服务器模式。");
    line(L"");

    std::vector<SnapshotWindow> sampleWindows;
    std::vector<std::pair<std::wstring,uint32_t>> reverseTargets;
    std::vector<uint32_t> dumpedAddresses;
    for(size_t index=0;index<gCandidates.size();++index){
        const Candidate& c=gCandidates[index];
        if(c.modeIndex>=kModes.size())continue;
        const std::wstring modeName=kModes[c.modeIndex].name;
        std::wstringstream head;
        head<<L"================ MODE "<<modeName<<L" candidate "<<(index+1)
            <<L" state="<<Hex(c.object)<<L" ================";
        line(L"");line(head.str());
        line(L"validationStage="+std::to_wstring(c.validationStage)+
             L" aiReady="+(c.aiReady?L"true":L"false")+
             L" state="+Hex(c.object)+L" context="+Hex(c.context)+
             L" AI="+Hex(c.ai)+L" geometry="+Hex(c.geometry)+
             L" gate="+Hex(c.gate));
        DumpWindow(file,gProcess,(modeName+L" State").c_str(),c.object,0x200,0);
        if(c.object){
            sampleWindows.push_back({modeName+L" State",c.object,0x200,0});
            reverseTargets.push_back({modeName+L" State",c.object});
            dumpedAddresses.push_back(c.object);
        }

        // Generic first-level object discovery is applied to every mode.
        // Only follow values that point to committed readable memory whose first DWORD
        // is a vtable inside this exact, fingerprint-matched client image.
        const auto references=CollectReferencedObjects(gProcess,c.object,gBase);
        line(L"--- State 内部对象引用（只跟随指向本客户端虚表的对象指针） ---");
        if(references.empty())line(L"未发现可确认的一级 UObject 虚表引用；原始字段仍完整保存在 State 窗口。");
        unsigned refIndex=0;
        for(const auto& ref:references){
            std::wstringstream item;
            item<<L"State+"<<Hex(ref.offset)<<L" -> object="<<Hex(ref.address)
                <<L" vtable="<<Hex(ref.vtable);
            line(item.str());
            if(std::find(dumpedAddresses.begin(),dumpedAddresses.end(),ref.address)!=dumpedAddresses.end())continue;
            const std::wstring objectName=modeName+L" Ref "+Hex(ref.offset);
            DumpWindow(file,gProcess,objectName.c_str(),ref.address,0x80,4);
            sampleWindows.push_back({objectName,ref.address,0x80,4});
            reverseTargets.push_back({objectName,ref.address});
            dumpedAddresses.push_back(ref.address);
            if(++refIndex>=32)break;
        }

        // Marathon has a separately verified native AI chain. Keep its known
        // structures explicit while the other modes remain discovery-only.
        if(c.modeIndex==kMarathonMode){
            line(L"--- Marathon 已知 Lua AI / Context / Geometry 链 ---");
            DumpWindow(file,gProcess,L"Marathon CTetrisLuaAI",c.ai,0x180,1);
            DumpWindow(file,gProcess,L"Marathon AI Context",c.context,0x100,2);
            DumpWindow(file,gProcess,L"Marathon Board Geometry",c.geometry,0x80,3);
            const std::array<SnapshotWindow,3> known={{
                {L"Marathon CTetrisLuaAI",c.ai,0x180,1},
                {L"Marathon AI Context",c.context,0x100,2},
                {L"Marathon Board Geometry",c.geometry,0x80,3}
            }};
            for(const auto& w:known){
                if(!w.address)continue;
                if(std::find(dumpedAddresses.begin(),dumpedAddresses.end(),w.address)!=dumpedAddresses.end())continue;
                sampleWindows.push_back(w);
                reverseTargets.push_back({w.name,w.address});
                dumpedAddresses.push_back(w.address);
            }
        }
    }

    DumpChangedWords(file,gProcess,sampleWindows);
    DumpReverseReferences(file,gProcess,reverseTargets);
    line(L"");
    line(L"采样结束。所有模式均已纳入只读结构检查；没有修改目标进程内存。");
    line(L"Multi 仅采集当前已存在的状态对象，不执行服务器进入、权限修改或联网路径探测。");
    FlushFileBuffers(file);
    CloseHandle(file);
    Log(L"四种模式的运行时结构快照已保存："+fullPath);
    Log(L"已覆盖所有识别到的状态对象，并导出一级 UObject 引用、约 1 秒变化采样及反向指针引用；未执行写入。");
}
bool Revalidate(const Candidate& c){
    if(c.modeIndex!=kMarathonMode||!c.aiReady)return false;
    Candidate q{};ScanStats stats{};
    return gProcess&&Validate(gProcess,gBase,c.object,q,stats)&&q.context==c.context&&q.ai==c.ai;
}
void Buttons(){
    const bool ready=std::any_of(gCandidates.begin(),gCandidates.end(),
        [](const Candidate& c){return c.modeIndex==kMarathonMode&&c.aiReady;});
    if(gStart)EnableWindow(gStart,!gActiveValid&&ready);
    if(gStop)EnableWindow(gStop,gActiveValid);
}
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
    gPid=0;gBase=0;
    gCandidates.clear();SendMessageW(gList,LB_RESETCONTENT,0,0);Buttons();
    Target t{};std::wstring e;
    Log(L"查找并核验 TOP 客户端……");
    if(!FindTarget(t,e)){Log(e);return;}
    HANDLE p=OpenProcess(PROCESS_QUERY_INFORMATION|PROCESS_VM_READ|PROCESS_VM_WRITE|PROCESS_VM_OPERATION|SYNCHRONIZE,FALSE,t.pid);
    if(!p){Log(L"打开进程失败："+ErrorText());return;}
    if(!VerifyImage(p,t.base,e)){CloseHandle(p);Log(e);return;}
    Log(L"客户端指纹匹配。正在只读识别 Premium / Marathon / VSMode / Multi 状态对象……");
    ScanStats stats{};
    std::vector<Candidate> found;
    if(!Scan(p,t.base,found,stats,e)){
        CloseHandle(p);Log(e);return;
    }
    gProcess=p;gBase=t.base;gPid=t.pid;gCandidates=std::move(found);
    for(size_t i=0;i<gCandidates.size();++i){
        const auto& c=gCandidates[i];
        const auto& mode=kModes[c.modeIndex];
        std::wstringstream s;
        s<<mode.name<<L" | "<<Hex(c.object)<<L" | ";
        if(c.aiReady){
            s<<L"官方 CTetrisLuaAI 已完整验证 | AI 内部高度字段="<<c.aiHeight<<L" | gate +0x80="<<c.gate;
        } else if(c.modeIndex==kMarathonMode){
            s<<L"Marathon 状态已识别，但 AI 绑定校验未通过："<<ValidationStageName(c.validationStage)
             <<L"；请查看下方诊断详情";
        } else if(mode.multiplayer){
            s<<L"多人状态；按约定拒绝接管";
        } else if(c.modeIndex==2){
            s<<L"VS 对战状态已识别；本地/联网属性及 AI 路径待验证（只读）";
        } else {
            s<<L"状态已识别；官方 AI 绑定/调度路径待验证（只读）";
        }
        LRESULT n=SendMessageW(gList,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(s.str().c_str()));
        SendMessageW(gList,LB_SETITEMDATA,n,static_cast<LPARAM>(i));
    }
    if(gCandidates.size()==1)SendMessageW(gList,LB_SETCURSEL,0,0);
    std::wstringstream d;
    const auto marathonReady=std::count_if(gCandidates.begin(),gCandidates.end(),
        [](const Candidate& c){return c.modeIndex==kMarathonMode&&c.aiReady;});
    d<<L"识别到 "<<gCandidates.size()<<L" 个状态实例；读取 "<<(stats.bytes/1024)
     <<L" KiB，AI 虚表命中 "<<stats.aiVtableHits
     <<L"；Marathon 完整 AI 绑定="<<marathonReady<<L"。";
    for(size_t i=0;i<kModes.size();++i)
        d<<L" "<<kModes[i].name<<L"="<<stats.modeSkeletonPass[i];
    Log(d.str());
    for(const auto& c:gCandidates){
        if(c.modeIndex!=kMarathonMode)continue;
        if(c.aiReady) Log(L"Marathon 官方 AI 完整绑定通过："+ValidationDetail(c));
        else Log(L"Marathon 仅识别到状态骨架，尚未开放启用。绑定校验失败："+ValidationDetail(c));
        Log(L"说明：全进程“AI 虚表命中”只是找到该指针值，不等于 Marathon 的 +0x70 已绑定该 AI。");
    }
    Buttons();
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
    if(c.modeIndex!=kMarathonMode||!c.aiReady){
        Log(std::wstring(kModes[c.modeIndex].name)+L" 已被识别，但当前仅开放完整验证过的 Marathon 官方 Lua AI；该候选保持只读。");
        return;
    }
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
    CreateWindowW(L"STATIC",L"TOP 官方 AI 接管器 · 四种模式均可分析；官方 AI 启用目前仅限 Marathon",WS_CHILD|WS_VISIBLE,16,12,720,24,w,nullptr,nullptr,nullptr);
    gAuth=CreateWindowW(L"BUTTON",L"我已获准且只在本地/私人训练 Marathon 使用 AI",WS_CHILD|WS_VISIBLE|BS_AUTOCHECKBOX,18,42,700,24,w,reinterpret_cast<HMENU>(ID_AUTH),nullptr,nullptr);
    CreateWindowW(L"BUTTON",L"扫描 TOP 并识别游戏状态",WS_CHILD|WS_VISIBLE|BS_PUSHBUTTON,18,76,240,32,w,reinterpret_cast<HMENU>(ID_SCAN),nullptr,nullptr);gList=CreateWindowW(L"LISTBOX",L"",WS_CHILD|WS_VISIBLE|WS_BORDER|LBS_NOTIFY|WS_VSCROLL,18,118,700,118,w,reinterpret_cast<HMENU>(ID_LIST),nullptr,nullptr);
    gStart=CreateWindowW(L"BUTTON",L"启用官方 AI",WS_CHILD|WS_VISIBLE|BS_PUSHBUTTON,18,248,150,34,w,reinterpret_cast<HMENU>(ID_START),nullptr,nullptr);gStop=CreateWindowW(L"BUTTON",L"停止并恢复原值",WS_CHILD|WS_VISIBLE|BS_PUSHBUTTON,182,248,180,34,w,reinterpret_cast<HMENU>(ID_STOP),nullptr,nullptr);
    gLog=CreateWindowExW(WS_EX_CLIENTEDGE,L"EDIT",L"就绪。识别 Premium / Marathon / VSMode / Multi；只有 Marathon 已开放接管。\\r\\n",WS_CHILD|WS_VISIBLE|ES_MULTILINE|ES_AUTOVSCROLL|ES_READONLY|WS_VSCROLL,18,294,700,220,w,reinterpret_cast<HMENU>(ID_LOG),nullptr,nullptr);
    gDump=CreateWindowW(L"BUTTON",L"导出全部模式运行时快照",WS_CHILD|WS_VISIBLE|BS_PUSHBUTTON,274,76,230,32,w,reinterpret_cast<HMENU>(ID_DUMP),nullptr,nullptr);
    font(gAuth);font(gStart);font(gStop);font(gDump);font(gList);font(gLog);EnableWindow(gStart,FALSE);EnableWindow(gStop,FALSE);
}
LRESULT CALLBACK WndProc(HWND w,UINT m,WPARAM a,LPARAM b){switch(m){case WM_CREATE:CreateUi(w);RegisterHotKey(w,HOTKEY_ID,MOD_CONTROL|MOD_NOREPEAT,VK_F12);return 0;
case WM_COMMAND:switch(LOWORD(a)){case ID_SCAN:ScanClicked();return 0;case ID_DUMP:DumpClicked();return 0;case ID_START:StartClicked();return 0;case ID_STOP:Stop(L"用户停止");return 0;}break;
case WM_HOTKEY:if(a==HOTKEY_ID)Stop(L"Ctrl+F12 紧急停止");return 0;
case WM_CLOSE:if(gActiveValid)Stop(L"关闭工具窗口");if(gActiveValid){MessageBoxW(w,L"尚未恢复原门控值。请不要关闭 TOP，重试停止。",L"停止未完成",MB_OK|MB_ICONERROR);return 0;}DestroyWindow(w);return 0;
case WM_DESTROY:UnregisterHotKey(w,HOTKEY_ID);if(gProcess)CloseHandle(gProcess);PostQuitMessage(0);return 0;}return DefWindowProcW(w,m,a,b);}
}
int WINAPI wWinMain(HINSTANCE h,HINSTANCE,PWSTR,int show){WNDCLASSEXW c{};c.cbSize=sizeof(c);c.lpfnWndProc=WndProc;c.hInstance=h;c.hCursor=LoadCursorW(nullptr,IDC_ARROW);c.hIcon=LoadIconW(nullptr,IDI_APPLICATION);c.hbrBackground=reinterpret_cast<HBRUSH>(COLOR_WINDOW+1);c.lpszClassName=L"TOPOfficialAITakeover";if(!RegisterClassExW(&c))return 1;gMain=CreateWindowExW(0,c.lpszClassName,L"TOP Official AI Takeover · x86",WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX,CW_USEDEFAULT,CW_USEDEFAULT,760,570,nullptr,nullptr,h,nullptr);if(!gMain)return 2;ShowWindow(gMain,show);UpdateWindow(gMain);MSG msg{};while(GetMessageW(&msg,nullptr,0,0)>0){TranslateMessage(&msg);DispatchMessageW(&msg);}return static_cast<int>(msg.wParam);}