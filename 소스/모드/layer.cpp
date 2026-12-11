// 삼국지14 DLSS 프레임 생성 모드 — 4단계 프레임 생성 층 (시험판)
//
// 하는 일
//  - 게임의 DX11 장치는 그대로 둠 (모든 모드가 지금처럼 장치·문맥에 걸 수 있게)
//  - 게임이 화면판(swap chain)을 만들 때 맨 아래(시스템 dxgi 함수 몸체)에서 받아, 대리 화면판을 돌려줌
//    · 게임·다른 모드는 대리 화면판의 '가짜 화면'(DX11 공유 텍스처)에 지금처럼 그림
//    · 넘기기(Present) 때 DX12 쪽이 공유 펜스로 기다렸다가 가짜 화면을 진짜 DX12 플립 화면판에 복사해 넘김
//  - dxgi 공용 함수표·내보내기는 안 바꿈. 원본 함수 주소는 디스크의 dxgi.dll 파일에서 읽음
//  - 시험판: 처음엔 지금 방식(A)으로 넘기다가, 자동 시험 중에 DX12 방식(B)으로 바꿔 같은 판에서 비교
// 기록은 게임 폴더 SAN14_기록\DLSS_기록\<시각>_4단계\ 에만 남김.

#include <windows.h>
#include <shellapi.h>
#include <winternl.h>
#include <psapi.h>
#include <d3d11_4.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wincodec.h>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <cstdarg>
#include <cmath>
#include <string>
#include <vector>
#include <atomic>
#include <algorithm>
#include <cctype>
#include <new>
#include <functional>
#include <array>
#include <utility>
#include "x64len.h"
#include "sl.h"
#include "sl_consts.h"
#include "sl_dlss_g.h"
#include "sl_reflex.h"
#include "sl_pcl.h"
#include "sl_dlss.h"

#if !defined(SAN14_RELEASE) || defined(SAN14_PERF)
#define SAN14_MEASURE 1   // 측정·시험 코드를 넣는 판 (시험판·성능 측정판). 정식판(SAN14_RELEASE 만)에는 하나도 안 넣음
#endif
#if defined(SAN14_RELEASE) && defined(SAN14_WINTEST)
#define LAYER_VERSION "v1.1.2 시험판 (목록 창 끊김 고침 + 창 자동 시험)"
#elif defined(SAN14_RELEASE) && defined(SAN14_PERF)
#define LAYER_VERSION "v1.0.5 + 14단계 성능 측정판 (S14-R43 E10 켬/끔 판정 — 20분 · 순마다 번갈아 · 달·해 고르게)"
#elif defined(SAN14_RELEASE)
#define LAYER_VERSION "v1.1.2 (S14 정식판 — 목록 창 끊김 고침)"
#else
#define LAYER_VERSION "S13-R5-20261129"
#endif
__attribute__((used)) static const char kMark[] = "SAN14DLSS-BODY-S12R6";

extern "C" {
extern const int SC_QueryInterface, SC_AddRef, SC_Release, SC_SetPrivateData, SC_SetPrivateDataInterface,
    SC_GetPrivateData, SC_GetParent, SC_GetDevice, SC_Present, SC_GetBuffer, SC_SetFullscreenState,
    SC_GetFullscreenState, SC_GetDesc, SC_ResizeBuffers, SC_ResizeTarget, SC_GetContainingOutput,
    SC_GetFrameStatistics, SC_GetLastPresentCount, SC_GetDesc1, SC_GetFullscreenDesc, SC_GetHwnd, SC_GetCoreWindow,
    SC_Present1, SC_IsTemporaryMonoSupported, SC_GetRestrictToOutput, SC_SetBackgroundColor, SC_GetBackgroundColor,
    SC_SetRotation, SC_GetRotation, SC_SetSourceSize, SC_GetSourceSize, SC_SetMaximumFrameLatency,
    SC_GetMaximumFrameLatency, SC_GetFrameLatencyWaitableObject, SC_SetMatrixTransform, SC_GetMatrixTransform,
    SC_GetCurrentBackBufferIndex, SC_CheckColorSpaceSupport, SC_SetColorSpace1, SC_ResizeBuffers1,
    SC_SetHDRMetaData, SC_Count;
extern const int F_CreateSwapChain, F_CreateSwapChainForHwnd, F_MakeWindowAssociation, D_CreateTexture2D, D_CreatePixelShader, D_CreateVertexShader;
}

// ---------------------------------------------------------------- 게임 판 (0·2단계 조사 결과)
static const DWORD kGameStamp = 0x6AD06F53;  // SAN14CE_KO.exe 1.0.2.0
static const DWORD kGameImage = 0x2A02000;
static const uintptr_t kRetRendererDev = 0x95748C;  // FUN_1409571D0 의 D3D11CreateDevice 호출(0x957487) 다음
static const uintptr_t kRetTempDev = 0x57E645;      // FUN_14057E590 기능 수준 검사 호출 다음
static const uintptr_t kRetGameSwap = 0x9517D3;     // FUN_140951300 의 CreateSwapChain 호출(0x9517D0) 다음
static const uintptr_t kDataRoot = 0x2780F60, kDateOff = 0x871E8;

// 이 시험판은 처음에 지금 방식(A)으로 넘기고, 시험 중에 DX12(B)로 바꿈
static const bool kStartNative = false;  // 4단계: 처음부터 DX12(+프레임 생성)

// ---------------------------------------------------------------- 공용
static LARGE_INTEGER g_qpf;
static inline int64_t Qpc() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }
static inline double TicksMs(int64_t t) { return (double)t * 1000.0 / (double)g_qpf.QuadPart; }
static int64_t g_t0;
static HMODULE g_self, g_exe;
static uintptr_t g_exeBase;
static size_t g_exeSize;
static bool g_exeOk;
static std::wstring g_gameDir, g_runDir;
static wchar_t g_sysDir[MAX_PATH];

static std::string W2U(const std::wstring &w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}
static std::string Fmt(const char *f, ...) {
    char buf[4096];
    va_list a; va_start(a, f);
    int n = vsnprintf(buf, sizeof(buf), f, a);
    va_end(a);
    if (n < 0) return {};
    if (n < (int)sizeof(buf)) return std::string(buf, n);
    std::string s(n + 1, 0);
    va_start(a, f); vsnprintf(&s[0], n + 1, f, a); va_end(a);
    s.resize(n);
    return s;
}

static CRITICAL_SECTION g_logCs;
static HANDLE g_logFile = INVALID_HANDLE_VALUE;
static volatile bool g_detaching;  // 프로세스가 끝나는 중: 다른 스레드가 잡고 죽은 잠금을 기다리지 않음
static bool WriteAll(const std::wstring &name, const void *p, size_t n, bool append = false) {
    std::wstring path = g_runDir + name;
    HANDLE h = CreateFileW(path.c_str(), append ? FILE_APPEND_DATA : GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                           append ? OPEN_ALWAYS : CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    const char *c = (const char *)p;
    while (n) {
        DWORD w = 0, chunk = (DWORD)std::min<size_t>(n, 1 << 24);
        if (!WriteFile(h, c, chunk, &w, nullptr) || !w) break;
        c += w; n -= w;
    }
    CloseHandle(h);
    return n == 0;
}
static bool WriteStr(const std::wstring &name, const std::string &s, bool append = false) {
    return WriteAll(name, s.data(), s.size(), append);
}
static void LOG(const char *f, ...) {
    char buf[8192];
    va_list a; va_start(a, f);
    int n = vsnprintf(buf, sizeof(buf) - 2, f, a);
    va_end(a);
    if (n < 0) return;
    if (n > (int)sizeof(buf) - 2) n = sizeof(buf) - 2;
    double t = TicksMs(Qpc() - g_t0) / 1000.0;
    char head[64];
    int hn = snprintf(head, sizeof(head), "[%9.3f] ", t);
    if (g_detaching) { if (!TryEnterCriticalSection(&g_logCs)) return; }
    else EnterCriticalSection(&g_logCs);
    if (g_logFile != INVALID_HANDLE_VALUE) {
        DWORD w;
        WriteFile(g_logFile, head, hn, &w, nullptr);
        WriteFile(g_logFile, buf, n, &w, nullptr);
        WriteFile(g_logFile, "\r\n", 2, &w, nullptr);
    }
    LeaveCriticalSection(&g_logCs);
}
static HMODULE ModHandleOf(const void *addr) {
    HMODULE m = nullptr;
    if (!addr) return nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCWSTR)addr, &m))
        return nullptr;
    return m;
}
static std::string ModOf(const void *addr) {
    if (!addr) return "null";
    HMODULE m = ModHandleOf(addr);
    if (m) {
        wchar_t p[MAX_PATH];
        GetModuleFileNameW(m, p, MAX_PATH);
        const wchar_t *n = p;
        for (const wchar_t *q = p; *q; ++q) if (*q == L'\\') n = q + 1;
        return Fmt("%s+0x%llx", W2U(n).c_str(), (unsigned long long)((uintptr_t)addr - (uintptr_t)m));
    }
    return Fmt("?%p", addr);
}
// 게임 폴더 안 모듈(다른 모드)인지
static bool InGameDirModule(const void *addr) {
    HMODULE m = ModHandleOf(addr);
    if (!m || m == g_exe || m == g_self) return false;
    wchar_t p[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(m, p, MAX_PATH * 2);
    if (!n || g_gameDir.empty() || n < g_gameDir.size()) return false;
    return CompareStringOrdinal(p, (int)g_gameDir.size(), g_gameDir.c_str(), (int)g_gameDir.size(), TRUE) == CSTR_EQUAL;
}
static bool Readable(const void *p, size_t n) {
    MEMORY_BASIC_INFORMATION mbi;
    uintptr_t a = (uintptr_t)p, e = a + n;
    while (a < e) {
        if (!VirtualQuery((void *)a, &mbi, sizeof(mbi))) return false;
        if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) return false;
        if (!(mbi.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE |
                             PAGE_WRITECOPY | PAGE_EXECUTE_WRITECOPY)))
            return false;
        a = (uintptr_t)mbi.BaseAddress + mbi.RegionSize;
    }
    return true;
}
// ---------------------------------------------------------------- 튕김 기록 (7단계 R2): 치명적인 예외가 나면 자리·호출 줄기를 기록.log 에 남김
// 첫 기회 예외도 보이므로(드라이버가 스스로 처리하는 것 포함) 6번까지만 적음. 마지막 줄이 실제 튕김일 가능성이 큼
static volatile LONG g_vehCount = 0;
static PVOID g_vehHandle = nullptr;
static void (*g_crashHook)(DWORD code) = nullptr;   // 14단계 R18: 엔진 개선이 튕김을 보고 스스로 꺼지게
static LONG CALLBACK CrashVeh(EXCEPTION_POINTERS *ep) {
    DWORD code = ep->ExceptionRecord->ExceptionCode;
    if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_ILLEGAL_INSTRUCTION && code != EXCEPTION_STACK_OVERFLOW &&
        code != EXCEPTION_INT_DIVIDE_BY_ZERO && code != EXCEPTION_PRIV_INSTRUCTION && code != EXCEPTION_BREAKPOINT &&
        code != 0xC0000409 && code != 0xC0000374 && code != 0xC0000602)
        return EXCEPTION_CONTINUE_SEARCH;
    if (g_crashHook && code != EXCEPTION_BREAKPOINT) g_crashHook(code);
    LONG n = InterlockedIncrement(&g_vehCount);
    if (n > 6) return EXCEPTION_CONTINUE_SEARCH;
    std::string s = Fmt("[예외 %ld] 코드 0x%08lX, 자리 %s, 스레드 %lu", n, code, ModOf(ep->ExceptionRecord->ExceptionAddress).c_str(), GetCurrentThreadId());
    if (code == EXCEPTION_ACCESS_VIOLATION && ep->ExceptionRecord->NumberParameters >= 2) {
        ULONG_PTR kind = ep->ExceptionRecord->ExceptionInformation[0];
        s += Fmt(" (%s 주소 %p)", kind == 0 ? "읽기" : kind == 1 ? "쓰기" : "실행", (void *)ep->ExceptionRecord->ExceptionInformation[1]);
    }
    if (code != EXCEPTION_STACK_OVERFLOW) {
        CONTEXT c = *ep->ContextRecord;
        s += " | 줄기:";
        for (int i = 0; i < 16 && c.Rip; i++) {
            s += " " + ModOf((void *)c.Rip);
            DWORD64 img = 0;
            PRUNTIME_FUNCTION fe = RtlLookupFunctionEntry(c.Rip, &img, nullptr);
            if (fe) {
                PVOID hd = nullptr;
                DWORD64 ef = 0;
                RtlVirtualUnwind(UNW_FLAG_NHANDLER, img, c.Rip, fe, &c, &hd, &ef, nullptr);
            } else {
                if (!Readable((void *)c.Rsp, 8)) break;
                c.Rip = *(DWORD64 *)c.Rsp;
                c.Rsp += 8;
            }
        }
    }
    LOG("%s", s.c_str());
    return EXCEPTION_CONTINUE_SEARCH;
}
// ---------------------------------------------------------------- v1.0.1: 다른 게임 판(롤백판·10월 16일판)에서 우리가 쓰는 게임 자리 찾기
//  11월 5일판이면 아래 값 그대로. 판이 다르면 게임이 켜질 때 한 번, 11월 5일판 함수 모양(상대 주소 칸은 빼고)으로 실행 파일을 훑어
//  딱 한 곳만 맞을 때만 씀 (계절 맵이 판을 맞출 때 함수 99% 가 상대 주소만 빼고 같았음). 못 찾으면 그 기능만 빠짐.
static uintptr_t g_rvEnvState = 0x27D5FF8, g_rvEnvTab = 0x63CF40, g_rvEnvReset = 0x3F2EE0, g_rvLoopSlot = 0x16FF3D8, g_rvLoopFn = 0xF41370;
static bool g_uiExeOk, g_loopExeOk;   // 그래픽 탭 / 정밀 리플렉스에 쓸 게임 자리가 있는지
static std::string g_sigWhy = "아직", g_sigDetail;
// v1.0.3: 오류 창 감시용 계기
static std::atomic<uint64_t> g_uiFrameCalls{0}, g_uiDrawn{0};
static char g_uiStepBuf[192] = "아직 안 불림";   // 그래픽 탭 그리기가 마지막으로 멈춘 곳 (스레드끼리 읽고 써도 깨지지 않게 고정 칸)
static void UiStep(const std::string &v) { size_t n = std::min(v.size(), sizeof(g_uiStepBuf) - 1); memcpy(g_uiStepBuf, v.c_str(), n); g_uiStepBuf[n] = 0; }
static int g_gdipStat = -1;
static std::atomic<int> g_cscCalls{0}, g_cscPass{0};
static SRWLOCK g_cscLock = SRWLOCK_INIT;
static std::string g_cscPassWhy;
static std::vector<int> SigPat(const char *t) {
    std::vector<int> v;
    for (const char *q = t; *q;) {
        while (*q == ' ') q++;
        if (!*q) break;
        if (q[0] == '?') { v.push_back(-1); q += (q[1] == '?') ? 2 : 1; continue; }
        v.push_back((int)strtol(std::string(q, 2).c_str(), nullptr, 16)); q += 2;
    }
    return v;
}
// 실행 파일의 코드(code=true) 또는 데이터 구역에서 모양 찾기 — 맞은 곳 수를 돌려줌 (앞 max 개는 hits 에)
static int SigScan(const std::vector<int> &pat, bool code, uintptr_t *hits, int max) {
    if (pat.empty() || pat[0] < 0) return 0;
    auto nt = (IMAGE_NT_HEADERS64 *)(g_exeBase + ((IMAGE_DOS_HEADER *)g_exe)->e_lfanew);
    auto sec = IMAGE_FIRST_SECTION(nt);
    int cnt = 0;
    size_t m = pat.size();
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++) {
        bool isCode = (sec[i].Characteristics & (IMAGE_SCN_CNT_CODE | IMAGE_SCN_MEM_EXECUTE)) != 0;
        if (isCode != code) continue;
        uintptr_t a = g_exeBase + sec[i].VirtualAddress, end = a + std::max(sec[i].Misc.VirtualSize, sec[i].SizeOfRawData);
        while (a < end) {   // 읽을 수 있는 칸만
            MEMORY_BASIC_INFORMATION mi;
            if (!VirtualQuery((void *)a, &mi, sizeof(mi))) break;
            uintptr_t rEnd = std::min(end, (uintptr_t)mi.BaseAddress + mi.RegionSize);
            const DWORD rd = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
            bool ok = mi.State == MEM_COMMIT && (mi.Protect & rd) && !(mi.Protect & (PAGE_NOACCESS | PAGE_GUARD));   // 읽을 수 있는 칸만 (실행 전용 칸은 건너뜀)
            if (ok && rEnd - a >= m) {
                const uint8_t *lo = (const uint8_t *)a;
                size_t n = rEnd - a;
                for (size_t k = 0; k + m <= n;) {
                    const uint8_t *q = (const uint8_t *)memchr(lo + k, pat[0], n - m + 1 - k);
                    if (!q) break;
                    size_t at = q - lo, j = 1;
                    for (; j < m; j++) if (pat[j] >= 0 && lo[at + j] != (uint8_t)pat[j]) break;
                    if (j == m) { if (cnt < max) hits[cnt] = (uintptr_t)(lo + at); cnt++; }
                    k = at + 1;
                }
            }
            a = rEnd;
        }
    }
    return cnt;
}
struct SigFound { uintptr_t env = 0, tab = 0, rst = 0, lf = 0, ls = 0; std::string r; double ms = 0; };
static void SigFind(SigFound &o) {
    int64_t t0 = Qpc();
    std::string &r = o.r;
    uintptr_t h[4];
    // 1) 환경설정 상태 칸: 환경설정에 들어갈 때 부르는 함수(11월 5일판 FUN_140605600) 첫머리에서 상태를 전역 칸에 넣음 (+0x33 mov [rip+disp],rsi)
    static const char *P_ENV = "48 8B C4 55 57 41 56 48 8B EC 48 81 EC 80 00 00 00 48 C7 45 B0 FE FF FF FF 48 89 58 10 48 89 70 18 48 8B F1 E8 ?? ?? ?? ?? "
                               "C7 80 C8 02 00 00 01 00 00 00 48 89 35 ?? ?? ?? ?? 48 8B CE E8";
    int n = SigScan(SigPat(P_ENV), true, h, 4);
    uintptr_t env = 0;
    if (n == 1 && Readable((void *)h[0], 0x240)) {
        const uint8_t *f = (const uint8_t *)h[0];   // 게임 탭 창 3개를 상태 +0x470/+0x478/+0x480 에 넣는 자리도 같아야 (우리 탭이 그 칸을 씀)
        bool anchors = !memcmp(f + 0xFB, "\x48\x89\x9E\x70\x04\x00\x00", 7) && !memcmp(f + 0x177, "\x48\x89\x86\x78\x04\x00\x00", 7) &&
                       !memcmp(f + 0x22F, "\x48\x89\xBE\x80\x04\x00\x00", 7);
        uintptr_t t = (uintptr_t)(f + 0x3A) + (intptr_t)*(const int32_t *)(f + 0x36);
        if (anchors && t > g_exeBase && t + 8 <= g_exeBase + g_exeSize) env = t - g_exeBase;
        r += Fmt(" 환경설정 상태 칸=%s", env ? Fmt("+0x%llX (들어가는 함수 +0x%llX)", (unsigned long long)env, (unsigned long long)(h[0] - g_exeBase)).c_str() : (anchors ? "칸 주소 이상" : "창 칸 자리 다름"));
    } else r += Fmt(" 환경설정 상태 칸=못 찾음(맞은 곳 %d)", n);
    // 2) 게임 탭 바꾸기 함수 (11월 5일판 FUN_14063CF40)
    static const char *P_TAB = "48 89 5C 24 08 57 48 83 EC 20 8B BA 80 00 00 00 48 8B D9 8B CF 85 FF 74 ?? 83 E9 01 74 ?? 83 F9 01 0F 85 ?? ?? ?? ?? "
                               "48 8B 8B 70 04 00 00 33 D2 48 8B 01 FF 90 C8 00 00 00 48 8B 8B 78 04 00 00 33 D2 48 8B 01 FF 90 C8 00 00 00 48 8B 8B 80 04 00 00";
    n = SigScan(SigPat(P_TAB), true, h, 4);
    uintptr_t tab = n == 1 ? h[0] - g_exeBase : 0;
    r += Fmt(" · 탭 바꾸기=%s", tab ? Fmt("+0x%llX", (unsigned long long)tab).c_str() : Fmt("못 찾음(맞은 곳 %d)", n).c_str());
    // 3) 설정 기본값 함수 (게임 '초기화' 버튼, 11월 5일판 FUN_1403F2EE0) — 없어도 탭은 됨 (우리 탭 초기화만 게임 버튼을 못 따라감)
    static const char *P_RESET = "33 C0 C7 41 30 01 00 00 00 89 41 2C 89 81 EC 00 00 00 89 41 18 C7 41 4C 01 00 00 00 48 83 89 A8 00 00 00 08 "
                                 "C7 41 50 01 00 00 00 48 81 A1 A8 00 00 00 FF 7F FF FF 48 81 89 A8 00 00 00 00 40 00 00 48 81 A1 A8 00 00 00 FF FF FF FE 85 D2 75";
    n = SigScan(SigPat(P_RESET), true, h, 4);
    uintptr_t rst = n == 1 ? h[0] - g_exeBase : 0;
    r += Fmt(" · 초기화=%s", rst ? Fmt("+0x%llX", (unsigned long long)rst).c_str() : Fmt("못 찾음(맞은 곳 %d)", n).c_str());
    // 4) 게임 한 바퀴 함수(11월 5일판 FUN_140F41370) + 그 함수를 가리키는 칸(데이터 구역에서 그 주소 값이 딱 한 곳)
    static const char *P_LOOP = "40 53 55 56 57 41 54 41 55 41 56 41 57 48 83 EC 68 48 8B 42 08 48 8B F2 48 8B E9 45 33 C0 48 8B 78 08 48 8B 41 08 48 8B D7 "
                                "48 8B 40 20 48 89 44 24 50 48 8B 81 80 00 00 00 4C 8B 78 20 48 8B 41 78 48 8B 58 20 48 8B CB 48 89 5C 24 30 E8 ?? ?? ?? ?? "
                                "4C 8B C7 48 8B D6 48 8B CB E8";
    n = SigScan(SigPat(P_LOOP), true, h, 4);
    uintptr_t lf = n == 1 ? h[0] - g_exeBase : 0, ls = 0;
    int ns = 0;
    if (lf) {
        uint64_t v = g_exeBase + lf;
        std::vector<int> pv;
        for (int i = 0; i < 8; i++) pv.push_back((int)((v >> (8 * i)) & 0xFF));
        ns = SigScan(pv, false, h, 4);
        if (ns == 1) ls = h[0] - g_exeBase;
    }
    r += Fmt(" · 한 바퀴 함수=%s", lf ? Fmt("+0x%llX, 칸 %s", (unsigned long long)lf, ls ? Fmt("+0x%llX", (unsigned long long)ls).c_str() : Fmt("못 찾음(%d곳)", ns).c_str()).c_str()
                                    : Fmt("못 찾음(맞은 곳 %d)", n).c_str());
    o.env = env; o.tab = tab; o.rst = rst; o.lf = lf; o.ls = ls; o.ms = TicksMs(Qpc() - t0);
}
// 11월 5일판에서도 한 번(뒤에서) 찾아 보고 알려진 자리와 같은지 기록 — 모양이 맞게 짜였는지 확인 (다른 판 사용자는 이 모양으로만 찾으니까)
static DWORD WINAPI SigSelfCheck(void *) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
    Sleep(15000);
    SigFound f;
    SigFind(f);
    bool same = f.env == 0x27D5FF8 && f.tab == 0x63CF40 && f.rst == 0x3F2EE0 && f.lf == 0xF41370 && f.ls == 0x16FF3D8;
    LOG("게임 자리 찾기 자가진단(11월 5일판): %s (%.0fms) →%s", same ? "모양으로 찾은 자리 = 알려진 자리 (다른 판도 이 모양으로 찾음)" : "다름! 다른 판에서 못 찾거나 틀릴 수 있음", f.ms, f.r.c_str());
    return 0;
}
static void ResolveExeSigs() {
    static SRWLOCK lk = SRWLOCK_INIT;   // 그리기 스레드와 감시 스레드가 같이 부를 수 있음
    static bool done = false;
    AcquireSRWLockExclusive(&lk);
    struct Un { SRWLOCK *l; ~Un() { ReleaseSRWLockExclusive(l); } } un{&lk};
    if (done) return;
    done = true;
    if (g_exeOk) {
        g_uiExeOk = g_loopExeOk = true; g_sigWhy = "11월 5일판 (그대로)";
        HANDLE th = CreateThread(nullptr, 0, SigSelfCheck, nullptr, 0, nullptr);
        if (th) CloseHandle(th);
        return;
    }
    SigFound f;
    SigFind(f);
    if (f.env && f.tab) { g_rvEnvState = f.env; g_rvEnvTab = f.tab; g_uiExeOk = true; }
    g_rvEnvReset = f.rst;   // 0 = 초기화 걸기 안 함
    if (f.lf && f.ls) { g_rvLoopFn = f.lf; g_rvLoopSlot = f.ls; g_loopExeOk = true; }
    g_sigWhy = Fmt("그래픽 탭 %s, 정밀 리플렉스 %s (%.0fms)", g_uiExeOk ? "됨" : "안 됨", g_loopExeOk ? "됨" : "안 됨", f.ms);
    g_sigDetail = f.r;
    LOG("다른 게임 판 — 게임 자리 찾기: %s →%s", g_sigWhy.c_str(), f.r.c_str());
}
template <class T> static bool ReadGame(uintptr_t rva, T &out) {
    if (!g_exeOk) return false;
    const void *p = (const void *)(g_exeBase + rva);
    if (!Readable(p, sizeof(T))) return false;
    memcpy(&out, p, sizeof(T));
    return true;
}
static std::string Prologue(const void *fn) {
    if (!fn || !Readable(fn, 16)) return "읽기 불가";
    const uint8_t *b = (const uint8_t *)fn;
    std::string s;
    for (int i = 0; i < 16; i++) s += Fmt("%02X ", b[i]);
    return s + "[" + ModOf(fn) + "]";
}
static std::string HrStr(HRESULT hr) { return Fmt("0x%08X", (unsigned)hr); }
// 오류 창용: HRESULT + 윈도우가 주는 뜻 (DXGI 이름은 직접)
static std::string HrText(HRESULT hr) {
    const char *n = nullptr;
    switch ((unsigned)hr) {
    case 0x887A0001: n = "DXGI_ERROR_INVALID_CALL"; break; case 0x887A0002: n = "DXGI_ERROR_NOT_FOUND"; break;
    case 0x887A0004: n = "DXGI_ERROR_UNSUPPORTED"; break; case 0x887A0005: n = "DXGI_ERROR_DEVICE_REMOVED"; break;
    case 0x887A0006: n = "DXGI_ERROR_DEVICE_HUNG"; break; case 0x887A0007: n = "DXGI_ERROR_DEVICE_RESET"; break;
    case 0x887A0022: n = "DXGI_ERROR_NOT_CURRENTLY_AVAILABLE"; break; case 0x887A002B: n = "DXGI_ERROR_ACCESS_DENIED"; break;
    case 0x80070005: n = "E_ACCESSDENIED"; break; case 0x80070057: n = "E_INVALIDARG"; break; case 0x8007000E: n = "E_OUTOFMEMORY"; break;
    case 0x80004005: n = "E_FAIL"; break; case 0x80004001: n = "E_NOTIMPL"; break; case 0x80004002: n = "E_NOINTERFACE"; break;
    }
    std::string t = Fmt("0x%08X", (unsigned)hr);
    if (n) t += std::string(" ") + n;
    wchar_t b[256] = {};
    if (FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, (DWORD)hr, 0, b, 255, nullptr)) {
        std::wstring w(b); while (!w.empty() && (w.back() == L'\n' || w.back() == L'\r' || w.back() == L' ' || w.back() == L'.')) w.pop_back();
        int m = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
        std::string u(m > 0 ? m - 1 : 0, 0); if (m > 1) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, &u[0], m, nullptr, nullptr);
        t += " (" + u + ")";
    }
    return t;
}
static std::string GuidStr(REFIID g) {
    return Fmt("{%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}", (unsigned long)g.Data1, g.Data2, g.Data3,
               g.Data4[0], g.Data4[1], g.Data4[2], g.Data4[3], g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7]);
}
// 지금 스레드 스택에 이 반환 주소가 있는지 (풀기 정보가 없는 모듈이 끼어 있어도 되게 날 값으로 훑음)
static bool StackHas(uintptr_t want) {
    NT_TIB *tib = (NT_TIB *)NtCurrentTeb();
    uintptr_t *sp = (uintptr_t *)__builtin_frame_address(0);
    uintptr_t *top = (uintptr_t *)tib->StackBase;
    for (int i = 0; sp < top && i < 32768; ++sp, ++i)
        if (*sp == want) return true;
    return false;
}

// ---------------------------------------------------------------- 디스크 파일에서 원본 함수 주소 읽기
struct ModImg {
    uintptr_t base = 0;
    size_t size = 0;
    uint64_t pref = 0;
    std::vector<uint8_t> file;
    std::vector<IMAGE_SECTION_HEADER> secs;
    bool ok = false;
    std::string why;
};
static bool LoadImg(HMODULE m, ModImg &mi) {
    mi = ModImg();
    if (!m) { mi.why = "모듈 없음"; return false; }
    mi.base = (uintptr_t)m;
    auto nt = (IMAGE_NT_HEADERS64 *)(mi.base + ((IMAGE_DOS_HEADER *)m)->e_lfanew);
    mi.size = nt->OptionalHeader.SizeOfImage;
    wchar_t p[MAX_PATH * 2];
    GetModuleFileNameW(m, p, MAX_PATH * 2);
    HANDLE h = CreateFileW(p, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) { mi.why = "파일 열기 실패"; return false; }
    LARGE_INTEGER sz; GetFileSizeEx(h, &sz);
    if (sz.QuadPart <= 0 || sz.QuadPart > (64ll << 20)) { CloseHandle(h); mi.why = "파일 크기 이상"; return false; }
    mi.file.resize((size_t)sz.QuadPart);
    DWORD rd = 0;
    BOOL ok = ReadFile(h, mi.file.data(), (DWORD)mi.file.size(), &rd, nullptr);
    CloseHandle(h);
    if (!ok || rd != mi.file.size()) { mi.why = "파일 읽기 실패"; return false; }
    auto dos = (IMAGE_DOS_HEADER *)mi.file.data();
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || (size_t)dos->e_lfanew + sizeof(IMAGE_NT_HEADERS64) > mi.file.size()) { mi.why = "PE 아님"; return false; }
    auto fnt = (IMAGE_NT_HEADERS64 *)(mi.file.data() + dos->e_lfanew);
    if (fnt->FileHeader.TimeDateStamp != nt->FileHeader.TimeDateStamp || fnt->OptionalHeader.SizeOfImage != nt->OptionalHeader.SizeOfImage) {
        mi.why = "디스크 파일이 올라온 모듈과 다름";
        return false;
    }
    mi.pref = fnt->OptionalHeader.ImageBase;
    auto sec = IMAGE_FIRST_SECTION(fnt);
    for (int i = 0; i < fnt->FileHeader.NumberOfSections; i++) mi.secs.push_back(sec[i]);
    mi.ok = true;
    return true;
}
static bool ImgQword(const ModImg &mi, uint32_t rva, uint64_t &v) {
    for (auto &s : mi.secs) {
        uint32_t span = std::max(s.Misc.VirtualSize, s.SizeOfRawData);
        if (rva >= s.VirtualAddress && rva + 8 <= s.VirtualAddress + span) {
            uint32_t off = rva - s.VirtualAddress;
            if (off + 8 > s.SizeOfRawData) return false;
            size_t fo = (size_t)s.PointerToRawData + off;
            if (fo + 8 > mi.file.size()) return false;
            memcpy(&v, mi.file.data() + fo, 8);
            return true;
        }
    }
    return false;
}
// 객체 함수표 slot 칸의 원래 값(파일 기준). 함수표가 그 모듈 안에 없으면 nullptr
static void *Pristine(const ModImg &mi, void *iface, int slot) {
    if (!mi.ok || !iface) return nullptr;
    void **vt = *(void ***)iface;
    uintptr_t a = (uintptr_t)&vt[slot];
    if (a < mi.base || a + 8 > mi.base + mi.size) return nullptr;
    uint64_t v;
    if (!ImgQword(mi, (uint32_t)(a - mi.base), v)) return nullptr;
    if (v < mi.pref || v >= mi.pref + mi.size) return nullptr;
    return (void *)(mi.base + (uintptr_t)(v - mi.pref));
}

// ---------------------------------------------------------------- 가까운 곳 메모리 · 함수 몸체 걸기(인라인)
static uint8_t *AllocNearAddr(uintptr_t addr) {
    SYSTEM_INFO si; GetSystemInfo(&si);
    uintptr_t gran = si.dwAllocationGranularity;
    uintptr_t hi = addr + 0x60000000ull, lo = addr > 0x60010000ull ? addr - 0x60000000ull : 0x10000;
    for (uintptr_t a = (addr + gran) & ~(gran - 1); a < hi;) {
        MEMORY_BASIC_INFORMATION mbi;
        if (!VirtualQuery((void *)a, &mbi, sizeof(mbi))) break;
        uintptr_t rb = (uintptr_t)mbi.BaseAddress, re = rb + mbi.RegionSize;
        if (mbi.State == MEM_FREE) {
            uintptr_t s = (rb + gran - 1) & ~(gran - 1);
            if (s + 4096 <= re) {
                void *p = VirtualAlloc((void *)s, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
                if (p) return (uint8_t *)p;
            }
        }
        if (re <= a) break;
        a = re;
    }
    for (uintptr_t a = (addr & ~(gran - 1)) - gran; a > lo; a -= gran) {
        void *p = VirtualAlloc((void *)a, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
        if (p) return (uint8_t *)p;
    }
    return nullptr;
}
struct IHook {
    const char *name = "";
    void *target = nullptr;
    void *tramp = nullptr;
    bool on = false;
    std::string how;
};
static bool InstallInline(IHook &h, void *target, void *fn) {
    h.target = target;
    uint8_t *t = (uint8_t *)target;
    if (!t || !Readable(t, 32)) { h.how = "읽을 수 없는 자리"; return false; }
    uint8_t *mem = AllocNearAddr((uintptr_t)t);
    if (!mem) { h.how = "가까운 메모리 없음"; return false; }
    // mem+0: 우리 함수로 가는 중계, mem+64: 원래 함수로 가는 길(trampoline)
    mem[0] = 0xFF; mem[1] = 0x25; *(int32_t *)(mem + 2) = 0; *(void **)(mem + 6) = fn;
    uint8_t *tr = mem + 64;
    if (t[0] == 0xE9 || (t[0] == 0xFF && t[1] == 0x25)) {
        void *dest = t[0] == 0xE9 ? (void *)(t + 5 + *(int32_t *)(t + 1)) : *(void **)(t + 6 + *(int32_t *)(t + 2));
        tr[0] = 0xFF; tr[1] = 0x25; *(int32_t *)(tr + 2) = 0; *(void **)(tr + 6) = dest;
        h.how = "이미 다른 걸기가 있음 → 이어 붙임 (" + ModOf(dest) + ")";
    } else {
        int tl = 0; const char *why = "";
        int n = X64Relocate(t, tr, 5, &tl, &why);
        if (!n) { h.how = std::string("첫머리 옮기기 실패: ") + why; VirtualFree(mem, 0, MEM_RELEASE); return false; }
        h.how = Fmt("첫머리 %d바이트 옮김", n);
    }
    FlushInstructionCache(GetCurrentProcess(), mem, 4096);
    uint8_t patch[5];
    patch[0] = 0xE9;
    int64_t rel = (int64_t)(intptr_t)mem - ((int64_t)(intptr_t)t + 5);
    if (rel != (int32_t)rel) { h.how = "중계 거리 초과"; return false; }
    *(int32_t *)(patch + 1) = (int32_t)rel;
    DWORD old;
    if (!VirtualProtect(t, 16, PAGE_EXECUTE_READWRITE, &old)) { h.how = "보호 바꾸기 실패"; return false; }
    uintptr_t al = (uintptr_t)t & ~(uintptr_t)7;
    if ((uintptr_t)t - al + 5 <= 8) {
        uint64_t q = *(volatile uint64_t *)al;
        memcpy((uint8_t *)&q + ((uintptr_t)t - al), patch, 5);
        InterlockedExchange64((volatile LONG64 *)al, (LONG64)q);
    } else {
        memcpy(t, patch, 5);
    }
    VirtualProtect(t, 16, old, &old);
    FlushInstructionCache(GetCurrentProcess(), t, 16);
    h.tramp = tr;
    h.on = true;
    return true;
}

// ---------------------------------------------------------------- 내보내기 표(EAT) 걸기 (시스템 d3d11 만)
static void *AllocNear(uintptr_t base, size_t size) {
    SYSTEM_INFO si; GetSystemInfo(&si);
    uintptr_t gran = si.dwAllocationGranularity;
    uintptr_t start = (base + size + gran) & ~(gran - 1);
    for (uintptr_t a = start; a < base + 0x70000000ull; a += gran) {
        void *p = VirtualAlloc((void *)a, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
        if (p) return p;
    }
    return nullptr;
}
static bool HookExport(HMODULE m, const char *name, void *hook, void **orig) {
    auto base = (uintptr_t)m;
    auto nt = (IMAGE_NT_HEADERS64 *)(base + ((IMAGE_DOS_HEADER *)m)->e_lfanew);
    auto &dd = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (!dd.VirtualAddress) return false;
    auto ed = (IMAGE_EXPORT_DIRECTORY *)(base + dd.VirtualAddress);
    auto names = (DWORD *)(base + ed->AddressOfNames);
    auto ords = (WORD *)(base + ed->AddressOfNameOrdinals);
    auto funcs = (DWORD *)(base + ed->AddressOfFunctions);
    for (DWORD i = 0; i < ed->NumberOfNames; i++) {
        if (strcmp((const char *)(base + names[i]), name) != 0) continue;
        DWORD *slot = &funcs[ords[i]];
        void *cur = (void *)(base + *slot);
        if (cur == hook) return true;
        uint8_t *s = (uint8_t *)AllocNear(base, nt->OptionalHeader.SizeOfImage);
        if (!s || (uintptr_t)s - base > 0xFFFFFFF0ull) return false;
        s[0] = 0xFF; s[1] = 0x25; *(int32_t *)(s + 2) = 0; *(void **)(s + 6) = hook;
        FlushInstructionCache(GetCurrentProcess(), s, 16);
        *orig = cur;
        DWORD old;
        if (!VirtualProtect(slot, 4, PAGE_READWRITE, &old)) return false;
        *slot = (DWORD)((uintptr_t)s - base);
        VirtualProtect(slot, 4, old, &old);
        return true;
    }
    return false;
}

// ---------------------------------------------------------------- 배너 (GDI 로 글자 그림 → 넘기기 직전 화면에만 얹음)
static SRWLOCK g_bannerLock = SRWLOCK_INIT;
static std::wstring g_bannerText;
static uint32_t g_bannerVer;
struct BannerPix { std::vector<uint32_t> pix; UINT w = 0, h = 0; uint32_t ver = 0xFFFFFFFF; UINT forW = 0, forH = 0; };
static BannerPix g_bp;
static void SetBanner(const wchar_t *t) {
    AcquireSRWLockExclusive(&g_bannerLock);
    g_bannerText = t ? t : L"";
    g_bannerVer++;
    ReleaseSRWLockExclusive(&g_bannerLock);
    LOG("배너: %s", W2U(t ? t : L"").c_str());
}
// v1.0.2: 오류 창 — 모드 기능이 꺼지는 까닭을 자세히 담은 창. 글자를 고르거나 [이 내용 복사] 로 통째로 복사해 댓글에 붙이게 함.
//  (게임 안에 그리는 판은 그리기 자체가 고장 난 경우(셰이더·GDI+)에 못 띄우므로, 윈도우 창으로 따로 띄움 — 게임은 그대로 돎)
static std::string g_gpuName, g_gpuDriver;
static UINT g_gpuVendor = 0, g_gpuDevId = 0;   // v1.1.1: 그래픽 탭 DLSS 칸 (FSR 을 골라 DLSS 프레임 생성을 안 올렸을 때 RTX 40 이상인지)
static SRWLOCK g_errLock = SRWLOCK_INIT;
static std::string g_errText;          // 지금까지 모인 오류 (여러 개면 이어 붙임)
static std::string g_errShown;         // 띄운 코드 |A|B|
static std::string g_errHead, g_errSub; // 창 위 두 줄: 첫 오류의 코드·요약 / 오류 개수
static HWND g_errWnd = nullptr;
static std::atomic<bool> g_errThread{false};
static std::wstring U2W(const std::string &u) {
    int n = MultiByteToWideChar(CP_UTF8, 0, u.c_str(), -1, nullptr, 0);
    std::wstring w(n > 0 ? n - 1 : 0, L'\0');
    if (n > 1) MultiByteToWideChar(CP_UTF8, 0, u.c_str(), -1, &w[0], n);
    return w;
}
static std::string WinVerStr() {
    typedef LONG(WINAPI * PFN_RtlGetVersion)(OSVERSIONINFOW *);
    auto f = (PFN_RtlGetVersion)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion");
    OSVERSIONINFOW v = {}; v.dwOSVersionInfoSize = sizeof(v);
    if (!f || f(&v) != 0) return "알 수 없음";
    return Fmt("Windows %s (빌드 %lu)", v.dwBuildNumber >= 22000 ? "11" : "10", v.dwBuildNumber);
}
static bool GameHas(const wchar_t *n) { return GetFileAttributesW((g_gameDir + n).c_str()) != INVALID_FILE_ATTRIBUTES; }
static std::string ModsStr() {
    std::string s;
    auto add = [&](const char *n) { if (!s.empty()) s += ", "; s += n; };
    if (GameHas(L"dxgi.dll") && (GameHas(L"SAN14Mods") || GameHas(L"SAN14_ModPack.dll"))) add("통합패치");
    if (GameHas(L"SeasonSync.dll") || GameHas(L"_SAN14_SeasonMap_installed.txt")) {
        HMODULE m = GetModuleHandleW((g_gameDir + L"d3d11.dll").c_str());
        add(m && GetProcAddress(m, "SeasonGfx_Params") ? "계절 맵(새 엔진)" : GameHas(L"d3dx.ini") ? "계절 맵(예전 엔진 3DMigoto)" : "계절 맵");
    }
    if (GameHas(L"d3d11_chain.dll")) add("2D");
    if (GameHas(L"SAN14_Condition.dll")) add("기색");
    if (GameHas(L"dinput8.dll") && GameHas(L"AI_TacticsMod")) add("AI 모드");
    if (GameHas(L"version.dll") && GameHas(L"SAN14CE_MapExpand.ini")) add("맵 확장");
    if (GameHas(L"ReShade.ini") || GameHas(L"reshade-shaders")) add("ReShade(남은 파일 포함)");
    return s.empty() ? "없음" : s;
}
static std::string SettingsStr() {
    HANDLE h = CreateFileW((g_gameDir + L"SAN14_DLSS\\설정.txt").c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return "설정 파일 없음(기본값)";
    char b[2048]; DWORD n = 0; ReadFile(h, b, sizeof(b) - 1, &n, nullptr); CloseHandle(h); b[n] = 0;
    std::string s, line;
    for (DWORD i = 0; i <= n; i++) {
        char c = i < n ? b[i] : '\n';
        if (c == '\r') continue;
        if (c == '\n') { if (!line.empty() && line[0] != '#') { if (!s.empty()) s += ' '; s += line; } line.clear(); }
        else line += c;
    }
    return s.empty() ? "비어 있음" : s;
}
static HWND ErrOwnerWnd();          // 아래 (대리 화면판 정의 뒤)
static std::string ErrScreenStr();
static LRESULT CALLBACK ErrWndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_COMMAND:
        if (LOWORD(w) == 101) {   // 복사
            HWND e = GetDlgItem(h, 100);
            int n = GetWindowTextLengthW(e);
            std::wstring t(n + 1, L'\0'); GetWindowTextW(e, &t[0], n + 1); t.resize(n);
            if (OpenClipboard(h)) {
                EmptyClipboard();
                HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, (t.size() + 1) * sizeof(wchar_t));
                if (g) { memcpy(GlobalLock(g), t.c_str(), (t.size() + 1) * sizeof(wchar_t)); GlobalUnlock(g); SetClipboardData(CF_UNICODETEXT, g); }
                CloseClipboard();
                SetDlgItemTextW(h, 101, L"복사했습니다 — 댓글에 붙여 넣기(Ctrl+V)");
            }
        } else if (LOWORD(w) == 102) {
            ShellExecuteW(nullptr, L"open", (g_gameDir + L"SAN14_기록\\DLSS_기록").c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        } else if (LOWORD(w) == 103) DestroyWindow(h);
        return 0;
    case WM_APP + 7: {   // 새 오류가 더해짐
        std::string t, hd, sub; AcquireSRWLockShared(&g_errLock); t = g_errText; hd = g_errHead; sub = g_errSub; ReleaseSRWLockShared(&g_errLock);
        SetDlgItemTextW(h, 104, U2W(hd).c_str());
        SetDlgItemTextW(h, 105, U2W(sub).c_str());
        std::wstring wt = U2W(t);
        for (size_t i = 0; (i = wt.find(L'\n', i)) != std::wstring::npos; i += 2) wt.insert(i, L"\r");
        SetDlgItemTextW(h, 100, wt.c_str());
        SetDlgItemTextW(h, 101, L"이 내용 복사");
        return 0;
    }
    case WM_CTLCOLORSTATIC: {
        HDC dc = (HDC)w;
        if ((HWND)l == GetDlgItem(h, 104)) SetTextColor(dc, RGB(180, 40, 40));
        SetBkColor(dc, GetSysColor(COLOR_WINDOW));
        return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
    }
    case WM_DESTROY: g_errWnd = nullptr; PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
static DWORD WINAPI ErrThread(void *) {
    typedef BOOL(WINAPI * PFN_SetCtx)(HANDLE);
    if (auto f = (PFN_SetCtx)GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetThreadDpiAwarenessContext")) f((HANDLE)-4);   // 또렷하게 (모니터별 DPI)
    WNDCLASSW wc = {};
    wc.lpfnWndProc = ErrWndProc; wc.hInstance = g_self; wc.lpszClassName = L"SAN14FG_Err";
    wc.hbrBackground = GetSysColorBrush(COLOR_WINDOW); wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    RegisterClassW(&wc);
    HDC sdc = GetDC(nullptr); int dpi = GetDeviceCaps(sdc, LOGPIXELSY); ReleaseDC(nullptr, sdc);
    auto S = [&](int v) { return MulDiv(v, dpi, 96); };
    int W = S(780), H = S(520);
    RECT wa; SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    (void)ErrOwnerWnd;   // 게임 창을 주인으로 두지 않음 (주인이 다른 스레드면 입력 줄이 묶여 게임이 기다릴 수 있음) — 맨 위 + 작업 표시줄에 보임
    HWND owner = nullptr;
    HWND h = CreateWindowExW(WS_EX_TOPMOST | WS_EX_APPWINDOW, L"SAN14FG_Err", L"프레임 생성 모드 오류", WS_CAPTION | WS_SYSMENU | WS_POPUP,
                             wa.left + (wa.right - wa.left - W) / 2, wa.top + (wa.bottom - wa.top - H) / 2, W, H, owner, nullptr, g_self, nullptr);
    if (!h) { g_errThread = false; return 0; }
    g_errWnd = h;
    HFONT f1 = CreateFontW(-S(15), 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Malgun Gothic");
    HFONT f2 = CreateFontW(-S(13), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Malgun Gothic");
    RECT cr; GetClientRect(h, &cr);
    int cw = cr.right, ch = cr.bottom, m = S(16), bh = S(34);
    HWND t1 = CreateWindowW(L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_ENDELLIPSIS, m, m, cw - 2 * m, S(22), h, (HMENU)104, g_self, nullptr);
    HWND t2 = CreateWindowW(L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_ENDELLIPSIS, m, m + S(26), cw - 2 * m, S(20), h, (HMENU)105, g_self, nullptr);
    int ey = m + S(54), eh = ch - ey - m - bh - S(10);
    HWND e = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL, m, ey, cw - 2 * m, eh, h, (HMENU)100, g_self, nullptr);
    int by = ch - m - bh;
    HWND b1 = CreateWindowW(L"BUTTON", L"이 내용 복사", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON, m, by, S(330), bh, h, (HMENU)101, g_self, nullptr);
    HWND b2 = CreateWindowW(L"BUTTON", L"기록 폴더 열기", WS_CHILD | WS_VISIBLE, m + S(340), by, S(150), bh, h, (HMENU)102, g_self, nullptr);
    HWND b3 = CreateWindowW(L"BUTTON", L"닫기", WS_CHILD | WS_VISIBLE, cw - m - S(110), by, S(110), bh, h, (HMENU)103, g_self, nullptr);
    SendMessageW(t1, WM_SETFONT, (WPARAM)f1, TRUE);
    for (HWND c : {t2, e, b1, b2, b3}) SendMessageW(c, WM_SETFONT, (WPARAM)f2, TRUE);
    SendMessageW(h, WM_APP + 7, 0, 0);
    ShowWindow(h, SW_SHOW);
    SetForegroundWindow(h);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) { if (!IsDialogMessageW(h, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); } }
    DeleteObject(f1); DeleteObject(f2);
    g_errThread = false;
    return 0;
}
static int g_errCount = 0;
static void Notice(const char *code, const std::string &msg, int = 0) {
    AcquireSRWLockExclusive(&g_errLock);
    bool dup = g_errShown.find(std::string("|") + code + "|") != std::string::npos;
    if (!dup) {
        g_errShown += std::string("|") + code + "|";
        SYSTEMTIME st; GetLocalTime(&st);
        auto nt = (IMAGE_NT_HEADERS64 *)(g_exeBase + ((IMAGE_DOS_HEADER *)g_exe)->e_lfanew);
        g_errCount++;
        std::string sum = msg, det;
        size_t nl = msg.find('\n');
        if (nl != std::string::npos) { sum = msg.substr(0, nl); det = msg.substr(nl + 1); }
        if (g_errCount == 1) g_errHead = std::string("[") + code + "] " + sum;
        g_errSub = g_errCount == 1 ? "아래 내용 전체가 원인 확인용입니다 — [이 내용 복사]" : Fmt("오류 %d개 — 아래 내용 전체를 [이 내용 복사]", g_errCount);
        std::string t = std::string("[프레임 생성 모드 오류 ") + code + "] " + sum + "\n";
        if (!det.empty()) { t += det; if (det.back() != '\n') t += "\n"; }
        t += std::string("· 모드: ") + LAYER_VERSION + "\n";
        t += Fmt("· 게임 판: %s (실행 파일 %08X)\n", g_exeOk ? "11월 5일 업데이트판" : "다른 판", (unsigned)nt->FileHeader.TimeDateStamp);
        t += "· 윈도우: " + WinVerStr() + "\n";
        t += "· 그래픽카드: " + (g_gpuName.empty() ? std::string("아직 모름") : g_gpuName) + (g_gpuDriver.empty() ? "" : " · 드라이버 " + g_gpuDriver) + "\n";
        t += ErrScreenStr();
        t += "· 함께 깔린 모드: " + ModsStr() + "\n";
        t += "· 설정: " + SettingsStr() + "\n";
        t += Fmt("· 때: %04u-%02u-%02u %02u:%02u:%02u\n", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
        t += "· 기록: 게임 폴더\\SAN14_기록\\DLSS_기록\\평소_최근\\기록.log\n";
        g_errText += (g_errText.empty() ? "" : "\n") + t;
    }
    ReleaseSRWLockExclusive(&g_errLock);
    if (dup) return;
    LOG("오류 창 [%s] %s", code, msg.c_str());
    if (g_errWnd) PostMessageW(g_errWnd, WM_APP + 7, 0, 0);
    else if (!g_errThread.exchange(true)) { HANDLE th = CreateThread(nullptr, 0, ErrThread, nullptr, 0, nullptr); if (th) CloseHandle(th); else g_errThread = false; }
}
static void NoticeTick() {}
static std::string ErrSwapStr();   // 아래
// v1.0.2: 셰이더 컴파일러 — 윈도우 것이 없으면 게임 폴더 것(삼국지14 가 d3dcompiler_46 을 같이 깖)
static HMODULE LoadCompiler() {
    static HMODULE m = nullptr;
    static bool tried = false;
    if (tried) return m;
    tried = true;
    const std::wstring cands[] = {std::wstring(g_sysDir) + L"\\d3dcompiler_47.dll", g_gameDir + L"d3dcompiler_47.dll", g_gameDir + L"d3dcompiler_46.dll"};
    for (auto &c : cands) {
        m = LoadLibraryW(c.c_str());
        if (m && GetProcAddress(m, "D3DCompile")) { LOG("셰이더 컴파일러: %s", W2U(c).c_str()); return m; }
        m = nullptr;
    }
    LOG("셰이더 컴파일러를 못 찾음 (윈도우 d3dcompiler_47·게임 폴더 d3dcompiler_46 모두 없음)");
    return nullptr;
}
static void RenderBanner(UINT bbW, UINT bbH) {
    std::wstring text;
    uint32_t ver;
    AcquireSRWLockShared(&g_bannerLock);
    text = g_bannerText; ver = g_bannerVer;
    ReleaseSRWLockShared(&g_bannerLock);
    if (ver == g_bp.ver && bbW == g_bp.forW && bbH == g_bp.forH) return;
    g_bp.ver = ver; g_bp.forW = bbW; g_bp.forH = bbH;
    g_bp.pix.clear(); g_bp.w = g_bp.h = 0;
    if (text.empty() || bbW < 200 || bbH < 100) return;
    UINT h = std::max(40u, bbH / 18), w = std::min(bbW - 20, (UINT)(bbW * 0.66));
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader); bi.bmiHeader.biWidth = (LONG)w; bi.bmiHeader.biHeight = -(LONG)h;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    void *bits = nullptr;
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bmp || !bits) { if (bmp) DeleteObject(bmp); DeleteDC(dc); return; }
    HGDIOBJ ob = SelectObject(dc, bmp);
    for (UINT i = 0; i < w * h; i++) ((uint32_t *)bits)[i] = 0x00202020;
    HFONT f = CreateFontW(-(int)(h * 0.46), 0, 0, 0, FW_BOLD, 0, 0, 0, HANGEUL_CHARSET, OUT_DEFAULT_PRECIS,
                          CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Malgun Gothic");
    HGDIOBJ of = SelectObject(dc, f);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 236, 140));
    RECT rc = {0, 0, (LONG)w, (LONG)h};
    DrawTextW(dc, text.c_str(), -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    GdiFlush();
    g_bp.pix.assign((uint32_t *)bits, (uint32_t *)bits + (size_t)w * h);
    for (auto &px : g_bp.pix) px |= 0xFF000000u;
    g_bp.w = w; g_bp.h = h;
    SelectObject(dc, of); DeleteObject(f);
    SelectObject(dc, ob); DeleteObject(bmp); DeleteDC(dc);
}
static bool IsRGBA(DXGI_FORMAT f) {
    return f == DXGI_FORMAT_R8G8B8A8_UNORM || f == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || f == DXGI_FORMAT_R8G8B8A8_TYPELESS;
}
static bool Is8888(DXGI_FORMAT f) {
    return IsRGBA(f) || f == DXGI_FORMAT_B8G8R8A8_UNORM || f == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB ||
           f == DXGI_FORMAT_B8G8R8A8_TYPELESS || f == DXGI_FORMAT_B8G8R8X8_UNORM;
}

// ---------------------------------------------------------------- 연결 상태 (게임 DX11 장치 ↔ 우리 DX12 장치)
struct Link {
    ID3D11Device *dev = nullptr;
    ID3D11Device5 *dev5 = nullptr;
    ID3D11DeviceContext *imm = nullptr;
    ID3D11DeviceContext3 *imm3 = nullptr;
    ID3D11DeviceContext4 *imm4 = nullptr;
    LUID luid = {};
    IDXGIFactory4 *fac = nullptr;
    IDXGIAdapter1 *adp = nullptr;
    ID3D12Device *d12 = nullptr;
    ID3D12CommandQueue *q = nullptr;
    ID3D12Fence *fReady12 = nullptr, *fDone12 = nullptr;
    ID3D11Fence *fReady11 = nullptr, *fDone11 = nullptr;
    HANDLE evRender = nullptr, evTest = nullptr;
    uint64_t val = 0;
    UINT64 tsFreq = 0;
    bool ok = false;
    std::string why;
    // 원본 함수
    HRESULT(STDMETHODCALLTYPE *createTex2D)(ID3D11Device *, const D3D11_TEXTURE2D_DESC *, const D3D11_SUBRESOURCE_DATA *, ID3D11Texture2D **) = nullptr;
};
static Link g_L;
static ModImg g_imgDxgi, g_imgD3D11;
static IHook g_hCSC, g_hCSCH;
typedef HRESULT(STDMETHODCALLTYPE *PFN_CSC)(IDXGIFactory *, IUnknown *, DXGI_SWAP_CHAIN_DESC *, IDXGISwapChain **);
typedef HRESULT(STDMETHODCALLTYPE *PFN_CSCH)(IDXGIFactory2 *, IUnknown *, HWND, const DXGI_SWAP_CHAIN_DESC1 *,
                                             const DXGI_SWAP_CHAIN_FULLSCREEN_DESC *, IDXGIOutput *, IDXGISwapChain1 **);
typedef HRESULT(STDMETHODCALLTYPE *PFN_PRESENT)(IDXGISwapChain *, UINT, UINT);
static PFN_CSCH g_pristineCSCH;
static DWORD g_tlsInside = TLS_OUT_OF_INDEXES;
struct Inside {
    Inside() { TlsSetValue(g_tlsInside, (void *)1); }
    ~Inside() { TlsSetValue(g_tlsInside, nullptr); }
};
static bool IsInside() { return g_tlsInside != TLS_OUT_OF_INDEXES && TlsGetValue(g_tlsInside) != nullptr; }

static bool CpuWait(ID3D12Fence *f, uint64_t v, HANDLE ev, DWORD ms = 3000) {
    if (!f || !v) return true;
    if (f->GetCompletedValue() >= v) return true;
    if (FAILED(f->SetEventOnCompletion(v, ev))) return false;
    if (WaitForSingleObject(ev, ms) != WAIT_OBJECT_0) {
        LOG("경고: DX12 펜스 %llu 를 %u ms 동안 못 기다림 (지금 %llu)", (unsigned long long)v, ms,
            (unsigned long long)f->GetCompletedValue());
        return false;
    }
    return true;
}
static ID3D12Resource *MkBuf(UINT64 size, D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES st) {
    D3D12_HEAP_PROPERTIES hp = {};
    hp.Type = type;
    D3D12_RESOURCE_DESC rd = {};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    rd.Width = size; rd.Height = 1; rd.DepthOrArraySize = 1; rd.MipLevels = 1;
    rd.SampleDesc.Count = 1;
    rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ID3D12Resource *r = nullptr;
    if (FAILED(g_L.d12->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, st, nullptr, __uuidof(ID3D12Resource), (void **)&r)))
        return nullptr;
    return r;
}
static void Bar(ID3D12GraphicsCommandList *l, ID3D12Resource *r, D3D12_RESOURCE_STATES a, D3D12_RESOURCE_STATES b) {
    D3D12_RESOURCE_BARRIER br = {};
    br.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    br.Transition.pResource = r;
    br.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    br.Transition.StateBefore = a;
    br.Transition.StateAfter = b;
    l->ResourceBarrier(1, &br);
}
template <class T> static void SafeRel(T *&p) { if (p) { p->Release(); p = nullptr; } }

// 진짜 화면판 함수: 공용 함수표 칸을 게임 폴더의 다른 모드가 바꿔 뒀으면 그 모드를 건너뛰고 원본을 부름
// (그 모드는 대리 화면판 쪽에서 이미 걸려 있으므로 두 번 돌지 않게, DX12 화면판을 DX11 것으로 착각하지 않게)
static void *PickFn(void *obj, int slot, const char *what) {
    void *cur = (*(void ***)obj)[slot];
    if (InGameDirModule(cur)) {
        void *pri = Pristine(g_imgDxgi, obj, slot);
        static std::atomic<int> n{0};
        if (n++ < 8) LOG("진짜 화면판 %s 칸을 다른 모드(%s)가 바꿔 둠 → %s", what, ModOf(cur).c_str(), pri ? "원본으로 부름" : "원본을 못 찾아 그대로 부름");
        if (pri) return pri;
    }
    return cur;
}
typedef HRESULT(STDMETHODCALLTYPE *PFN_RESIZE)(IDXGISwapChain *, UINT, UINT, UINT, DXGI_FORMAT, UINT);
typedef HRESULT(STDMETHODCALLTYPE *PFN_SETFS)(IDXGISwapChain *, BOOL, IDXGIOutput *);

// ---------------------------------------------------------------- 시험 상태 · 프레임 기록
// 11단계: 프레임마다 끊김 원인 몫 (stutter.inc 가 채움)
enum { SA_SH = 0, SA_TEX, SA_BUF, SA_IL, SA_UPD, SA_MAP, SA_OTH, SA_N };
struct SaFrame { float ms[SA_N]; uint16_t n[SA_N]; float texMB, ioKB; };
struct FrameRec { double t; float dt, ourUs, presUs; uint8_t mode, phase; int32_t hr; uint8_t fg, pres, valid; SaFrame sa; };
static SRWLOCK g_frLock = SRWLOCK_INIT;
static std::vector<FrameRec> g_frames;
static std::vector<float> g_copyUs[3];  // 방식별 (1 바로, 2 옮겨 담기)
static std::atomic<int> g_phase{0};
static std::atomic<bool> g_wantB{false}, g_switchFailed{false}, g_testStarted{false}, g_testDone{false};
#ifdef SAN14_RELEASE
static constexpr bool g_keepMode = true;   // 정식판: 늘 켜 둠 — 시험 갈래는 컴파일러가 통째로 뺌
#else
static bool g_keepMode = false;  // SAN14_DLSS\keep.txt 가 있으면: 시험 없이 늘 켜 둠 (프레임 생성 켬, 표시 안 지움)
#endif
static std::atomic<int> g_bVar{1};  // B 방식: 1 바로(가짜 화면을 DX12 가 읽음, DX11 이 복사 끝날 때까지 기다림), 2 옮겨 담기(DX11 이 공유 텍스처에 복사)
static std::atomic<int> g_resizeCalls{0}, g_fsCalls{0}, g_occluded{0};
static double g_lastPresentT;

struct DiagReq {
    ID3D12Resource *rbFake = nullptr, *rbPre = nullptr, *rbAfter = nullptr;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fpFake = {}, fpBuf = {};
    UINT w = 0, h = 0;
    DXGI_FORMAT fmt = DXGI_FORMAT_UNKNOWN;
    uint64_t doneVal = 0;
    ID3D12Resource *src = nullptr;  // 그 프레임에 DX12 가 읽은 원본
    std::atomic<int> state{0};  // 0 없음, 1 요청, 2 GPU 에 올림, 3 실패
    std::string why;
};
static DiagReq g_diag;

// ---------------------------------------------------------------- 대리 화면판
static const uint64_t kProxyMagic = 0x5057534458343153ull;  // 'S14XDSWP'
struct PrivData { GUID g; std::vector<uint8_t> data; IUnknown *unk; };
struct Proxy {
    void **vtbl;
    uint64_t magic;
    volatile LONG ref;
    IDXGIFactory *fac;          // 게임이 부른 팩토리 (GetParent 용)
    IUnknown *passedDev;        // 게임이 넘긴 장치 (GetDevice 용)
    ID3D11Device *dev;          // 진짜 DX11 장치
    HWND hwnd;
    DXGI_SWAP_CHAIN_DESC desc;  // 게임에 보여 주는 설명
    int mode;                   // 0 지금 방식(A), 1 DX12(B)
    bool canB;
    std::string noB;
    // 가짜 화면 (게임이 그리는 곳)
    ID3D11Texture2D *fake;
    ID3D12Resource *fake12;       // B1: 가짜 화면 자체를 DX12 에서 바로 엶
    ID3D11Texture2D *xfer[2];     // B2: DX11 이 넘기기 때 복사해 두는 공유 텍스처 2장 (번갈아)
    ID3D12Resource *xfer12[2];
    // A
    IDXGISwapChain *nat;
    ID3D11Texture2D *natBuf;
    // B
    IDXGISwapChain3 *real;        // 진짜(원래) 화면판
    IDXGISwapChain3 *slSwap;      // 스트림라인 대리 화면판 (있으면 Present·GetBuffer·ResizeBuffers·전체화면은 이걸로)
    bool realBorrowed;            // real 은 스트림라인에서 받은 원래 화면판(참조 1개를 우리가 가짐 → 대리보다 먼저 놓음)
    volatile LONG fsBusy;         // 전체 화면 바꾸는 중이면 1 (그동안 넘기기 건너뜀)
    ID3D12Resource *buf[8];
    UINT nbuf;
    UINT outW, outH;              // 8단계: 진짜 화면판 크기 (게임 그림보다 크면 DLSS 로 키워 넘김)
    DXGI_FORMAT realFmt;
    UINT realFlags;
    PFN_PRESENT presFn, presFnA;
    ID3D12CommandAllocator *alloc[3];
    ID3D12GraphicsCommandList *list;
    ID3D12CommandAllocator *allocPost;
    ID3D12GraphicsCommandList *listPost;
    ID3D12QueryHeap *qh;
    ID3D12Resource *tsRb;
    ID3D12Resource *upl[3];
    UINT64 uplCap[3];
    uint32_t uplVer[3];
    ID3D11Texture2D *bannerTex;   // A: 배너 그림을 한 번만 올려 두고 GPU 복사만
    uint32_t bannerTexVer;
    uint64_t slotVal[3];
    int slotVar[3];
    bool bInit;
    uint64_t frameNo;
    int lastVar, prevVar;
    DXGI_RGBA bg;
    std::vector<PrivData> *priv;
    void **seenVt;
    // v1.0.1: 우리 아래에서 게임 화면판을 감싼 모드(계절 맵 예전 엔진 = 3DMigoto, 계절 맵 새 엔진)가 있으면
    //  DX12 로 바꿀 때 그 감싼 화면판을 버리지 않고 숨은 창에 살려 두고, 게임이 넘길 때마다 그쪽 Present 를 대신 불러 줌
    //  (그 모드는 Present 안에서 그 프레임 일 — 계절 맵은 '몇 월' 값 — 을 하므로, 버리면 땅이 통째로 안 그려져 바다만 보였음)
    bool belowKeep;               // 감싼 모드가 살려 둘 대상인지
    std::string below;            // 감싼 모듈 (없으면 빈칸)
    IDXGISwapChain *keep;         // 숨은 창의 감싼 화면판
    HWND keepWnd;
    uint64_t keepPres, keepFail;
};
static SRWLOCK g_pxLock = SRWLOCK_INIT;
struct PxLk { PxLk() { AcquireSRWLockExclusive(&g_pxLock); } ~PxLk() { ReleaseSRWLockExclusive(&g_pxLock); } };
static void *g_vt[64];
static Proxy *volatile g_px;
static HWND ErrOwnerWnd() { Proxy *p = g_px; return p ? p->hwnd : nullptr; }
static std::string ErrSwapStr() {
    Proxy *p = g_px;
    if (!p) return Fmt("· 게임 화면판: 못 가져옴 (화면판 만들기 받은 %d번, 넘긴 %d번)", g_cscCalls.load(), g_cscPass.load());
    return Fmt("· 게임 화면판: 가져옴, 방식 %s%s", p->mode == 1 ? "DX12" : "지금 방식(DX11)", p->mode == 1 ? "" : (" — " + p->noB).c_str());
}
static std::string ErrScreenStr() {
    Proxy *p = g_px;
    if (!p) return "· 게임 화면: 아직 못 받음 (게임 화면판을 우리 쪽으로 못 가져옴)\n";
    return Fmt("· 게임 화면: %ux%u %s, 방식 %s\n", p->desc.BufferDesc.Width, p->desc.BufferDesc.Height, p->desc.Windowed ? "창" : "전체 화면", p->mode == 1 ? "DX12" : "지금 방식(DX11)");
}
static std::atomic<int> g_callCount[64];
static void NoteCall(Proxy *p, int slot, void *ret) {
    if (slot < 0 || slot >= 64) return;
    int n = g_callCount[slot]++;
    if (n < 3) LOG("대리 화면판 칸 %d 호출 (부른 곳 %s)", slot, ModOf(ret).c_str());
    if (p && p->vtbl != p->seenVt) {
        LOG("대리 화면판 함수표가 바뀜: %s → %s (Present 칸 %s) — 다른 모드가 사본을 넣은 것", ModOf(p->seenVt).c_str(),
            ModOf(p->vtbl).c_str(), ModOf(p->vtbl[SC_Present]).c_str());
        p->seenVt = p->vtbl;
    }
}
static IDXGISwapChain *ActRef(Proxy *p) {
    AcquireSRWLockShared(&g_pxLock);
    IDXGISwapChain *a = p->mode == 1 ? (IDXGISwapChain *)p->real : p->nat;
    if (a) a->AddRef();
    ReleaseSRWLockShared(&g_pxLock);
    return a;
}
static IDXGISwapChain3 *Hooked(Proxy *p) { return p->slSwap ? p->slSwap : p->real; }
static DXGI_FORMAT FlipFormat(DXGI_FORMAT f) {
    switch (f) {
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_UNORM;
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: case DXGI_FORMAT_B8G8R8A8_TYPELESS: case DXGI_FORMAT_B8G8R8X8_UNORM:
        return DXGI_FORMAT_B8G8R8A8_UNORM;
    case DXGI_FORMAT_R10G10B10A2_TYPELESS: return DXGI_FORMAT_R10G10B10A2_UNORM;
    case DXGI_FORMAT_R16G16B16A16_TYPELESS: return DXGI_FORMAT_R16G16B16A16_FLOAT;
    default: return f;
    }
}
static std::string DescStr(const DXGI_SWAP_CHAIN_DESC &d) {
    return Fmt("%ux%u 형식%d 주사율%u/%u 다중샘플%u/%u 사용0x%x 버퍼%u 창모드%d 방식%d 플래그0x%x 창%p", d.BufferDesc.Width,
               d.BufferDesc.Height, (int)d.BufferDesc.Format, d.BufferDesc.RefreshRate.Numerator,
               d.BufferDesc.RefreshRate.Denominator, d.SampleDesc.Count, d.SampleDesc.Quality, d.BufferUsage,
               d.BufferCount, d.Windowed, (int)d.SwapEffect, d.Flags, (void *)d.OutputWindow);
}

// 가짜 화면 만들기 (공유 텍스처 → DX12 에서 바로 열기) + 옮겨 담기용 공유 텍스처 2장
static void DropFake(Proxy *p) {
    SafeRel(p->fake12);
    SafeRel(p->fake);
    for (int k = 0; k < 2; k++) { SafeRel(p->xfer12[k]); SafeRel(p->xfer[k]); }
}
static bool MakeShared(Proxy *p, const D3D11_TEXTURE2D_DESC &base, DXGI_FORMAT fmt, UINT bind, ID3D11Texture2D **t11,
                       ID3D12Resource **t12, std::string &why) {
    D3D11_TEXTURE2D_DESC sd = base;
    sd.Format = fmt;
    sd.BindFlags = bind;
    sd.MiscFlags = base.MiscFlags | D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
    HRESULT hr = g_L.createTex2D(p->dev, &sd, nullptr, t11);
    if (FAILED(hr)) { why = Fmt("공유 텍스처(형식%d) 만들기 실패 %s", (int)fmt, HrStr(hr).c_str()); *t11 = nullptr; return false; }
    IDXGIResource1 *r1 = nullptr;
    HANDLE h = nullptr;
    hr = (*t11)->QueryInterface(__uuidof(IDXGIResource1), (void **)&r1);
    if (SUCCEEDED(hr)) hr = r1->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, nullptr, &h);
    SafeRel(r1);
    if (SUCCEEDED(hr)) hr = g_L.d12->OpenSharedHandle(h, __uuidof(ID3D12Resource), (void **)t12);
    if (h) CloseHandle(h);
    if (FAILED(hr)) { why = Fmt("공유 텍스처(형식%d)를 DX12 에서 못 엶 %s", (int)fmt, HrStr(hr).c_str()); SafeRel(*t11); *t12 = nullptr; return false; }
    return true;
}
static HRESULT CreateFake(Proxy *p) {
    DropFake(p);
    const DXGI_SWAP_CHAIN_DESC &d = p->desc;
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = d.BufferDesc.Width; td.Height = d.BufferDesc.Height;
    td.MipLevels = 1; td.ArraySize = 1;
    td.Format = d.BufferDesc.Format;
    td.SampleDesc = d.SampleDesc;
    if (!td.SampleDesc.Count) td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    if (d.BufferUsage & DXGI_USAGE_RENDER_TARGET_OUTPUT) td.BindFlags |= D3D11_BIND_RENDER_TARGET;
    if (d.BufferUsage & DXGI_USAGE_SHADER_INPUT) td.BindFlags |= D3D11_BIND_SHADER_RESOURCE;
    if (d.BufferUsage & DXGI_USAGE_UNORDERED_ACCESS) td.BindFlags |= D3D11_BIND_UNORDERED_ACCESS;
    if (!td.BindFlags) td.BindFlags = D3D11_BIND_RENDER_TARGET;
    bool gdi = (d.Flags & DXGI_SWAP_CHAIN_FLAG_GDI_COMPATIBLE) != 0;
    if (gdi) td.MiscFlags |= D3D11_RESOURCE_MISC_GDI_COMPATIBLE;
    p->canB = false;
    p->noB.clear();
    std::string why;
    if (td.SampleDesc.Count == 1 && !gdi && g_L.ok) {
        if (!MakeShared(p, td, td.Format, td.BindFlags, &p->fake, &p->fake12, why)) {
            LOG("가짜 화면을 공유로 못 만듦 (%s) → 옮겨 담기(B2)만 씀", why.c_str());
            p->noB = why;
        }
        D3D11_TEXTURE2D_DESC xd = td;
        xd.MiscFlags = 0;
        bool xok = true;
        for (int k = 0; k < 2 && xok; k++) {
            std::string w2;
            if (!MakeShared(p, xd, td.Format, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET, &p->xfer[k], &p->xfer12[k], w2) &&
                !MakeShared(p, xd, FlipFormat(td.Format), D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET, &p->xfer[k], &p->xfer12[k], w2)) {
                xok = false;
                LOG("옮겨 담기 텍스처 못 만듦: %s", w2.c_str());
                if (p->noB.empty()) p->noB = w2; else p->noB += " / " + w2;
            }
        }
        if (!xok) for (int k = 0; k < 2; k++) { SafeRel(p->xfer12[k]); SafeRel(p->xfer[k]); }
        p->canB = p->fake12 || p->xfer12[0];
        if (!p->fake) {
            HRESULT hr = g_L.createTex2D(p->dev, &td, nullptr, &p->fake);
            if (FAILED(hr)) return hr;
        }
        return S_OK;
    }
    if (td.SampleDesc.Count != 1) p->noB = Fmt("다중 샘플(%u) 화면이라 DX12 넘기기 안 함", td.SampleDesc.Count);
    else if (!g_L.ok) p->noB = "DX12 장치 없음: " + g_L.why;
    else p->noB = "GDI 호환 화면이라 DX12 넘기기 안 함";
    return g_L.createTex2D(p->dev, &td, nullptr, &p->fake);
}

// A: 지금 방식 화면판을 원래 함수로 만듦
// 화면판 객체의 함수표가 시스템 dxgi 밖에 있으면 누군가(아래 모드) 감싼 것
static std::string BelowWrapper(IDXGISwapChain *sc, bool &keepIt) {
    keepIt = false;
    if (!sc) return "";
    HMODULE m = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)*(void ***)sc, &m);
    HMODULE sysDxgi = GetModuleHandleW((std::wstring(g_sysDir) + L"\\dxgi.dll").c_str());
    if (!m || m == sysDxgi) return "";
    wchar_t path[MAX_PATH] = {};
    GetModuleFileNameW(m, path, MAX_PATH);
    std::wstring dir(path);
    size_t sl = dir.find_last_of(L"\\/");
    dir = sl == std::wstring::npos ? L"" : dir.substr(0, sl);
    bool migoto = !dir.empty() && GetFileAttributesW((dir + L"\\d3dx.ini").c_str()) != INVALID_FILE_ATTRIBUTES;
    bool season = GetProcAddress(m, "SeasonGfx_Params") != nullptr;
    keepIt = migoto || season;   // ReShade 같은 것은 살려 두면 숨은 창에 효과를 헛그려 일만 늘어 → 그대로 둠
    return W2U(path) + (season ? " (계절 맵 새 엔진)" : migoto ? " (3DMigoto — 계절 맵 예전 엔진 등)" : " (살려 둘 대상 아님)");
}
static LRESULT CALLBACK KeepWndProc(HWND h, UINT m, WPARAM w, LPARAM l) { return DefWindowProcW(h, m, w, l); }
// DX12 로 바꾼 뒤: 아래 모드가 감싼 화면판을 숨은 창에 하나 만들어 살려 둠 (게임 창은 DX12 가 씀)
static void MakeKeep(Proxy *p) {
    if (p->keep || !p->belowKeep) return;
    static ATOM cls = 0;
    if (!cls) {
        WNDCLASSW wc = {};
        wc.lpfnWndProc = KeepWndProc; wc.hInstance = g_self; wc.lpszClassName = L"SAN14DLSS_Keep";
        cls = RegisterClassW(&wc);
    }
    HWND w = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"SAN14DLSS_Keep", L"", WS_POPUP, 0, 0, 16, 16, nullptr, nullptr, g_self, nullptr);
    if (!w) { LOG("아래 모드 화면판 살려 두기 실패: 숨은 창 못 만듦 (오류 %lu)", GetLastError()); return; }
    DXGI_SWAP_CHAIN_DESC d = p->desc;   // 크기·형식은 게임 것 그대로 (그 모드가 해상도로 판단하는 일이 있어서)
    d.OutputWindow = w; d.Windowed = TRUE; d.SwapEffect = DXGI_SWAP_EFFECT_DISCARD; d.BufferCount = 1; d.Flags = 0;
    d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; d.SampleDesc.Count = 1; d.SampleDesc.Quality = 0;
    IDXGISwapChain *sc = nullptr;
    HRESULT hr;
    { Inside in; hr = ((PFN_CSC)g_hCSC.tramp)(p->fac, p->passedDev, &d, &sc); }
    if (FAILED(hr) || !sc) { LOG("아래 모드 화면판 살려 두기 실패: 만들기 %s", HrStr(hr).c_str()); PostMessageW(w, WM_CLOSE, 0, 0); return; }
    bool k = false;
    std::string who = BelowWrapper(sc, k);
    if (who.empty()) {   // 이번엔 아무도 안 감쌈 → 살려 둘 까닭 없음
        sc->Release(); PostMessageW(w, WM_CLOSE, 0, 0);
        LOG("아래 모드 화면판 살려 두기: 숨은 창 화면판은 감싸지지 않음 → 안 함");
        return;
    }
    p->keep = sc; p->keepWnd = w;
    LOG("아래 모드 화면판 살려 둠: 숨은 창 %ux%u, 감싼 모듈 %s → 게임이 넘길 때마다 그쪽 Present 를 대신 부름", d.BufferDesc.Width, d.BufferDesc.Height, who.c_str());
}
static void KeepPresent(Proxy *p) {
    if (!p->keep) return;
    HRESULT hr;
    { Inside in; hr = p->keep->Present(0, 0); }
    p->keepPres++;
    if (FAILED(hr)) p->keepFail++;
    if (p->keepPres <= 2 || (FAILED(hr) && p->keepFail <= 5)) LOG("아래 모드 화면판 Present %llu번째 → %s", (unsigned long long)p->keepPres, HrStr(hr).c_str());
}
static void DropKeep(Proxy *p) {
    if (p->keep) { ULONG r = p->keep->Release(); p->keep = nullptr; LOG("아래 모드 화면판 놓음 (Present %llu번, 실패 %llu, 남은 참조 %lu)", (unsigned long long)p->keepPres, (unsigned long long)p->keepFail, r); }
    if (p->keepWnd) { PostMessageW(p->keepWnd, WM_CLOSE, 0, 0); p->keepWnd = nullptr; }
}
static HRESULT CreateNative(Proxy *p) {
    DXGI_SWAP_CHAIN_DESC d = p->desc;
    IDXGISwapChain *sc = nullptr;
    HRESULT hr;
    { Inside in; hr = ((PFN_CSC)g_hCSC.tramp)(p->fac, p->passedDev, &d, &sc); }
    if (FAILED(hr)) return hr;
    ID3D11Texture2D *b = nullptr;
    hr = sc->GetBuffer(0, __uuidof(ID3D11Texture2D), (void **)&b);
    if (FAILED(hr)) { sc->Release(); return hr; }
    DXGI_SWAP_CHAIN_DESC got;
    if (SUCCEEDED(sc->GetDesc(&got))) {
        p->desc.BufferDesc.Width = got.BufferDesc.Width;
        p->desc.BufferDesc.Height = got.BufferDesc.Height;
        if (!p->desc.BufferCount) p->desc.BufferCount = got.BufferCount;
    }
    p->nat = sc;
    p->natBuf = b;
    p->presFnA = (PFN_PRESENT)PickFn(sc, SC_Present, "Present(A)");
    static bool logged;
    if (!logged) { logged = true; LOG("지금 방식 화면판 Present: %s", ModOf((void *)p->presFnA).c_str()); }
    {   // v1.0.1: 우리 아래에서 감쌌는지
        bool k = false;
        std::string who = BelowWrapper(sc, k);
        if (who != p->below || k != p->belowKeep) LOG("게임 화면판을 우리 아래에서 감싼 모드: %s", who.empty() ? "없음" : who.c_str());
        p->below = who; p->belowKeep = k;
    }
    return S_OK;
}
static void DropNative(Proxy *p) {
    SafeRel(p->natBuf);
    if (p->nat) {
        ULONG r = p->nat->Release();
        p->nat = nullptr;
        LOG("지금 방식 화면판 놓음 (남은 참조 %lu)", r);
    }
}

// B: DX12 플립 화면판
static bool InitB(Proxy *p) {
    if (p->bInit) return true;
    auto d = g_L.d12;
    for (int i = 0; i < 3; i++)
        if (FAILED(d->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, __uuidof(ID3D12CommandAllocator), (void **)&p->alloc[i]))) return false;
    if (FAILED(d->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, p->alloc[0], nullptr, __uuidof(ID3D12GraphicsCommandList), (void **)&p->list))) return false;
    p->list->Close();
    if (FAILED(d->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, __uuidof(ID3D12CommandAllocator), (void **)&p->allocPost))) return false;
    if (FAILED(d->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, p->allocPost, nullptr, __uuidof(ID3D12GraphicsCommandList), (void **)&p->listPost))) return false;
    p->listPost->Close();
    D3D12_QUERY_HEAP_DESC qd = {};
    qd.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
    qd.Count = 6;
    if (FAILED(d->CreateQueryHeap(&qd, __uuidof(ID3D12QueryHeap), (void **)&p->qh))) p->qh = nullptr;
    p->tsRb = MkBuf(64, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
    p->bInit = true;
    return true;
}
static void DropRealBuffers(Proxy *p) {
    for (UINT i = 0; i < 8; i++) SafeRel(p->buf[i]);
    p->nbuf = 0;
}
static HRESULT GetRealBuffers(Proxy *p) {
    DXGI_SWAP_CHAIN_DESC1 d1;
    HRESULT hr = p->real->GetDesc1(&d1);
    if (FAILED(hr)) return hr;
    p->nbuf = std::min<UINT>(d1.BufferCount, 8);
    for (UINT i = 0; i < p->nbuf; i++) {
        hr = Hooked(p)->GetBuffer(i, __uuidof(ID3D12Resource), (void **)&p->buf[i]);
        if (FAILED(hr)) return hr;
    }
    return S_OK;
}
#include "fg.inc"
#ifdef SAN14_MEASURE
#include "perf.inc"   // 14단계: 엔진 성능 측정 · 자동 시험 (평소엔 꺼짐)
#else
#include "perf_rel.inc"   // 정식판: 측정·자동 시험은 아예 안 넣음 — 기능이 쓰는 도움 함수만
#endif

static HRESULT CreateReal(Proxy *p) {
    if (!InitB(p)) return E_FAIL;
    const DXGI_SWAP_CHAIN_DESC &g = p->desc;
    DXGI_SWAP_CHAIN_DESC1 d1 = {};
    d1.Width = g.BufferDesc.Width; d1.Height = g.BufferDesc.Height;
    p->realFmt = FlipFormat(g.BufferDesc.Format);
    d1.Format = p->realFmt;
    d1.SampleDesc.Count = 1;
    d1.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    d1.BufferCount = std::max<UINT>(2, std::min<UINT>(g.BufferCount, 8));
    d1.Scaling = DXGI_SCALING_STRETCH;
    d1.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    d1.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    p->realFlags = g.Flags & DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
    d1.Flags = p->realFlags;
    DXGI_SWAP_CHAIN_FULLSCREEN_DESC fd = {};
    fd.RefreshRate = g.BufferDesc.RefreshRate;
    fd.ScanlineOrdering = g.BufferDesc.ScanlineOrdering;
    fd.Scaling = g.BufferDesc.Scaling;
    fd.Windowed = TRUE;
    IDXGISwapChain1 *s1 = nullptr;
    HRESULT hr = E_FAIL;
    p->slSwap = nullptr; p->real = nullptr; p->realBorrowed = false;
    int backend = FgDecideBackend();   // 7단계: DLSS(스트림라인 대리 화면판) / FSR(AMD 화면판) / 없음
    if (backend == 2) {
        // v1.1.1: 한 번 실패하면 바로 이 실행 내내 프레임 생성 없이 갔음 → 잠깐 쉬었다 3번까지 (게임이 화면판을 다시 만들 때 앞 화면판이 덜 풀린 경우 등)
        bool ok = false;
        for (int i = 0; i < 3 && !ok; i++) {
            if (i) { LOG("FSR 화면판 다시 만들어 봄 (%d번째)", i + 1); Sleep(150); }
            ok = FsrCreateSwap(p, &d1, &fd);
            if (!ok && g_ffx.tried && !g_ffx.ok) break;   // 파일을 못 불러온 건 다시 해도 같음
        }
        if (ok) g_fsrFail = 0;
        else {
            g_fsrFail = (g_ffx.tried && !g_ffx.ok) ? 4 : 5;
            g_fgBackend = (g_fg.slOk && g_fg.proxyFac && g_fg.dlssgOk) ? 1 : 0;
            LOG("FSR 화면판을 못 만들어 %s (%s)", g_fgBackend == 1 ? "DLSS 프레임 생성으로 바꿈" : "프레임 생성 없이 진행", g_fsr.why.c_str());
            g_fsrNoticeWant = true;   // 오류 창은 첫 넘기기 뒤
        }
    }
    if (!p->slSwap && g_fg.slOk && g_fg.proxyFac && g_fgBackend != 2) {
        { Inside in; hr = g_fg.proxyFac->CreateSwapChainForHwnd(g_L.q, p->hwnd, &d1, &fd, nullptr, &s1); }
        LOG("스트림라인 대리 팩토리로 화면판 만들기 → %s", HrStr(hr).c_str());
        if (SUCCEEDED(hr) && s1) {
            hr = s1->QueryInterface(__uuidof(IDXGISwapChain3), (void **)&p->slSwap);
            s1->Release(); s1 = nullptr;
            if (SUCCEEDED(hr) && p->slSwap) {
                IDXGISwapChain3 *nat = nullptr;
                sl::Result r = g_sl.getNative(p->slSwap, (void **)&nat);
                p->real = (r == sl::Result::eOk && nat) ? nat : p->slSwap;
                p->realBorrowed = true;
                LOG("스트림라인 대리 화면판 %p, 원래 화면판 %p (가져오기 %d)", (void *)p->slSwap, (void *)p->real, (int)r);
            } else {
                SafeRel(p->slSwap);
            }
        }
        if (!p->slSwap) LOG("스트림라인 화면판을 못 만들어 프레임 생성 없이 진행");
    }
    if (!p->slSwap) {
        {
            Inside in;
            PFN_CSCH fn = g_hCSCH.on ? (PFN_CSCH)g_hCSCH.tramp : g_pristineCSCH;
            if (fn) hr = fn((IDXGIFactory2 *)g_L.fac, g_L.q, p->hwnd, &d1, &fd, nullptr, &s1);
            else hr = g_L.fac->CreateSwapChainForHwnd(g_L.q, p->hwnd, &d1, &fd, nullptr, &s1);
        }
        if (FAILED(hr)) return hr;
        hr = s1->QueryInterface(__uuidof(IDXGISwapChain3), (void **)&p->real);
        s1->Release();
        if (FAILED(hr)) return hr;
    }
    g_L.fac->MakeWindowAssociation(p->hwnd, DXGI_MWA_NO_WINDOW_CHANGES | DXGI_MWA_NO_ALT_ENTER);
    hr = GetRealBuffers(p);
    if (FAILED(hr)) {
        DropRealBuffers(p);
        ReleaseSwapRefs(p);
        return hr;
    }
    if (p->slSwap) p->presFn = (PFN_PRESENT)(*(void ***)p->slSwap)[SC_Present];
    else p->presFn = (PFN_PRESENT)PickFn(p->real, SC_Present, "Present(B)");
    p->outW = d1.Width; p->outH = d1.Height;
    SrConfigure(p);
    LOG("DX12 플립 화면판 만듦: %ux%u 형식%d 버퍼%u 플래그0x%x, Present=%s", d1.Width, d1.Height, (int)d1.Format,
        d1.BufferCount, d1.Flags, ModOf((void *)p->presFn).c_str());
    {   // v1.1.1: 그래픽 탭에서 보일 것 (제보 대응 — 2배가 왜 회색인지, DLSS 칸을 고를 수 있는지)
        static bool told = false;
        if (!told) {
            told = true;
            bool dlssPick = g_fg.dlssgOk || (g_dlssgSkipped && g_gpuVendor == 0x10DE && g_gpuDevId >= 0x2600);
            LOG("그래픽 탭 미리 보기: 프레임 생성 2배 %s · 프레임 생성 방식 DLSS 칸 %s (장치 %04X:%04X)", FgAvail() ? "고를 수 있음" : ("회색 — " + W2U(FgUnavailWhy())).c_str(),
                dlssPick ? "고를 수 있음" : "회색", g_gpuVendor, g_gpuDevId);
        }
    }
    return S_OK;
}
static void WaitIdle12() {
    if (!g_L.q) return;
    uint64_t v = ++g_L.val;
    g_L.q->Signal(g_L.fDone12, v);
    CpuWait(g_L.fDone12, v, g_L.evRender, 5000);
}
// 플립 방식은 전체 화면 상태가 바뀐 뒤 ResizeBuffers 를 한 번 해 줘야 Present 가 됨 (S3-R1 시험: 안 하면 0x887A0001)
static HRESULT RealRebuffer(Proxy *p, const char *why) {
    if (p->mode != 1 || !p->real) return S_OK;
    WaitIdle12();
    FgPause(why);
    DropRealBuffers(p);
    UINT tw = 0, th = 0;
    SrDecideOut(p, tw, th);
    HRESULT hr = p->slSwap ? p->slSwap->ResizeBuffers(0, tw, th, p->realFmt, p->realFlags)
                           : ((PFN_RESIZE)PickFn(p->real, SC_ResizeBuffers, "ResizeBuffers(B)"))((IDXGISwapChain *)p->real, 0, tw, th, p->realFmt, p->realFlags);
    HRESULT h2 = GetRealBuffers(p);
    DXGI_SWAP_CHAIN_DESC1 d1 = {};
    if (SUCCEEDED(p->real->GetDesc1(&d1))) { p->outW = d1.Width; p->outH = d1.Height; }
    SrConfigure(p);
    HdrAfterResize(p);
    LOG("DX12 화면판 버퍼 다시 잡기 (%s) → %s / %s, 게임 그림 %ux%u, 화면판 %ux%u", why, HrStr(hr).c_str(), HrStr(h2).c_str(), p->desc.BufferDesc.Width,
        p->desc.BufferDesc.Height, p->outW, p->outH);
    return FAILED(hr) ? hr : h2;
}
// 8단계: 창 크기·전체 화면·DLAA 설정이 바뀌었으면 진짜 화면판을 맞춤 (넘긴 직후에 부름 — 다음 프레임은 새 크기로)
static void SrCheckOut(Proxy *p) {
    UINT tw = 0, th = 0;
    SrDecideOut(p, tw, th);
    bool dlaaChanged = (g_srDlaaWant.load() != 0) != (g_sr.mode == sl::DLSSMode::eDLAA) && !g_sr.upscale;
    if (tw == p->outW && th == p->outH && !dlaaChanged) return;
    WaitIdle12();
    if (tw != p->outW || th != p->outH) {
        g_fgBlock = 1;
        FgPause("창 크기 바뀜");
        DropRealBuffers(p);
        HRESULT hr = p->slSwap ? p->slSwap->ResizeBuffers(0, tw, th, p->realFmt, p->realFlags)
                               : ((PFN_RESIZE)PickFn(p->real, SC_ResizeBuffers, "ResizeBuffers(B)"))((IDXGISwapChain *)p->real, 0, tw, th, p->realFmt, p->realFlags);
        HRESULT h2 = GetRealBuffers(p);
        DXGI_SWAP_CHAIN_DESC1 d1 = {};
        if (SUCCEEDED(p->real->GetDesc1(&d1))) { p->outW = d1.Width; p->outH = d1.Height; }
        g_fgBlock = 0;
        HdrAfterResize(p);
        LOG("창 안쪽 크기가 바뀌어 진짜 화면판을 %ux%u 로 맞춤 → %s / %s", p->outW, p->outH, HrStr(hr).c_str(), HrStr(h2).c_str());
    }
    SrConfigure(p);
}
static bool SwitchToB(Proxy *p) {
    LOG("DX12 넘기기로 바꾸는 중");
    if (!p->canB) { LOG("DX12 로 못 바꿈: %s", p->noB.c_str()); return false; }
    BOOL fs = FALSE;
    if (p->nat) p->nat->GetFullscreenState(&fs, nullptr);
    if (fs) p->nat->SetFullscreenState(FALSE, nullptr);
    DropNative(p);
    g_L.imm3->Flush1(D3D11_CONTEXT_TYPE_ALL, nullptr);
    HRESULT hr = E_FAIL;
    for (int i = 0; i < 20; i++) {
        hr = CreateReal(p);
        if (SUCCEEDED(hr)) break;
        LOG("DX12 화면판 만들기 실패 %s (%d번째), 잠깐 뒤 다시", HrStr(hr).c_str(), i + 1);
        Sleep(50);
    }
    if (FAILED(hr)) {
        HRESULT h2 = CreateNative(p);
        LOG("DX12 화면판을 끝내 못 만들어 지금 방식으로 되돌림 (%s)", HrStr(h2).c_str());
        Notice("E-DX12-SWAP", "DX12 화면판을 못 만듦 — 프레임 생성·DLSS·HDR 꺼짐\n· DX12 화면판 만들기 20번 실패, 마지막 결과: " + HrText(hr) +
                                  "\n· 지금 방식(DX11) 화면판으로 되돌림: " + HrText(h2) + Fmt("\n· 게임 화면판: %ux%u 형식 %d 버퍼 %u 플래그 0x%x, 전체 화면 %d",
                                  p->desc.BufferDesc.Width, p->desc.BufferDesc.Height, (int)p->desc.BufferDesc.Format, p->desc.BufferCount, p->desc.Flags, (int)fs));
        return false;
    }
    p->mode = 1;
    if (fs) { p->real->SetFullscreenState(TRUE, nullptr); RealRebuffer(p, "전체 화면으로 시작"); }
    MakeKeep(p);   // v1.0.1
    return true;
}

// 배너를 B 화면판에 얹기 (올림 버퍼 → 화면판 일부)
static void BannerB(Proxy *p, int s, ID3D12Resource *dst, UINT bw, UINT bh) {
    RenderBanner(bw, bh);
    bool hdr = p->realFmt == DXGI_FORMAT_R10G10B10A2_UNORM;   // 9단계: HDR10 화면판이면 글자 밝기로 바꿔 올림
    if (!g_bp.w || !(Is8888(p->realFmt) || hdr)) return;
    UINT w = g_bp.w, h = g_bp.h;
    UINT pitch = (w * 4 + 255) & ~255u;
    UINT64 need = (UINT64)pitch * h;
    if (p->uplCap[s] < need) {
        SafeRel(p->upl[s]);
        p->upl[s] = MkBuf(need, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
        p->uplCap[s] = p->upl[s] ? need : 0;
        p->uplVer[s] = 0xFFFFFFFF;
    }
    if (!p->upl[s]) return;
    uint32_t ver = g_bp.ver ^ (g_bp.forW << 1) ^ (g_bp.forH << 17) ^ (hdr ? 0x9E3779B9u ^ (uint32_t)g_hdr.uiNits : 0);
    if (p->uplVer[s] == ver) goto copy;
    {
    uint8_t *m = nullptr;
    D3D12_RANGE nr = {0, 0};
    if (FAILED(p->upl[s]->Map(0, &nr, (void **)&m))) return;
    bool swap = IsRGBA(p->realFmt);
    for (UINT y = 0; y < h; y++) {
        uint32_t *o = (uint32_t *)(m + (size_t)y * pitch);
        const uint32_t *i = &g_bp.pix[(size_t)y * w];
        if (hdr) for (UINT x = 0; x < w; x++) o[x] = HdrPackPixel(i[x]);
        else if (!swap) memcpy(o, i, w * 4);
        else for (UINT x = 0; x < w; x++) { uint32_t v = i[x]; o[x] = (v & 0xFF00FF00u) | ((v & 0xFF) << 16) | ((v >> 16) & 0xFF); }
    }
    D3D12_RANGE wr = {0, (SIZE_T)need};
    p->upl[s]->Unmap(0, &wr);
    p->uplVer[s] = ver;
    }
copy:
    D3D12_TEXTURE_COPY_LOCATION dl = {}, sl = {};
    dl.pResource = dst; dl.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; dl.SubresourceIndex = 0;
    sl.pResource = p->upl[s]; sl.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    sl.PlacedFootprint.Offset = 0;
    sl.PlacedFootprint.Footprint.Format = p->realFmt;
    sl.PlacedFootprint.Footprint.Width = w;
    sl.PlacedFootprint.Footprint.Height = h;
    sl.PlacedFootprint.Footprint.Depth = 1;
    sl.PlacedFootprint.Footprint.RowPitch = pitch;
    UINT x = (bw - w) / 2, y = bh > h + bh / 12 ? bh - h - bh / 12 : 0;
    p->list->CopyTextureRegion(&dl, x, y, 0, &sl, nullptr);
}
static void BannerA(Proxy *p) {
    D3D11_TEXTURE2D_DESC d; p->natBuf->GetDesc(&d);
    if (d.SampleDesc.Count != 1 || !Is8888(d.Format)) return;
    RenderBanner(d.Width, d.Height);
    if (!g_bp.w) return;
    UINT w = g_bp.w, h = g_bp.h;
    uint32_t ver = g_bp.ver ^ (g_bp.forW << 1) ^ (g_bp.forH << 17);
    if (!p->bannerTex || p->bannerTexVer != ver) {
        SafeRel(p->bannerTex);
        std::vector<uint32_t> t(g_bp.pix);
        if (IsRGBA(d.Format)) for (auto &v : t) v = (v & 0xFF00FF00u) | ((v & 0xFF) << 16) | ((v >> 16) & 0xFF);
        D3D11_TEXTURE2D_DESC bd = {};
        bd.Width = w; bd.Height = h; bd.MipLevels = 1; bd.ArraySize = 1; bd.Format = d.Format;
        bd.SampleDesc.Count = 1; bd.Usage = D3D11_USAGE_DEFAULT; bd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA sd = {t.data(), w * 4, 0};
        if (FAILED(g_L.createTex2D(p->dev, &bd, &sd, &p->bannerTex))) { p->bannerTex = nullptr; return; }
        p->bannerTexVer = ver;
    }
    UINT x = (d.Width - w) / 2, y = d.Height > h + d.Height / 12 ? d.Height - h - d.Height / 12 : 0;
    g_L.imm->CopySubresourceRegion(p->natBuf, 0, x, y, 0, p->bannerTex, 0, nullptr);
}

static void UiFrame(Proxy *p);
static HRESULT PresentA(Proxy *p, UINT sync, UINT flags, double *presUs) {
    if (p->fake && p->natBuf) {
        UiFrame(p);   // v1.0.2: DX12 로 못 바꾼 PC 에서도 그래픽 탭은 보이게 (까닭을 보여 줌)
        g_L.imm->CopyResource(p->natBuf, p->fake);
        BannerA(p);
    }
    int64_t t = Qpc();
    HRESULT hr = p->presFnA(p->nat, sync, flags);
    *presUs = (float)(TicksMs(Qpc() - t) * 1000.0);
    return hr;
}
static HRESULT PresentB(Proxy *p, UINT sync, UINT flags, double *presUs) {
    int var = (g_bVar.load() == 1 && p->fake12) ? 1 : (p->xfer12[0] ? 2 : (p->fake12 ? 1 : 0));
    if (!var || !p->nbuf) {
        static std::atomic<int> n{0};
        if (n++ < 5) LOG("경고: DX12 넘기기에 가짜 화면/화면판 버퍼가 없음 — 복사 없이 넘김");
        UiStep(Fmt("DX12 넘기기에 화면 버퍼가 없어 그리기 건너뜀 (방식 %d, 버퍼 %u)", var, p->nbuf));
        int64_t t = Qpc();
        HRESULT hr = p->presFn((IDXGISwapChain *)Hooked(p), sync, flags);
        *presUs = TicksMs(Qpc() - t) * 1000.0;
        return hr;
    }
    UiFrame(p);   // 12단계: 환경설정 '그래픽' 탭 (열려 있을 때만 그림)
    FgPreSignal(p);
    uint64_t N = ++g_L.val;
    int k = (int)(p->frameNo & 1);
    ID3D12Resource *src12 = var == 1 ? p->fake12 : p->xfer12[k];
    if (var == 2) g_L.imm->CopyResource(p->xfer[k], p->fake);
    p->lastVar = var;
    g_L.imm4->Signal(g_L.fReady11, N);
    g_L.imm3->Flush1(D3D11_CONTEXT_TYPE_ALL, nullptr);
    int s = (int)(p->frameNo % 3);
    if (p->slotVal[s]) {
        CpuWait(g_L.fDone12, p->slotVal[s], g_L.evRender);
        if (p->qh && p->tsRb && g_L.tsFreq) {
            uint64_t *ts = nullptr;
            D3D12_RANGE rr = {(SIZE_T)s * 16, (SIZE_T)s * 16 + 16};
            if (SUCCEEDED(p->tsRb->Map(0, &rr, (void **)&ts))) {
                uint64_t a = ts[s * 2], b = ts[s * 2 + 1];
                D3D12_RANGE nr = {0, 0};
                p->tsRb->Unmap(0, &nr);
                if (b > a) {
                    AcquireSRWLockExclusive(&g_frLock);
                    g_copyUs[p->slotVar[s] == 2 ? 2 : 1].push_back((float)((double)(b - a) * 1e6 / (double)g_L.tsFreq));
                    ReleaseSRWLockExclusive(&g_frLock);
                }
            }
        }
    }
    HdrReadStat(s);   // 9단계: 이 칸의 장면 밝기 비율(시험 기록용)
    p->alloc[s]->Reset();
    p->list->Reset(p->alloc[s], nullptr);
    g_L.q->Wait(g_L.fReady12, N);
    UINT bi = Hooked(p)->GetCurrentBackBufferIndex();
    if (bi >= p->nbuf) bi = 0;
    ID3D12Resource *dst = p->buf[bi];
    auto L = p->list;
    bool diag = g_diag.state.load() == 1;
    bool crumbs = g_fgBackend == 2 && p->frameNo < 2;   // 7단계 R2: FSR 첫 넘기기 단계 기록
    if (crumbs) LOG("첫 넘기기 %llu: 시작 (버퍼 %u/%u, 화면판 %ux%u)", (unsigned long long)p->frameNo, bi, p->nbuf, p->outW, p->outH);
    bool srF = SrRecordPresent(p, L, s);   // 8단계: 글자 없는 화면(R) → DLSS → 출력 크기
    D3D12_RESOURCE_DESC sdsc = src12->GetDesc(), ddsc = dst->GetDesc();
    bool same = sdsc.Width == ddsc.Width && sdsc.Height == ddsc.Height;
    if (p->qh) L->EndQuery(p->qh, D3D12_QUERY_TYPE_TIMESTAMP, s * 2);
    bool composed = false;
    bool hdrOut = g_hdr.active && p->realFmt == DXGI_FORMAT_R10G10B10A2_UNORM;
    if (!hdrOut) g_hdr.hudFrameOk = false;
    if (hdrOut) {
        // 9단계 HDR: 늘 합치기 (SDR 색 → HDR10 밝기 펴기 + 글자 밝기 고정 + 프레임 생성용 글자 없는 화면)
        composed = HdrCompose(L, s, src12, sdsc.Format, dst, srF, g_fg.hudFrame);
        if (!composed) HdrMarkBroken(g_cmp.hdrWhy.empty() ? (g_cmp.why.empty() ? "크기 안 맞음" : g_cmp.why.c_str()) : g_cmp.hdrWhy.c_str());
    } else if (srF || !same) {
        // DLSS 한 프레임: DLSS 3D + 글자·메뉴 자리는 게임 화면을 부드럽게 키워 올림
        // DLSS 안 한 프레임(메뉴·불러오기)인데 화면판이 더 크면: 게임 화면을 부드럽게 키움
        composed = SrCompose(L, s, src12, sdsc.Format, dst, p->realFmt, srF);
        static std::atomic<int> cf{0};
        if (!composed && cf++ < 5) LOG("합치기 실패 (%s)", g_cmp.why.c_str());
    }
    if (!composed) {
        Bar(L, src12, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_SOURCE);
        Bar(L, dst, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_DEST);
        if (same && !hdrOut) L->CopyResource(dst, src12);
    }
    if (p->qh) L->EndQuery(p->qh, D3D12_QUERY_TYPE_TIMESTAMP, s * 2 + 1);
    if (crumbs) LOG("첫 넘기기: 합치기 %s", composed ? "함" : "안 함(복사)");
    SrCapCopy(L, 1, dst, D3D12_RESOURCE_STATE_COPY_DEST, p->realFmt);
    if (!diag) {
        D3D12_RESOURCE_DESC dd = dst->GetDesc();
        BannerB(p, s, dst, (UINT)dd.Width, dd.Height);
    }
    if (diag) {
        D3D12_TEXTURE_COPY_LOCATION a = {}, b = {};
        a.pResource = g_diag.rbFake; a.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; a.PlacedFootprint = g_diag.fpFake;
        b.pResource = src12; b.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; b.SubresourceIndex = 0;
        L->CopyTextureRegion(&a, 0, 0, 0, &b, nullptr);
        g_diag.src = src12;
        Bar(L, dst, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE);
        a.pResource = g_diag.rbPre; a.PlacedFootprint = g_diag.fpBuf;
        b.pResource = dst;
        L->CopyTextureRegion(&a, 0, 0, 0, &b, nullptr);
        Bar(L, dst, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_PRESENT);
    } else {
        Bar(L, dst, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PRESENT);
    }
    Bar(L, src12, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON);
    FgRecord(p, L);
    if (crumbs) LOG("첫 넘기기: 프레임 생성 기록 끝");
    if (p->qh && p->tsRb) L->ResolveQueryData(p->qh, D3D12_QUERY_TYPE_TIMESTAMP, s * 2, 2, p->tsRb, (UINT64)s * 16);
    L->Close();
    ID3D12CommandList *lists[] = {L};
    g_L.q->ExecuteCommandLists(1, lists);
    if (!diag) {
        g_L.q->Signal(g_L.fDone12, N);
        if (g_inDiag.state.load() == 3) { g_inDiag.doneVal = N; g_inDiag.state = 2; }
        SrCapSubmitted(N);
    }
    g_sr.frameDone = false;
    Pcl(sl::PCLMarker::ePresentStart);
    FsrBeforePresent();
    if (crumbs) LOG("첫 넘기기: 명령 보냄 → FSR 화면판 Present 부름");
    int64_t t = Qpc();
    HRESULT hr = p->presFn((IDXGISwapChain *)Hooked(p), sync, flags);
    *presUs = TicksMs(Qpc() - t) * 1000.0;
    if (crumbs) LOG("첫 넘기기: Present 돌아옴 %s", HrStr(hr).c_str());
    FsrAfterPresentLocked(p);
    if (diag) {
        p->allocPost->Reset();
        auto P = p->listPost;
        P->Reset(p->allocPost, nullptr);
        Bar(P, dst, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_SOURCE);
        D3D12_TEXTURE_COPY_LOCATION a = {}, b = {};
        a.pResource = g_diag.rbAfter; a.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; a.PlacedFootprint = g_diag.fpBuf;
        b.pResource = dst; b.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; b.SubresourceIndex = 0;
        P->CopyTextureRegion(&a, 0, 0, 0, &b, nullptr);
        Bar(P, dst, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_PRESENT);
        P->Close();
        ID3D12CommandList *pl[] = {P};
        g_L.q->ExecuteCommandLists(1, pl);
        g_L.q->Signal(g_L.fDone12, N);
        g_diag.doneVal = N;
        g_diag.state = 2;
        if (g_inDiag.state.load() == 3) { g_inDiag.doneVal = N; g_inDiag.state = 2; }
    }
    // 다음 프레임 DX11 일이 같은 텍스처를 덮기 전에 DX12 복사가 끝나야 함
    //  B1: 가짜 화면 자체 → 이번 프레임(N) 복사 완료를 기다림
    //  B2: 다음 프레임은 다른 장(지난 프레임 N-1 이 쓴 장)에 복사 → N-1 완료만 기다림 (거의 늘 이미 끝나 있음)
    if (var == 1 || p->prevVar != 2) g_L.imm4->Wait(g_L.fDone11, N);
    else if (N > 1) g_L.imm4->Wait(g_L.fDone11, N - 1);
    p->prevVar = var;
    p->slotVal[s] = N;
    p->slotVar[s] = var;
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
        LOG("DX12 넘기기 장치 오류 %s, DX12 장치 %s, DX11 장치 %s", HrStr(hr).c_str(),
            HrStr(g_L.d12->GetDeviceRemovedReason()).c_str(), HrStr(g_L.dev->GetDeviceRemovedReason()).c_str());
    }
    return hr;
}

// --- 대리 화면판 칸 함수
#define PX Proxy *p
#define RET __builtin_return_address(0)
static ULONG STDMETHODCALLTYPE Px_AddRef(PX) { return (ULONG)InterlockedIncrement(&p->ref); }
static void DestroyProxy(Proxy *p);
static ULONG STDMETHODCALLTYPE Px_Release(PX) {
    LONG r = InterlockedDecrement(&p->ref);
    if (r == 0) DestroyProxy(p);
    return (ULONG)(r < 0 ? 0 : r);
}
static HRESULT STDMETHODCALLTYPE Px_QueryInterface(PX, REFIID riid, void **pp) {
    if (!pp) return E_POINTER;
    if (riid == __uuidof(IUnknown) || riid == __uuidof(IDXGIObject) || riid == __uuidof(IDXGIDeviceSubObject) ||
        riid == __uuidof(IDXGISwapChain) || riid == __uuidof(IDXGISwapChain1) || riid == __uuidof(IDXGISwapChain2) ||
        riid == __uuidof(IDXGISwapChain3) || riid == __uuidof(IDXGISwapChain4)) {
        Px_AddRef(p);
        *pp = p;
        return S_OK;
    }
    static std::atomic<int> logged{0};
    if (logged++ < 12) LOG("대리 화면판에 모르는 인터페이스 요청 %s (부른 곳 %s) → 없음", GuidStr(riid).c_str(), ModOf(RET).c_str());
    *pp = nullptr;
    return E_NOINTERFACE;
}
static HRESULT STDMETHODCALLTYPE Px_SetPrivateData(PX, REFGUID g, UINT n, const void *d) {
    NoteCall(p, SC_SetPrivateData, RET);
    PxLk l;
    for (auto it = p->priv->begin(); it != p->priv->end(); ++it)
        if (it->g == g) { if (it->unk) it->unk->Release(); p->priv->erase(it); break; }
    if (n && d) p->priv->push_back({g, std::vector<uint8_t>((const uint8_t *)d, (const uint8_t *)d + n), nullptr});
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE Px_SetPrivateDataInterface(PX, REFGUID g, const IUnknown *u) {
    NoteCall(p, SC_SetPrivateDataInterface, RET);
    PxLk l;
    for (auto it = p->priv->begin(); it != p->priv->end(); ++it)
        if (it->g == g) { if (it->unk) it->unk->Release(); p->priv->erase(it); break; }
    if (u) { ((IUnknown *)u)->AddRef(); p->priv->push_back({g, {}, (IUnknown *)u}); }
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE Px_GetPrivateData(PX, REFGUID g, UINT *n, void *d) {
    if (!n) return E_INVALIDARG;
    AcquireSRWLockShared(&g_pxLock);
    HRESULT hr = DXGI_ERROR_NOT_FOUND;
    for (auto &e : *p->priv) {
        if (e.g != g) continue;
        if (e.unk) {
            if (!d) { *n = sizeof(void *); hr = S_OK; }
            else if (*n < sizeof(void *)) { *n = sizeof(void *); hr = DXGI_ERROR_MORE_DATA; }
            else { e.unk->AddRef(); *(IUnknown **)d = e.unk; *n = sizeof(void *); hr = S_OK; }
        } else {
            UINT sz = (UINT)e.data.size();
            if (!d) { *n = sz; hr = S_OK; }
            else if (*n < sz) { *n = sz; hr = DXGI_ERROR_MORE_DATA; }
            else { memcpy(d, e.data.data(), sz); *n = sz; hr = S_OK; }
        }
        break;
    }
    ReleaseSRWLockShared(&g_pxLock);
    if (hr == DXGI_ERROR_NOT_FOUND) *n = 0;
    return hr;
}
static HRESULT STDMETHODCALLTYPE Px_GetParent(PX, REFIID riid, void **pp) {
    NoteCall(p, SC_GetParent, RET);
    return p->fac->QueryInterface(riid, pp);
}
static HRESULT STDMETHODCALLTYPE Px_GetDevice(PX, REFIID riid, void **pp) {
    NoteCall(p, SC_GetDevice, RET);
    return p->passedDev->QueryInterface(riid, pp);
}
static HRESULT PresentCore(Proxy *p, UINT sync, UINT flags) {
    int64_t t0 = Qpc();
    HRESULT hr;
    double presUs = 0;
    int mode;
    NoticeTick();
    PfPresentTick();   // 14단계 측정 (꺼져 있으면 바로 돌아감)
    // v1.0.1: 아래 모드의 프레임 일 (계절 맵 예전 엔진의 '몇 월' 값 등) — 잠금 밖에서 (그 모드가 화면판 함수를 불러도 막히지 않게)
    if (!(flags & DXGI_PRESENT_TEST) && p->mode == 1 && p->keep) KeepPresent(p);
    {
        PxLk l;
        if (flags & DXGI_PRESENT_TEST) {
            IDXGISwapChain *a = p->mode == 1 ? (IDXGISwapChain *)p->real : p->nat;
            return a ? a->Present(sync, flags) : DXGI_ERROR_INVALID_CALL;
        }
        if (p->mode == 0 && g_wantB.load() && !g_switchFailed.load()) {
            if (!SwitchToB(p)) g_switchFailed = true;
        }
        if (p->mode == 1 && p->fsBusy) {
            hr = S_OK;  // 전체 화면 바꾸는 중: 화면판 버퍼를 다시 잡기 전이라 이번 프레임은 안 넘김
            static std::atomic<int> n{0};
            if (n++ < 10) LOG("전체 화면 바꾸는 중이라 넘기기 한 번 건너뜀");
        } else if (p->mode == 1) {
            hr = PresentB(p, sync, flags, &presUs);
            if (!p->fsBusy && ((p->frameNo % 30) == 0 || g_srRecheck.exchange(0))) SrCheckOut(p);
            if (!p->fsBusy && ((p->frameNo % 30) == 15 || g_hdrRecheck.load())) { HdrCheck(p); g_hdrRecheck = 0; }   // 9단계
        }
        else if (p->nat) hr = PresentA(p, sync, flags, &presUs);
        else hr = DXGI_ERROR_INVALID_CALL;
        p->frameNo++;
        mode = p->mode == 1 ? (p->lastVar ? p->lastVar : 1) : 0;
    }
    if (g_fg.syncLogged++ == 0) LOG("게임 넘기기 값: 수직동기 %u, 플래그 0x%x", sync, flags);
    if (mode != 0) FgAfterPresent();
    {   // v1.1.1: 게임 한 바퀴 감싸기 (대화 창 끄기·엔진 순 처리 몫이 씀) — 스트림라인이 안 되는 카드는 FSR 화면판을 만든 첫 넘기기 뒤에 걺 (v1.1.0 은 그 앞에 걸었음)
        static bool loopTried = false;
        if (!loopTried) { loopTried = true; InstallLoopHook(); }
    }
    if (g_fsrNoticeWant && (mode != 0 || p->frameNo > 120)) { g_fsrNoticeWant = false; FsrNotice(); }   // v1.1.1: FSR 못 씀 오류 창 — 게임 화면 정보가 채워진 뒤
    if (hr == DXGI_STATUS_OCCLUDED) g_occluded++;
    double now = TicksMs(Qpc() - g_t0);
    double ourUs = TicksMs(Qpc() - t0) * 1000.0 - presUs;
    PfPresentDone(presUs, ourUs);   // R40: 번갈아 4가지별 넘기기 안 시간
    FrameRec r;
    r.t = now;
    r.dt = g_lastPresentT > 0 ? (float)(now - g_lastPresentT) : 0.f;
    g_lastPresentT = now;
    r.ourUs = (float)ourUs; r.presUs = (float)presUs;
    r.mode = (uint8_t)mode; r.phase = (uint8_t)g_phase.load(); r.hr = (int32_t)hr;
    r.fg = (uint8_t)(g_fg.modeSet == 1); r.pres = (uint8_t)std::min<uint32_t>(g_fg.presentedLast, 255); r.valid = (uint8_t)g_fg.frameValid;
    g_renderTid.store(GetCurrentThreadId(), std::memory_order_relaxed);
    SaTake(r.sa);
    if (g_pfMode.load(std::memory_order_relaxed)) PfFrameSa(r.sa, r.dt);   // 14단계: 끊긴 프레임에 셰이더·그림 만들기가 있었는지
    AcquireSRWLockExclusive(&g_frLock);
    if (!g_testDone.load() && g_frames.size() < 400000) g_frames.push_back(r);
    ReleaseSRWLockExclusive(&g_frLock);
    static std::atomic<int> badLogged{0};
    if (FAILED(hr) && badLogged++ < 10) LOG("넘기기 결과 %s (방식 %s)", HrStr(hr).c_str(), mode == 0 ? "A" : mode == 1 ? "B1" : "B2");
    return hr;
}
static HRESULT STDMETHODCALLTYPE Px_Present(PX, UINT sync, UINT flags) {
    NoteCall(p, SC_Present, RET);
    return PresentCore(p, sync, flags);
}
static HRESULT STDMETHODCALLTYPE Px_Present1(PX, UINT sync, UINT flags, const DXGI_PRESENT_PARAMETERS *) {
    NoteCall(p, SC_Present1, RET);
    return PresentCore(p, sync, flags);
}
static HRESULT STDMETHODCALLTYPE Px_GetBuffer(PX, UINT i, REFIID riid, void **pp) {
    NoteCall(p, SC_GetBuffer, RET);
    if (!pp) return E_POINTER;
    *pp = nullptr;
    AcquireSRWLockShared(&g_pxLock);
    HRESULT hr;
    if (i != 0 && p->desc.SwapEffect == DXGI_SWAP_EFFECT_DISCARD) hr = DXGI_ERROR_INVALID_CALL;
    else if (!p->fake) hr = DXGI_ERROR_INVALID_CALL;
    else hr = p->fake->QueryInterface(riid, pp);
    ReleaseSRWLockShared(&g_pxLock);
    return hr;
}
// 게임 쪽 출력 → 우리 어댑터의 같은 모니터 출력
static IDXGIOutput *MapOutput(IDXGIOutput *o) {
    if (!o || !g_L.adp) return nullptr;
    DXGI_OUTPUT_DESC od;
    if (FAILED(o->GetDesc(&od))) return nullptr;
    for (UINT i = 0;; i++) {
        IDXGIOutput *m = nullptr;
        if (FAILED(g_L.adp->EnumOutputs(i, &m))) break;
        DXGI_OUTPUT_DESC md;
        if (SUCCEEDED(m->GetDesc(&md)) && md.Monitor == od.Monitor) return m;
        m->Release();
    }
    return nullptr;
}
static HRESULT STDMETHODCALLTYPE Px_SetFullscreenState(PX, BOOL fs, IDXGIOutput *o) {
    NoteCall(p, SC_SetFullscreenState, RET);
    g_fsCalls++;
    AcquireSRWLockShared(&g_pxLock);
    int mode = p->mode;
    ReleaseSRWLockShared(&g_pxLock);
    IDXGISwapChain *a = ActRef(p);
    if (!a) return DXGI_ERROR_INVALID_CALL;
    IDXGIOutput *m = (mode == 1 && o) ? MapOutput(o) : nullptr;
    HRESULT hr;
    if (mode == 1 && p->slSwap) {
        { PxLk l; g_fgBlock = 1; FgPause("전체 화면 바꿈"); InterlockedExchange(&p->fsBusy, 1); }  // 넘기기 스레드와 겹치지 않게 잠깐 잠그고 끔
        hr = p->slSwap->SetFullscreenState(fs, m);
    } else {
        hr = ((PFN_SETFS)PickFn(a, SC_SetFullscreenState, "SetFullscreenState"))(a, fs, mode == 1 ? m : o);
    }
    if (m) m->Release();
    a->Release();
    if (SUCCEEDED(hr) && mode == 1) {
        PxLk l;
        if (p->mode == 1) RealRebuffer(p, fs ? "전체 화면 켬" : "전체 화면 끔");
    }
    InterlockedExchange(&p->fsBusy, 0);
    g_fgBlock = 0;
    LOG("전체 화면 바꾸기 요청 %d (출력 %p) → %s (방식 %c, 부른 곳 %s)", fs, (void *)o, HrStr(hr).c_str(), mode ? 'B' : 'A', ModOf(RET).c_str());
    return hr;
}
static HRESULT STDMETHODCALLTYPE Px_GetFullscreenState(PX, BOOL *fs, IDXGIOutput **o) {
    NoteCall(p, SC_GetFullscreenState, RET);
    IDXGISwapChain *a = ActRef(p);
    if (!a) return DXGI_ERROR_INVALID_CALL;
    HRESULT hr = a->GetFullscreenState(fs, o);
    a->Release();
    return hr;
}
static HRESULT STDMETHODCALLTYPE Px_GetDesc(PX, DXGI_SWAP_CHAIN_DESC *d) {
    NoteCall(p, SC_GetDesc, RET);
    if (!d) return E_INVALIDARG;
    AcquireSRWLockShared(&g_pxLock);
    *d = p->desc;
    ReleaseSRWLockShared(&g_pxLock);
    BOOL fs = FALSE;
    IDXGISwapChain *a = ActRef(p);
    if (a) { a->GetFullscreenState(&fs, nullptr); a->Release(); }
    d->Windowed = !fs;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE Px_ResizeBuffers(PX, UINT cnt, UINT w, UINT h, DXGI_FORMAT fmt, UINT flags) {
    NoteCall(p, SC_ResizeBuffers, RET);
    g_resizeCalls++;
    PxLk l;
    HRESULT hr;
    UINT ow = p->desc.BufferDesc.Width, oh = p->desc.BufferDesc.Height;
    if (p->mode == 1) {
        WaitIdle12();
        DropRealBuffers(p);
        DropFake(p);
        UINT nw = w, nh = h;
        if (!nw || !nh) {
            RECT c = {};
            GetClientRect(p->hwnd, &c);
            if (!nw) nw = (UINT)std::max<LONG>(8, c.right - c.left);
            if (!nh) nh = (UINT)std::max<LONG>(8, c.bottom - c.top);
        }
        if (nw != ow || nh != oh) FgResetInputs("화면판 크기 바뀜");
        DXGI_FORMAT rf = fmt == DXGI_FORMAT_UNKNOWN ? p->realFmt : FlipFormat(fmt);
        if (g_hdr.active) {   // 9단계: HDR 중이면 진짜 화면판은 HDR10 그대로 (게임이 바란 형식은 끌 때 씀)
            if (rf != DXGI_FORMAT_R10G10B10A2_UNORM) g_hdr.sdrFmt = rf;
            rf = DXGI_FORMAT_R10G10B10A2_UNORM;
        }
        UINT rc = cnt ? std::max<UINT>(2, std::min<UINT>(cnt, 8)) : 0;
        p->desc.BufferDesc.Width = nw; p->desc.BufferDesc.Height = nh;   // 게임 그림 크기 = 게임이 바란 크기
        UINT tw = 0, th = 0;
        SrDecideOut(p, tw, th);                                          // 진짜 화면판 = 창 안쪽(전체 화면이면 모니터)
        g_fgBlock = 1;
        FgPause("게임이 화면판 크기 바꿈");
        if (g_fsr.swap && (void *)p->slSwap == (void *)g_fsr.swap) rc = 0;   // FSR 화면판은 버퍼 수를 그대로 둠
        hr = p->slSwap ? p->slSwap->ResizeBuffers(rc, tw, th, rf, p->realFlags)
                       : ((PFN_RESIZE)PickFn(p->real, SC_ResizeBuffers, "ResizeBuffers(B)"))((IDXGISwapChain *)p->real, rc, tw, th, rf, p->realFlags);
        g_fgBlock = 0;
        if (SUCCEEDED(hr)) {
            p->realFmt = rf;
            DXGI_SWAP_CHAIN_DESC1 d1;
            p->real->GetDesc1(&d1);
            p->outW = d1.Width; p->outH = d1.Height;
        } else {
            p->desc.BufferDesc.Width = ow; p->desc.BufferDesc.Height = oh;
        }
        HRESULT h2 = GetRealBuffers(p);
        if (SUCCEEDED(hr)) hr = h2;
        SrConfigure(p);
        HdrAfterResize(p);
        if (p->keep && SUCCEEDED(hr)) {   // v1.0.1: 살려 둔 화면판도 게임 크기로 (그 모드가 해상도를 봄)
            HRESULT hk;
            { Inside in; hk = p->keep->ResizeBuffers(0, p->desc.BufferDesc.Width, p->desc.BufferDesc.Height, DXGI_FORMAT_UNKNOWN, 0); }
            LOG("아래 모드 화면판 크기 맞춤 %ux%u → %s", p->desc.BufferDesc.Width, p->desc.BufferDesc.Height, HrStr(hk).c_str());
        }
    } else {
        SafeRel(p->natBuf);
        DropFake(p);
        hr = ((PFN_RESIZE)PickFn(p->nat, SC_ResizeBuffers, "ResizeBuffers(A)"))(p->nat, cnt, w, h, fmt, flags);
        p->nat->GetBuffer(0, __uuidof(ID3D11Texture2D), (void **)&p->natBuf);
        DXGI_SWAP_CHAIN_DESC got;
        if (SUCCEEDED(p->nat->GetDesc(&got))) {
            p->desc.BufferDesc.Width = got.BufferDesc.Width; p->desc.BufferDesc.Height = got.BufferDesc.Height;
        }
    }
    if (SUCCEEDED(hr)) {
        if (cnt) p->desc.BufferCount = cnt;
        if (fmt != DXGI_FORMAT_UNKNOWN) p->desc.BufferDesc.Format = fmt;
        p->desc.Flags = flags;
    }
    HRESULT hf = CreateFake(p);
    if (FAILED(hf)) LOG("크기 바꾼 뒤 가짜 화면 만들기 실패 %s", HrStr(hf).c_str());
    LOG("화면판 크기 바꾸기 %ux%u → 요청 (%u, %ux%u, 형식%d, 0x%x) → %ux%u (진짜 화면판 %ux%u) %s (방식 %c, 부른 곳 %s)", ow, oh, cnt, w, h, (int)fmt,
        flags, p->desc.BufferDesc.Width, p->desc.BufferDesc.Height, p->outW, p->outH, HrStr(hr).c_str(), p->mode ? 'B' : 'A', ModOf(RET).c_str());
    return FAILED(hf) && SUCCEEDED(hr) ? hf : hr;
}
static HRESULT STDMETHODCALLTYPE Px_ResizeBuffers1(PX, UINT cnt, UINT w, UINT h, DXGI_FORMAT fmt, UINT flags, const UINT *, IUnknown *const *) {
    return Px_ResizeBuffers(p, cnt, w, h, fmt, flags);
}
static HRESULT STDMETHODCALLTYPE Px_ResizeTarget(PX, const DXGI_MODE_DESC *m) {
    NoteCall(p, SC_ResizeTarget, RET);
    IDXGISwapChain *a = ActRef(p);
    if (!a) return DXGI_ERROR_INVALID_CALL;
    HRESULT hr = a->ResizeTarget(m);
    a->Release();
    LOG("화면 목표 크기 바꾸기 %ux%u → %s", m ? m->Width : 0, m ? m->Height : 0, HrStr(hr).c_str());
    return hr;
}
static HRESULT STDMETHODCALLTYPE Px_GetContainingOutput(PX, IDXGIOutput **o) {
    NoteCall(p, SC_GetContainingOutput, RET);
    IDXGISwapChain *a = ActRef(p);
    if (!a) return DXGI_ERROR_INVALID_CALL;
    HRESULT hr = a->GetContainingOutput(o);
    a->Release();
    return hr;
}
static HRESULT STDMETHODCALLTYPE Px_GetFrameStatistics(PX, DXGI_FRAME_STATISTICS *s) {
    IDXGISwapChain *a = ActRef(p);
    if (!a) return DXGI_ERROR_INVALID_CALL;
    HRESULT hr = a->GetFrameStatistics(s);
    a->Release();
    return hr;
}
static HRESULT STDMETHODCALLTYPE Px_GetLastPresentCount(PX, UINT *c) {
    IDXGISwapChain *a = ActRef(p);
    if (!a) return DXGI_ERROR_INVALID_CALL;
    HRESULT hr = a->GetLastPresentCount(c);
    a->Release();
    return hr;
}
static HRESULT STDMETHODCALLTYPE Px_GetDesc1(PX, DXGI_SWAP_CHAIN_DESC1 *d) {
    NoteCall(p, SC_GetDesc1, RET);
    if (!d) return E_INVALIDARG;
    DXGI_SWAP_CHAIN_DESC g;
    Px_GetDesc(p, &g);
    memset(d, 0, sizeof(*d));
    d->Width = g.BufferDesc.Width; d->Height = g.BufferDesc.Height; d->Format = g.BufferDesc.Format;
    d->SampleDesc = g.SampleDesc; d->BufferUsage = g.BufferUsage; d->BufferCount = g.BufferCount;
    d->Scaling = DXGI_SCALING_STRETCH; d->SwapEffect = g.SwapEffect; d->AlphaMode = DXGI_ALPHA_MODE_UNSPECIFIED;
    d->Flags = g.Flags;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE Px_GetFullscreenDesc(PX, DXGI_SWAP_CHAIN_FULLSCREEN_DESC *d) {
    if (!d) return E_INVALIDARG;
    DXGI_SWAP_CHAIN_DESC g;
    Px_GetDesc(p, &g);
    d->RefreshRate = g.BufferDesc.RefreshRate; d->ScanlineOrdering = g.BufferDesc.ScanlineOrdering;
    d->Scaling = g.BufferDesc.Scaling; d->Windowed = g.Windowed;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE Px_GetHwnd(PX, HWND *h) { if (!h) return E_INVALIDARG; *h = p->hwnd; return S_OK; }
static HRESULT STDMETHODCALLTYPE Px_GetCoreWindow(PX, REFIID, void **pp) { if (pp) *pp = nullptr; return DXGI_ERROR_INVALID_CALL; }
static BOOL STDMETHODCALLTYPE Px_IsTemporaryMonoSupported(PX) { return FALSE; }
static HRESULT STDMETHODCALLTYPE Px_GetRestrictToOutput(PX, IDXGIOutput **o) { if (!o) return E_INVALIDARG; *o = nullptr; return S_OK; }
static HRESULT STDMETHODCALLTYPE Px_SetBackgroundColor(PX, const DXGI_RGBA *c) { if (!c) return E_INVALIDARG; p->bg = *c; return S_OK; }
static HRESULT STDMETHODCALLTYPE Px_GetBackgroundColor(PX, DXGI_RGBA *c) { if (!c) return E_INVALIDARG; *c = p->bg; return S_OK; }
static HRESULT STDMETHODCALLTYPE Px_SetRotation(PX, DXGI_MODE_ROTATION r) { return r == DXGI_MODE_ROTATION_IDENTITY ? S_OK : DXGI_ERROR_INVALID_CALL; }
static HRESULT STDMETHODCALLTYPE Px_GetRotation(PX, DXGI_MODE_ROTATION *r) { if (!r) return E_INVALIDARG; *r = DXGI_MODE_ROTATION_IDENTITY; return S_OK; }
static HRESULT STDMETHODCALLTYPE Px_SetSourceSize(PX, UINT, UINT) { return DXGI_ERROR_INVALID_CALL; }
static HRESULT STDMETHODCALLTYPE Px_GetSourceSize(PX, UINT *w, UINT *h) { if (w) *w = p->desc.BufferDesc.Width; if (h) *h = p->desc.BufferDesc.Height; return S_OK; }
static HRESULT STDMETHODCALLTYPE Px_SetMaximumFrameLatency(PX, UINT) { return DXGI_ERROR_INVALID_CALL; }
static HRESULT STDMETHODCALLTYPE Px_GetMaximumFrameLatency(PX, UINT *) { return DXGI_ERROR_INVALID_CALL; }
static HANDLE STDMETHODCALLTYPE Px_GetFrameLatencyWaitableObject(PX) { return nullptr; }
static HRESULT STDMETHODCALLTYPE Px_SetMatrixTransform(PX, const DXGI_MATRIX_3X2_F *) { return DXGI_ERROR_INVALID_CALL; }
static HRESULT STDMETHODCALLTYPE Px_GetMatrixTransform(PX, DXGI_MATRIX_3X2_F *) { return DXGI_ERROR_INVALID_CALL; }
static UINT STDMETHODCALLTYPE Px_GetCurrentBackBufferIndex(PX) { return 0; }
static HRESULT STDMETHODCALLTYPE Px_CheckColorSpaceSupport(PX, DXGI_COLOR_SPACE_TYPE cs, UINT *s) {
    NoteCall(p, SC_CheckColorSpaceSupport, RET);
    IDXGISwapChain *a = ActRef(p);
    if (!a) return DXGI_ERROR_INVALID_CALL;
    IDXGISwapChain3 *a3 = nullptr;
    HRESULT hr = a->QueryInterface(__uuidof(IDXGISwapChain3), (void **)&a3);
    if (SUCCEEDED(hr)) { hr = a3->CheckColorSpaceSupport(cs, s); a3->Release(); }
    a->Release();
    return hr;
}
static HRESULT STDMETHODCALLTYPE Px_SetColorSpace1(PX, DXGI_COLOR_SPACE_TYPE cs) {
    NoteCall(p, SC_SetColorSpace1, RET);
    IDXGISwapChain *a = ActRef(p);
    if (!a) return DXGI_ERROR_INVALID_CALL;
    IDXGISwapChain3 *a3 = nullptr;
    HRESULT hr = a->QueryInterface(__uuidof(IDXGISwapChain3), (void **)&a3);
    if (SUCCEEDED(hr)) { hr = a3->SetColorSpace1(cs); a3->Release(); }
    a->Release();
    LOG("색 공간 바꾸기 %d → %s", (int)cs, HrStr(hr).c_str());
    return hr;
}
static HRESULT STDMETHODCALLTYPE Px_SetHDRMetaData(PX, DXGI_HDR_METADATA_TYPE t, UINT n, void *m) {
    NoteCall(p, SC_SetHDRMetaData, RET);
    IDXGISwapChain *a = ActRef(p);
    if (!a) return DXGI_ERROR_INVALID_CALL;
    IDXGISwapChain4 *a4 = nullptr;
    HRESULT hr = a->QueryInterface(__uuidof(IDXGISwapChain4), (void **)&a4);
    if (SUCCEEDED(hr)) { hr = a4->SetHDRMetaData(t, n, m); a4->Release(); }
    a->Release();
    return hr;
}
static HRESULT STDMETHODCALLTYPE Px_Unknown(PX) { return E_NOTIMPL; }

static void BuildVtable() {
    for (int i = 0; i < 64; i++) g_vt[i] = (void *)Px_Unknown;
    g_vt[SC_QueryInterface] = (void *)Px_QueryInterface;
    g_vt[SC_AddRef] = (void *)Px_AddRef;
    g_vt[SC_Release] = (void *)Px_Release;
    g_vt[SC_SetPrivateData] = (void *)Px_SetPrivateData;
    g_vt[SC_SetPrivateDataInterface] = (void *)Px_SetPrivateDataInterface;
    g_vt[SC_GetPrivateData] = (void *)Px_GetPrivateData;
    g_vt[SC_GetParent] = (void *)Px_GetParent;
    g_vt[SC_GetDevice] = (void *)Px_GetDevice;
    g_vt[SC_Present] = (void *)Px_Present;
    g_vt[SC_GetBuffer] = (void *)Px_GetBuffer;
    g_vt[SC_SetFullscreenState] = (void *)Px_SetFullscreenState;
    g_vt[SC_GetFullscreenState] = (void *)Px_GetFullscreenState;
    g_vt[SC_GetDesc] = (void *)Px_GetDesc;
    g_vt[SC_ResizeBuffers] = (void *)Px_ResizeBuffers;
    g_vt[SC_ResizeTarget] = (void *)Px_ResizeTarget;
    g_vt[SC_GetContainingOutput] = (void *)Px_GetContainingOutput;
    g_vt[SC_GetFrameStatistics] = (void *)Px_GetFrameStatistics;
    g_vt[SC_GetLastPresentCount] = (void *)Px_GetLastPresentCount;
    g_vt[SC_GetDesc1] = (void *)Px_GetDesc1;
    g_vt[SC_GetFullscreenDesc] = (void *)Px_GetFullscreenDesc;
    g_vt[SC_GetHwnd] = (void *)Px_GetHwnd;
    g_vt[SC_GetCoreWindow] = (void *)Px_GetCoreWindow;
    g_vt[SC_Present1] = (void *)Px_Present1;
    g_vt[SC_IsTemporaryMonoSupported] = (void *)Px_IsTemporaryMonoSupported;
    g_vt[SC_GetRestrictToOutput] = (void *)Px_GetRestrictToOutput;
    g_vt[SC_SetBackgroundColor] = (void *)Px_SetBackgroundColor;
    g_vt[SC_GetBackgroundColor] = (void *)Px_GetBackgroundColor;
    g_vt[SC_SetRotation] = (void *)Px_SetRotation;
    g_vt[SC_GetRotation] = (void *)Px_GetRotation;
    g_vt[SC_SetSourceSize] = (void *)Px_SetSourceSize;
    g_vt[SC_GetSourceSize] = (void *)Px_GetSourceSize;
    g_vt[SC_SetMaximumFrameLatency] = (void *)Px_SetMaximumFrameLatency;
    g_vt[SC_GetMaximumFrameLatency] = (void *)Px_GetMaximumFrameLatency;
    g_vt[SC_GetFrameLatencyWaitableObject] = (void *)Px_GetFrameLatencyWaitableObject;
    g_vt[SC_SetMatrixTransform] = (void *)Px_SetMatrixTransform;
    g_vt[SC_GetMatrixTransform] = (void *)Px_GetMatrixTransform;
    g_vt[SC_GetCurrentBackBufferIndex] = (void *)Px_GetCurrentBackBufferIndex;
    g_vt[SC_CheckColorSpaceSupport] = (void *)Px_CheckColorSpaceSupport;
    g_vt[SC_SetColorSpace1] = (void *)Px_SetColorSpace1;
    g_vt[SC_ResizeBuffers1] = (void *)Px_ResizeBuffers1;
    g_vt[SC_SetHDRMetaData] = (void *)Px_SetHDRMetaData;
}

static void DestroyProxy(Proxy *p) {
    LOG("대리 화면판 없앰 (프레임 %llu)", (unsigned long long)p->frameNo);
    {
        PxLk l;
        if (g_px == p) g_px = nullptr;
        if (p->mode == 1) {
            WaitIdle12();
            BOOL fs = FALSE;
            if (p->real) { p->real->GetFullscreenState(&fs, nullptr); if (fs) Hooked(p)->SetFullscreenState(FALSE, nullptr); }
            FgPause("대리 화면판 없앰");
            DropRealBuffers(p);
            ReleaseSwapRefs(p);
            DropKeep(p);   // v1.0.1
            if (g_hdr.active) LOG("HDR: 화면판을 없애서 꺼짐 표시 (새 화면판에서 다시 켬)");
            g_hdr.active = false; g_hdr.hudFrameOk = false; g_hdr.sdrFmt = DXGI_FORMAT_UNKNOWN; g_hdr.copyFrame = 0; g_rh.frame = 0;
        } else {
            BOOL fs = FALSE;
            if (p->nat) { p->nat->GetFullscreenState(&fs, nullptr); if (fs) p->nat->SetFullscreenState(FALSE, nullptr); }
            DropNative(p);
        }
        DropFake(p);
        for (int i = 0; i < 3; i++) { SafeRel(p->alloc[i]); SafeRel(p->upl[i]); }
        SafeRel(p->bannerTex);
        SafeRel(p->list); SafeRel(p->allocPost); SafeRel(p->listPost); SafeRel(p->qh); SafeRel(p->tsRb);
        for (auto &e : *p->priv) if (e.unk) e.unk->Release();
        delete p->priv;
        SafeRel(p->fac);
        SafeRel(p->passedDev);
        SafeRel(p->dev);
    }
    p->magic = 0;
    delete p;
}

static DWORD WINAPI TestThread(void *);
static HRESULT MakeProxy(IDXGIFactory *f, IUnknown *dev, const DXGI_SWAP_CHAIN_DESC &desc, IDXGISwapChain **pp, const char *how, void *ret) {
    Proxy *p = new (std::nothrow) Proxy();
    if (!p) return E_OUTOFMEMORY;
    p->vtbl = g_vt; p->seenVt = g_vt;
    p->magic = kProxyMagic;
    p->ref = 1;
    p->priv = new (std::nothrow) std::vector<PrivData>();
    p->fac = f; f->AddRef();
    p->passedDev = dev; dev->AddRef();
    p->dev = g_L.dev; p->dev->AddRef();
    p->desc = desc;
    p->hwnd = desc.OutputWindow;
    LOG("게임 화면판 만들기 받음 (%s, 부른 곳 %s): %s", how, ModOf(ret).c_str(), DescStr(desc).c_str());
    HRESULT hr;
    {
        PxLk l;
        hr = CreateNative(p);
        if (SUCCEEDED(hr)) hr = CreateFake(p);
        if (SUCCEEDED(hr) && !kStartNative && p->canB) {
            if (!SwitchToB(p)) LOG("처음부터 DX12 로 못 함");
        }
    }
    if (FAILED(hr)) {
        LOG("대리 화면판 준비 실패 %s → 원래대로 만듦", HrStr(hr).c_str());
        DropNative(p);
        DropFake(p);
        delete p->priv;
        p->fac->Release(); p->passedDev->Release(); p->dev->Release();
        delete p;
        DXGI_SWAP_CHAIN_DESC d = desc;
        Inside in;
        return ((PFN_CSC)g_hCSC.tramp)(f, dev, &d, pp);
    }
    LOG("대리 화면판 준비됨: %s, DX12 가능=%d %s", DescStr(p->desc).c_str(), p->canB, p->canB ? "" : p->noB.c_str());
    if (!p->canB) Notice("E-DX12-NO", "DX12 로 바꿀 수 없음 — 프레임 생성·DLSS·HDR 꺼짐\n· 까닭: " + p->noB + "\n· 게임 화면판: " + DescStr(p->desc));
    *pp = (IDXGISwapChain *)p;
    g_px = p;
    bool exp = false;
    if (!g_keepMode && g_testStarted.compare_exchange_strong(exp, true)) {
        HANDLE th = CreateThread(nullptr, 0, TestThread, nullptr, 0, nullptr);
        if (th) CloseHandle(th);
    }
    return S_OK;
}
static bool SameDevice(IUnknown *u) {
    if (!u || !g_L.dev) return false;
    ID3D11Device *d = nullptr;
    if (FAILED(u->QueryInterface(__uuidof(ID3D11Device), (void **)&d)) || !d) return false;
    bool same = d == g_L.dev;
    d->Release();
    return same;
}
static HRESULT STDMETHODCALLTYPE Hk_CreateSwapChain(IDXGIFactory *f, IUnknown *dev, DXGI_SWAP_CHAIN_DESC *desc, IDXGISwapChain **pp) {
    PFN_CSC o = (PFN_CSC)g_hCSC.tramp;
    if (IsInside() || !g_L.ok || !dev || !desc || !pp) return o(f, dev, desc, pp);
    g_cscCalls++;
    bool same = SameDevice(dev);
    bool stack = g_exeOk && StackHas(g_exeBase + kRetGameSwap);
    if (!same && !stack) {
        g_cscPass++;
        AcquireSRWLockExclusive(&g_cscLock);
        if (g_cscPassWhy.size() < 400) g_cscPassWhy += Fmt("%s%s(%ux%u)", g_cscPassWhy.empty() ? "" : ", ", ModOf(RET).c_str(), desc->BufferDesc.Width, desc->BufferDesc.Height);
        ReleaseSRWLockExclusive(&g_cscLock);
        static std::atomic<int> n{0};
        if (n++ < 6) LOG("다른 화면판 만들기 (게임 것 아님, 부른 곳 %s) → 그대로", ModOf(RET).c_str());
        return o(f, dev, desc, pp);
    }
    return MakeProxy(f, dev, *desc, pp, same ? (stack ? "같은 장치+게임 자리" : "같은 장치") : "게임 자리", RET);
}
static HRESULT STDMETHODCALLTYPE Hk_CreateSwapChainForHwnd(IDXGIFactory2 *f, IUnknown *dev, HWND hwnd, const DXGI_SWAP_CHAIN_DESC1 *d1,
                                                         const DXGI_SWAP_CHAIN_FULLSCREEN_DESC *fd, IDXGIOutput *out, IDXGISwapChain1 **pp) {
    PFN_CSCH o = (PFN_CSCH)g_hCSCH.tramp;
    if (IsInside() || !g_L.ok || !dev || !d1 || !pp || !SameDevice(dev)) return o(f, dev, hwnd, d1, fd, out, pp);
    DXGI_SWAP_CHAIN_DESC d = {};
    d.BufferDesc.Width = d1->Width; d.BufferDesc.Height = d1->Height; d.BufferDesc.Format = d1->Format;
    if (fd) { d.BufferDesc.RefreshRate = fd->RefreshRate; d.BufferDesc.ScanlineOrdering = fd->ScanlineOrdering; d.BufferDesc.Scaling = fd->Scaling; }
    d.SampleDesc = d1->SampleDesc; d.BufferUsage = d1->BufferUsage; d.BufferCount = d1->BufferCount;
    d.OutputWindow = hwnd; d.Windowed = fd ? fd->Windowed : TRUE; d.SwapEffect = d1->SwapEffect; d.Flags = d1->Flags;
    LOG("게임 장치로 CreateSwapChainForHwnd 가 옴 (부른 곳 %s)", ModOf(RET).c_str());
    IUnknown *f0 = nullptr;
    f->QueryInterface(__uuidof(IDXGIFactory), (void **)&f0);
    HRESULT hr = MakeProxy((IDXGIFactory *)f0, dev, d, (IDXGISwapChain **)pp, "ForHwnd", RET);
    if (f0) f0->Release();
    return hr;
}

// ---------------------------------------------------------------- 게임 장치 연결 (DX12 준비)
static bool InitLink(ID3D11Device *d, ID3D11DeviceContext *c) {
    Link &L = g_L;
    L.dev = d; d->AddRef();
    if (c) { c->AddRef(); L.imm = c; } else d->GetImmediateContext(&L.imm);
    auto fail = [&](const std::string &w) { L.why = w; LOG("DX12 준비 실패: %s → 게임은 지금 방식 그대로", w.c_str());
        Notice("E-DX12-INIT", "DX12 준비 실패 — 프레임 생성·DLSS·HDR·그래픽 탭 꺼짐\n· 실패한 단계: " + w); return false; };
    if (FAILED(d->QueryInterface(__uuidof(ID3D11Device5), (void **)&L.dev5))) return fail("ID3D11Device5 없음");
    if (FAILED(L.imm->QueryInterface(__uuidof(ID3D11DeviceContext4), (void **)&L.imm4))) return fail("ID3D11DeviceContext4 없음");
    if (FAILED(L.imm->QueryInterface(__uuidof(ID3D11DeviceContext3), (void **)&L.imm3))) return fail("ID3D11DeviceContext3 없음");
    {
        IDXGIDevice *xd = nullptr; IDXGIAdapter *a = nullptr;
        if (FAILED(d->QueryInterface(__uuidof(IDXGIDevice), (void **)&xd))) return fail("IDXGIDevice 없음");
        HRESULT hr = xd->GetAdapter(&a);
        xd->Release();
        if (FAILED(hr)) return fail("어댑터 못 얻음");
        DXGI_ADAPTER_DESC ad; a->GetDesc(&ad);
        L.luid = ad.AdapterLuid;
        LOG("게임 장치 그래픽카드: %s (LUID %08lx:%08lx)", W2U(ad.Description).c_str(), (unsigned long)ad.AdapterLuid.HighPart, ad.AdapterLuid.LowPart);
        g_gpuName = W2U(ad.Description);
        g_gpuVendor = ad.VendorId; g_gpuDevId = ad.DeviceId;
        LARGE_INTEGER umd = {};
        if (SUCCEEDED(a->CheckInterfaceSupport(__uuidof(IDXGIDevice), &umd))) {
            unsigned c = HIWORD(umd.LowPart), dd = LOWORD(umd.LowPart);
            g_gpuDriver = ad.VendorId == 0x10DE ? Fmt("%u.%02u", ((c % 10) * 10000 + dd) / 100, ((c % 10) * 10000 + dd) % 100)
                                                : Fmt("%u.%u.%u.%u", HIWORD(umd.HighPart), LOWORD(umd.HighPart), c, dd);
        }
        a->Release();
    }
    std::wstring sysDxgi = std::wstring(g_sysDir) + L"\\dxgi.dll", sysD12 = std::wstring(g_sysDir) + L"\\d3d12.dll";
    HMODULE mx = LoadLibraryW(sysDxgi.c_str());
    HMODULE m12 = LoadLibraryW(sysD12.c_str());
    if (!mx || !m12) return fail("시스템 dxgi/d3d12 못 올림");
    auto pCF2 = (HRESULT(WINAPI *)(UINT, REFIID, void **))GetProcAddress(mx, "CreateDXGIFactory2");
    auto pD12 = (PFN_D3D12_CREATE_DEVICE)GetProcAddress(m12, "D3D12CreateDevice");
    if (!pCF2 || !pD12) return fail("함수 못 찾음");
    LOG("CreateDXGIFactory2 첫머리: %s", Prologue((void *)pCF2).c_str());
    if (FAILED(pCF2(0, __uuidof(IDXGIFactory4), (void **)&L.fac))) return fail("우리 팩토리 못 만듦");
    g_pCF2 = (PFN_CF2)pCF2;   // 9단계: 모니터 HDR 정보를 새로 읽을 때
    if (FAILED(L.fac->EnumAdapterByLuid(L.luid, __uuidof(IDXGIAdapter1), (void **)&L.adp))) return fail("같은 그래픽카드를 못 찾음");
    bool slInited = SlLoadAndInit();
    if (!slInited) LOG("스트림라인 없이 진행: %s", g_fg.slWhy.c_str());
    HRESULT hr = pD12(L.adp, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), (void **)&L.d12);
    if (FAILED(hr)) return fail("DX12 장치 못 만듦 " + HrStr(hr));
    if (slInited) {
        SlAttachDevice(L.d12, L.luid);
        if (!g_fg.slOk) LOG("스트림라인 장치 연결 실패: %s", g_fg.slWhy.c_str());
    }
    D3D12_COMMAND_QUEUE_DESC qd = {};
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    ID3D12Device *qdev = g_fg.proxyDev ? g_fg.proxyDev : L.d12;
    if (FAILED(qdev->CreateCommandQueue(&qd, __uuidof(ID3D12CommandQueue), (void **)&L.q))) return fail("DX12 명령 줄 못 만듦");
    L.q->GetTimestampFrequency(&L.tsFreq);
    for (int i = 0; i < 2; i++) {
        ID3D12Fence *&f12 = i ? L.fDone12 : L.fReady12;
        ID3D11Fence *&f11 = i ? L.fDone11 : L.fReady11;
        if (FAILED(L.d12->CreateFence(0, D3D12_FENCE_FLAG_SHARED, __uuidof(ID3D12Fence), (void **)&f12))) return fail("공유 펜스 못 만듦");
        HANDLE h = nullptr;
        if (FAILED(L.d12->CreateSharedHandle(f12, nullptr, GENERIC_ALL, nullptr, &h))) return fail("공유 펜스 손잡이 못 만듦");
        hr = L.dev5->OpenSharedFence(h, __uuidof(ID3D11Fence), (void **)&f11);
        CloseHandle(h);
        if (FAILED(hr)) return fail("DX11 에서 공유 펜스 못 엶 " + HrStr(hr));
    }
    L.evRender = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    L.evTest = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    // 원본 함수 (디스크 파일 기준)
    LoadImg(mx, g_imgDxgi);
    HMODULE md = GetModuleHandleW((std::wstring(g_sysDir) + L"\\d3d11.dll").c_str());
    LoadImg(md, g_imgD3D11);
    if (!g_imgDxgi.ok) LOG("dxgi 파일 읽기 실패: %s", g_imgDxgi.why.c_str());
    if (!g_imgD3D11.ok) LOG("d3d11 파일 읽기 실패: %s", g_imgD3D11.why.c_str());
    void *ct = Pristine(g_imgD3D11, d, D_CreateTexture2D);
    void *ctCur = (*(void ***)d)[D_CreateTexture2D];
    L.createTex2D = (decltype(L.createTex2D))(ct ? ct : ctCur);
    LOG("DX11 CreateTexture2D: 지금 %s, 원본 %s", ModOf(ctCur).c_str(), ModOf(ct).c_str());
    void *csCur = (*(void ***)L.fac)[F_CreateSwapChain], *chCur = (*(void ***)L.fac)[F_CreateSwapChainForHwnd];
    void *cs = Pristine(g_imgDxgi, L.fac, F_CreateSwapChain), *ch = Pristine(g_imgDxgi, L.fac, F_CreateSwapChainForHwnd);
    LOG("팩토리 함수표 %s: CreateSwapChain 지금 %s / 원본 %s, ForHwnd 지금 %s / 원본 %s", ModOf(*(void **)L.fac).c_str(),
        ModOf(csCur).c_str(), ModOf(cs).c_str(), ModOf(chCur).c_str(), ModOf(ch).c_str());
    if (!cs && ModHandleOf(csCur) == mx) cs = csCur;
    if (!ch && ModHandleOf(chCur) == mx) ch = chCur;
    g_pristineCSCH = (PFN_CSCH)ch;
    if (!cs) return fail("CreateSwapChain 원본 자리를 못 찾음");
    LOG("CreateSwapChain 원본 첫머리: %s", Prologue(cs).c_str());
    if (ch) LOG("CreateSwapChainForHwnd 원본 첫머리: %s", Prologue(ch).c_str());
    g_hCSC.name = "CreateSwapChain";
    if (!InstallInline(g_hCSC, cs, (void *)Hk_CreateSwapChain)) return fail("CreateSwapChain 걸기 실패: " + g_hCSC.how);
    LOG("CreateSwapChain 몸체에 걸었음: %s", g_hCSC.how.c_str());
    if (ch) {
        g_hCSCH.name = "CreateSwapChainForHwnd";
        if (InstallInline(g_hCSCH, ch, (void *)Hk_CreateSwapChainForHwnd)) LOG("CreateSwapChainForHwnd 몸체에 걸었음: %s", g_hCSCH.how.c_str());
        else LOG("CreateSwapChainForHwnd 걸기 실패: %s (우리 화면판 만들기엔 원본 함수 씀)", g_hCSCH.how.c_str());
    }
    SlUpgradeFactory(L.fac, g_hCSC.tramp, g_hCSCH.on ? g_hCSCH.tramp : (void *)g_pristineCSCH);
    InstallCtxHooks();
    InstallShaderCapture(d);   // 셰이더 지문(늘, 진짜 HDR) + 시험 때 톤맵 셰이더 뽑기
    InstallStutterProbe(d);    // 11단계: 끊김 원인 재기 (시험 때만)
    InstallResProbe(L.d12);    // S14-R34: DX12 자원·우리 DX11 그림도 누가 만들고 안 지우나 (14단계 자동 시험 때만)
    if (g_fg.slOk) InstallLoopHook();   // 스트림라인이 되면 여기서 (v1.0.5 와 같음). v1.1.1: 안 되는 카드(라데온·인텔 등)는 첫 넘기기 뒤 — FSR 화면판을 만든 다음 (PresentCore)
    L.ok = true;
    LOG("DX12 준비 끝: 장치·명령 줄·공유 펜스 2개 (시간 눈금 %llu), 스트림라인 %s, DLSS-G %s", (unsigned long long)L.tsFreq,
        g_fg.slOk ? "연결됨" : g_fg.slWhy.c_str(), g_fg.dlssgOk ? "지원" : g_fg.dlssgWhy.c_str());
    return true;
}

// ---------------------------------------------------------------- 시스템 d3d11 장치 만들기 받기
static std::atomic<int> g_devCalls{0};
static HRESULT WINAPI Hk_CreateDevice(IDXGIAdapter *a, D3D_DRIVER_TYPE t, HMODULE sw, UINT fl, const D3D_FEATURE_LEVEL *fls, UINT nfl,
                                      UINT sdk, ID3D11Device **pd, D3D_FEATURE_LEVEL *pfl, ID3D11DeviceContext **pc) {
    bool rend = g_exeOk && StackHas(g_exeBase + kRetRendererDev);
    bool temp = g_exeOk && StackHas(g_exeBase + kRetTempDev);
    ID3D11Device *d = nullptr; ID3D11DeviceContext *c = nullptr;
    HRESULT hr = o_CreateDevice(a, t, sw, fl, fls, nfl, sdk, pd ? &d : nullptr, pfl, pc ? &c : nullptr);
    if (pd) *pd = d;
    if (pc) *pc = c;
    int n = ++g_devCalls;
    LOG("D3D11CreateDevice #%d → %s 장치=%p 어댑터=%p 플래그=0x%x 게임렌더러=%d 기능검사=%d (부른 곳 %s)", n, HrStr(hr).c_str(), (void *)d,
        (void *)a, fl, rend, temp, ModOf(RET).c_str());
    static bool fallbackUsed;
    bool pick = rend;
    if (!pick && !temp && pd && pc && d && !g_L.dev && !fallbackUsed) {
        // 스택에서 게임 렌더러 자리를 못 찾았을 때: 장치·문맥을 둘 다 받는 첫 호출을 게임 장치로 봄 (1단계 기록: 기능 검사는 둘 다 비움)
        fallbackUsed = true;
        pick = true;
        LOG("게임 렌더러 자리를 스택에서 못 찾음 → 장치·문맥을 둘 다 받는 첫 호출을 게임 장치로 봄");
    }
    if (SUCCEEDED(hr) && d && pick) {
        if (g_L.dev) LOG("게임 렌더러 장치가 다시 만들어짐 — 이 모드는 첫 장치만 씀");
        else InitLink(d, c);
    }
    return hr;
}
static bool g_d3dHooked;
static std::wstring g_sysD3D;
// v1.0.5: 함수 몸체에 검. 예전(내보내기 표만 바꿈)은 게임이 시작할 때 이미 시스템 d3d11 을 바로 가져다 쓴 PC(계절 맵·2D 가 없어
//  게임 폴더에 d3d11.dll 이 없는 PC)에서 게임 쪽 가져오기 표가 원래 함수를 그대로 가리켜 장치 만들기를 아예 못 봤음 → 모드가 안 끼어듦
static IHook g_hCD;
static void HookD3D11Module(HMODULE m, bool early) {
    if (g_d3dHooked) return;
    g_d3dHooked = true;
    void *fn = (void *)GetProcAddress(m, "D3D11CreateDevice");
    std::string pro = Prologue(fn);
    bool a = false;
    const char *how = "";
    if (fn) {
        g_hCD.name = "D3D11CreateDevice";
        if (InstallInline(g_hCD, fn, (void *)Hk_CreateDevice)) { o_CreateDevice = (decltype(o_CreateDevice))g_hCD.tramp; a = true; how = "함수 몸체"; }
    }
    if (!a) { a = HookExport(m, "D3D11CreateDevice", (void *)Hk_CreateDevice, (void **)&o_CreateDevice); how = a ? "내보내기 표(몸체 걸기 실패)" : "실패"; }
    LOG("시스템 d3d11 걸기 (%s): CreateDevice=%d %s %s  원래 함수 %s", early ? "이미 올라와 있었음" : "올라오는 순간", a, how, g_hCD.how.c_str(), pro.c_str());
    if (!a) Notice("E-HOOK-D3D", "시스템 d3d11 장치 만들기에 걸지 못함 — 모드가 게임에 안 끼어듦\n· 함수 첫머리: " + pro + "\n· 걸기: " + g_hCD.how);
}
typedef struct { ULONG Flags; PCUNICODE_STRING FullDllName; PCUNICODE_STRING BaseDllName; PVOID DllBase; ULONG SizeOfImage; } LDR_DLL_LOADED_NOTIFICATION_DATA_;
typedef VOID(CALLBACK *PLDR_NOTIFY)(ULONG, const void *, PVOID);
typedef NTSTATUS(NTAPI *PFN_LdrRegister)(ULONG, PLDR_NOTIFY, PVOID, PVOID *);
static PVOID g_notifyCookie;
static bool PathEq(const UNICODE_STRING *u, const std::wstring &w) {
    if (!u || !u->Buffer) return false;
    if (u->Length / 2 != w.size()) return false;
    return CompareStringOrdinal(u->Buffer, u->Length / 2, w.c_str(), (int)w.size(), TRUE) == CSTR_EQUAL;
}
static VOID CALLBACK OnDllNotify(ULONG reason, const void *data, PVOID) {
    if (reason != 1) return;
    auto d = (const LDR_DLL_LOADED_NOTIFICATION_DATA_ *)data;
    if (PathEq(d->FullDllName, g_sysD3D)) HookD3D11Module((HMODULE)d->DllBase, false);
}

// ---------------------------------------------------------------- 그림 저장
static bool SaveBmp(const std::wstring &name, const uint8_t *data, UINT pitch, UINT w, UINT h, bool rgba, UINT x0 = 0, UINT y0 = 0, UINT cw = 0, UINT ch = 0) {
    if (!cw) cw = w;
    if (!ch) ch = h;
    UINT rowB = (cw * 3 + 3) & ~3u;
    std::vector<uint8_t> out(54 + (size_t)rowB * ch);
    uint8_t *b = out.data();
    b[0] = 'B'; b[1] = 'M';
    *(uint32_t *)(b + 2) = (uint32_t)out.size();
    *(uint32_t *)(b + 10) = 54;
    *(uint32_t *)(b + 14) = 40;
    *(int32_t *)(b + 18) = (int32_t)cw;
    *(int32_t *)(b + 22) = (int32_t)ch;
    *(uint16_t *)(b + 26) = 1;
    *(uint16_t *)(b + 28) = 24;
    *(uint32_t *)(b + 34) = rowB * ch;
    for (UINT y = 0; y < ch; y++) {
        const uint8_t *src = data + (size_t)(y0 + y) * pitch + (size_t)x0 * 4;
        uint8_t *dst = b + 54 + (size_t)(ch - 1 - y) * rowB;
        for (UINT x = 0; x < cw; x++) {
            const uint8_t *s = src + x * 4;
            if (rgba) { dst[x * 3] = s[2]; dst[x * 3 + 1] = s[1]; dst[x * 3 + 2] = s[0]; }
            else { dst[x * 3] = s[0]; dst[x * 3 + 1] = s[1]; dst[x * 3 + 2] = s[2]; }
        }
    }
    return WriteAll(name, out.data(), out.size());
}

// ---------------------------------------------------------------- 자동 시험
static HWND g_hwnd;
static bool IsGameForeground() {
    HWND f = GetForegroundWindow();
    if (!f || !g_hwnd) return false;
    return f == g_hwnd || GetAncestor(f, GA_ROOT) == GetAncestor(g_hwnd, GA_ROOT);
}
static void WaitFg(const wchar_t *banner) {
    bool told = false;
    while (!IsGameForeground()) {
        if (!told) { LOG("게임 창이 앞에 없어서 기다림"); SetBanner(L"DLSS 모드 시험 대기 중 — 게임 창을 눌러 주세요"); told = true; }
        Sleep(300);
    }
    if (told) { LOG("게임 창이 다시 앞에 옴"); SetBanner(banner); Sleep(600); }
}
static void Key(WORD scan, bool down) {
    INPUT in = {};
    in.type = INPUT_KEYBOARD;
    in.ki.wScan = scan;
    in.ki.dwFlags = KEYEVENTF_SCANCODE | (down ? 0 : KEYEVENTF_KEYUP);
    SendInput(1, &in, sizeof(in));
}
static const wchar_t *kBusy = L"DLSS 모드 시험 중 — 키보드·마우스를 만지지 마세요 (약 1분, 환경설정에 둔 채로 — 마우스가 저절로 움직여요)";
static void Hold(WORD scan, DWORD ms) { WaitFg(kBusy); Key(scan, true); Sleep(ms); Key(scan, false); }
enum { SC_W = 0x11, SC_A = 0x1E, SC_S = 0x1F, SC_D = 0x20, SC_Q = 0x10, SC_E = 0x12, SC_Z = 0x2C, SC_X = 0x2D };
static void CameraPath(int phase) {
    g_phase = phase;
    LOG("카메라 경로 시작 (단계 %d)", phase);
    Hold(SC_W, 600); Sleep(600);
    Hold(SC_S, 600); Sleep(600);
    Hold(SC_A, 600); Sleep(600);
    Hold(SC_D, 600); Sleep(600);
    Hold(SC_Q, 500); Sleep(700);
    Hold(SC_E, 500); Sleep(700);
    Hold(SC_Z, 60); Sleep(700);
    Hold(SC_Z, 60); Sleep(700);
    Hold(SC_X, 60); Sleep(700);
    Hold(SC_X, 60); Sleep(900);
}
static void Idle(int phase, DWORD ms) { g_phase = phase; LOG("가만히 %u ms (단계 %d)", ms, phase); Sleep(ms); }

struct Stat { size_t n = 0; double med = 0, p95 = 0, p99 = 0, mean = 0, maxv = 0; };
static Stat StatOf(std::vector<double> v) {
    Stat s;
    s.n = v.size();
    if (v.empty()) return s;
    std::sort(v.begin(), v.end());
    double sum = 0;
    for (double x : v) sum += x;
    s.mean = sum / v.size();
    s.med = v[v.size() / 2];
    s.p95 = v[std::min(v.size() - 1, (size_t)(v.size() * 0.95))];
    s.p99 = v[std::min(v.size() - 1, (size_t)(v.size() * 0.99))];
    s.maxv = v.back();
    return s;
}
static Stat PhaseStat(int phase, int what /*0 dt 1 our 2 pres*/) {
    std::vector<double> v;
    AcquireSRWLockShared(&g_frLock);
    bool first = true;
    for (auto &r : g_frames) {
        if (r.phase != phase) { first = true; continue; }
        if (first) { first = false; continue; }  // 단계 첫 프레임은 앞 단계와 걸쳐 있어서 뺌
        v.push_back(what == 0 ? r.dt : what == 1 ? r.ourUs : r.presUs);
    }
    ReleaseSRWLockShared(&g_frLock);
    return StatOf(v);
}
static std::string StatStr(const Stat &s) {
    if (!s.n) return "기록 없음";
    return Fmt("%zu프레임, 가운데 %.2fms(%.0f fps), 평균 %.2fms(%.0f fps), 95%% %.2fms, 99%% %.2fms, 최대 %.1fms", s.n, s.med,
               s.med > 0 ? 1000.0 / s.med : 0, s.mean, s.mean > 0 ? 1000.0 / s.mean : 0, s.p95, s.p99, s.maxv);
}
static void FlushFrames() {
    std::string out = "프레임,시각ms,간격ms,방식,단계,우리처리us,넘기기us,결과,프레임생성,올린장수,입력갖춤,"
                      "셰이더수,셰이더ms,그림수,그림MB,그림ms,버퍼수,버퍼ms,입력배치ms,올리기ms,Map수,Mapms,다른스레드수,다른스레드ms,디스크KB\n";
    if (g_detaching) { if (!TryAcquireSRWLockShared(&g_frLock)) return; }
    else AcquireSRWLockShared(&g_frLock);
    size_t i = 0;
    for (auto &r : g_frames)
        out += Fmt("%zu,%.3f,%.3f,%s,%d,%.1f,%.1f,0x%08X,%d,%d,%d,%u,%.2f,%u,%.2f,%.2f,%u,%.2f,%.2f,%.2f,%u,%.2f,%u,%.2f,%.0f\n", i++, r.t, r.dt,
                   r.mode == 0 ? "A" : r.mode == 1 ? "B1" : "B2", r.phase, r.ourUs, r.presUs, (unsigned)r.hr, r.fg, r.pres, r.valid, r.sa.n[SA_SH], r.sa.ms[SA_SH],
                   r.sa.n[SA_TEX], r.sa.texMB, r.sa.ms[SA_TEX], r.sa.n[SA_BUF], r.sa.ms[SA_BUF], r.sa.ms[SA_IL], r.sa.ms[SA_UPD], r.sa.n[SA_MAP], r.sa.ms[SA_MAP],
                   r.sa.n[SA_OTH], r.sa.ms[SA_OTH], r.sa.ioKB);
    ReleaseSRWLockShared(&g_frLock);
    WriteStr(L"frames.csv", out);
}
static bool MapReady(std::string &why) {
    static int64_t dateSince = 0;
    uint64_t root = 0; uint32_t date = 0;
    bool loaded = false;
    if (g_exeOk) loaded = ReadGame(kDataRoot, root) && root && Readable((void *)(root + kDateOff), 4) &&
                          (memcpy(&date, (void *)(root + kDateOff), 4), date != 0);
    else loaded = TicksMs(Qpc() - g_t0) > 120000;
    if (!loaded) { dateSince = 0; why = "저장 안 불러옴"; return false; }
    if (!dateSince) { dateSince = Qpc(); LOG("게임 날짜 칸 0x%08x — 저장 불러옴", date); }
    if (TicksMs(Qpc() - dateSince) < 10000) { why = "불러온 지 10초 안 됨"; return false; }
    double now = TicksMs(Qpc() - g_t0);
    size_t n = 0; double mx = 0;
    AcquireSRWLockShared(&g_frLock);
    for (size_t i = g_frames.size(); i-- > 0;) {
        if (g_frames[i].t < now - 4000) break;
        n++; mx = std::max(mx, (double)g_frames[i].dt);
    }
    ReleaseSRWLockShared(&g_frLock);
    if (n < 100 || mx > 150) { why = Fmt("최근 4초 프레임 %zu, 최대 간격 %.0fms — 아직 불안정", n, mx); return false; }
    return true;
}
static std::string ModuleList() {
    std::string s = "[올라온 모듈 중 게임 폴더·화면 관련]\n";
    HMODULE mods[1024]; DWORD need = 0;
    if (!EnumProcessModules(GetCurrentProcess(), mods, sizeof(mods), &need)) return s;
    for (DWORD i = 0; i < need / sizeof(HMODULE) && i < 1024; i++) {
        wchar_t p[MAX_PATH * 2];
        GetModuleFileNameW(mods[i], p, MAX_PATH * 2);
        std::wstring w = p;
        std::wstring low = w;
        for (auto &ch : low) ch = towlower(ch);
        bool inGame = !g_gameDir.empty() && CompareStringOrdinal(p, (int)std::min(w.size(), g_gameDir.size()), g_gameDir.c_str(), (int)g_gameDir.size(), TRUE) == CSTR_EQUAL;
        bool gfx = low.find(L"d3d") != std::wstring::npos || low.find(L"dxgi") != std::wstring::npos ||
                   low.find(L"overlay") != std::wstring::npos || low.find(L"nvapi") != std::wstring::npos ||
                   low.find(L"rtss") != std::wstring::npos || low.find(L"reshade") != std::wstring::npos;
        if (!inGame && !gfx) continue;
        MODULEINFO mi = {};
        GetModuleInformation(GetCurrentProcess(), mods[i], &mi, sizeof(mi));
        s += Fmt("  %p %8lu %s\n", mi.lpBaseOfDll, (unsigned long)mi.SizeOfImage, W2U(w).c_str());
    }
    return s;
}

// 진단: 가짜 화면 = 넘긴 화면(점 단위), 넘긴 뒤 화면과의 차이(Steam 등 겉그림)
static std::string g_res;
static void ResLine(const std::string &s) { g_res += s + "\r\n"; LOG("[결과] %s", s.c_str()); }
static void RunDiag(Proxy *p, int var) {
    g_phase = var == 2 ? 26 : 20;
    DiagReq &q = g_diag;
    const char *tag = var == 2 ? "B2" : "B1";
    ID3D12Resource *srcRes = var == 2 ? p->xfer12[0] : p->fake12;
    if (!srcRes || !p->nbuf) { ResLine(Fmt("화면 비교(%s): 원본 텍스처가 없어 건너뜀", tag)); return; }
    D3D12_RESOURCE_DESC fd = srcRes->GetDesc(), bd = p->buf[0]->GetDesc();
    UINT rows; UINT64 rowSize, totF = 0, totB = 0;
    g_L.d12->GetCopyableFootprints(&fd, 0, 1, 0, &q.fpFake, &rows, &rowSize, &totF);
    g_L.d12->GetCopyableFootprints(&bd, 0, 1, 0, &q.fpBuf, &rows, &rowSize, &totB);
    q.w = (UINT)fd.Width; q.h = fd.Height; q.fmt = fd.Format;
    q.rbFake = MkBuf(totF, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
    q.rbPre = MkBuf(totB, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
    q.rbAfter = MkBuf(totB, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
    if (!q.rbFake || !q.rbPre || !q.rbAfter || bd.Width != fd.Width || bd.Height != fd.Height || !Is8888(fd.Format)) {
        ResLine(Fmt("화면 비교(%s): 준비 실패 (크기·형식이 달라서 건너뜀)", tag));
        SafeRel(q.rbFake); SafeRel(q.rbPre); SafeRel(q.rbAfter);
        return;
    }
    q.state = 1;
    for (int i = 0; i < 200 && q.state.load() != 2; i++) Sleep(20);
    if (q.state.load() != 2) {
        ResLine(Fmt("화면 비교(%s): 넘기기가 안 와서 못 함", tag));
        // 렌더 스레드가 늦게 집어 갈 수 있으니 버퍼는 남겨 둠(작은 누수)
        q.state = 0;
        return;
    }
    CpuWait(g_L.fDone12, q.doneVal, g_L.evTest, 5000);
    uint8_t *mf = nullptr, *mp = nullptr, *ma = nullptr;
    D3D12_RANGE all = {0, (SIZE_T)totF}, allB = {0, (SIZE_T)totB}, none = {0, 0};
    q.rbFake->Map(0, &all, (void **)&mf);
    q.rbPre->Map(0, &allB, (void **)&mp);
    q.rbAfter->Map(0, &allB, (void **)&ma);
    if (mf && mp && ma) {
        UINT pf = q.fpFake.Footprint.RowPitch, pb = q.fpBuf.Footprint.RowPitch;
        uint64_t diffPre = 0, diffAfter = 0;
        UINT x0 = q.w, y0 = q.h, x1 = 0, y1 = 0;
        bool swapRB = IsRGBA(fd.Format) != IsRGBA(bd.Format);
        for (UINT y = 0; y < q.h; y++) {
            const uint32_t *a = (const uint32_t *)(mf + (size_t)y * pf);
            const uint32_t *b = (const uint32_t *)(mp + (size_t)y * pb);
            const uint32_t *c = (const uint32_t *)(ma + (size_t)y * pb);
            for (UINT x = 0; x < q.w; x++) {
                uint32_t v = a[x];
                if (swapRB) v = (v & 0xFF00FF00u) | ((v & 0xFF) << 16) | ((v >> 16) & 0xFF);
                if (b[x] != v) diffPre++;
                if ((c[x] & 0xFFFFFF) != (v & 0xFFFFFF)) {
                    diffAfter++;
                    x0 = std::min(x0, x); y0 = std::min(y0, y); x1 = std::max(x1, x); y1 = std::max(y1, y);
                }
            }
        }
        ResLine(Fmt("무손실 확인(%s): 게임 화면과 DX12 화면판에 넘긴 화면이 다른 점 %llu개 / %u개 → %s", tag, (unsigned long long)diffPre,
                    q.w * q.h, diffPre == 0 ? "통과 (점 하나까지 같음)" : "다름"));
        bool rgba = IsRGBA(fd.Format);
        std::wstring wt = var == 2 ? L"B2_" : L"B1_";
        SaveBmp(wt + L"게임화면.bmp", mf, pf, q.w, q.h, rgba);
        SaveBmp(wt + L"넘긴뒤화면.bmp", ma, pb, q.w, q.h, IsRGBA(bd.Format));
        bool steam = GetModuleHandleW(L"GameOverlayRenderer64.dll") != nullptr;
        if (diffAfter) {
            UINT cw = x1 - x0 + 1, ch = y1 - y0 + 1;
            ResLine(Fmt("넘긴 뒤 겉그림(%s): 다른 점 %llu개, 영역 (%u,%u)~(%u,%u) 크기 %ux%u — Steam 오버레이 모듈 %s", tag,
                        (unsigned long long)diffAfter, x0, y0, x1, y1, cw, ch, steam ? "있음" : "없음"));
            if (cw <= 1200 && ch <= 800) {
                UINT px = x0 > 40 ? x0 - 40 : 0, py = y0 > 40 ? y0 - 40 : 0;
                UINT pw = std::min(q.w - px, cw + 80), ph = std::min(q.h - py, ch + 80);
                SaveBmp(wt + L"겉그림_넘긴뒤.bmp", ma, pb, q.w, q.h, IsRGBA(bd.Format), px, py, pw, ph);
                SaveBmp(wt + L"겉그림_게임.bmp", mf, pf, q.w, q.h, rgba, px, py, pw, ph);
            }
        } else {
            ResLine(Fmt("넘긴 뒤 겉그림(%s): 없음 (넘긴 뒤 화면 = 게임 화면) — Steam 오버레이 모듈 %s", tag, steam ? "있음" : "없음"));
        }
    } else {
        ResLine("화면 비교: 읽기 실패");
    }
    if (mf) q.rbFake->Unmap(0, &none);
    if (mp) q.rbPre->Unmap(0, &none);
    if (ma) q.rbAfter->Unmap(0, &none);
    SafeRel(q.rbFake); SafeRel(q.rbPre); SafeRel(q.rbAfter);
    q.state = 0;
}
static RECT WndRect(HWND h) { RECT r = {}; GetWindowRect(h, &r); return r; }
static RECT CliRect(HWND h) { RECT r = {}; GetClientRect(h, &r); return r; }
static std::string RectStr(const RECT &r) { return Fmt("(%ld,%ld)-(%ld,%ld) %ldx%ld", r.left, r.top, r.right, r.bottom, r.right - r.left, r.bottom - r.top); }
static int CountHr(int phase, HRESULT want) {
    int n = 0;
    AcquireSRWLockShared(&g_frLock);
    for (auto &r : g_frames) if (r.phase == phase && r.hr == (int32_t)want) n++;
    ReleaseSRWLockShared(&g_frLock);
    return n;
}
static int CountFrames(int phase) {
    int n = 0;
    AcquireSRWLockShared(&g_frLock);
    for (auto &r : g_frames) if (r.phase == phase) n++;
    ReleaseSRWLockShared(&g_frLock);
    return n;
}
static int CountBad(int phase) {
    int n = 0;
    AcquireSRWLockShared(&g_frLock);
    for (auto &r : g_frames) if (r.phase == phase && FAILED(r.hr)) n++;
    ReleaseSRWLockShared(&g_frLock);
    return n;
}
static void DisarmOnce() {
    static bool done;
    if (done || g_gameDir.empty() || g_keepMode) return;
    done = true;
    std::wstring a = g_gameDir + L"SAN14_DLSS\\arm.txt";
    BOOL ok = DeleteFileW(a.c_str());
    BOOL ok2 = g_fgBackendTestFile ? DeleteFileW((g_gameDir + L"SAN14_DLSS\\fg_backend_test.txt").c_str()) : TRUE;
    LOG("한 번만 시험: 다음 실행부터 안 실림 (표시 지움=%d, 시험용 방식 지움=%d)", ok, ok2);
}
static BOOL CALLBACK FindWndCb(HWND h, LPARAM lp) {
    DWORD pid = 0; GetWindowThreadProcessId(h, &pid);
    if (pid != GetCurrentProcessId() || !IsWindowVisible(h) || GetWindow(h, GW_OWNER)) return TRUE;
    RECT r; if (!GetClientRect(h, &r)) return TRUE;
    auto best = (std::pair<HWND, long> *)lp;
    long area = (r.right - r.left) * (r.bottom - r.top);
    if (area > best->second) { best->first = h; best->second = area; }
    return TRUE;
}
static HWND FindMainWnd() { std::pair<HWND, long> best(nullptr, 0); EnumWindows(FindWndCb, (LPARAM)&best); return best.first; }

// ---------------------------------------------------------------- 4단계 자동 시험
struct FgPhase { int n = 0, fgOn = 0, valid = 0; double presSum = 0; };
static FgPhase FgPhaseOf(int phase) {
    FgPhase f;
    AcquireSRWLockShared(&g_frLock);
    for (auto &r : g_frames) {
        if (r.phase != phase) continue;
        f.n++;
        if (r.fg) { f.fgOn++; f.presSum += r.pres; }
        if (r.valid) f.valid++;
    }
    ReleaseSRWLockShared(&g_frLock);
    return f;
}
static std::string FpsLine(const char *what, int phase) {
    Stat s = PhaseStat(phase, 0);
    FgPhase f = FgPhaseOf(phase);
    if (!s.n) return Fmt("%s: 기록 없음", what);
    double real = s.mean > 0 ? 1000.0 / s.mean : 0;
    double per = f.fgOn ? f.presSum / f.fgOn : 1.0;
    double shown = real * (f.n ? ((double)(f.n - f.fgOn) + f.presSum) / f.n : 1.0);
    return Fmt("%s: 실제 %.0f fps(가운데 %.2fms, 99%% %.2fms, 최대 %.1fms) → 화면에 %.0f fps (프레임 생성 켜진 프레임 %d/%d, 한 번에 %.2f장, 입력 갖춘 프레임 %d)",
               what, real, s.med, s.p99, s.maxv, shown, f.fgOn, f.n, per, f.valid);
}
static const char *StatusKo(uint32_t st) {
    static char buf[256];
    if (!st) return "정상";
    buf[0] = 0;
    if (st & 1) strcat(buf, "화면 해상도 너무 낮음 ");
    if (st & 2) strcat(buf, "리플렉스가 안 켜짐 ");
    if (st & 4) strcat(buf, "HDR 형식 지원 안 함 ");
    if (st & 8) strcat(buf, "카메라 상수 잘못됨 ");
    if (st & 16) strcat(buf, "GetCurrentBackBufferIndex 안 부름 ");
    if (st & ~31u) strcat(buf, "기타 ");
    return buf;
}
static inline float Lum8(const uint8_t *px, bool rgba) {
    float r = rgba ? px[0] : px[2], b = rgba ? px[2] : px[0];
    return 0.2126f * r + 0.7152f * px[1] + 0.0722f * b;
}
static void HsvToBgr(float h, float s, float v, uint8_t *o) {
    h = fmodf(h, 1.0f); if (h < 0) h += 1.0f;
    float c = v * s, x = c * (1 - fabsf(fmodf(h * 6, 2) - 1)), m = v - c, r, g, b;
    int i = (int)(h * 6);
    switch (i) { case 0: r = c; g = x; b = 0; break; case 1: r = x; g = c; b = 0; break; case 2: r = 0; g = c; b = x; break;
                 case 3: r = 0; g = x; b = c; break; case 4: r = x; g = 0; b = c; break; default: r = c; g = 0; b = x; }
    o[0] = (uint8_t)((b + m) * 255); o[1] = (uint8_t)((g + m) * 255); o[2] = (uint8_t)((r + m) * 255);
}
// 입력 점검: 이어진 두 프레임의 글자 없는 화면·최종 화면·깊이·움직임을 읽어 그림 저장 + 움직임으로 앞 프레임을 옮겨 맞춰 봄
static bool g_inputsVerified = false;
static void InputDiag(Proxy *p, const char *what, const wchar_t *fileTag, WORD holdScan) {
    if (!g_fg.inputsOk || !p->fake12) { ResLine(Fmt("입력 점검(%s): 입력 준비 안 됨 (%s)", what, g_fg.inputsWhy.empty() ? "장면 깊이·카메라를 아직 못 찾음" : g_fg.inputsWhy.c_str())); return; }
    InDiag &q = g_inDiag;
    D3D12_RESOURCE_DESC dh = g_fg.hud12->GetDesc(), df = p->fake12->GetDesc(), dd = g_fg.dout12->GetDesc(), dm = g_fg.mvec12->GetDesc();
    UINT rows; UINT64 rs, tH = 0, tF = 0, tD = 0, tM = 0;
    g_L.d12->GetCopyableFootprints(&dh, 0, 1, 0, &q.fpHud, &rows, &rs, &tH);
    g_L.d12->GetCopyableFootprints(&df, 0, 1, 0, &q.fpFinal, &rows, &rs, &tF);
    g_L.d12->GetCopyableFootprints(&dd, 0, 1, 0, &q.fpDepth, &rows, &rs, &tD);
    g_L.d12->GetCopyableFootprints(&dm, 0, 1, 0, &q.fpMv, &rows, &rs, &tM);
    bool ok = true;
    for (int i = 0; i < 2; i++) {
        q.rbHud[i] = MkBuf(tH, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
        q.rbFinal[i] = MkBuf(tF, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
        q.rbDepth[i] = MkBuf(tD, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
        q.rbMv[i] = MkBuf(tM, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
        ok = ok && q.rbHud[i] && q.rbFinal[i] && q.rbDepth[i] && q.rbMv[i];
    }
    auto freeAll = [&]() { for (int i = 0; i < 2; i++) { SafeRel(q.rbHud[i]); SafeRel(q.rbFinal[i]); SafeRel(q.rbDepth[i]); SafeRel(q.rbMv[i]); } };
    UINT W = (UINT)dh.Width, H = dh.Height;
    if (!ok || !Is8888(dh.Format) || !Is8888(df.Format) || df.Width != W || df.Height != H || dd.Width != W || dd.Height != H) {
        ResLine(Fmt("입력 점검(%s): 준비 실패 (형식 %d/%d, 크기 %ux%u / %llux%u / %llux%u)", what, (int)dh.Format, (int)df.Format, W, H,
                    (unsigned long long)df.Width, df.Height, (unsigned long long)dd.Width, dd.Height));
        freeAll();
        return;
    }
    if (holdScan) { WaitFg(kBusy); Key(holdScan, true); Sleep(450); }
    q.idx = 0;
    q.state = 1;
    for (int i = 0; i < 250 && q.state.load() != 2; i++) Sleep(20);
    if (holdScan) Key(holdScan, false);
    if (q.state.load() != 2) {
        ResLine(Fmt("입력 점검(%s): 입력 갖춘 프레임이 이어서 두 번 안 와서 못 함 (입력 갖춘 %llu / 못 갖춘 %llu)", what,
                    (unsigned long long)g_fg.framesValid, (unsigned long long)g_fg.framesInvalid));
        q.state = 0;
        return;  // 렌더 스레드가 늦게 쓸 수 있으니 버퍼는 남김
    }
    CpuWait(g_L.fDone12, q.doneVal, g_L.evTest, 5000);
    uint8_t *mH[2] = {}, *mF[2] = {}, *mD[2] = {}, *mM[2] = {};
    D3D12_RANGE none = {0, 0};
    for (int i = 0; i < 2; i++) {
        D3D12_RANGE a = {0, (SIZE_T)tH}, b = {0, (SIZE_T)tF}, c = {0, (SIZE_T)tD}, d = {0, (SIZE_T)tM};
        q.rbHud[i]->Map(0, &a, (void **)&mH[i]); q.rbFinal[i]->Map(0, &b, (void **)&mF[i]);
        q.rbDepth[i]->Map(0, &c, (void **)&mD[i]); q.rbMv[i]->Map(0, &d, (void **)&mM[i]);
    }
    if (mH[0] && mH[1] && mF[1] && mD[1] && mM[1]) {
        UINT pH = q.fpHud.Footprint.RowPitch, pF = q.fpFinal.Footprint.RowPitch, pD = q.fpDepth.Footprint.RowPitch, pM = q.fpMv.Footprint.RowPitch;
        bool rgbaH = IsRGBA(dh.Format), rgbaF = IsRGBA(df.Format);
        // 1) 글자 차이 (최종 - 글자 없는 화면)
        std::vector<uint8_t> ui((size_t)W * H);
        g_uiMask.assign((size_t)W * H, 0); g_uiMaskW = W; g_uiMaskH = H;
        uint64_t uiN = 0;
        for (UINT y = 0; y < H; y++) {
            const uint8_t *a = mH[1] + (size_t)y * pH, *b = mF[1] + (size_t)y * pF;
            for (UINT x = 0; x < W; x++) {
                const uint8_t *pa = a + x * 4, *pb = b + x * 4;
                int r1 = rgbaH ? pa[0] : pa[2], b1 = rgbaH ? pa[2] : pa[0], r2 = rgbaF ? pb[0] : pb[2], b2 = rgbaF ? pb[2] : pb[0];
                int dmax = std::max(abs(r1 - r2), std::max(abs(pa[1] - pb[1]), abs(b1 - b2)));
                ui[(size_t)y * W + x] = dmax > 3;
                g_uiMask[(size_t)y * W + x] = (uint8_t)std::min(dmax, 255);
                uiN += dmax > 3;
            }
        }
        double uiPct = 100.0 * uiN / ((double)W * H);
        // 2) 깊이·움직임 통계
        std::vector<float> dep;
        dep.reserve((size_t)(W / 4) * (H / 4));
        uint64_t zero = 0, mvBig = 0, mvN = 0;
        double mvSum = 0, mvMax = 0;
        for (UINT y = 0; y < H; y += 4)
            for (UINT x = 0; x < W; x += 4) {
                float d = *(const float *)(mD[1] + (size_t)y * pD + x * 4);
                dep.push_back(d);
                if (d <= 0) zero++;
                const uint16_t *mv = (const uint16_t *)(mM[1] + (size_t)y * pM + x * 4);
                float mx = HalfToFloat(mv[0]), my = HalfToFloat(mv[1]);
                double m = sqrt((double)mx * mx + (double)my * my);
                mvSum += m; mvN++; mvMax = std::max(mvMax, m);
                if (m > 0.25) mvBig++;
            }
        std::sort(dep.begin(), dep.end());
        // 3) 움직임으로 앞 프레임 맞춰 보기 (글자 없는 점만, 2점마다)
        std::vector<float> prevL((size_t)W * H);
        for (UINT y = 0; y < H; y++) for (UINT x = 0; x < W; x++) prevL[(size_t)y * W + x] = Lum8(mH[0] + (size_t)y * pH + x * 4, rgbaH);
        auto sample = [&](float fx, float fy, float &out) -> bool {
            if (fx < 0 || fy < 0 || fx > W - 1.001f || fy > H - 1.001f) return false;
            int x0 = (int)fx, y0 = (int)fy; float ax = fx - x0, ay = fy - y0;
            const float *r0 = &prevL[(size_t)y0 * W + x0], *r1 = r0 + W;
            out = (r0[0] * (1 - ax) + r0[1] * ax) * (1 - ay) + (r1[0] * (1 - ax) + r1[1] * ax) * ay;
            return true;
        };
        double eMv = 0, eZero = 0, eNeg = 0, eFlip = 0; uint64_t nE = 0;
        for (UINT y = 8; y + 8 < H; y += 2)
            for (UINT x = 8; x + 8 < W; x += 2) {
                if (ui[(size_t)y * W + x]) continue;
                const uint16_t *mv = (const uint16_t *)(mM[1] + (size_t)y * pM + x * 4);
                float mx = HalfToFloat(mv[0]), my = HalfToFloat(mv[1]);
                if (!(fabsf(mx) < 4000 && fabsf(my) < 4000)) continue;
                float cur = Lum8(mH[1] + (size_t)y * pH + x * 4, rgbaH), a, b, c, d;
                if (!sample(x + mx, y + my, a) || !sample((float)x, (float)y, b) || !sample(x - mx, y - my, c) || !sample(x + mx, y - my, d)) continue;
                eMv += fabsf(cur - a); eZero += fabsf(cur - b); eNeg += fabsf(cur - c); eFlip += fabsf(cur - d); nE++;
            }
        if (nE) { eMv /= nE; eZero /= nE; eNeg /= nE; eFlip /= nE; }
        double ratio = eZero > 0 ? eMv / eZero : 1;
        bool moving = eZero > 1.0 && mvSum / std::max<uint64_t>(mvN, 1) > 0.3;
        bool mvPass = moving && ratio < 0.7 && eMv <= eNeg && eMv <= eFlip;
        ResLine(Fmt("입력 점검(%s) 글자 없는 화면: 최종 화면과 다른 점 %.1f%% (글자·창이 있는 곳) → %s", what, uiPct,
                    uiPct >= 0.3 && uiPct <= 70 ? "정상 (글자가 빠진 화면)" : uiPct < 0.3 ? "확인 필요 (글자가 남았거나 화면에 글자가 없음)" : "확인 필요 (다른 장면을 잡은 듯)"));
        ResLine(Fmt("입력 점검(%s) 깊이: 가장 작음 %.6f, 가운데 %.6f, 가장 큼 %.6f, 0(하늘·먼 곳) %.1f%% (뒤집힌 깊이: 가까울수록 1)", what, dep.front(),
                    dep[dep.size() / 2], dep.back(), 100.0 * zero / dep.size()));
        ResLine(Fmt("입력 점검(%s) 움직임: 평균 %.2f점, 최대 %.1f점, 0.25점 넘게 움직인 곳 %.1f%%, 이번 프레임 처음 표시=%d", what, mvSum / std::max<uint64_t>(mvN, 1), mvMax,
                    100.0 * mvBig / std::max<uint64_t>(mvN, 1), (int)q.reset[1]));
        ResLine(Fmt("입력 점검(%s) 움직임 맞춰 보기: 앞 프레임을 움직임대로 옮겼을 때 차이 %.2f / 안 옮겼을 때 %.2f (비율 %.2f), 반대로 %.2f, 위아래 뒤집어 %.2f (%llu점) → %s",
                    what, eMv, eZero, ratio, eNeg, eFlip, (unsigned long long)nE,
                    !moving ? "화면이 거의 안 움직여서 판정 못 함" : mvPass ? "통과 (움직임 벡터 방향·크기 맞음)" : "확인 필요"));
        if (mvPass) g_inputsVerified = true;
        // 4) 그림 저장
        std::vector<uint8_t> bgr((size_t)W * H * 3);
        auto toBgr = [&](const uint8_t *m, UINT pitch, bool rgba) {
            for (UINT y = 0; y < H; y++) {
                const uint8_t *r = m + (size_t)y * pitch; uint8_t *o = &bgr[(size_t)y * W * 3];
                for (UINT x = 0; x < W; x++) { o[x * 3] = rgba ? r[x * 4 + 2] : r[x * 4]; o[x * 3 + 1] = r[x * 4 + 1]; o[x * 3 + 2] = rgba ? r[x * 4] : r[x * 4 + 2]; }
            }
        };
        std::wstring ft = fileTag;
        toBgr(mH[1], pH, rgbaH); SavePng(L"입력_" + ft + L"_글자없는화면.png", bgr.data(), W, H);
        toBgr(mF[1], pF, rgbaF); SavePng(L"입력_" + ft + L"_최종화면.png", bgr.data(), W, H);
        UINT hw = W / 2, hh = H / 2;
        std::vector<uint8_t> half((size_t)hw * hh * 3);
        for (UINT y = 0; y < hh; y++) for (UINT x = 0; x < hw; x++) {
            uint8_t v = ui[(size_t)(y * 2) * W + x * 2] ? 255 : 0;
            uint8_t *o = &half[((size_t)y * hw + x) * 3]; o[0] = o[1] = o[2] = v;
        }
        SavePng(L"입력_" + ft + L"_글자차이.png", half.data(), hw, hh);
        for (UINT y = 0; y < hh; y++) for (UINT x = 0; x < hw; x++) {
            float d = *(const float *)(mD[1] + (size_t)(y * 2) * pD + (x * 2) * 4);
            float v = d > 0 ? (float)((log10(d) + 5.0) / 5.0) : 0.f;
            v = std::min(1.f, std::max(0.f, v));
            uint8_t *o = &half[((size_t)y * hw + x) * 3]; o[0] = o[1] = o[2] = (uint8_t)(v * 255);
        }
        SavePng(L"입력_" + ft + L"_깊이.png", half.data(), hw, hh);
        float scale = (float)std::max(4.0, std::min(64.0, mvMax));
        for (UINT y = 0; y < hh; y++) for (UINT x = 0; x < hw; x++) {
            const uint16_t *mv = (const uint16_t *)(mM[1] + (size_t)(y * 2) * pM + (x * 2) * 4);
            float mx = HalfToFloat(mv[0]), my = HalfToFloat(mv[1]);
            float m = sqrtf(mx * mx + my * my);
            HsvToBgr(atan2f(my, mx) / 6.2831853f, std::min(1.f, m / scale), 1.0f, &half[((size_t)y * hw + x) * 3]);
        }
        SavePng(L"입력_" + ft + L"_움직임.png", half.data(), hw, hh);
        ResLine(Fmt("입력 점검(%s) 그림: 입력_%s_글자없는화면·최종화면·글자차이·깊이·움직임.png (움직임 색: 방향=색, 진하기=크기, 최대 %.0f점)", what,
                    W2U(ft).c_str(), scale));
    } else {
        ResLine(Fmt("입력 점검(%s): 읽기 실패", what));
    }
    for (int i = 0; i < 2; i++) {
        if (mH[i]) q.rbHud[i]->Unmap(0, &none);
        if (mF[i]) q.rbFinal[i]->Unmap(0, &none);
        if (mD[i]) q.rbDepth[i]->Unmap(0, &none);
        if (mM[i]) q.rbMv[i]->Unmap(0, &none);
    }
    freeAll();
    q.state = 0;
}
// 5단계: 만든 프레임만 보이게 한 채 창 전체를 연속으로 잡아, 글자·창 자리(진하게 덮인 곳)가 프레임마다 흔들리는지 봄
static void UiCheck(const std::vector<std::vector<uint8_t>> &fr, UINT w, UINT h) {
    if (fr.size() < 2) { ResLine("글자 번짐 점검: 녹화 장수가 모자람"); return; }
    // 글자 자리 지도는 게임 그림 크기 — 녹화(창 크기)가 다르면 비율로 맞춰 읽음 (가로세로 비율이 같을 때)
    if (g_uiMask.empty() || !g_uiMaskW || !g_uiMaskH || fabs((double)w / h - (double)g_uiMaskW / g_uiMaskH) > 0.02) {
        ResLine(Fmt("글자 번짐 점검: 글자 자리 지도(%ux%u)와 녹화 크기(%ux%u)가 안 맞아 못 함", g_uiMaskW, g_uiMaskH, w, h));
        return;
    }
    auto lum = [](const uint8_t *p) { return 0.0722f * p[0] + 0.7152f * p[1] + 0.2126f * p[2]; };
    double uiD = 0, scD = 0, uiMax = 0; uint64_t uiN = 0, scN = 0, uiBad = 0;
    for (size_t k = 0; k + 1 < fr.size(); k++) {
        const uint8_t *a = fr[k].data(), *b = fr[k + 1].data();
        for (UINT y = 0; y < h; y += 2)
            for (UINT x = 0; x < w; x += 2) {
                size_t i = (size_t)y * w + x;
                float d = fabsf(lum(a + i * 3) - lum(b + i * 3));
                uint8_t m = g_uiMask[(size_t)((uint64_t)y * g_uiMaskH / h) * g_uiMaskW + (size_t)((uint64_t)x * g_uiMaskW / w)];
                if (m >= 48) { uiD += d; uiN++; if (d > 24) uiBad++; uiMax = std::max(uiMax, (double)d); }
                else if (m == 0) { scD += d; scN++; }
            }
    }
    if (uiN) uiD /= uiN;
    if (scN) scD /= scN;
    double badPct = uiN ? 100.0 * uiBad / uiN : 0;
    ResLine(Fmt("글자 번짐 점검(만든 프레임끼리 %zu쌍): 글자·창 자리 바뀜 평균 %.2f (크게 바뀐 점 %.2f%%), 장면 자리 바뀜 평균 %.2f → %s", fr.size() - 1, uiD,
                badPct, scD, scD < 2 ? "카메라가 안 움직여 판정 못 함" : (uiD < scD * 0.15 && badPct < 3.0) ? "통과 (글자·창이 흔들리지 않음 — 크게 바뀐 점은 맵 위 이름표처럼 카메라 따라 움직이는 글자)" : "확인 필요 (글자·창이 흔들림)"));
    // 눈으로 볼 수 있게 왼쪽 위(초상화·날짜·명령 메뉴) 자른 그림
    UINT cw = std::min<UINT>(w, 900), ch = std::min<UINT>(h, 1000);
    std::vector<uint8_t> crop((size_t)cw * ch * 3);
    for (UINT y = 0; y < ch; y++) memcpy(&crop[(size_t)y * cw * 3], &fr[1][(size_t)y * w * 3], (size_t)cw * 3);
    SavePng(L"글자확인_만든프레임_왼쪽위.png", crop.data(), cw, ch);
}
static void CapLine(const char *what, const CapResult &c) {
    if (!c.frames) { ResLine(Fmt("화면 녹화(%s): 못 함 — %s", what, c.why.c_str())); return; }
    double presPerSec = c.spanMs > 0 ? c.accum * 1000.0 / c.spanMs : 0;
    ResLine(Fmt("화면 녹화(%s): %d장 %.0fms, 바탕화면 갱신 간격 평균 %.2fms(최소 %.2f, 최대 %.2f), 그동안 화면에 올라온 프레임 초당 %.0f장, 형식 %s%s", what, c.frames, c.spanMs,
                c.avgMs, c.minMs, c.maxMs, presPerSec, c.fmt.c_str(), c.why.empty() ? "" : (" — " + c.why).c_str()));
}
static void SaveRes() { WriteStr(L"결과.txt", g_res); }
static void FgSetWantAndWait(int want, int interp) {
    g_fgInterpOnly = interp;
    g_fgWant = want;
    for (int i = 0; i < 150; i++) { if (g_fg.modeSet == (want && FgAvail() ? 1 : 0) && g_fg.interpSet == (want && FgAvail() ? interp : 0)) break; Sleep(20); }
}
// ---------------------------------------------------------------- 8단계 시험 도구 (그림 읽기·선명도)
// DLSS 결과(글자 없음, point 0) 또는 최종 화면(넘기기 직전, point 1)의 한 구역을 n 장 이어서 읽어 BGR 로 돌려줌
static std::vector<float> g_capNits;   // 9단계: HDR10 로 읽은 마지막 장의 점마다 밝기(nit)
static std::vector<float> g_capSat;    // 9단계 R5: 점마다 색 진하기 (BT.709 직선, (가장 큰 칸 - 가장 작은 칸) / 가장 큰 칸)
static bool SrCapture(int point, UINT x, UINT y, UINT w, UINT h, int n, std::vector<std::vector<uint8_t>> &out, std::string &why) {
    out.clear();
    if (g_cap.state.load() != 0) { why = "읽기 중복"; return false; }
    n = std::max(1, std::min(n, 12));
    Proxy *p = g_px;
    DXGI_FORMAT f = point == 0 ? g_sr.outFmt : (p ? p->realFmt : DXGI_FORMAT_B8G8R8A8_UNORM);
    if (f == DXGI_FORMAT_UNKNOWN) { why = "형식 모름"; return false; }
    D3D12_RESOURCE_DESC td = {};
    td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    td.Width = w; td.Height = h; td.DepthOrArraySize = 1; td.MipLevels = 1; td.Format = f; td.SampleDesc.Count = 1;
    UINT64 total = 0;
    g_L.d12->GetCopyableFootprints(&td, 0, 1, 0, &g_cap.fp, nullptr, nullptr, &total);
    for (int i = 0; i < 12; i++) g_cap.rb[i] = nullptr;
    for (int i = 0; i < n; i++) {
        g_cap.rb[i] = MkBuf(total, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
        if (!g_cap.rb[i]) { for (int k = 0; k < i; k++) SafeRel(g_cap.rb[k]); why = "읽기 버퍼 실패"; return false; }
    }
    g_cap.point = point; g_cap.x = x; g_cap.y = y; g_cap.w = w; g_cap.h = h; g_cap.n = n; g_cap.got = 0; g_cap.val = 0;
    g_cap.state = 1;
    int64_t t0 = Qpc();
    while (g_cap.state.load() == 1 && TicksMs(Qpc() - t0) < 5000) Sleep(5);
    int st = g_cap.state.load();
    bool ok = false;
    if (st == 2 && CpuWait(g_L.fDone12, g_cap.val, g_L.evTest, 3000)) {
        bool rgba = IsRGBA(f);
        bool hdr10 = f == DXGI_FORMAT_R10G10B10A2_UNORM;   // 9단계: HDR10 → 밝기(nit) + 보기용 그림(장면 밝기를 하얀색으로)
        if (hdr10) { g_capNits.assign((size_t)w * h, 0.f); g_capSat.assign((size_t)w * h, 0.f); }
        std::vector<float> lut;
        if (hdr10) {   // 10비트 PQ → nit 표
            lut.resize(1024);
            for (int k = 0; k < 1024; k++) {
                float p = powf(k / 1023.0f, 1.0f / 78.84375f);
                lut[k] = powf(std::max(p - 0.8359375f, 0.0f) / (18.8515625f - 18.6875f * p), 1.0f / 0.1593017578125f) * 10000.0f;
            }
        }
        float inv = 1.0f / std::max(g_hdr.sceneNits, 1.0f);
        bool g22 = g_hdrGamma.load() == 0;   // 보기용 그림은 합치기가 푼 곡선 그대로 되감음 (SDR 그림과 같은 값이면 같은 색)
        auto enc = [g22](float c) -> uint8_t {
            c = std::min(std::max(c, 0.0f), 1.0f);
            c = g22 ? powf(c, 1.0f / 2.2f) : (c <= 0.0031308f ? c * 12.92f : 1.055f * powf(c, 1.0f / 2.4f) - 0.055f);
            return (uint8_t)(c * 255.0f + 0.5f);
        };
        for (int i = 0; i < n; i++) {
            uint8_t *m = nullptr;
            D3D12_RANGE rr = {0, (SIZE_T)total};
            if (FAILED(g_cap.rb[i]->Map(0, &rr, (void **)&m))) continue;
            std::vector<uint8_t> bgr((size_t)w * h * 3);
            for (UINT yy = 0; yy < h; yy++) {
                const uint8_t *row = m + (size_t)yy * g_cap.fp.Footprint.RowPitch;
                uint8_t *o = &bgr[(size_t)yy * w * 3];
                for (UINT xx = 0; xx < w; xx++) {
                    const uint8_t *px = row + xx * 4;
                    if (hdr10) {
                        uint32_t v; memcpy(&v, px, 4);
                        float R = lut[v & 1023], G = lut[(v >> 10) & 1023], B = lut[(v >> 20) & 1023];
                        float r = 1.660491f * R - 0.587641f * G - 0.072850f * B, g = -0.124550f * R + 1.132900f * G - 0.008349f * B,
                              b = -0.018151f * R - 0.100579f * G + 1.118730f * B;
                        g_capNits[(size_t)yy * w + xx] = 0.2627f * R + 0.6780f * G + 0.0593f * B;
                        { float mx = std::max(r, std::max(g, b)), mn = std::min(r, std::min(g, b)); g_capSat[(size_t)yy * w + xx] = mx > 1e-3f ? std::max(0.f, (mx - mn) / mx) : 0.f; }
                        o[xx * 3] = enc(b * inv); o[xx * 3 + 1] = enc(g * inv); o[xx * 3 + 2] = enc(r * inv);
                    } else if (rgba) { o[xx * 3] = px[2]; o[xx * 3 + 1] = px[1]; o[xx * 3 + 2] = px[0]; }
                    else { o[xx * 3] = px[0]; o[xx * 3 + 1] = px[1]; o[xx * 3 + 2] = px[2]; }
                }
            }
            D3D12_RANGE nr = {0, 0};
            g_cap.rb[i]->Unmap(0, &nr);
            out.push_back(std::move(bgr));
        }
        ok = !out.empty();
    } else {
        why = st == 3 ? "구역이 화면 밖" : (st == 1 ? "프레임이 안 옴(그 지점을 안 지남)" : "그래픽카드 대기 실패");
    }
    g_cap.state = 0;
    if (st == 2) {
        for (int i = 0; i < 12; i++) SafeRel(g_cap.rb[i]);
    } else {
        // 그리기 스레드가 복사를 올렸을 수도 있어 놓지 않음 (그래픽카드가 쓰는 중에 놓으면 장치 오류)
        static std::vector<ID3D12Resource *> keep;
        for (int i = 0; i < 12; i++) if (g_cap.rb[i]) { keep.push_back(g_cap.rb[i]); g_cap.rb[i] = nullptr; }
    }
    return ok;
}
static void LumaOf(const std::vector<uint8_t> &bgr, std::vector<float> &y) {
    size_t n = bgr.size() / 3;
    y.resize(n);
    for (size_t i = 0; i < n; i++) y[i] = 0.114f * bgr[i * 3] + 0.587f * bgr[i * 3 + 1] + 0.299f * bgr[i * 3 + 2];
}
// 선명도 = 밝기 라플라시안 절댓값 평균 (클수록 또렷)
static double Sharp(const std::vector<uint8_t> &bgr, UINT w, UINT h) {
    std::vector<float> y;
    LumaOf(bgr, y);
    double s = 0;
    size_t c = 0;
    for (UINT yy = 1; yy + 1 < h; yy++)
        for (UINT xx = 1; xx + 1 < w; xx++) {
            size_t i = (size_t)yy * w + xx;
            s += fabs(4 * y[i] - y[i - 1] - y[i + 1] - y[i - w] - y[i + w]);
            c++;
        }
    return c ? s / c : 0;
}
// 떨림 = 이어진 프레임 사이 밝기 차 평균 (가만히 있을 때 작을수록 안정)
static double TDiff(const std::vector<std::vector<uint8_t>> &fr) {
    if (fr.size() < 2) return 0;
    double s = 0;
    size_t c = 0;
    std::vector<float> a, b;
    LumaOf(fr[0], a);
    for (size_t k = 1; k < fr.size(); k++) {
        LumaOf(fr[k], b);
        for (size_t i = 0; i < a.size() && i < b.size(); i++) s += fabs(a[i] - b[i]);
        c += std::min(a.size(), b.size());
        a.swap(b);
    }
    return c ? s / c : 0;
}
struct ImgStat { bool ok = false; double sharp = 0, tdiff = 0; std::string why; };
static ImgStat Measure(int point, UINT x, UINT y, UINT w, UINT h, int n, const wchar_t *png) {
    ImgStat r;
    std::vector<std::vector<uint8_t>> fr;
    if (!SrCapture(point, x, y, w, h, n, fr, r.why)) return r;
    double s = 0;
    for (auto &f : fr) s += Sharp(f, w, h);
    r.sharp = s / fr.size();
    r.tdiff = TDiff(fr);
    r.ok = true;
    if (png && !SavePng(png, fr.back().data(), w, h)) LOG("그림 저장 실패");
    return r;
}
static std::string ImgStr(const ImgStat &s) {
    if (!s.ok) return "읽기 실패 (" + s.why + ")";
    return Fmt("선명도 %.2f, 가만히 떨림 %.3f", s.sharp, s.tdiff);
}
static RECT MonRect(HWND h) {
    MONITORINFO mi = {};
    mi.cbSize = sizeof(mi);
    HMONITOR m = MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST);
    if (m && GetMonitorInfoW(m, &mi)) return mi.rcMonitor;
    RECT r = {0, 0, 0, 0};
    return r;
}
static bool WaitOut(Proxy *p, UINT w, UINT h, DWORD ms) {
    int64_t t0 = Qpc();
    while (TicksMs(Qpc() - t0) < ms) {
        if (p->outW == w && p->outH == h) return true;
        Sleep(50);
    }
    return p->outW == w && p->outH == h;
}
// 지도 화면(3D 합치기가 거의 매 프레임)인지: 1초 동안 입력 갖춘 프레임이 90% 넘으면 true
static bool WaitScene3D(DWORD ms) {
    int64_t t0 = Qpc();
    while (TicksMs(Qpc() - t0) < ms) {
        uint64_t v0 = g_fg.framesValid, f0 = g_fg.frameCount;
        Sleep(1000);
        uint64_t dv = g_fg.framesValid - v0, df = g_fg.frameCount - f0;
        if (df >= 20 && dv * 10 >= df * 9) return true;
        LOG("지도 화면 대기: 1초에 %llu프레임 중 3D %llu", (unsigned long long)df, (unsigned long long)dv);
    }
    return false;
}
// 시험 시작 직후 게임이 전체 화면↔창·해상도를 바꾸는 중일 수 있음 → 화면판 크기·전체 화면·창 크기가 잠시 그대로일 때까지 기다림 (7단계 R3)
static void WaitSwapStable(Proxy *p, DWORD stableMs, DWORD maxMs) {
    DWORD t0 = GetTickCount(), ts = t0;
    auto snap = [&](UINT &w, UINT &h, BOOL &fs, RECT &c) {
        w = p->desc.BufferDesc.Width; h = p->desc.BufferDesc.Height;
        fs = FALSE; Px_GetFullscreenState(p, &fs, nullptr);
        c = CliRect(p->hwnd);
    };
    UINT w, h; BOOL fs; RECT c;
    snap(w, h, fs, c);
    int changes = 0;
    while (GetTickCount() - t0 < maxMs) {
        Sleep(100);
        UINT w2, h2; BOOL fs2; RECT c2;
        snap(w2, h2, fs2, c2);
        if (w2 != w || h2 != h || fs2 != fs || memcmp(&c2, &c, sizeof(RECT))) { w = w2; h = h2; fs = fs2; c = c2; ts = GetTickCount(); changes++; }
        else if (GetTickCount() - ts >= stableMs) break;
    }
    LOG("화면판 안정 대기: %lu ms, 바뀐 횟수 %d → 게임 %ux%u %s", GetTickCount() - t0, changes, w, h, fs ? "전체 화면" : "창 모드");
}
static void SrSettle(DWORD ms) {
    uint64_t r0 = g_sr.runs;
    Sleep(ms);
    if (g_sr.runs == r0) Sleep(500);
}

// ---------------------------------------------------------------- 7단계 시험 (FSR 프레임 생성)
static std::string Shown5s(uint64_t cb0, uint64_t pr0, double sec) {
    uint64_t cb = g_fsr.cbCalls.load() - cb0, pr = g_fsr.presents - pr0;
    return Fmt("%.0f초 동안 만든 프레임 계산 %llu번(초당 %.0f), 진짜 화면판에 올린 장수 %llu(초당 %.0f)", sec, (unsigned long long)cb, cb / sec,
               (unsigned long long)pr, pr / sec);
}
static void FsrPassLine(const char *what, int phase) {
    FgPhase f = FgPhaseOf(phase);
    double per = f.fgOn ? f.presSum / f.fgOn : 0;
    ResLine(Fmt("%s: 켠 프레임마다 화면에 올린 장수 평균 %.2f → %s", what, per, per >= 1.8 ? "통과" : per > 1.05 ? "일부만 — 확인 필요" : "실패"));
}
static void RunFsrTest(Proxy *p, UINT rw, UINT rh, UINT mw, UINT mh, BOOL fs0) {
    ResLine("");
    ResLine(Fmt("[FSR 준비] 방식 %s (바람 %s), FSR 화면판 %s, 판 %s, 안티랙 2: %s, 리플렉스 %s", FgBackendKo(g_fgBackend),
                g_fgBackendWant.load() == 2 ? "FSR" : g_fgBackendWant.load() == 1 ? "DLSS" : "자동", g_fsr.scOk ? "만듦" : ("못 만듦 — " + g_fsr.why).c_str(),
                g_fsr.scVer.c_str(), g_fsr.al2Why.empty() ? "-" : g_fsr.al2Why.c_str(), g_fg.reflexOk ? "됨" : "안 됨"));
    if (!g_fsr.scOk) { ResLine("FSR 화면판이 없어 시험 못 함"); SaveRes(); return; }
    bool up = g_sr.supported && (rw < mw || rh < mh);
    bool forced = false;
    if (up && !fs0) {
        HRESULT hf = Px_SetFullscreenState(p, TRUE, nullptr);
        forced = SUCCEEDED(hf);
        ResLine(Fmt("시험용으로 잠깐 전체 화면 켬 → %s", HrStr(hf).c_str()));
        Sleep(2500);
    }
    if (up) WaitOut(p, mw, mh, 3000);
    ResLine(WaitScene3D(20000) ? "지도 화면 확인 (3D 합치기가 매 프레임 있음)" : "지도 화면이 아닌 것 같음 — 그대로 진행");
    // 가) RTX 20·30 경로: DLSS 업스케일 + 리플렉스 + FSR 프레임 생성
    ResLine("");
    ResLine(Fmt("[가. 엔비디아 RTX 20·30 경로 — 게임 %ux%u → 화면 %ux%u, DLSS %s, 리플렉스 %s, 주사율 %.0fHz]", rw, rh, p->outW, p->outH,
                p->outW > rw ? g_sr.modeName.c_str() : "안 씀(같은 크기)", g_fg.reflexOk ? "켬" : "없음", FsrHz()));
    FgSetWantAndWait(0, 0);
    Sleep(800);
    Idle(41, 4000);
    WaitFg(kBusy);
    FgSetWantAndWait(1, 0);
    Sleep(1500);
    ResLine(Fmt("켜기: 걸린 모드 %d, 문맥 %s, 판 %s, 진짜 프레임 상한 %.1f fps", g_fg.modeSet, g_fsr.fg ? "있음" : "없음", g_fsr.fgVer.c_str(), FsrCapFps()));
    uint64_t cb0 = g_fsr.cbCalls.load(), pr0 = g_fsr.presents;
    Idle(42, 5000);
    ResLine("가만히 " + Shown5s(cb0, pr0, 5.0));
    WaitFg(kBusy);
    CapLine("FSR 켬 (회전하며, 바탕화면 녹화)", CaptureFrames(L"녹화_FSR켬", 16, SC_E, false));
    CameraPath(43);
    ResLine(FpsLine("FSR 끔 (DLSS 업스케일만)", 41));
    ResLine(FpsLine("FSR 켬 가만히", 42));
    ResLine(FpsLine("FSR 켬 카메라 움직임", 43));
    FsrPassLine("FSR 프레임 생성(가)", 42);
    std::vector<std::vector<uint8_t>> frA;
    UINT aw = 0, ah = 0;
    FgSetWantAndWait(1, 1);
    Sleep(500);
    WaitFg(kBusy);
    CapLine("가 경로 만든 프레임만·창 전체", CaptureFrames(L"녹화_FSR_가_만든프레임만", 4, SC_E, false, true, &frA, &aw, &ah, 2));
    FgSetWantAndWait(1, 0);
    if (g_fg.reflexOk) ResLine("지연(FSR + 리플렉스): " + LatStr(ReflexLatency()));
    ResLine(FsrStatStr());
    SaveRes();
    // 나) AMD·인텔 경로 흉내: DLSS·리플렉스 없이 게임 해상도 그대로 + 우리 프레임 제한
    ResLine("");
    bool srWas = g_srOff;
    g_simNoReflex = 1;
    g_srOff = true;
    g_srRecheck = 1;
    Sleep(2500);
    WaitOut(p, rw, rh, 3000);
    ResLine(WaitScene3D(15000) ? "지도 화면 확인" : "지도 화면이 아닌 것 같음 — 그대로 진행");
    ResLine(Fmt("[나. AMD·인텔 경로 흉내 — DLSS·리플렉스 없이 게임 %ux%u → 화면판 %ux%u, 안티랙 2 %s, 우리 프레임 제한]", rw, rh, p->outW, p->outH,
                g_al2.api ? "켬" : "없음(엔비디아라 흉내만)"));
    InputDiag(p, "나 경로", L"나경로", SC_E);   // 글자 자리 지도도 여기서 만듦
    FgSetWantAndWait(1, 0);
    Sleep(1500);
    ResLine(Fmt("켜기: 걸린 모드 %d, 문맥 %s, 진짜 프레임 상한 %.1f fps", g_fg.modeSet, g_fsr.fg ? "있음" : "없음", FsrCapFps()));
    cb0 = g_fsr.cbCalls.load(); pr0 = g_fsr.presents;
    Idle(44, 5000);
    ResLine("가만히 " + Shown5s(cb0, pr0, 5.0));
    CameraPath(45);
    WaitFg(kBusy);
    CapLine("나 경로 FSR 켬 (회전하며, 바탕화면 녹화)", CaptureFrames(L"녹화_나경로_FSR켬", 16, SC_E, false));
    {
        std::vector<std::vector<uint8_t>> fr;
        UINT fw = 0, fh = 0;
        FgSetWantAndWait(1, 1);
        Sleep(500);
        WaitFg(kBusy);
        CapLine("나 경로 만든 프레임만·창 전체", CaptureFrames(L"녹화_FSR_나_만든프레임만", 4, SC_E, false, true, &fr, &fw, &fh, 2));
        FgSetWantAndWait(1, 0);
        ResLine("나 경로 글자 번짐:");
        UiCheck(fr, fw, fh);
    }
    if (!frA.empty()) { ResLine("가 경로 글자 번짐:"); UiCheck(frA, aw, ah); }
    frA.clear(); frA.shrink_to_fit();
    ResLine(FpsLine("나 경로 FSR 켬 가만히", 44));
    ResLine(FpsLine("나 경로 FSR 켬 카메라 움직임", 45));
    FsrPassLine("FSR 프레임 생성(나)", 44);
    ResLine(FsrStatStr());
    g_simNoReflex = 0;
    g_srOff = srWas;
    g_srRecheck = 1;
    Sleep(2500);
    ResLine(Fmt("되돌림: 진짜 화면판 %ux%u, 리플렉스 %s", p->outW, p->outH, g_fg.reflexOk ? "켬" : "없음"));
    SaveRes();
    if (forced) {
        HRESULT hf = Px_SetFullscreenState(p, FALSE, nullptr);
        Sleep(2500);
        ResLine(Fmt("시험용 전체 화면 끔 → %s, 창 안쪽 %s, 진짜 화면판 %ux%u", HrStr(hf).c_str(), RectStr(CliRect(p->hwnd)).c_str(), p->outW, p->outH));
    }
}
// ---------------------------------------------------------------- 9단계 시험 (HDR · 지연 줄이기)
struct HdrShotR { bool ok = false; double mean = 0, p10 = 0, med = 0, p95 = 0, p999 = 0, maxv = 0, hiPct = 0, peakPct = 0, satHi = 0, satMid = 0; std::string why; std::vector<uint8_t> bgr; };
static double Pct(std::vector<float> &v, double q) {
    if (v.empty()) return 0;
    size_t k = (size_t)std::min<double>((double)v.size() - 1, q * (v.size() - 1));
    std::nth_element(v.begin(), v.begin() + k, v.end());
    return v[k];
}
// 최종 화면(넘기기 직전) 한 구역을 HDR10 그대로 읽어 밝기 분포 + 보기용 그림 + 밝은 곳 지도
static HdrShotR HdrShot(UINT x, UINT y, UINT w, UINT h, const wchar_t *png, const wchar_t *hiPng) {
    HdrShotR r;
    std::vector<std::vector<uint8_t>> fr;
    if (!SrCapture(1, x, y, w, h, 1, fr, r.why)) return r;
    if (g_capNits.size() != (size_t)w * h) { r.why = "HDR10 화면이 아님"; return r; }
    float sc = g_hdr.sceneNits, pk = g_hdr.peakNits;
    double sum = 0; uint64_t hi = 0, nearPk = 0;
    double sHi = 0, sMid = 0; uint64_t nMid = 0;
    for (size_t i = 0; i < g_capNits.size(); i++) {
        float n = g_capNits[i];
        sum += n; if (n >= pk * 0.97f) nearPk++; r.maxv = std::max(r.maxv, (double)n);
        float s = i < g_capSat.size() ? g_capSat[i] : 0.f;
        if (n > sc * 1.1f) { hi++; sHi += s; } else if (n > sc * 0.1f) { nMid++; sMid += s; }
    }
    size_t N = g_capNits.size();
    r.satHi = hi ? sHi / hi : 0; r.satMid = nMid ? sMid / nMid : 0;
    r.mean = sum / N; r.hiPct = 100.0 * hi / N; r.peakPct = 100.0 * nearPk / N;
    std::vector<float> v(g_capNits);
    r.p10 = Pct(v, 0.10); r.med = Pct(v, 0.5); r.p95 = Pct(v, 0.95); r.p999 = Pct(v, 0.999);
    r.bgr = fr[0];
    r.ok = true;
    if (png) SavePng(png, r.bgr.data(), w, h);
    if (hiPng) {   // 장면 밝기보다 10% 넘게 밝은 곳만 색칠 (노랑 → 빨강 = 최대 밝기에 가까움), 나머지는 어둡게
        std::vector<uint8_t> m((size_t)w * h * 3);
        for (size_t i = 0; i < N; i++) {
            float n = g_capNits[i];
            uint8_t *o = &m[i * 3];
            if (n > sc * 1.1f) {
                float t = std::min(1.0f, std::max(0.0f, (n - sc * 1.1f) / std::max(pk - sc * 1.1f, 1.0f)));
                HsvToBgr(0.16f * (1 - t), 1.0f, 1.0f, o);
            } else {
                uint8_t g = (uint8_t)((r.bgr[i * 3] * 0.0722f + r.bgr[i * 3 + 1] * 0.7152f + r.bgr[i * 3 + 2] * 0.2126f) * 0.4f);
                o[0] = o[1] = o[2] = g;
            }
        }
        SavePng(hiPng, m.data(), w, h);
    }
    return r;
}
static std::string HdrShotStr(const HdrShotR &r) {
    if (!r.ok) return "읽기 실패 (" + r.why + ")";
    return Fmt("밝기 평균 %.0f / 어두운 쪽 10%% %.1f / 가운데 %.0f / 95%% %.0f / 99.9%% %.0f / 가장 밝은 점 %.0f nit, 장면 밝기보다 밝은 곳 %.2f%%, 최대 밝기 근처(97%%+) %.3f%%, 색 진하기 밝은 곳 %.2f / 중간 %.2f",
               r.mean, r.p10, r.med, r.p95, r.p999, r.maxv, r.hiPct, r.peakPct, r.satHi, r.satMid);
}
// 두 그림(BGR, 같은 크기)의 어두운~중간 밝기 점끼리 밝기 차 평균 (색·밝기가 SDR 과 같은지)
static double MidDiff(const std::vector<uint8_t> &a, const std::vector<uint8_t> &b, double *pct = nullptr) {
    if (a.size() != b.size() || a.empty()) return -1;
    double s = 0; uint64_t n = 0, all = a.size() / 3;
    for (size_t i = 0; i < a.size(); i += 3) {
        float la = 0.0722f * a[i] + 0.7152f * a[i + 1] + 0.2126f * a[i + 2];
        if (la < 8 || la > 150) continue;
        float lb = 0.0722f * b[i] + 0.7152f * b[i + 1] + 0.2126f * b[i + 2];
        s += fabs(la - lb);
        n++;
    }
    if (pct) *pct = all ? 100.0 * n / all : 0;
    return n ? s / n : -1;
}
static bool SdrShot(UINT x, UINT y, UINT w, UINT h, const wchar_t *png, std::vector<uint8_t> &out, std::string &why) {
    std::vector<std::vector<uint8_t>> fr;
    if (!SrCapture(1, x, y, w, h, 1, fr, why)) return false;
    out = fr[0];
    if (png) SavePng(png, out.data(), w, h);
    return true;
}
static bool HdrSet(int want, DWORD ms) {
    g_hdrWant = want;
    g_hdrRecheck = 1;
    int64_t t0 = Qpc();
    while (TicksMs(Qpc() - t0) < ms) {
        if (g_hdr.active == (want == 1) || (want == 1 && g_hdr.broken)) break;
        Sleep(50);
    }
    return g_hdr.active == (want == 1);
}
// 설정 한 가지를 바꾸기 바로 앞뒤로 같은 구역을 찍어 비교 (카메라가 안 움직이는 사이 — S9-R2 는 사이에 카메라가 돌아 비교가 틀렸음)
template <class F> static void HdrPair(const char *what, UINT x, UINT y, UINT w, UINT h, F set, F unset, const wchar_t *pngB, HdrShotR &a, HdrShotR &b) {
    WaitFg(kBusy);
    a = HdrShot(x, y, w, h, nullptr, nullptr);
    set();
    Sleep(900);   // 밝기 값은 30프레임마다 다시 계산
    b = HdrShot(x, y, w, h, pngB, nullptr);
    unset();
    Sleep(700);
    (void)what;
}
// 시험용 전체 화면: 전체 화면을 켠 뒤 화면 크기를 모니터 해상도로 맞춤(ResizeTarget) → 창이 모니터 크기 → DLSS 가 4K 로 키움.
// (S9-R2: 그냥 켜면 모니터가 2560 으로 바뀜, S9-R3: 해상도 바꾸기 깃발을 빼면 창 크기가 그대로) — 게임이 스스로 전체 화면을 켤 때도 화면 크기를 모니터로 맞춤
static HRESULT TestFullscreen(Proxy *p, BOOL on, UINT mw = 0, UINT mh = 0) {
    HRESULT hr = Px_SetFullscreenState(p, on, nullptr);
    if (!on || FAILED(hr) || !mw || !mh) return hr;
    Sleep(1500);
    RECT c = CliRect(p->hwnd);
    if ((UINT)(c.right - c.left) == mw && (UINT)(c.bottom - c.top) == mh) return hr;
    IDXGIOutput *o = nullptr;
    HRESULT ho = Hooked(p)->GetContainingOutput(&o);
    DXGI_MODE_DESC want = {}, match = {};
    want.Width = mw; want.Height = mh; want.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    want.RefreshRate.Numerator = (UINT)(FsrHz() + 0.5); want.RefreshRate.Denominator = 1;
    HRESULT hm = o ? o->FindClosestMatchingMode(&want, &match, nullptr) : ho;
    SafeRel(o);
    if (FAILED(hm)) { match = want; match.RefreshRate.Numerator = 0; match.RefreshRate.Denominator = 0; }
    match.Format = DXGI_FORMAT_UNKNOWN;
    HRESULT hz;
    { PxLk l; g_fgBlock = 1; FgPause("시험: 화면 크기 맞춤"); InterlockedExchange(&p->fsBusy, 1); }   // 넘기기 쉬게 (잠금은 놓고 부름 — 창 메시지 교착 방지)
    hz = Hooked(p)->ResizeTarget(&match);
    Sleep(300);
    { PxLk l; if (p->mode == 1) RealRebuffer(p, "시험: 화면 크기 맞춘 뒤"); }
    InterlockedExchange(&p->fsBusy, 0);
    g_fgBlock = 0;
    g_srRecheck = 1;
    LOG("시험: 전체 화면 크기를 모니터에 맞춤 %ux%u %u/%u Hz → %s (모드 찾기 %s)", match.Width, match.Height, match.RefreshRate.Numerator, match.RefreshRate.Denominator,
        HrStr(hz).c_str(), HrStr(hm).c_str());
    return hr;
}
static std::string FgStateStr() {
    if (g_fgBackend == 2) return Fmt("FSR 프레임 생성: 걸린 모드 %d, 문맥 %s, 진짜 프레임 상한 %.1f fps", g_fg.modeSet, g_fsr.fg ? "있음" : "없음", FsrCapFps());
    return Fmt("DLSS 프레임 생성 상태: %s (0x%x), 걸린 모드 %d", StatusKo(g_fg.statusLast), g_fg.statusLast, g_fg.modeSet);
}
// ---------------------------------------------------------------- 9단계 R3: 화면 기준 지연 (키 누름 → 바뀐 화면이 바탕화면에 올라옴)
// 엔비디아 PC 지연(흉내 시작 → 그래픽카드 끝)은 프레임 생성이 진짜 프레임을 반 프레임 늦게 보여 주는 몫을 못 셈 → 순정과 비교하려면 화면에서 재야 함.
// 윈도우 화면 복제로 화면 가운데 구역을 계속 받다가, 카메라가 멈춘 상태에서 회전 키를 누르고 처음 달라진 화면이 올라온 시각까지.
struct DispLat {
    ID3D11Device *dev = nullptr; ID3D11DeviceContext *ctx = nullptr;
    IDXGIOutputDuplication *dup = nullptr;
    ID3D11Texture2D *st = nullptr;
    D3D11_BOX box = {};
    UINT w = 0, h = 0; int bpp = 4;
    float expo = 1.0f; bool expoSet = false;
    std::string why;
    IDXGIOutput *outp = nullptr;
    // 진단 (S9-R4 에서 한 장도 못 받음 — 전체 화면에서는 바탕화면 합성을 안 거쳐서였던 걸로 봄)
    uint64_t nOk = 0, nNoPresent = 0, nTimeout = 0, nLost = 0, nOther = 0, nRedup = 0;
    HRESULT lastErr = S_OK;
    ~DispLat() { if (dup) { dup->Release(); } SafeRel(outp); SafeRel(st); SafeRel(ctx); SafeRel(dev); }
    HRESULT Dup() {
        if (dup) { dup->Release(); dup = nullptr; }
        HRESULT hr = E_FAIL;
        IDXGIOutput5 *o5 = nullptr;
        if (SUCCEEDED(outp->QueryInterface(__uuidof(IDXGIOutput5), (void **)&o5)) && o5) {
            DXGI_FORMAT fmts[2] = {DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_B8G8R8A8_UNORM};
            hr = o5->DuplicateOutput1(dev, 0, 2, fmts, &dup);
            o5->Release();
        }
        if (!dup) { IDXGIOutput1 *o1 = nullptr; if (SUCCEEDED(outp->QueryInterface(__uuidof(IDXGIOutput1), (void **)&o1)) && o1) { hr = o1->DuplicateOutput(dev, &dup); o1->Release(); } }
        return hr;
    }
    std::string Diag() const {
        return Fmt("화면 복제: 받은 장 %llu, 새 그림 없는 장 %llu, 기다림 초과 %llu, 끊김 %llu(다시 연결 %llu), 다른 오류 %llu%s", (unsigned long long)nOk, (unsigned long long)nNoPresent,
                   (unsigned long long)nTimeout, (unsigned long long)nLost, (unsigned long long)nRedup, (unsigned long long)nOther,
                   FAILED(lastErr) ? (" (마지막 " + HrStr(lastErr) + ")").c_str() : "");
    }
    bool Init() {
        typedef DPI_AWARENESS_CONTEXT(WINAPI * PFN_SetTDAC)(DPI_AWARENESS_CONTEXT);
        auto setTdac = (PFN_SetTDAC)GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetThreadDpiAwarenessContext");
        if (setTdac) setTdac(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        HWND hw = g_px ? g_px->hwnd : nullptr;
        if (!hw || !o_CreateDevice || !g_L.adp) { why = "준비 안 됨"; return false; }
        D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
        HRESULT hr = o_CreateDevice(g_L.adp, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &dev, nullptr, &ctx);
        if (FAILED(hr)) { why = "장치 실패 " + HrStr(hr); return false; }
        RECT wr; GetClientRect(hw, &wr);
        POINT tl = {0, 0}; ClientToScreen(hw, &tl);
        POINT ctr = {tl.x + (wr.right - wr.left) / 2, tl.y + (wr.bottom - wr.top) / 2};
        IDXGIOutput *out = nullptr; DXGI_OUTPUT_DESC od = {};
        for (UINT i = 0;; i++) {
            IDXGIOutput *o = nullptr;
            if (FAILED(g_L.adp->EnumOutputs(i, &o))) break;
            DXGI_OUTPUT_DESC d; o->GetDesc(&d);
            if (PtInRect(&d.DesktopCoordinates, ctr)) { out = o; od = d; break; }
            o->Release();
        }
        if (out) { outp = out; hr = Dup(); }
        if (!dup) { why = "화면 복제 실패 " + HrStr(hr); return false; }
        DXGI_OUTDUPL_DESC dd; dup->GetDesc(&dd);
        bpp = dd.ModeDesc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT ? 8 : 4;
        w = std::min<UINT>(384, wr.right - wr.left); h = std::min<UINT>(384, wr.bottom - wr.top);
        LONG cx = tl.x - od.DesktopCoordinates.left + ((wr.right - wr.left) - (LONG)w) / 2, cy = tl.y - od.DesktopCoordinates.top + ((wr.bottom - wr.top) - (LONG)h) / 2;
        box = {(UINT)std::max<LONG>(0, cx), (UINT)std::max<LONG>(0, cy), 0, (UINT)std::max<LONG>(0, cx) + w, (UINT)std::max<LONG>(0, cy) + h, 1};
        D3D11_TEXTURE2D_DESC sd = {};
        sd.Width = w; sd.Height = h; sd.MipLevels = 1; sd.ArraySize = 1; sd.Format = dd.ModeDesc.Format; sd.SampleDesc.Count = 1;
        sd.Usage = D3D11_USAGE_STAGING; sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(dev->CreateTexture2D(&sd, nullptr, &st))) { why = "스테이징 실패"; return false; }
        return true;
    }
    // 다음 화면 한 장 (최대 ms 기다림): 성공하면 밝기 표본(8비트 크기)과 화면에 올라온 시각
    bool Next(DWORD ms, std::vector<float> &sig, int64_t &tPresent) {
        if (!dup) { if (outp && SUCCEEDED(Dup())) nRedup++; else { Sleep(ms); return false; } }
        DXGI_OUTDUPL_FRAME_INFO fi; IDXGIResource *r = nullptr;
        HRESULT hr = dup->AcquireNextFrame(ms, &fi, &r);
        if (hr == DXGI_ERROR_WAIT_TIMEOUT) { nTimeout++; return false; }
        if (hr == DXGI_ERROR_ACCESS_LOST) { nLost++; lastErr = hr; dup->Release(); dup = nullptr; return false; }
        if (FAILED(hr)) { nOther++; lastErr = hr; return false; }
        if (fi.LastPresentTime.QuadPart == 0) nNoPresent++; else nOk++;
        bool ok = false;
        if (fi.LastPresentTime.QuadPart != 0 && r) {
            ID3D11Texture2D *tx = nullptr;
            if (SUCCEEDED(r->QueryInterface(__uuidof(ID3D11Texture2D), (void **)&tx)) && tx) {
                ctx->CopySubresourceRegion(st, 0, 0, 0, 0, tx, 0, &box);
                tx->Release();
                tPresent = fi.LastPresentTime.QuadPart;
                ok = true;
            }
        }
        SafeRel(r);
        dup->ReleaseFrame();
        if (!ok) return false;
        D3D11_MAPPED_SUBRESOURCE m;
        if (FAILED(ctx->Map(st, 0, D3D11_MAP_READ, 0, &m))) return false;
        sig.clear();
        std::vector<float> raw;
        for (UINT y = 0; y < h; y += 3) {
            const uint8_t *row = (const uint8_t *)m.pData + (size_t)y * m.RowPitch;
            for (UINT x = 0; x < w; x += 3) {
                float L;
                if (bpp == 8) { const uint16_t *p = (const uint16_t *)row + x * 4; L = 0.2126f * HalfToFloat(p[0]) + 0.7152f * HalfToFloat(p[1]) + 0.0722f * HalfToFloat(p[2]); }
                else { const uint8_t *p = row + x * 4; L = (0.0722f * p[0] + 0.7152f * p[1] + 0.2126f * p[2]) / 255.0f; L = L * L; }
                raw.push_back(L);
            }
        }
        ctx->Unmap(st, 0);
        if (!expoSet && !raw.empty()) {
            std::vector<float> s(raw); std::sort(s.begin(), s.end());
            float hi = s[(size_t)(s.size() * 0.995)];
            expo = hi > 1e-4f ? 1.0f / hi : 1.0f; expoSet = true;
        }
        sig.resize(raw.size());
        for (size_t i = 0; i < raw.size(); i++) sig[i] = (float)LinToSrgb8(raw[i] * expo);
        return true;
    }
};
static double SigDiff(const std::vector<float> &a, const std::vector<float> &b) {
    if (a.size() != b.size() || a.empty()) return 0;
    double s = 0;
    for (size_t i = 0; i < a.size(); i++) s += fabs(a[i] - b[i]);
    return s / a.size();
}
struct DispRes { std::vector<double> ms, pipe; int timeouts = 0, notStill = 0, pipeMiss = 0; double noise = 0; };
static DispRes DispRun(DispLat &d, int phase, int n) {
    DispRes r;
    g_phase = phase;
    std::vector<float> b, ref, prev;
    int64_t tp = 0;
    double noiseSum = 0; int noiseN = 0;
    for (int i = 0; i < n; i++) {
        WaitFg(kBusy);
        // 카메라가 멈췄는지: 350ms 동안 들어온 화면끼리 차이 (그림이 안 바뀌면 화면 복제가 새 장을 안 줌 — S9-R3 → 안 들어오면 멈춘 것)
        double mx = 0;
        int64_t t = Qpc();
        prev.clear();
        while (TicksMs(Qpc() - t) < 350) {
            if (!d.Next(25, b, tp)) continue;
            if (!prev.empty()) mx = std::max(mx, SigDiff(prev, b));
            prev = b;
            ref = b;
        }
        if (mx > 3.0) { r.notStill++; Sleep(300); continue; }
        noiseSum += mx; noiseN++;
        double thr = std::max(2.0, mx * 3 + 0.5);
        for (int k = 0; k < 40 && g_latp.still < 8; k++) Sleep(10);   // 우리 쪽에서도 카메라가 멈춤
        memcpy(g_latp.snap, g_latp.last, sizeof(g_latp.snap));
        int64_t t0 = Qpc();
        g_latp.t0 = t0;
        g_latp.state = 1;
        Key(SC_E, true);
        bool hit = false;
        while (TicksMs(Qpc() - t0) < 700) {
            if (!d.Next(20, b, tp)) continue;
            if (ref.empty() || SigDiff(ref, b) > thr) {
                double ms = (tp > t0 ? tp - t0 : Qpc() - t0) * 1000.0 / g_qpf.QuadPart;
                r.ms.push_back(ms);
                hit = true;
                break;
            }
        }
        for (int k = 0; k < 70 && g_latp.state.load() == 1; k++) Sleep(10);
        if (g_latp.state.load() == 2) r.pipe.push_back(g_latp.ms); else r.pipeMiss++;
        g_latp.state = 0;
        Key(SC_E, false);
        if (!hit) r.timeouts++;
        Sleep(350 + (i * 41) % 120);   // 프레임과 누르는 때가 늘 같은 자리에 오지 않게
        // 키를 뗀 뒤 남은 화면을 비워 기준 그림을 새로 잡음
        int64_t td = Qpc();
        while (TicksMs(Qpc() - td) < 150) { if (d.Next(10, b, tp)) ref = b; }
    }
    r.noise = noiseN ? noiseSum / noiseN : 0;
    return r;
}
static std::string PipeStr(DispRes r, double *med) {
    if (r.pipe.empty()) { if (med) *med = 0; return Fmt("우리가 넘긴 때: 못 잼 (%d번 놓침)", r.pipeMiss); }
    std::vector<float> v(r.pipe.begin(), r.pipe.end());
    double m = Pct(v, 0.5);
    if (med) *med = m;
    return Fmt("키 → 바뀐 진짜 프레임을 우리가 넘김 가운데 %.1fms (가장 짧음 %.1f, 가장 김 %.1f, %zu번, 놓침 %d)", m, Pct(v, 0.0), Pct(v, 1.0), r.pipe.size(), r.pipeMiss);
}
static std::string DispStr(const char *what, DispRes r, double *med) {
    if (r.ms.empty()) { if (med) *med = 0; return Fmt("%s: 화면 기준 못 잼 (시간 초과 %d, 카메라 안 멈춤 %d)", what, r.timeouts, r.notStill); }
    std::vector<float> v(r.ms.begin(), r.ms.end());
    double sum = 0; for (double x : r.ms) sum += x;
    double m = Pct(v, 0.5);
    if (med) *med = m;
    return Fmt("%s: 키 → 화면에 보임 가운데 %.1fms, 평균 %.1fms (가장 짧음 %.1f, 가장 김 %.1f, %zu번, 시간 초과 %d, 카메라 안 멈춤 %d, 화면 흔들림 %.2f)", what, m,
               sum / r.ms.size(), Pct(v, 0.0), Pct(v, 1.0), r.ms.size(), r.timeouts, r.notStill, r.noise);
}
// 순정(프레임 생성·리플렉스 없음)과 비교: YOO 기준 — 프레임 생성 + 리플렉스 지연이 순정 이하여야 의미 있음
static void RunLatencyVsStock(Proxy *p) {
    ResLine("");
    BOOL fsNow = FALSE;
    if (p->real) p->real->GetFullscreenState(&fsNow, nullptr);
    ResLine(Fmt("[지연 — 순정과 비교 (평소 화면: %s %ux%u, 화면 기준: 키 누름 → 바뀐 화면이 바탕화면에 올라옴, 12번씩)]", fsNow ? "전체 화면" : "창", p->outW, p->outH));
    DispLat d;
    if (!d.Init()) { ResLine("화면 복제를 못 해서 못 잼: " + d.why); return; }
    double hz = FsrHz();
    int capUs = hz >= 60 ? (int)(1e6 / (hz - 3.0) + 0.5) : 0;
    struct M { const char *name; int fg, reflex, cap, phase; double med = 0, pmed = 0; LatStat ls; };
    M ms[5] = {{"순정 (프레임 생성·리플렉스 없음)", 0, 0, 0, 71}, {"리플렉스만", 0, 1, 0, 72}, {"프레임 생성 + 리플렉스 + 화면 상한(평소 설정)", 1, 1, 1, 73},
               {"프레임 생성 + 리플렉스, 상한 없음", 1, 1, 0, 74}, {"순정 다시", 0, 0, 0, 75}};
    for (auto &m : ms) {
        g_simNoReflex = m.reflex ? 0 : 1;
        g_reflexLimitWant = m.cap ? capUs : 0;
        FgSetWantAndWait(m.fg, 0);
        Sleep(1200);
        Idle(m.phase, 2500);
        DispRes r = DispRun(d, m.phase, 12);
        m.ls = ReflexLatency();
        ResLine(DispStr(m.name, r, &m.med));
        ResLine("  " + PipeStr(r, &m.pmed));
        ResLine("  " + FpsLine(m.name, m.phase));
        ResLine(Fmt("  엔비디아 PC 지연(프레임 생성이 늦추는 몫은 안 셈%s): %s", m.reflex ? "" : ", 리플렉스 꺼도 재는 값", LatStr(m.ls).c_str()));
        ResLine("  " + d.Diag());
        SaveRes();
    }
    g_simNoReflex = 0;
    g_reflexLimitWant = 0;
    FgSetWantAndWait(1, 0);
    double pstock = (ms[0].pmed + ms[4].pmed) / 2;
    if (pstock > 0 && ms[2].pmed > 0)
        ResLine(Fmt("정리(우리가 넘긴 때 기준, 프레임 생성이 늦추는 몫 빠짐): 순정 %.1fms, 리플렉스만 %.1fms (%+.1f), 프레임 생성 + 리플렉스 평소 %.1fms (%+.1f), 상한 없음 %.1fms (%+.1f)",
                    pstock, ms[1].pmed, ms[1].pmed - pstock, ms[2].pmed, ms[2].pmed - pstock, ms[3].pmed, ms[3].pmed - pstock));
    double stock = (ms[0].med + ms[4].med) / 2;
    if (stock > 0 && ms[2].med > 0)
        ResLine(Fmt("정리: 순정 %.1fms(두 번 평균), 리플렉스만 %.1fms (%+.1f), 프레임 생성 + 리플렉스 평소 설정 %.1fms (%+.1f), 상한 없음 %.1fms (%+.1f) — 기준: 프레임 생성 + 리플렉스가 순정 이하",
                    stock, ms[1].med, ms[1].med - stock, ms[2].med, ms[2].med - stock, ms[3].med, ms[3].med - stock));
}
static std::wstring Utf8ToW(const char *s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    std::wstring w(n > 0 ? n - 1 : 0, L'\0');
    if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s, -1, &w[0], n);
    return w;
}
// 진짜 HDR(S9-R5) — 화면 전체: 진짜 HDR / 예전 밝기 펴기 / 밝은 곳 세기 약·강, 켬·끔 프레임
static void RealHdrCompare(const char *where, UINT ow, UINT oh, int phase) {
    ResLine("");
    ResLine(Fmt("[진짜 HDR — %s %ux%u] ", where, ow, oh) + HdrStatStr());
    std::wstring tag = Utf8ToW(where);
    WaitFg(kBusy);
    HdrShotR rr = HdrShot(0, 0, ow, oh, (L"HDR_7_진짜HDR_전체_" + tag + L".png").c_str(), (L"HDR_7_진짜HDR_밝은곳_" + tag + L".png").c_str());
    g_hdrReal = 0; Sleep(900);
    HdrShotR ro = HdrShot(0, 0, ow, oh, (L"HDR_8_밝기펴기_전체_" + tag + L".png").c_str(), (L"HDR_8_밝기펴기_밝은곳_" + tag + L".png").c_str());
    g_hdrReal = 1; Sleep(900);
    g_hdrPop = 0; Sleep(900);
    HdrShotR rl = HdrShot(0, 0, ow, oh, nullptr, (L"HDR_9_세기약_밝은곳_" + tag + L".png").c_str());
    g_hdrPop = 2; Sleep(900);
    HdrShotR rh2 = HdrShot(0, 0, ow, oh, nullptr, (L"HDR_9_세기강_밝은곳_" + tag + L".png").c_str());
    g_hdrPop = 1; Sleep(900);
    ResLine("진짜 HDR(세기 보통): " + HdrShotStr(rr));
    ResLine("예전 밝기 펴기: " + HdrShotStr(ro));
    ResLine("진짜 HDR 세기 약: " + HdrShotStr(rl));
    ResLine("진짜 HDR 세기 강: " + HdrShotStr(rh2));
    ResLine(Fmt("밝은 곳 색 진하기: 밝기 펴기 %.2f → 진짜 HDR %.2f (진짜가 커야 맞음: 하얗게 바래던 밝은 곳에 색이 돌아옴), 중간 밝기 %.2f → %.2f (거의 같아야 맞음)",
                ro.satHi, rr.satHi, ro.satMid, rr.satMid));
    ResLine(Fmt("밝은 곳 99.9%%: 약 %.0f / 보통 %.0f / 강 %.0f nit (차례로 커야 맞음), 가운데값 %.0f / %.0f / %.0f (같아야 맞음)", rl.p999, rr.p999, rh2.p999, rl.med, rr.med, rh2.med));
    g_hdrReal = 0; Sleep(600);
    Idle(phase, 3000);
    ResLine(FpsLine("밝기 펴기 (진짜 HDR 끔)", phase));
    g_hdrReal = 1; Sleep(600);
    Idle(phase + 1, 3000);
    ResLine(FpsLine("진짜 HDR 켬", phase + 1));
    ResLine("[진짜 HDR] " + HdrStatStr());
    SaveRes();
}
// 카메라가 키에 반응하는지 (S9-R3~R5: 전체 화면을 억지로 바꾼 뒤엔 게임이 키를 안 받았음 → 지연·회전 녹화가 다 헛돎)
static bool KeyWorks() {
    WaitFg(kBusy);
    for (int k = 0; k < 60 && g_latp.still < 8; k++) Sleep(10);
    float snap[20]; memcpy(snap, g_latp.last, sizeof(snap));
    Key(SC_E, true);
    bool moved = false;
    for (int k = 0; k < 50 && !moved; k++) { Sleep(10); moved = memcmp(snap, g_latp.last, sizeof(snap)) != 0; }
    Key(SC_E, false);
    Sleep(400);
    return moved;
}
static void KeyCheckLine(const char *when) {
    bool ok = KeyWorks();
    if (!ok) {   // 게임 창을 다시 '눌린' 상태로 알려 줌 (마우스는 안 씀)
        HWND hw = g_px ? g_px->hwnd : nullptr;
        if (hw) { SetForegroundWindow(hw); SendMessageW(hw, WM_ACTIVATEAPP, TRUE, 0); SendMessageW(hw, WM_ACTIVATE, WA_CLICKACTIVE, 0); SendMessageW(hw, WM_SETFOCUS, 0, 0); }
        Sleep(500);
        bool ok2 = KeyWorks();
        ResLine(Fmt("키 반응(%s): 안 함 → 창 다시 깨운 뒤 %s", when, ok2 ? "반응함" : "여전히 안 함 (이 뒤 키로 하는 시험은 믿을 수 없음)"));
        return;
    }
    ResLine(Fmt("키 반응(%s): 회전 키에 카메라가 움직임", when));
}
// 시험용 4K 전체 화면: 켜고 → 모니터 크기로 맞춤, 안 되면 한 번 껐다 다시 (S9-R5: 한 번에 안 되고 창이 2582x1496 으로 남은 적 있음)
static bool Try4K(Proxy *p, UINT mw, UINT mh) {
    for (int t = 0; t < 2; t++) {
        HRESULT hf = TestFullscreen(p, TRUE, mw, mh);
        Sleep(1500);
        bool outOk = WaitOut(p, mw, mh, 5000);
        ResLine(Fmt("시험용 전체 화면 켬(%d번째) → %s, 창 안쪽 %s, 진짜 화면판 %ux%u → %s", t + 1, HrStr(hf).c_str(), RectStr(CliRect(p->hwnd)).c_str(), p->outW, p->outH,
                    outOk ? "모니터 크기 (DLSS 업스케일)" : "모니터 크기가 아님"));
        if (outOk) return true;
        TestFullscreen(p, FALSE);
        Sleep(2500);
    }
    return false;
}
static void HdrBlock(Proxy *p, int hdrWas, UINT rw, UINT rh) {
    UINT ow = p->outW, oh = p->outH;
    UINT cw = std::min<UINT>(1280, ow), ch = std::min<UINT>(720, oh), cx = (ow - cw) / 2, cy = (oh - ch) / 2;
    UINT uw = std::min<UINT>(960, ow), uh = std::min<UINT>(540, oh);
    ResLine(Fmt("게임 %ux%u → 화면 %ux%u, DLSS %s (실행 %llu번), 프레임 생성 켬", rw, rh, ow, oh, ow > rw ? g_sr.modeName.c_str() : "안 씀(같은 크기)",
                (unsigned long long)g_sr.runs));
    FgSetWantAndWait(1, 0);
    // 0) 진짜 HDR(S9-R4) 준비: 게임 톤맵 셰이더와 그 입력을 한 번 뽑음
    if (g_bc) {
        g_tm.state = 1;
        int64_t t0 = Qpc();
        while (g_tm.state.load() != 3 && TicksMs(Qpc() - t0) < 5000) Sleep(20);
        if (g_tm.state.load() == 3)
            ResLine("[톤맵 셰이더 뽑기] " + TmWrite() + Fmt(" (본 픽셀 셰이더 %llu개 중 3D 그림 읽는 것 %llu개 기억, %.1f MB)", (unsigned long long)g_bcSeenPs,
                                                       (unsigned long long)g_bcCount, g_bcBytes / 1048576.0));
        else { g_tm.state = 0; ResLine(Fmt("[톤맵 셰이더 뽑기] 못 함 — 톤맵 패스를 못 봄 (합치기 입력 %s)", g_hdr.tmOut ? "찾음" : "못 찾음")); }
        SaveRes();
    } else {
        ResLine("[톤맵 셰이더 뽑기] 셰이더 기억이 꺼져 있음");
    }
    // 1) SDR 기준
    HdrSet(0, 3000);
    Sleep(800);
    Idle(51, 4000);
    WaitFg(kBusy);
    std::vector<uint8_t> sdrC, sdrU, sdrC2;
    std::string why;
    bool okC = SdrShot(cx, cy, cw, ch, L"HDR_0_SDR_가운데.png", sdrC, why);
    bool okU = SdrShot(0, 0, uw, uh, L"HDR_0_SDR_글자.png", sdrU, why);
    ResLine(Fmt("SDR 기준 그림: 가운데 %s, 왼쪽 위 글자 %s", okC ? "읽음" : why.c_str(), okU ? "읽음" : why.c_str()));
    ResLine(FpsLine("SDR (HDR 끔)", 51));
    SaveRes();
    ResLine("");
    if (!g_hdr.displayHdr) {
        ResLine("[HDR] 윈도우 HDR 이 꺼져 있어 HDR 시험 못 함");
    } else {
        // 2) HDR 켬 — 켠 바로 뒤 SDR 과 같은 자리를 찍어 색이 같은지
        bool on = HdrSet(1, 4000);
        ResLine(Fmt("[HDR 켬] %s — %s", on ? "켜짐" : "못 켬", g_hdr.lastSwitch.c_str()));
        if (on) {
            DXGI_SWAP_CHAIN_DESC1 d1 = {};
            p->real->GetDesc1(&d1);
            ResLine(Fmt("진짜 화면판: %ux%u 형식 %d (24 = HDR10 10비트), 글자 없는 화면 %ux%u", d1.Width, d1.Height, (int)d1.Format, g_hdr.hw, g_hdr.hh));
            Sleep(1200);
            WaitFg(kBusy);
            HdrShotR c = HdrShot(cx, cy, cw, ch, L"HDR_1_켬_가운데.png", L"HDR_1_켬_가운데_밝은곳.png");
            HdrShotR u = HdrShot(0, 0, uw, uh, L"HDR_1_켬_글자.png", nullptr);
            ResLine("HDR 가운데: " + HdrShotStr(c));
            ResLine("HDR 왼쪽 위 글자: " + HdrShotStr(u));
            double pc = 0, pu = 0;
            if (c.ok && okC) {
                double d = MidDiff(sdrC, c.bgr, &pc);
                ResLine(Fmt("어두운~중간 밝기가 SDR 과 같은지(가운데 %.0f%% 점): 밝기 차 평균 %.2f (8비트 단계) → %s", pc, d,
                            d < 0 ? "판정 못 함" : d < 6 ? "같음 (색감 그대로)" : d < 14 ? "조금 다름" : "확인 필요"));
            }
            if (u.ok && okU) {
                double d = MidDiff(sdrU, u.bgr, &pu);
                ResLine(Fmt("글자 구역이 SDR 과 같은지(왼쪽 위 %.0f%% 점): 밝기 차 평균 %.2f → %s", pu, d, d < 0 ? "판정 못 함" : d < 6 ? "같음" : d < 14 ? "조금 다름" : "확인 필요"));
            }
            // 3) 설정 단계: 바꾸기 바로 앞뒤 (카메라 안 움직임)
            HdrShotR a, b;
            HdrPair("최대 낮게", cx, cy, cw, ch, std::function<void()>([] { g_hdrPeakLow = 1; }), std::function<void()>([] { g_hdrPeakLow = 0; }),
                    L"HDR_2_최대낮게_가운데.png", a, b);
            ResLine(Fmt("최대 밝기 한 단계 낮게: 99.9%% %.0f → %.0f nit (%.2f배), 가장 밝은 점 %.0f → %.0f (바라는 값: 밝은 곳 약 0.75배)", a.p999, b.p999, a.p999 > 0 ? b.p999 / a.p999 : 0,
                        a.maxv, b.maxv));
            HdrPair("글자 밝게", 0, 0, uw, uh, std::function<void()>([] { g_hdrUi = 2; }), std::function<void()>([] { g_hdrUi = 1; }), L"HDR_3_글자밝게_글자.png", a, b);
            ResLine(Fmt("글자 밝게: 왼쪽 위 95%% %.0f → %.0f nit (%.2f배, 바라는 값: 글자 약 1.25배)", a.p95, b.p95, a.p95 > 0 ? b.p95 / a.p95 : 0));
            HdrPair("장면 밝게", cx, cy, cw, ch, std::function<void()>([] { g_hdrScene = 2; }), std::function<void()>([] { g_hdrScene = 1; }), L"HDR_4_장면밝게_가운데.png", a, b);
            ResLine(Fmt("장면 밝게: 가운데값 %.0f → %.0f nit (%.2f배, 바라는 값 약 1.25배)", a.med, b.med, a.med > 0 ? b.med / a.med : 0));
            HdrPair("곡선 sRGB", cx, cy, cw, ch, std::function<void()>([] { g_hdrGamma = 1; }), std::function<void()>([] { g_hdrGamma = 0; }), L"HDR_5_곡선sRGB_가운데.png", a, b);
            ResLine(Fmt("어두운 곳 곡선: 감마 2.2 → sRGB 어두운 쪽 10%% %.1f → %.1f nit (%.2f배), 가운데값 %.0f → %.0f (sRGB 가 어두운 곳을 더 띄우는 게 맞음)", a.p10, b.p10,
                        a.p10 > 0 ? b.p10 / a.p10 : 0, a.med, b.med));
            SaveRes();
            RealHdrCompare("창", ow, oh, 56);
            SaveRes();
            // 4) HDR 로 프레임 생성·카메라
            Idle(52, 5000);
            WaitFg(kBusy);
            ResLine(FgStateStr());
            ResLine(HdrStatStr());
            FsrPassLine("HDR + 프레임 생성", 52);
            ResLine(FpsLine("HDR 켬 가만히", 52));
            if (g_fgBackend == 2) ResLine(FsrStatStr());
            SaveRes();
            CameraPath(53);
            ResLine(FpsLine("HDR 켬 카메라 움직임", 53));
            CapLine("HDR 켬 (회전하며, 바탕화면 녹화)", CaptureFrames(L"녹화_HDR켬", 8, SC_E, false));
            {
                std::vector<std::vector<uint8_t>> fr;
                UINT fw = 0, fh = 0;
                FgSetWantAndWait(1, 1);
                Sleep(500);
                WaitFg(kBusy);
                CapLine("HDR 만든 프레임만·창 전체", CaptureFrames(L"녹화_HDR_만든프레임만", 4, SC_E, false, true, &fr, &fw, &fh, 2));
                FgSetWantAndWait(1, 0);
            }
            if (g_fg.reflexOk && g_fgBackend != 2) ResLine("지연(HDR + DLSS 프레임 생성): " + LatStr(ReflexLatency()));
            if (g_fg.reflexOk && g_fgBackend == 2) ResLine("지연(HDR + FSR + 리플렉스): " + LatStr(ReflexLatency()));
            SaveRes();
        }
        // 5) HDR 끔 → 끄기 바로 앞 HDR 그림과 끈 뒤 SDR 그림이 같은 색인지 (카메라 안 움직임)
        WaitFg(kBusy);
        HdrShotR last = HdrShot(cx, cy, cw, ch, nullptr, nullptr);
        bool off = HdrSet(0, 4000);
        Sleep(1200);
        WaitFg(kBusy);
        std::string w2;
        bool ok2 = SdrShot(cx, cy, cw, ch, L"HDR_6_끔_가운데.png", sdrC2, w2);
        DXGI_SWAP_CHAIN_DESC1 d1 = {};
        p->real->GetDesc1(&d1);
        double dd = ok2 && last.ok ? MidDiff(last.bgr, sdrC2) : -1;
        ResLine(Fmt("[HDR 끔] %s, 진짜 화면판 형식 %d, 끄기 바로 앞 HDR 과 밝기 차 %.2f → %s", off ? "꺼짐" : "못 끔", (int)d1.Format, dd,
                    dd < 0 ? "판정 못 함" : dd < 6 ? "그대로 돌아옴" : "확인 필요"));
        Idle(54, 3000);
        ResLine(FpsLine("HDR 끈 뒤", 54));
        SaveRes();
    }
}
static void RunHdrTest(Proxy *p, UINT rw, UINT rh, UINT mw, UINT mh, BOOL fs0) {
    int hdrWas = g_hdrWant.load();
    ResLine("");
    if (!hdrWas) { HdrQueryDisplay(p->hwnd); HdrUpdateLevels(); }   // HDR 이 켜져 있으면 넘기기 쪽이 이미 읽음
    else for (int i = 0; i < 40 && !g_hdr.dispChecked; i++) Sleep(50);
    ResLine(Fmt("[HDR 준비] 모니터: %s → %s, 윈도우 SDR 콘텐츠 밝기 %.0f nit", g_hdr.dispWhy.c_str(), g_hdr.displayHdr ? "윈도우 HDR 켜짐" : "HDR 아님", g_hdr.sdrWhite));
    ResLine(Fmt("기본 밝기: 장면 %.0f nit, 글자 %.0f nit, 최대 %.0f nit (모니터 최대 %.0f, 화면 전체 %.0f), 프레임 생성 %s", g_hdr.sceneNits, g_hdr.uiNits, g_hdr.peakNits,
                g_hdr.maxNits, g_hdr.fullNits, FgBackendKo(g_fgBackend)));
    if (g_fgBackend == 2)
        ResLine(Fmt("FSR 준비: 화면판 %s, 판 %s, 안티랙 2: %s, 리플렉스 %s", g_fsr.scOk ? "만듦" : ("못 만듦 — " + g_fsr.why).c_str(), g_fsr.scVer.c_str(),
                    g_fsr.al2Why.empty() ? "-" : g_fsr.al2Why.c_str(), g_fg.reflexOk ? "됨" : "안 됨"));
    ResLine(WaitScene3D(20000) ? "지도 화면 확인 (3D 합치기가 매 프레임 있음)" : "지도 화면이 아닌 것 같음 — 그대로 진행");
    SrSettle(1500);
    // A) 지연: 평소 화면(창)에서, 전체 화면을 건드리기 전에 (키가 확실히 먹을 때)
    KeyCheckLine("시험 처음");
    RunLatencyVsStock(p);
    // B) HDR: 평소 화면(창)
    ResLine("");
    ResLine("[HDR — 평소 화면(창)]");
    HdrBlock(p, hdrWas, rw, rh);
    g_hdrWant = hdrWas; g_hdrRecheck = 1;
    Sleep(1500);
    SaveRes();
    // C) 4K DLSS(전체 화면) 에서 진짜 HDR: 게임 그림(2560)보다 큰 화면이라 비율을 늘려 씀
    if (g_sr.supported && (rw < mw || rh < mh) && !fs0) {
        ResLine("");
        ResLine("[4K DLSS + 진짜 HDR — 시험용 전체 화면]");
        bool forced = Try4K(p, mw, mh);
        if (forced) {
            WaitScene3D(8000);
            SrSettle(1500);
            KeyCheckLine("4K 전체 화면");
            if (g_hdr.displayHdr && HdrSet(1, 4000)) {
                Sleep(1200);
                RealHdrCompare("4K", p->outW, p->outH, 58);
                HdrSet(hdrWas, 4000);
            }
        }
        HRESULT hf = TestFullscreen(p, FALSE);
        Sleep(2500);
        ResLine(Fmt("시험용 전체 화면 끔 → %s, 창 안쪽 %s, 진짜 화면판 %ux%u", HrStr(hf).c_str(), RectStr(CliRect(p->hwnd)).c_str(), p->outW, p->outH));
        g_hdrWant = hdrWas; g_hdrRecheck = 1;
        Sleep(1500);
        KeyCheckLine("전체 화면 끈 뒤");
        SaveRes();
    }
}
static void FinishTest() {
    g_phase = 30;
    ResLine("");
    ResLine("[통계] " + SrStatStr());
    if (g_fgBackend == 2) ResLine("[통계] " + FsrStatStr());
    ResLine("[통계] " + HdrStatStr());
    ResLine("[통계] 톤맵 패스 픽셀 셰이더 종류(지문×번): " + TmSeenStr());
    ResLine("[통계] " + UiStatStr());
    ResLine(Fmt("게임 문맥 감시: 다시 건 횟수 %u번 (넘기기 때 끊겨 있던 프레임 %u), 입력 갖춘 %llu / 못 갖춘 %llu", g_ctxRepatch, g_ctxRepatchFrames,
                (unsigned long long)g_fg.framesValid, (unsigned long long)g_fg.framesInvalid));
    ResLine(Fmt("끝 상태: 프레임 생성(%s) %s, DLSS 업스케일 %s (게임 해상도가 모니터보다 낮은 전체 화면이면 켜짐)", FgBackendKo(g_fgBackend),
                g_fg.modeSet == 1 ? "켜짐" : "꺼짐", g_srRunWant.load() ? "켬" : "끔"));
    FlushFrames();
    SaveRes();
    g_testDone = true;
    SetBanner(L"DLSS 모드 시험 끝 — 게임을 끄고 \"끝\"이라고 말해 주세요");
    LOG("시험 끝");
    DisarmOnce();
    Sleep(15000);
    SetBanner(nullptr);
}

// ---------------------------------------------------------------- 11단계 R1: 처음 보는 장면 끊김 — 원인 재기
// 같은 길을 두 번 돎: 1번째 = 처음 보는 곳(새 그림·셰이더가 생김), 2번째 = 같은 곳 다시(게임·드라이버가 이미 가진 것).
// 길: 멀리 보기로 조금 물러난 뒤 지도를 크게 한 바퀴(앞·옆·뒤로) 돌며, 멈출 때마다 가까이 보기 + 마우스를 여러 자리에 올려 둠(부대·도시 정보, 장수 얼굴).
// 누르기는 안 함(마우스는 움직이기만). 끝나면 마우스를 처음 자리로.
static void MouseTo(HWND hw, int cx, int cy) {
    POINT pt = {cx, cy}; ClientToScreen(hw, &pt);
    int vx = GetSystemMetrics(SM_XVIRTUALSCREEN), vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int vw = std::max(1, GetSystemMetrics(SM_CXVIRTUALSCREEN)), vh = std::max(1, GetSystemMetrics(SM_CYVIRTUALSCREEN));
    INPUT in = {};
    in.type = INPUT_MOUSE;
    in.mi.dx = (LONG)(((int64_t)(pt.x - vx) * 65535) / (vw - 1));
    in.mi.dy = (LONG)(((int64_t)(pt.y - vy) * 65535) / (vh - 1));
    in.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
    SendInput(1, &in, sizeof(in));
}
static void StutterPass(int phase) {
    g_phase = phase;
    HWND hw = g_px ? g_px->hwnd : nullptr;
    RECT cr = {}; if (hw) GetClientRect(hw, &cr);
    int W = cr.right - cr.left, H = cr.bottom - cr.top;
    static const WORD path[] = {SC_W, SC_W, SC_D, SC_D, SC_S, SC_S, SC_S, SC_S, SC_A, SC_A, SC_A, SC_A, SC_W, SC_W, SC_W, SC_W, SC_D, SC_D, SC_S, SC_S};
    LOG("11단계 길 시작 (단계 %d)", phase);
    for (int i = 0; i < 3; i++) { Hold(SC_X, 60); Sleep(350); }   // 멀리 보기
    for (size_t s = 0; s < sizeof(path) / sizeof(path[0]); s++) {
        Hold(path[s], 1200);
        Sleep(250);
        if (s % 2 == 1) {   // 멈춰서 가까이 보기 + 마우스 올리기
            for (int i = 0; i < 5; i++) { Hold(SC_Z, 60); Sleep(300); }
            if (hw && W > 0) {
                for (int gy = 0; gy < 3; gy++)
                    for (int gx = 0; gx < 3; gx++) { WaitFg(kBusy); MouseTo(hw, W * (3 + gx * 2) / 10, H * (3 + gy * 2) / 10); Sleep(220); }
            }
            for (int i = 0; i < 5; i++) { Hold(SC_X, 60); Sleep(300); }
        }
    }
    for (int i = 0; i < 3; i++) { Hold(SC_Z, 60); Sleep(350); }    // 처음 거리로
    Sleep(800);
}
struct SpikeR { size_t idx; double t, dt; SaFrame sa; };
static std::string SaShort(const SaFrame &s) {
    return Fmt("셰이더 %u개 %.1fms, 그림 %u개 %.1fMB %.1fms, 버퍼 %u개 %.1fms, 고쳐쓰기 %.1fms, Map %.1fms, 다른 스레드 %u개 %.1fms, 디스크 %.0fKB", s.n[SA_SH], s.ms[SA_SH],
               s.n[SA_TEX], s.texMB, s.ms[SA_TEX], s.n[SA_BUF], s.ms[SA_BUF], s.ms[SA_UPD] + s.ms[SA_IL], s.ms[SA_MAP], s.n[SA_OTH], s.ms[SA_OTH], s.ioKB);
}
static void StutterReport(const char *what, int phase) {
    std::vector<SpikeR> fr;
    AcquireSRWLockShared(&g_frLock);
    for (size_t i = 0; i < g_frames.size(); i++) if (g_frames[i].phase == phase) fr.push_back({i, g_frames[i].t, g_frames[i].dt, g_frames[i].sa});
    ReleaseSRWLockShared(&g_frLock);
    if (fr.size() < 30) { ResLine(Fmt("%s: 프레임 기록이 너무 적음 (%zu)", what, fr.size())); return; }
    std::vector<float> d; for (auto &f : fr) d.push_back((float)f.dt);
    double med = Pct(d, 0.5), p99 = Pct(d, 0.99), mx = Pct(d, 1.0);
    double thr = std::max(25.0, med * 2.5);
    SaFrame tot = {};
    double totIo = 0;
    std::vector<SpikeR> sp;
    for (auto &f : fr) {
        for (int k = 0; k < SA_N; k++) { tot.n[k] = (uint16_t)std::min<uint32_t>(65535u, (uint32_t)tot.n[k] + f.sa.n[k]); tot.ms[k] += f.sa.ms[k]; }
        tot.texMB += f.sa.texMB; totIo += f.sa.ioKB;
        if (f.dt > thr) sp.push_back(f);
    }
    tot.ioKB = (float)totIo;
    double spTotal = 0, spSh = 0, spTex = 0, spUpd = 0, spOth = 0, spAcc = 0; int spIo = 0;
    for (auto &s : sp) {
        double acc = s.sa.ms[SA_SH] + s.sa.ms[SA_TEX] + s.sa.ms[SA_BUF] + s.sa.ms[SA_IL] + s.sa.ms[SA_UPD] + s.sa.ms[SA_MAP];
        spTotal += s.dt - med; spSh += s.sa.ms[SA_SH]; spTex += s.sa.ms[SA_TEX]; spUpd += s.sa.ms[SA_UPD] + s.sa.ms[SA_MAP] + s.sa.ms[SA_BUF] + s.sa.ms[SA_IL];
        spOth += s.sa.ms[SA_OTH]; spAcc += acc; if (s.sa.ioKB > 64) spIo++;
    }
    ResLine(Fmt("%s: %zu프레임, 가운데 %.1fms, 99%% %.1fms, 가장 김 %.1fms | 멈칫(%.0fms 넘음) %zu번, 넘친 시간 합 %.0fms", what, fr.size(), med, p99, mx, thr, sp.size(), spTotal));
    ResLine("  전체 동안 만든 것: " + SaShort(tot));
    if (!sp.empty())
        ResLine(Fmt("  멈칫 프레임에서 그리기 스레드가 쓴 시간: 셰이더 %.0fms, 그림 %.0fms, 고쳐쓰기·버퍼 %.0fms (합 %.0fms = 넘친 시간의 %.0f%%), 다른 스레드 %.0fms, 디스크 읽은 멈칫 %d번",
                    spSh, spTex, spUpd, spAcc, spTotal > 0 ? 100.0 * spAcc / spTotal : 0, spOth, spIo));
    std::sort(sp.begin(), sp.end(), [](const SpikeR &a, const SpikeR &b) { return a.dt > b.dt; });
    for (size_t i = 0; i < sp.size() && i < 12; i++)
        ResLine(Fmt("  %2zu) %.1f초 %.1fms — %s", i + 1, sp[i].t / 1000.0, sp[i].dt, SaShort(sp[i].sa).c_str()));
}
static void RunStutterTest(Proxy *p) {
    (void)p;
    POINT cur0 = {}; GetCursorPos(&cur0);
    ResLine("");
    ResLine("[11단계 — 처음 보는 장면 끊김 원인]");
    ResLine(WaitScene3D(20000) ? "지도 화면 확인" : "지도 화면이 아닌 것 같음 — 그대로 진행");
    KeyCheckLine("시험 처음");
    ResLine(FgStateStr());
    Idle(80, 3000);
    ResLine(FpsLine("가만히 (기준)", 80));
    StutterPass(81);
    SaveRes();
    Idle(83, 1500);
    StutterPass(82);
    SetCursorPos(cur0.x, cur0.y);
    ResLine("");
    StutterReport("1번째 길 (처음 보는 곳)", 81);
    StutterReport("2번째 길 (같은 곳 다시)", 82);
    ResLine("판정 기준: 1번째에만 멈칫이 많고 그 프레임에 셰이더·그림 시간이 크면 → 미리 만들기·미리 올리기로 줄일 수 있음. "
            "멈칫인데 우리가 잰 시간이 작고 디스크 읽기가 있으면 → 게임이 파일을 읽고 푸는 시간(미리 읽어 두기). 둘 다 작으면 게임 자체 계산.");
    SaveRes();
}
// ---------------------------------------------------------------- 12단계 R1 시험: 환경설정 '그래픽' 탭 (YOO 가 환경설정만 열면 나머지는 자동)
static bool UiUnitsToScreen(HWND hw, float ux, float uy, POINT &pt) {
    RECT rc; if (!GetClientRect(hw, &rc)) return false;
    float cw = (float)(rc.right - rc.left), ch = (float)(rc.bottom - rc.top);
    float s = std::min(cw / 1920.f, ch / 1080.f), ox = (cw - 1920.f * s) / 2, oy = (ch - 1080.f * s) / 2;
    pt.x = (LONG)(ox + ux * s); pt.y = (LONG)(oy + uy * s);
    return true;
}
static void UiMouse(HWND hw, float ux, float uy) { POINT pt; if (UiUnitsToScreen(hw, ux, uy, pt)) MouseTo(hw, pt.x, pt.y); }
static void UiBtn(bool down) { INPUT in = {}; in.type = INPUT_MOUSE; in.mi.dwFlags = down ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP; SendInput(1, &in, sizeof(in)); }
static void UiClick(HWND hw, float ux, float uy) { WaitFg(kBusy); UiMouse(hw, ux, uy); Sleep(120); UiBtn(true); Sleep(70); UiBtn(false); Sleep(250); }
static void UiWheel(int notches) { INPUT in = {}; in.type = INPUT_MOUSE; in.mi.dwFlags = MOUSEEVENTF_WHEEL; in.mi.mouseData = (DWORD)(notches * WHEEL_DELTA); SendInput(1, &in, sizeof(in)); }
static void UiShot(const wchar_t *png) {
    Proxy *p = g_px; if (!p) return;
    std::vector<uint8_t> px; std::string why;
    if (!SdrShot(0, 0, p->outW, p->outH, png, px, why)) ResLine("  그림 실패: " + why);
}
static float UiRowY(int r) { return kListY + r * kRowStep - g_ui.scroll + 25; }
static float UiBtnX(int r, int o) { const UiItem &it = g_uiItems[r]; float bw = UiBtnW(it); return kListX + kCtlX + o * bw + bw / 2; }
static int UiFind(const char *key) { for (int i = 0; i < kUiN; i++) if (!strcmp(g_uiItems[i].key, key)) return i; return -1; }
static std::string UiWinStr() {
    void *st = g_ui.state; if (!st) return "닫힘";
    return Fmt("게임 탭 %d, 창 보임 %d%d%d", *(int *)((uint8_t *)st + 0x4A4), UiWinVisible(*UiWins(st, 0)), UiWinVisible(*UiWins(st, 1)), UiWinVisible(*UiWins(st, 2)));
}
static void RunUiTest() {
    Proxy *p = g_px; HWND hw = p ? p->hwnd : nullptr;
    POINT cur0 = {}; GetCursorPos(&cur0);
    ResLine("");
    SetBanner(nullptr);   // 배너가 설명 띠 자리를 가려서 끔 (시작 전 안내로 대신)
    ResLine("[12단계 — 환경설정 '그래픽' 탭]");
    ResLine(Fmt("화면 %ux%u (게임 그림 %ux%u), %s", p ? p->outW : 0, p ? p->outH : 0, g_uiBbW.load(), g_uiBbH.load(), UiWinStr().c_str()));
    ResLine(UiStatStr());
    Sleep(800);
    UiShot(L"12_1_처음.png");
    // 1) 우리 탭 누르기
    UiClick(hw, kTabX0 + 3 * kTabStep + kTabW / 2, kTabY + kTabH / 2);
    Sleep(600);
    ResLine(Fmt("그래픽 탭 누름 → %s (%s)", g_ui.active ? "켜짐" : "안 켜짐", UiWinStr().c_str()));
    UiShot(L"12_2_그래픽탭.png");
    if (!g_ui.active) { ResLine("그래픽 탭이 안 켜져 나머지 시험 못 함"); SetCursorPos(cur0.x, cur0.y); return; }
    // 2) 휠 3칸 (한 칸 = 한 줄, 미끄럽게)
    UiMouse(hw, kListX + 600, kListY + 300); Sleep(300);
    float s0 = g_ui.scroll;
    for (int i = 0; i < 3; i++) { UiWheel(-1); Sleep(40); }
    Sleep(150); float mid = g_ui.scroll;
    Sleep(700);
    ResLine(Fmt("휠 아래 3칸: 목록 %.0f → %.0f (바라는 값 %.0f, 0.15초 때 %.0f — 중간값이면 미끄럽게 움직인 것)", s0, g_ui.scroll, std::min(UiMaxScroll(), s0 + 3 * kRowStep), mid));
    UiShot(L"12_3_휠.png");
    // 줄 사이 빈 곳·막대 위에서도 휠
    UiMouse(hw, kListX + 600, kListY + kRowH + 6); Sleep(200);   // 첫 줄과 둘째 줄 사이 틈
    float s1 = g_ui.scroll; UiWheel(-1); Sleep(700);
    ResLine(Fmt("줄 사이 틈에서 휠 1칸: %.0f → %.0f", s1, g_ui.scroll));
    UiMouse(hw, kSbX + kSbW / 2, kSbY + kSbH / 2); Sleep(200);
    s1 = g_ui.scroll; UiWheel(1); Sleep(700);
    ResLine(Fmt("막대 위에서 휠 위로 1칸: %.0f → %.0f", s1, g_ui.scroll));
    // 3) 손잡이 끌기 (손잡이 옆 넓은 자리를 잡고, 막대 밖으로 나가도 따라오는지)
    float ty = UiThumbY(g_ui.scroll) + UiThumbH() / 2;
    WaitFg(kBusy);
    UiMouse(hw, kSbX + kSbW / 2 + 22, ty); Sleep(150);   // 손잡이 오른쪽 22 (보이는 손잡이 밖)
    UiBtn(true); Sleep(80);
    for (int k = 1; k <= 12; k++) { UiMouse(hw, kSbX + 140, ty + (kSbY + kSbH - ty) * k / 12.f + 60); Sleep(25); }   // 막대 밖 오른쪽으로 끌기
    Sleep(150); float dragged = g_ui.scroll; UiBtn(false); Sleep(400);
    ResLine(Fmt("손잡이 끌기(넓은 자리를 잡고 막대 밖으로): 목록 %.0f (끝 %.0f) → %s", dragged, UiMaxScroll(), dragged >= UiMaxScroll() - 1 ? "끝까지 따라옴" : "덜 따라옴"));
    UiShot(L"12_4_끌기.png");
    // 4) 위 화살표 누르고 있기 (계속 올라가는지)
    WaitFg(kBusy);
    UiMouse(hw, kSbX + kSbW / 2, kSbY + kSbArrow / 2); Sleep(150);
    float s2 = g_ui.scroll; UiBtn(true); Sleep(1000); UiBtn(false); Sleep(600);
    ResLine(Fmt("위 화살표 1초 누름: %.0f → %.0f (줄 %.1f개 — 1개보다 많으면 계속 내려감)", s2, g_ui.scroll, (s2 - g_ui.scroll) / kRowStep));
    UiMouse(hw, kListX + 600, kListY + 300); for (int i = 0; i < 25; i++) { UiWheel(1); Sleep(15); } Sleep(800);
    // 5) 값 바꾸기: 선명도 약하게 → 끔
    int rs = UiFind("sharp");
    int was = g_uiItems[rs].get();
    UiMouse(hw, UiBtnX(rs, 2), UiRowY(rs)); Sleep(300);   // R2: 올린 버튼이 노랗게 바뀌는지 (게임과 같은 그림)
    ResLine(Fmt("선명도 '보통' 버튼에 마우스: 올린 줄 %d 버튼 %d (바라는 값 %d 2)", g_ui.hoverRow, g_ui.hoverBtn, rs));
    UiShot(L"12_5a_올림.png");
    UiClick(hw, UiBtnX(rs, 1), UiRowY(rs));
    Sleep(400);
    ResLine(Fmt("선명도 '약하게' 누름: %d → %d (선명화 %d%%)", was, g_uiItems[rs].get(), g_srCasPct.load()));
    UiShot(L"12_5_선명도.png");
    UiClick(hw, UiBtnX(rs, was), UiRowY(rs));
    ResLine(Fmt("되돌림: %d (선명화 %d%%)", g_uiItems[rs].get(), g_srCasPct.load()));
    // 6) 설명 띠 (마우스 올림) + 못 고르는 칸 누르기
    int rh = UiFind("hdr");
    if (UiRowY(rh) > kListY + kListH - 30) { UiMouse(hw, kListX + 600, kListY + 300); Sleep(150); for (int i = 0; i < 3; i++) { UiWheel(-1); Sleep(40); } Sleep(800); }   // R2: 9줄만 보여서 HDR 줄이 가려져 있음
    UiMouse(hw, kListX + 100, UiRowY(rh)); Sleep(500);
    ResLine(Fmt("HDR 줄에 마우스: 설명 줄 %d", g_ui.helpRow));
    UiShot(L"12_6_설명.png");
    int rp = UiFind("hdr_pop");
    if (UiRowY(rp) > kListY + kListH - 30) { UiMouse(hw, kListX + 600, kListY + 300); UiWheel(-3); Sleep(800); }
    int popWas = g_uiItems[rp].get();
    UiClick(hw, UiBtnX(rp, 2), UiRowY(rp)); Sleep(400);
    ResLine(Fmt("밝은 곳 세기 '강' 누름(HDR %s): 값 %d → %d, 이유 표시 %s", UiHdrOn() ? "켬" : "끔", popWas, g_uiItems[rp].get(), g_ui.helpWhy ? W2U(g_ui.helpWhy).c_str() : "없음"));
    if (g_uiItems[rp].get() != popWas) UiClick(hw, UiBtnX(rp, popWas), UiRowY(rp));
    UiShot(L"12_7_못고름.png");
    // 6-2) R5: 초기화(우리 값만 — 게임 초기화 버튼은 게임 설정도 기본값으로 바꿔서 시험에서 누르지 않음) → 기본값인지 → 되돌림
    {
        std::vector<int> was2; for (int i = 0; i < kUiN; i++) was2.push_back(g_uiItems[i].get());
        g_uiRestoreVals = was2;
        g_uiResetReq = 2; Sleep(500);
        int bad = 0; std::string badKeys;
        for (int i = 0; i < kUiN; i++) {
            const UiItem &it = g_uiItems[i];
            int want = it.def; if (it.why && it.why(want)) for (int o = 0; o < it.nopt; o++) if (!it.why(o)) { want = o; break; }
            if (it.get() != want) { bad++; badKeys += Fmt(" %s(%d≠%d)", it.key, it.get(), want); }
        }
        UiShot(L"12_7a_초기화.png");
        g_uiRestoreReq = 1; Sleep(500);
        int back = 0; for (int i = 0; i < kUiN; i++) back += g_uiItems[i].get() == was2[i];
        ResLine(Fmt("초기화(우리 값): 기본값 아닌 줄 %d개%s, 되돌림 %d/%d줄, 게임 초기화 함수 걸기: %s", bad, badKeys.c_str(), back, kUiN, g_uiResetHookWhy.c_str()));
    }
    // 6-3) R6: 프레임 생성 7칸(끔~6배·자동) 못 고르는 이유 + DLSS 화질(모델) 바꾸기 (모델마다 DLSS 걸린 시간 — 모델이 정말 바뀌면 시간이 달라짐)
    {
        UiMouse(hw, kListX + 600, kListY + 300); for (int i = 0; i < 25; i++) { UiWheel(1); Sleep(15); } Sleep(800);
        int rf = UiFind("fg");
        std::string fl;
        for (int o = 0; o < g_uiItems[rf].nopt; o++) { const wchar_t *w = g_uiItems[rf].why(o); fl += Fmt(" %s=%s", W2U(g_uiItems[rf].opt[o]).c_str(), w ? ("× " + W2U(w)).c_str() : "○"); }
        ResLine(Fmt("프레임 생성 칸(최대 %d장, 자동 배수 %d):%s", g_fg.genMax.load(), g_fg.dynOk.load(), fl.c_str()));
        int rm = UiFind("dlss_model");
        int mWas = g_uiItems[rm].get();
        UiMouse(hw, kListX + 100, UiRowY(rm)); Sleep(500);
        UiShot(L"12_7b_모델.png");
        // DLSS 가 안 돌면(게임 해상도 = 창이고 DLAA 끔) 시험 동안만 DLAA 를 켰다가 끝나면 원래대로 (YOO 가 DLAA 를 꺼 둬도 모델 시험이 돌게)
        int dlaaWas = g_srDlaaWant.load();
        bool dlaaTmp = false;
        if ((g_sr.mode == sl::DLSSMode::eOff || !g_sr.optSet) && g_sr.supported && !g_sr.upscale && !dlaaWas) {
            g_srDlaaWant = 1; g_srRecheck = 1; dlaaTmp = true;
            for (int i = 0; i < 100 && !(g_sr.mode == sl::DLSSMode::eDLAA && g_sr.optSet); i++) Sleep(30);
            Sleep(800);
        }
        if (g_sr.mode == sl::DLSSMode::eOff || !g_sr.optSet) ResLine(Fmt("DLSS 모델 시험: DLSS 가 지금 안 돌아서 못 함 (단계 %s%s)", SrModeKo(g_sr.mode), dlaaTmp ? ", 잠깐 DLAA 켜기도 안 됨" : ""));
        else {
            static const int order[] = {0, 1, 2, 3};
            std::string ml;
            for (int k = 0; k < 4; k++) {
                int w = order[k];
                UiClick(hw, UiBtnX(rm, w), UiRowY(rm));
                Sleep(1200);   // 모델 바꾸면 스트림라인이 DLSS 를 다시 만듦 → 자리 잡을 때까지
                double s0 = g_sr.gpuMsSum; uint32_t n0 = g_sr.gpuMsN; uint64_t f0 = g_sr.evalFail, r0 = g_sr.runs;
                Sleep(2000);
                double ms = g_sr.gpuMsN > n0 ? (g_sr.gpuMsSum - s0) / (g_sr.gpuMsN - n0) : -1;
                ml += Fmt(" %s(값 %d, 건 모델 %d)=%.3fms 실행 %llu 실패 %llu;", SrPresetKo(w), g_uiItems[rm].get(), g_sr.setPreset, ms,
                          (unsigned long long)(g_sr.runs - r0), (unsigned long long)(g_sr.evalFail - f0));
            }
            UiClick(hw, UiBtnX(rm, mWas), UiRowY(rm)); Sleep(800);
            ResLine(Fmt("DLSS 모델 시험(단계 %s%s):%s 되돌림 %d", SrModeKo(g_sr.mode), dlaaTmp ? ", 시험 동안만 DLAA 켬" : "", ml.c_str(), g_uiItems[rm].get()));
        }
        if (dlaaTmp) { g_srDlaaWant = dlaaWas; g_srRecheck = 1; UiSave(); Sleep(600); ResLine(Fmt("DLAA 원래대로: %s (설정 값 %d)", g_sr.mode == sl::DLSSMode::eDLAA ? "아직 켜짐" : "끔", g_uiItems[UiFind("dlaa")].get())); }
    }
    // 7) 우리가 그린 '시스템설정2' 탭 → 게임 탭으로 돌아감
    UiClick(hw, kTabX0 + 1 * kTabStep + kTabW / 2, kTabY + kTabH / 2); Sleep(600);
    ResLine(Fmt("시스템설정2 누름 → %s (%s)", g_ui.active ? "아직 그래픽" : "게임 탭으로", UiWinStr().c_str()));
    UiShot(L"12_8_시스템2.png");
    // 8) 다시 그래픽 → 시스템설정1 로 끝냄
    UiClick(hw, kTabX0 + 3 * kTabStep + kTabW / 2, kTabY + kTabH / 2); Sleep(500);
    ResLine(Fmt("다시 그래픽 탭 → %s (목록 %.0f)", g_ui.active ? "켜짐" : "안 켜짐", g_ui.scroll));
    UiShot(L"12_9_다시.png");
    UiClick(hw, kTabX0 + kTabW / 2, kTabY + kTabH / 2); Sleep(500);
    ResLine(Fmt("시스템설정1 누름 → %s (%s)", g_ui.active ? "아직 그래픽" : "게임 탭으로", UiWinStr().c_str()));
    SetCursorPos(cur0.x, cur0.y);
    ResLine(UiStatStr());
    // 설정.txt
    HANDLE h = CreateFileW(UiFile().c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h != INVALID_HANDLE_VALUE) { char b[2048] = {}; DWORD rd = 0; ReadFile(h, b, sizeof(b) - 1, &rd, nullptr); CloseHandle(h); std::string t(b, rd); for (auto &c : t) if (c == '\r') c = ' '; else if (c == '\n') c = ';'; ResLine("설정.txt: " + t); }
    else ResLine("설정.txt 없음");
    SaveRes();
}
#ifdef SAN14_WINTEST
#include "wintest.inc"   // v1.1.2 시험판: 목록·명령 창 자동 시험
#endif
static DWORD WINAPI TestThread(void *) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    std::string why, lastWhy;
    int64_t waitStart = Qpc();
    // 12단계 R1: 환경설정이 열리면 시작 (타이틀 화면이든 게임 중이든)
    SetBanner(L"DLSS 모드 시험 준비됨 — 환경설정을 열어 주세요 (타이틀 화면 또는 게임 중 ESC → 환경설정). 열면 저절로 시작해요");
    for (;;) {
        if (!g_hwnd || !IsWindow(g_hwnd)) { Proxy *p = g_px; g_hwnd = p && IsWindow(p->hwnd) ? p->hwnd : FindMainWnd(); }
        if (g_uiOpenA.load()) {
            int64_t t1 = Qpc(); bool stable = true;
            while (TicksMs(Qpc() - t1) < 2000) { if (!g_uiOpenA.load()) { stable = false; break; } Sleep(30); }
            if (stable) break;
        }
        if (TicksMs(Qpc() - waitStart) > 30 * 60 * 1000.0) { LOG("30분 동안 환경설정이 안 열려서 시험 안 함"); SetBanner(nullptr); DisarmOnce(); return 0; }
        Sleep(50);
    }
    LOG("환경설정 열림 확인 — 시험 시작");
    if (false) {
    // 불러오는 동안 시작하지 않게 (S9-R3 까지: 불러오기 화면도 3D·프레임이 고르게 나와서 그 사이에 시작됨 — YOO 지적)
    // → 저장을 불러왔고 프레임이 안정된 '뒤에' 게임 창을 누르면, 그때부터 2초 더 안정이면 시작
    bool clicked = false, wasDown = true;
    int64_t clickAt = 0;
    for (;;) {
        if (!g_hwnd || !IsWindow(g_hwnd)) { Proxy *p = g_px; g_hwnd = p && IsWindow(p->hwnd) ? p->hwnd : FindMainWnd(); }
        bool ready = MapReady(why);
        bool down = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0 && IsGameForeground();
        if (ready && down && !wasDown && !clicked) {
            clicked = true; clickAt = Qpc();
            LOG("게임 창 누름 (불러오기 끝난 뒤) — 2초 더 안정이면 시작");
            SetBanner(L"DLSS 모드 시험 곧 시작 — 키보드·마우스를 만지지 마세요");
        }
        wasDown = down || !ready;   // 불러오기 전에 누르고 있던 건 안 셈
        if (clicked && !ready) {    // 누른 뒤 다시 불안정(불러오기 계속) → 처음부터
            clicked = false;
            LOG("누른 뒤 화면이 다시 불안정 — 다시 기다림 (%s)", why.c_str());
            SetBanner(L"DLSS 모드 시험 준비됨 — 지도가 보이면 게임 창을 한 번 눌러 주세요 (그때 시작)");
        }
        if (clicked && ready && TicksMs(Qpc() - clickAt) >= 2000) break;
        if (!ready && why != lastWhy) { LOG("맵 대기: %s", why.c_str()); lastWhy = why; }
        if (TicksMs(Qpc() - waitStart) > 30 * 60 * 1000.0) { LOG("30분 동안 맵이 안 떠서 시험 안 함"); SetBanner(nullptr); DisarmOnce(); return 0; }
        Sleep(30);
    }
    LOG("맵 화면 + 누름 확인 — 시험 시작");
    }
    LOG("%s", ModuleList().c_str());
    SetBanner(kBusy);
    WaitFg(kBusy);
    Sleep(1500);
    g_res = Fmt("삼국지14 DLSS 모드 12단계 설정 창 시험 결과 — 프레임 생성 %s (%s)\r\n\r\n", g_fgBackend == 2 ? "FSR" : "DLSS", LAYER_VERSION);
    Proxy *p = g_px;
    if (!p || p->mode != 1) {
        ResLine(Fmt("DX12 화면판이 없음 — 시험 못 함 (%s)", p ? p->noB.c_str() : "대리 화면판 없음"));
        SaveRes(); DisarmOnce(); return 0;
    }
    ResLine("[준비]");
    ResLine(Fmt("스트림라인: %s", g_fg.slOk ? "연결됨" : ("안 됨 — " + g_fg.slWhy).c_str()));
    ResLine(Fmt("프레임 생성(DLSS-G) 지원: %s", g_fg.dlssgOk ? "됨" : ("안 됨 — " + g_fg.dlssgWhy).c_str()));
    ResLine(Fmt("DLSS 업스케일 지원: %s", g_sr.supported ? "됨" : ("안 됨 — " + g_sr.why).c_str()));
    for (int i = 0; i < 100 && g_fg.framesValid < 30; i++) Sleep(50);
    ResLine(Fmt("게임 그리기에서 받은 것: 장면 깊이 %s, 카메라 버퍼 %s, 입력 준비 %s, 입력 갖춘 프레임 %llu / 못 갖춘 %llu",
                g_fg.sceneDepth ? Fmt("찾음 %ux%u", g_fg.dw, g_fg.dh).c_str() : "못 찾음", g_fg.camCB ? "찾음" : "못 찾음",
                g_fg.inputsOk ? "끝" : (g_fg.inputsWhy.empty() ? "아직" : g_fg.inputsWhy.c_str()), (unsigned long long)g_fg.framesValid,
                (unsigned long long)g_fg.framesInvalid));
    ResLine("화면: " + DisplayInfo(p->hwnd));
    WaitSwapStable(p, 1500, 8000);
    RECT mr = MonRect(p->hwnd);
    UINT mw = (UINT)(mr.right - mr.left), mh = (UINT)(mr.bottom - mr.top);
    BOOL fs0 = FALSE;
    Px_GetFullscreenState(p, &fs0, nullptr);
    UINT rw = p->desc.BufferDesc.Width, rh = p->desc.BufferDesc.Height;
    ResLine(Fmt("게임 해상도 %ux%u (%s), 창 안쪽 %s, 모니터 %ux%u, 진짜 화면판 %ux%u, DLSS 단계 %s", rw, rh, fs0 ? "전체 화면" : "창 모드",
                RectStr(CliRect(p->hwnd)).c_str(), mw, mh, p->outW, p->outH, g_sr.modeName.c_str()));
    ResLine(Fmt("흔들기 방향(저장된 값): 가로 %d, 세로 %d", g_srSignX.load(), g_srSignY.load()));
    ResLine(Fmt("프레임 생성 방식: %s", FgBackendKo(g_fgBackend)));
    SaveRes();
    RunUiTest();   // 12단계 R1 (11단계 끊김 시험은 source\11단계_끊김 에 있음)
    (void)RunStutterTest;
    (void)rw; (void)rh; (void)mw; (void)mh; (void)fs0;
    FinishTest();
    return 0;
}

// ---------------------------------------------------------------- 시작
// v1.0.3: 감시 — 아무 표시 없이 기능이 빠지는 경우를 잡아 오류 창으로 (0.5초마다 포인터 하나 읽는 정도, 게임 스레드와 무관)
static DWORD WINAPI WatchThread(void *) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
    double t0 = TicksMs(Qpc() - g_t0), openAt = -1;
    uint64_t drawnAtOpen = 0, frameAtOpen = 0;
    bool devChecked = false;
    for (;;) {
        Sleep(500);
        double t = TicksMs(Qpc() - g_t0) - t0;
        if (!devChecked && t > 90000) {   // 게임이 켜지고 1분 반: 모드가 게임 화면을 잡았는지
            devChecked = true;
            if (g_devCalls.load() == 0)
                Notice("E-DEV-MISS", "게임 그래픽 장치를 못 받음 — 모드가 게임에 안 끼어듦(프레임 생성·그래픽 탭 없음)\n· D3D11CreateDevice 받은 횟수: 0\n· 시스템 d3d11: " +
                                         std::string(GetModuleHandleW(g_sysD3D.c_str()) ? "올라와 있음" : "안 올라옴") + "\n· 게임 폴더 d3d11.dll: " + (GameHas(L"d3d11.dll") ? "있음" : "없음"));
            else if (g_L.ok && !ErrOwnerWnd()) {
                std::string pw; AcquireSRWLockShared(&g_cscLock); pw = g_cscPassWhy; ReleaseSRWLockShared(&g_cscLock);
                Notice("E-SWAP-MISS", Fmt("게임 화면판을 못 가져옴 — 프레임 생성·그래픽 탭 없음\n· 화면판 만들기 받은 횟수 %d, 게임 것이 아니라고 보고 넘긴 횟수 %d", g_cscCalls.load(), g_cscPass.load()) +
                                          "\n· 넘긴 것(부른 곳·크기): " + (pw.empty() ? std::string("없음") : pw) + Fmt("\n· 장치 만들기 받은 횟수 %d", g_devCalls.load()));
            }
        }
        // 환경설정이 열렸는데 그래픽 탭이 안 그려지면
        ResolveExeSigs();
        void **slot = (void **)(g_exeBase + g_rvEnvState);
        bool open = (g_exeOk || g_uiExeOk) && Readable(slot, 8) && *slot != nullptr;
        if (!open) { openAt = -1; continue; }
        Proxy *wp = g_px;
        uint64_t fn = wp ? wp->frameNo : 0;
        if (openAt < 0) { openAt = t; drawnAtOpen = g_uiDrawn.load(); frameAtOpen = fn; continue; }
        bool presenting = !wp || fn - frameAtOpen >= 30;   // 화면판을 못 가져왔으면 그 자체가 문제 / 가져왔으면 그 사이 넘기기가 있어야 판정
        if (t - openAt > 2500 && presenting && g_uiDrawn.load() == drawnAtOpen) {
            std::string step = g_uiStepBuf;
            Notice("E-UI-NODRAW", "환경설정이 열렸는데 그래픽 탭이 안 그려짐\n· 그래픽 탭 그리기: 불린 횟수 " + std::to_string(g_uiFrameCalls.load()) + ", 마지막으로 멈춘 곳: " + step +
                                      "\n" + ErrSwapStr() + "\n· 게임 판 자리: " + g_sigWhy + Fmt("\n· 환경설정 상태 칸: 실행 파일+0x%llX = %p", (unsigned long long)g_rvEnvState, *slot));
            openAt = 1e300;   // 한 번만
        }
    }
    return 0;
}
BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID reserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(h);
        g_self = h;
        QueryPerformanceFrequency(&g_qpf);
        g_t0 = Qpc();
        InitializeCriticalSection(&g_logCs);
        g_tlsInside = TlsAlloc();
        g_exe = GetModuleHandleW(nullptr);
        g_exeBase = (uintptr_t)g_exe;
        auto nt = (IMAGE_NT_HEADERS64 *)(g_exeBase + ((IMAGE_DOS_HEADER *)g_exe)->e_lfanew);
        g_exeSize = nt->OptionalHeader.SizeOfImage;
        g_exeOk = nt->FileHeader.TimeDateStamp == kGameStamp && nt->OptionalHeader.SizeOfImage == kGameImage;
        wchar_t exe[MAX_PATH * 2];
        GetModuleFileNameW(nullptr, exe, MAX_PATH * 2);
        g_gameDir = exe;
        g_gameDir.resize(g_gameDir.find_last_of(L'\\') + 1);
        GetSystemDirectoryW(g_sysDir, MAX_PATH);
        g_sysD3D = std::wstring(g_sysDir) + L"\\d3d11.dll";
        SYSTEMTIME st; GetLocalTime(&st);
        wchar_t sub[64];
        swprintf(sub, 64, L"%04u%02u%02u_%02u%02u%02u_12단계", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
#ifdef SAN14_RELEASE
        // 정식판: g_keepMode 는 늘 참(상수)
#else
        g_keepMode = GetFileAttributesW((g_gameDir + L"SAN14_DLSS\\keep.txt").c_str()) != INVALID_FILE_ATTRIBUTES;
#endif
        if (g_keepMode) wcscpy(sub, L"평소_최근");  // 늘 켜 둘 때는 기록을 한 폴더에 덮어씀 (쌓이지 않게)
        std::wstring rec = g_gameDir + L"SAN14_기록";
        CreateDirectoryW(rec.c_str(), nullptr);
        rec += L"\\DLSS_기록";
        CreateDirectoryW(rec.c_str(), nullptr);
        g_runDir = rec + L"\\" + sub + L"\\";
        CreateDirectoryW(g_runDir.c_str(), nullptr);
        g_logFile = CreateFileW((g_runDir + L"기록.log").c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
        LOG("삼국지14 DLSS 모드 층 %s (9단계 HDR + 7단계 FSR + 8단계 업스케일) — 게임 판 확인 %s (exe %s)", LAYER_VERSION, g_exeOk ? "맞음" : "다름", W2U(exe).c_str());
        g_vehHandle = AddVectoredExceptionHandler(1, CrashVeh);
        { HANDLE th = CreateThread(nullptr, 0, WatchThread, nullptr, 0, nullptr); if (th) CloseHandle(th); }   // v1.0.3: 감시
        PfInit();   // 14단계: 성능측정.txt / 성능시험.txt 가 있을 때만
#ifdef SAN14_WINTEST
        WtInit();   // v1.1.2 시험판: 창시험.txt 가 있을 때만
#endif
        EngInit();  // 14단계: 엔진 성능 향상 (잠금 회전 대기 등 — 설정 탭 항목)
        {
            std::wstring d = g_gameDir + L"SAN14_DLSS\\";
            auto has = [&](const wchar_t *f) { return GetFileAttributesW((d + f).c_str()) != INVALID_FILE_ATTRIBUTES; };
            g_srOff = has(L"sr_off.txt");
            if (has(L"dlaa.txt")) g_srDlaaWant = 1;
            if (has(L"sr_bias_off.txt")) g_srBiasWant = 0;
            HANDLE fh = CreateFileW((d + L"sr_jitter.txt").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
            if (fh != INVALID_HANDLE_VALUE) {
                char b[32] = {};
                DWORD rd = 0;
                ReadFile(fh, b, sizeof(b) - 1, &rd, nullptr);
                CloseHandle(fh);
                int x = 0, y = 0;
                if (sscanf(b, "%d %d", &x, &y) == 2 && (x == 1 || x == -1) && (y == 1 || y == -1)) { g_srSignX = x; g_srSignY = y; }
            }
            LOG("8단계 설정: DLSS 업스케일 %s, DLAA %s, 밉 낮추기 %s, 흔들기 방향 %d %d", g_srOff ? "끔(sr_off.txt)" : "켬", g_srDlaaWant.load() ? "켬" : "끔",
                g_srBiasWant.load() ? "켬" : "끔", g_srSignX.load(), g_srSignY.load());
            // 7단계: 프레임 생성 방식 (fg_backend_test.txt = 시험 한 번만, fg_backend.txt = 늘)
            auto readWord = [&](const wchar_t *f, char *out, int cap) -> bool {
                HANDLE h2 = CreateFileW((d + f).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
                if (h2 == INVALID_HANDLE_VALUE) return false;
                DWORD rd2 = 0;
                ReadFile(h2, out, cap - 1, &rd2, nullptr);
                CloseHandle(h2);
                out[rd2] = 0;
                for (char *c = out; *c; c++) *c = (char)tolower((unsigned char)*c);
                return true;
            };
            char bw[32] = {};
            const char *src = "없음(자동)";
            if (!g_keepMode && readWord(L"fg_backend_test.txt", bw, sizeof(bw))) { src = "fg_backend_test.txt(시험 한 번만)"; g_fgBackendTestFile = true; }
            else if (readWord(L"fg_backend.txt", bw, sizeof(bw))) src = "fg_backend.txt";
            if (strstr(bw, "fsr")) g_fgBackendWant = 2;
            else if (strstr(bw, "dlss")) g_fgBackendWant = 1;
            LOG("7단계 설정: 프레임 생성 방식 바람 %s (%s)", g_fgBackendWant.load() == 2 ? "FSR" : g_fgBackendWant.load() == 1 ? "DLSS" : "자동", src);
            // 9단계: HDR (hdr.txt — on/off, peak low, ui dark/bright, scene dark/bright, gamma srgb, real on/off, pop low/high). 12단계 설정 창이 이 파일을 씀
            char hb[256] = {};
            if (readWord(L"hdr.txt", hb, sizeof(hb))) {
                std::vector<std::string> tk;
                std::string cur;
                for (char *c = hb;; c++) {
                    if (*c && !isspace((unsigned char)*c) && *c != ',' && *c != '=') cur += *c;
                    else { if (!cur.empty()) tk.push_back(cur); cur.clear(); if (!*c) break; }
                }
                for (size_t i = 0; i < tk.size(); i++) {
                    const std::string &t = tk[i], nx = i + 1 < tk.size() ? tk[i + 1] : "";
                    if (t == "on") g_hdrWant = 1;
                    else if (t == "off") g_hdrWant = 0;
                    else if (t == "peak") g_hdrPeakLow = nx == "low" ? 1 : 0;
                    else if (t == "ui") g_hdrUi = nx == "dark" ? 0 : nx == "bright" ? 2 : 1;
                    else if (t == "scene") g_hdrScene = nx == "dark" ? 0 : nx == "bright" ? 2 : 1;
                    else if (t == "gamma") g_hdrGamma = nx == "srgb" ? 1 : 0;
                    else if (t == "real") g_hdrReal = nx == "off" ? 0 : 1;
                    else if (t == "pop") g_hdrPop = nx == "low" ? 0 : nx == "high" ? 2 : 1;
                }
            }
            LOG("9단계 설정: HDR %s, 최대 밝기 %s, 글자 %d, 장면 %d (0 어둡게 1 윈도우와 같게 2 밝게), 곡선 %s, 진짜 HDR %s (밝은 곳 세기 %d: 0 약 1 보통 2 강)",
                g_hdrWant.load() ? "켬(윈도우 HDR 일 때)" : "끔", g_hdrPeakLow.load() ? "한 단계 낮게" : "모니터 값", g_hdrUi.load(), g_hdrScene.load(),
                g_hdrGamma.load() ? "sRGB" : "감마 2.2", g_hdrReal.load() ? "켬" : "끔(밝기 펴기)", g_hdrPop.load());
        }
        if (g_keepMode) {
            g_fgWant = 1;
            g_testDone = true;  // 프레임 표는 쌓지 않음 (구간 기록만)
            g_keepModeFg = true;
            LOG("늘 켜 두기 모드: 시험 없이 프레임 생성 켬");
        }
        UiLoad();   // 12단계: 설정 창이 쓴 값 (예전 설정 파일보다 나중에 — 덮어씀)
        BuildVtable();
        LOG("대리 화면판 칸 수 %d (Present %d, ResizeBuffers %d, Present1 %d)", SC_Count, SC_Present, SC_ResizeBuffers, SC_Present1);
        HMODULE d3d = GetModuleHandleW(g_sysD3D.c_str());
        if (d3d) HookD3D11Module(d3d, true);
        auto reg = (PFN_LdrRegister)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "LdrRegisterDllNotification");
        if (reg) reg(0, OnDllNotify, nullptr, &g_notifyCookie);
        else LOG("DLL 적재 알림을 못 걸음");
        (void)reserved;
    } else if (reason == DLL_PROCESS_DETACH) {
        g_detaching = true;
        if (!g_testDone.load() && g_testStarted.load()) {
            LOG("시험이 끝나기 전에 게임이 꺼짐 (단계 %d)", g_phase.load());
            if (!g_res.empty()) WriteStr(L"결과.txt", g_res + "\r\n(시험이 끝나기 전에 게임이 꺼짐)\r\n");
        }
        if (g_testStarted.load()) FlushFrames();
        DisarmOnce();
        FsrGuardClear("정상 종료");   // v1.1.1: 이번 실행이 쓴 표시면 (화면판을 먼저 놓았어도) 지움
        if (g_vehHandle) RemoveVectoredExceptionHandler(g_vehHandle);
        LOG("끝");
        if (g_logFile != INVALID_HANDLE_VALUE) CloseHandle(g_logFile);
    }
    return TRUE;
}
