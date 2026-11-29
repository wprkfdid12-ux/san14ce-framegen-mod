// ======================================================================================
// 7단계 — FSR 프레임 생성 (AMD FidelityFX SDK 2.4: FSR 프레임 생성 화면판)  — fg.inc 끝에서 포함됨
//
//  · DLSS 프레임 생성을 못 쓰는 그래픽카드(RTX 20·30, GTX, AMD, 인텔)용. RTX 40 이상도 고를 수 있음
//  · 고르기: SAN14_DLSS\fg_backend.txt (auto / dlss / fsr), 시험 한 번만: fg_backend_test.txt
//    자동이면 DLSS 프레임 생성이 되면 DLSS, 아니면 FSR. 방식은 화면판을 만들 때 정해짐 (바꾸면 게임 다시 켜기)
//  · FSR 화면판(IDXGISwapChain4 를 흉내 내는 AMD 화면판)을 진짜 화면판 자리에 씀
//    → Present 때 AMD 쪽이 만든 프레임 계산(우리가 준 콜백) + 고른 간격으로 두 장 넘김
//  · 입력은 4단계 그대로: 깊이(dout12)·움직임(mvec12)·글자 없는 화면(DLSS 결과 out12 또는 hud12)·카메라
//  · 프레임 제한: 프레임 생성 중에는 진짜 프레임 = (주사율-3)/2
//      엔비디아 = 리플렉스 상한, AMD = 안티랙 2 상한, 그 밖 = 우리 타이머
//  · 안티랙 2 (AMD 드라이버 기능): amdxc64.dll 이 있으면 켬. FSR 화면판에 개인 자료로 알려 주면
//    AMD 화면판이 만든/진짜 프레임 종류를 드라이버에 알림
// ======================================================================================
#include "ffx_api.h"
#include "ffx_api_types.h"
#include "dx12/ffx_api_dx12.h"
#include "ffx_framegeneration.h"
#include "dx12/ffx_api_framegeneration_dx12.h"

struct FfxApi {
    HMODULE mod = nullptr;
    PfnFfxCreateContext create = nullptr;
    PfnFfxDestroyContext destroy = nullptr;
    PfnFfxConfigure configure = nullptr;
    PfnFfxQuery query = nullptr;
    PfnFfxDispatch dispatch = nullptr;
    bool tried = false, ok = false;
};
static FfxApi g_ffx;

// 안티랙 2 (FidelityFX SDK 의 ffx_antilag2_dx12.h 와 같은 구조)
struct IAmdExtAntiLagApi : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE UpdateAntiLagState(VOID *pData) = 0;
};
struct Al2Context {               // AMD 화면판이 첫 칸(m_pAntiLagAPI)을 읽으므로 순서 그대로
    IAmdExtAntiLagApi *api = nullptr;
    bool enabled = false;
    unsigned int maxFps = 0;
};
struct Al2DataV1 { unsigned int size, version, mode; const char *ctl; unsigned int ctlLen, maxFps; };
struct Al2DataV2 { unsigned int size, version, flags; unsigned long long frameIdx; unsigned long long reserved[19]; };
static_assert(sizeof(Al2DataV1) == 32, "안티랙 2 자료 크기");
static_assert(sizeof(Al2DataV2) == 176, "안티랙 2 자료 크기");
static Al2Context g_al2;
static const GUID kIID_AmdAntiLag = {0x44085fbe, 0xe839, 0x40c5, {0xbf, 0x38, 0x0e, 0xbc, 0x5a, 0xb4, 0xd0, 0xa6}};
static const GUID kIID_FfxAntiLag2Data = {0x5083ae5b, 0x8070, 0x4fca, {0x8e, 0xe5, 0x35, 0x82, 0xdd, 0x36, 0x7d, 0x13}};
struct FfxAl2Private { Al2Context *context; bool enabled; };

struct FsrState {
    bool scOk = false;                 // FSR 화면판 만듦
    ID3D12CommandQueue *nativeQ = nullptr;
    uint64_t okPresents = 0;
    bool guardSkip = false;
    ffxContext sc = nullptr, fg = nullptr;
    IDXGISwapChain4 *swap = nullptr;   // 비교만 (참조는 Proxy 가 가짐)
    std::string why, scVer, fgVer, al2Why;
    UINT fgDw = 0, fgDh = 0, fgRw = 0, fgRh = 0;
    DXGI_FORMAT fgBb = DXGI_FORMAT_UNKNOWN, fgHud = DXGI_FORMAT_UNKNOWN;
    bool fgFailed = false;
    int fgFailCode = 0;
    uint64_t frameId = 0;
    int64_t lastRecQpc = 0;
    bool resetNext = true;
    UINT lastPresentCount = 0;
    bool havePc = false;
    double hz = 0;
    // 통계
    std::atomic<uint64_t> cbCalls{0}, cbFail{0};
    uint64_t prepOk = 0, prepFail = 0, cfgFail = 0, fgMade = 0, fgDrops = 0, framesOn = 0, presents = 0;
    int lastPrep = 0, lastCfg = 0, lastCb = 0;
};
static FsrState g_fsr;

static const char *FgBackendKo(int b) { return b == 1 ? "DLSS" : b == 2 ? "FSR" : "없음"; }
static bool FgAvail() { return (g_fgBackend == 1 && g_fg.dlssgOk) || (g_fgBackend == 2 && g_fsr.scOk); }

static void FfxMsg(uint32_t type, const wchar_t *msg) {
    static std::atomic<int> n{0};
    if (!msg || n++ > 300) return;
    int len = (int)wcslen(msg);
    std::string s(len * 3 + 1, '\0');
    int k = WideCharToMultiByte(CP_UTF8, 0, msg, len, &s[0], (int)s.size(), nullptr, nullptr);
    s.resize(k > 0 ? k : 0);
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
    LOG("[FSR %s] %s", type == FFX_API_MESSAGE_TYPE_ERROR ? "오류" : "경고", s.c_str());
}
static bool FsrFilesOk() {
    std::wstring d = g_gameDir + L"SAN14_DLSS\\";
    return GetFileAttributesW((d + L"amd_fidelityfx_loader_dx12.dll").c_str()) != INVALID_FILE_ATTRIBUTES &&
           GetFileAttributesW((d + L"amd_fidelityfx_framegeneration_dx12.dll").c_str()) != INVALID_FILE_ATTRIBUTES;
}
static bool FsrLoad() {
    if (g_ffx.tried) return g_ffx.ok;
    g_ffx.tried = true;
    if (!FsrFilesOk()) { g_fsr.why = "amd_fidelityfx_loader_dx12.dll 또는 amd_fidelityfx_framegeneration_dx12.dll 없음"; return false; }
    std::wstring p = g_gameDir + L"SAN14_DLSS\\amd_fidelityfx_loader_dx12.dll";
    g_ffx.mod = LoadLibraryExW(p.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!g_ffx.mod) { g_fsr.why = Fmt("FSR 불러오기 파일을 못 올림 (오류 %lu)", GetLastError()); return false; }
    g_ffx.create = (PfnFfxCreateContext)GetProcAddress(g_ffx.mod, "ffxCreateContext");
    g_ffx.destroy = (PfnFfxDestroyContext)GetProcAddress(g_ffx.mod, "ffxDestroyContext");
    g_ffx.configure = (PfnFfxConfigure)GetProcAddress(g_ffx.mod, "ffxConfigure");
    g_ffx.query = (PfnFfxQuery)GetProcAddress(g_ffx.mod, "ffxQuery");
    g_ffx.dispatch = (PfnFfxDispatch)GetProcAddress(g_ffx.mod, "ffxDispatch");
    if (!g_ffx.create || !g_ffx.destroy || !g_ffx.configure || !g_ffx.query || !g_ffx.dispatch) { g_fsr.why = "FSR 함수가 모자람"; return false; }
    ffxConfigureDescGlobalDebug gd = {};
    gd.header.type = FFX_API_CONFIGURE_DESC_TYPE_GLOBALDEBUG;
    gd.fpMessage = FfxMsg;
    gd.debugLevel = FFX_API_CONFIGURE_GLOBALDEBUG_LEVEL_WARNINGS;
    g_ffx.configure(nullptr, &gd.header);
    g_ffx.ok = true;
    LOG("FSR 불러오기 파일 올림 (%s)", W2U(p).c_str());
    return true;
}
static std::string FfxVer(ffxContext *c) {
    if (!c || !*c) return "?";
    ffxQueryGetProviderVersion q = {};
    q.header.type = FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION;
    ffxReturnCode_t r = g_ffx.query(c, &q.header);
    if (r != FFX_API_RETURN_OK || !q.versionName) return Fmt("모름(%u)", r);
    return Fmt("%s (0x%llx)", q.versionName, (unsigned long long)q.versionId);
}

// ---------------------------------------------------------------- 튕김 지킴이: FSR 화면판을 만들 때 표시를 쓰고, 넘기기 600번이 문제없으면 지움.
// 다음 실행 때 표시가 남아 있으면 지난번 FSR 에서 튕긴 것 → 이번엔 FSR 을 안 씀 (START 적용·설정창에서 다시 고르면 표시를 지움)
static std::wstring FsrGuardPath() { return g_gameDir + L"SAN14_DLSS\\fsr_guard.txt"; }
static void FsrGuardWrite() {
    HANDLE h = CreateFileW(FsrGuardPath().c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    const char m[] = "FSR trial (deleted after 600 good presents)";
    DWORD w = 0;
    WriteFile(h, m, sizeof(m) - 1, &w, nullptr);
    CloseHandle(h);
}
static void FsrGuardClear(const char *why) {
    if (DeleteFileW(FsrGuardPath().c_str())) LOG("FSR 튕김 지킴이 표시 지움 (%s)", why);
}
static bool FsrGuardTripped() { return GetFileAttributesW(FsrGuardPath().c_str()) != INVALID_FILE_ATTRIBUTES; }

// ---------------------------------------------------------------- 방식 정하기 (진짜 화면판을 처음 만들 때 한 번)
static int FgDecideBackend() {
    if (g_fgBackend) return g_fgBackend;
    int want = g_fgBackendWant.load();
    bool dl = g_fg.slOk && g_fg.proxyFac && g_fg.dlssgOk;
    bool fs = FsrFilesOk();
    if (fs && FsrGuardTripped()) {
        g_fsr.guardSkip = true;
        fs = false;
        g_fsr.why = "지난번 FSR 실행이 넘기기 600번 전에 끝남(튕김 의심) → 이번엔 FSR 안 씀";
        LOG("%s", g_fsr.why.c_str());
    }
    if (want == 2) g_fgBackend = fs ? 2 : (dl ? 1 : 0);
    else if (want == 1) g_fgBackend = dl ? 1 : (fs ? 2 : 0);
    else g_fgBackend = dl ? 1 : (fs ? 2 : 0);
    LOG("프레임 생성 방식: 바람 %s → %s (DLSS 프레임 생성 %s, FSR 파일 %s)", want == 2 ? "FSR" : want == 1 ? "DLSS" : "자동", FgBackendKo(g_fgBackend),
        dl ? "됨" : ("안 됨 — " + (g_fg.slOk ? g_fg.dlssgWhy : g_fg.slWhy)).c_str(), fs ? "있음" : "없음");
    return g_fgBackend;
}

// ---------------------------------------------------------------- 안티랙 2
static void Al2Init(IDXGISwapChain4 *sc) {
    if (g_al2.api) return;
    HMODULE m = GetModuleHandleW(L"amdxc64.dll");
    if (!m) { g_fsr.al2Why = "AMD 드라이버가 아님 (amdxc64.dll 없음)"; return; }
    typedef HRESULT(__cdecl * PFN_AmdCreate)(IUnknown *, REFIID, void **);
    auto fn = (PFN_AmdCreate)GetProcAddress(m, "AmdExtD3DCreateInterface");
    if (!fn) { g_fsr.al2Why = "AmdExtD3DCreateInterface 없음"; return; }
    HRESULT hr = fn(g_L.d12, kIID_AmdAntiLag, (void **)&g_al2.api);
    if (FAILED(hr) || !g_al2.api) { g_al2.api = nullptr; g_fsr.al2Why = "안티랙 2 지원 안 함 " + HrStr(hr); return; }
    Al2DataV1 d = {};
    d.size = sizeof(d); d.version = 1; d.mode = 2;   // 2 = 끔 (켜기는 매 프레임 Update 에서)
    hr = g_al2.api->UpdateAntiLagState(&d);
    if (hr != S_OK) { g_al2.api->Release(); g_al2.api = nullptr; g_fsr.al2Why = "안티랙 2 시작 실패 " + HrStr(hr); return; }
    FfxAl2Private pd = {&g_al2, true};
    hr = sc->SetPrivateData(kIID_FfxAntiLag2Data, sizeof(pd), &pd);
    g_fsr.al2Why = Fmt("켬 (FSR 화면판에 알림 %s)", HrStr(hr).c_str());
    LOG("안티랙 2: %s", g_fsr.al2Why.c_str());
}
static void Al2Update(unsigned int maxFps) {
    if (!g_al2.api) return;
    if (!g_al2.enabled || g_al2.maxFps != maxFps) {
        g_al2.enabled = true; g_al2.maxFps = maxFps;
        Al2DataV1 d = {};
        d.size = sizeof(d); d.version = 1; d.mode = 1; d.maxFps = maxFps;
        g_al2.api->UpdateAntiLagState(&d);
        LOG("안티랙 2 상한 %u fps", maxFps);
    }
    g_al2.api->UpdateAntiLagState(nullptr);   // 여기서 드라이버가 기다림 (입력 읽기 직전 자리)
}
static void Al2MarkEnd() {
    if (!g_al2.api || !g_al2.enabled) return;
    Al2DataV2 d = {};
    d.size = sizeof(d); d.version = 2; d.flags = 1u << 5;   // signalEndOfFrameIdx
    g_al2.api->UpdateAntiLagState(&d);
}

// ---------------------------------------------------------------- FSR 화면판 만들기 (CreateReal 안, 진짜 화면판 대신)
static bool FsrCreateSwap(Proxy *p, DXGI_SWAP_CHAIN_DESC1 *d1, DXGI_SWAP_CHAIN_FULLSCREEN_DESC *fd) {
    if (!FsrLoad()) { LOG("FSR 못 씀: %s", g_fsr.why.c_str()); return false; }
    ffxCreateContextDescFrameGenerationSwapChainForHwndDX12 cd = {};
    cd.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATIONSWAPCHAIN_FOR_HWND_DX12;
    ffxCreateContextDescFrameGenerationSwapChainVersionDX12 ver = {};
    ver.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATIONSWAPCHAIN_VERSION_DX12;
    ver.version = FFX_FRAMEGENERATION_SWAPCHAIN_DX12_VERSION;
    cd.header.pNext = &ver.header;
    IDXGISwapChain4 *sc = nullptr;
    cd.swapchain = &sc;
    cd.hwnd = p->hwnd;
    cd.desc = d1;
    cd.fullscreenDesc = fd;
    cd.dxgiFactory = g_L.fac;
    // 스트림라인 대리 줄을 그대로 주면 AMD 화면판이 대리 장치·대리 줄로 진짜 화면판을 만듦 → 원래(네이티브) 줄을 줌
    // (스트림라인 안내: 다른 회사 SDK 에는 대리가 아닌 원래 인터페이스를 줄 것). 같은 줄이라 우리 명령과 순서는 그대로
    ID3D12CommandQueue *gq = g_L.q;
    if (g_fg.slOk && g_sl.getNative) {
        void *nq = nullptr;
        sl::Result rn = g_sl.getNative(g_L.q, &nq);
        if (rn == sl::Result::eOk && nq) gq = (ID3D12CommandQueue *)nq;
        LOG("FSR 에 넘길 게임 줄: 스트림라인 대리 %p → 원래 줄 %p (결과 %d)", (void *)g_L.q, (void *)gq, (int)rn);
    }
    g_fsr.nativeQ = gq;
    cd.gameQueue = gq;
    FsrGuardWrite();
    ffxReturnCode_t r;
    { Inside in; r = g_ffx.create(&g_fsr.sc, &cd.header, nullptr); }
    if (r != FFX_API_RETURN_OK || !sc) {
        if (g_fsr.sc) g_ffx.destroy(&g_fsr.sc, nullptr);
        g_fsr.sc = nullptr;
        if (sc) sc->Release();
        FsrGuardClear("만들기 실패");
        g_fsr.why = Fmt("FSR 화면판 만들기 실패 (코드 %u)", r);
        LOG("%s", g_fsr.why.c_str());
        return false;
    }
    g_fsr.swap = sc;
    g_fsr.scOk = true;
    g_fsr.scVer = FfxVer(&g_fsr.sc);
    g_fsr.havePc = false;
    g_bbNoSrgbView = true;   // FSR 화면판이 주는 버퍼는 일반 텍스처 → sRGB 보기 대신 합치기 셰이더가 부호화
    p->slSwap = sc;          // Present·GetBuffer·ResizeBuffers·전체 화면은 FSR 화면판으로 (스트림라인 대리와 같은 자리)
    p->real = sc;
    p->realBorrowed = false;
    LOG("FSR 프레임 생성 화면판 만듦: %p, 판 %s", (void *)sc, g_fsr.scVer.c_str());
    if (!g_fg.reflexOk) Al2Init(sc);
    else g_fsr.al2Why = "엔비디아 — 리플렉스를 씀";
    return true;
}

// ---------------------------------------------------------------- FSR 프레임 생성 문맥
static ffxReturnCode_t FsrFgCb(ffxDispatchDescFrameGeneration *params, void *ctx) {
    ffxReturnCode_t r = g_ffx.dispatch((ffxContext *)ctx, &params->header);
    g_fsr.cbCalls++;
    if (r != FFX_API_RETURN_OK) { g_fsr.cbFail++; g_fsr.lastCb = (int)r; }
    return r;
}
// 프레임 생성 끄고 문맥 없앰 (넘기기 잠금 PxLk 안에서 부를 것: 넘기기·크기 바꾸기·전체 화면·없애기)
static void FsrDropFg(const char *why) {
    if (!g_fsr.fg) return;
    ffxConfigureDescFrameGeneration c = {};
    c.header.type = FFX_API_CONFIGURE_DESC_TYPE_FRAMEGENERATION;
    c.swapChain = g_fsr.swap;
    c.frameGenerationEnabled = false;
    c.frameID = ++g_fsr.frameId;
    ffxReturnCode_t r1 = g_ffx.configure(&g_fsr.fg, &c.header);   // AMD 화면판이 하던 계산·넘기기를 다 기다림
    ffxReturnCode_t r2 = g_ffx.destroy(&g_fsr.fg, nullptr);
    g_fsr.fg = nullptr;
    g_fsr.fgDrops++;
    g_fsr.resetNext = true;
    g_fg.modeSet = 0;
    g_fsr.hz = 0;
    LOG("FSR 프레임 생성 문맥 없앰 (%s) → 끄기 %u, 없애기 %u", why, r1, r2);
}
static bool FsrCreateFg(UINT dw, UINT dh, UINT rw, UINT rh, DXGI_FORMAT bb, DXGI_FORMAT hud) {
    ffxCreateContextDescFrameGeneration cg = {};
    cg.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION;
    cg.flags = FFX_FRAMEGENERATION_ENABLE_DEPTH_INVERTED;   // 게임 깊이: 가까울수록 1
    if (HdrActive()) cg.flags |= FFX_FRAMEGENERATION_ENABLE_HIGH_DYNAMIC_RANGE;   // 9단계: HDR10 화면판
    cg.displaySize = {dw, dh};
    cg.maxRenderSize = {rw, rh};
    cg.backBufferFormat = ffxApiGetSurfaceFormatDX12(bb);
    ffxCreateContextDescFrameGenerationVersion ver = {};
    ver.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION_VERSION;
    ver.version = FFX_FRAMEGENERATION_VERSION;
    ffxCreateBackendDX12Desc be = {};
    be.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12;
    be.device = g_L.d12;
    ffxCreateContextDescFrameGenerationHudless hl = {};
    hl.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION_HUDLESS;
    hl.hudlessBackBufferFormat = ffxApiGetSurfaceFormatDX12(hud);
    cg.header.pNext = &ver.header;
    ver.header.pNext = &be.header;
    if (hud != bb) be.header.pNext = &hl.header;
    ffxReturnCode_t r = g_ffx.create(&g_fsr.fg, &cg.header, nullptr);
    if (r != FFX_API_RETURN_OK || !g_fsr.fg) {
        g_fsr.fg = nullptr;
        g_fsr.fgFailed = true;
        g_fsr.fgFailCode = (int)r;
        LOG("FSR 프레임 생성 문맥 만들기 실패 (코드 %u): 화면 %ux%u, 그림 %ux%u, 형식 %d / 글자 없는 화면 %d", r, dw, dh, rw, rh, (int)bb, (int)hud);
        return false;
    }
    g_fsr.fgDw = dw; g_fsr.fgDh = dh; g_fsr.fgRw = rw; g_fsr.fgRh = rh; g_fsr.fgBb = bb; g_fsr.fgHud = hud;
    g_fsr.fgMade++;
    g_fsr.resetNext = true;
    g_fsr.fgVer = FfxVer(&g_fsr.fg);
    LOG("FSR 프레임 생성 문맥 만듦: 화면 %ux%u, 그림 %ux%u, 형식 %d / 글자 없는 화면 %d, 판 %s", dw, dh, rw, rh, (int)bb, (int)hud, g_fsr.fgVer.c_str());
    return true;
}

// ---------------------------------------------------------------- 프레임 제한
static double FsrHz() {
    if (g_fsr.hz > 0) return g_fsr.hz;
    Proxy *p = g_pxFg;
    HMONITOR mon = p && p->hwnd ? MonitorFromWindow(p->hwnd, MONITOR_DEFAULTTONEAREST) : nullptr;
    MONITORINFOEXW mi = {}; mi.cbSize = sizeof(mi);
    DEVMODEW dm = {}; dm.dmSize = sizeof(dm);
    double hz = 60;
    if (mon && GetMonitorInfoW(mon, &mi) && EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency >= 50) hz = dm.dmDisplayFrequency;
    g_fsr.hz = hz;
    return hz;
}
// FSR 방식일 때 진짜 프레임 상한 (0 = 없음)
static double FsrCapFps() {
    if (g_fgBackend != 2) return 0;
    double hz = FsrHz();
    if (g_fg.modeSet == 1) return std::max(20.0, (hz - 3.0) / 2.0);
    return g_keepModeFg ? hz - 3.0 : 0;
}
static bool FsrReflexUsable() { return g_fg.reflexOk && g_sl.rSetOpt && !g_simNoReflex.load(); }
// 우리 타이머 (리플렉스·안티랙 2 가 없을 때)
static void OwnLimiterWait(double fps) {
    static HANDLE tmr = nullptr;
    static bool tmrTried = false;
    static int64_t next = 0, lastIv = 0;
    static uint64_t waits = 0;
    if (fps <= 0) { next = 0; return; }
    if (!tmrTried) {
        tmrTried = true;
        tmr = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /*CREATE_WAITABLE_TIMER_HIGH_RESOLUTION*/, TIMER_ALL_ACCESS);
        if (!tmr) tmr = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);
        LOG("우리 프레임 제한 타이머: %s", tmr ? "만듦" : "못 만듦 (Sleep 사용)");
    }
    int64_t iv = (int64_t)(g_qpf.QuadPart / fps);
    int64_t now = Qpc();
    if (iv != lastIv || !next || now - next > iv * 4) next = now;
    lastIv = iv;
    next += iv;
    int64_t wait = next - now;
    if (wait <= 0) return;
    double ms = TicksMs(wait);
    if (ms > 1.6) {
        if (tmr) {
            LARGE_INTEGER due;
            due.QuadPart = -(LONGLONG)((ms - 1.0) * 10000.0);
            if (SetWaitableTimerEx(tmr, &due, 0, nullptr, nullptr, nullptr, 0)) WaitForSingleObject(tmr, 100);
        } else {
            Sleep((DWORD)(ms - 1.0));
        }
    }
    while (Qpc() < next) YieldProcessor();
    if (waits++ == 0) LOG("우리 프레임 제한 시작: %.1f fps", fps);
}
// 넘긴 직후 (리플렉스 잠자기 자리): 안티랙 2 또는 우리 타이머
static void FsrSleepPoint() {
    if (g_fgBackend != 2) return;
    double cap = FsrCapFps();
    if (g_al2.api && g_al2Want.load()) { Al2Update(cap > 0 ? (unsigned int)(cap + 0.5) : 0); return; }   // 12단계: 설정에서 끌 수 있음
    if (!FsrReflexUsable()) OwnLimiterWait(cap);
}
// 리플렉스 상한 (마이크로초) — FSR 방식일 때 FgAfterPresent 가 씀
static int FsrReflexLimitUs() {
    double cap = FsrCapFps();
    return cap > 0 ? (int)(1e6 / cap + 0.5) : 0;
}

// ---------------------------------------------------------------- 매 프레임 (PresentB 안, 명령 목록 L 에 준비 계산을 넣음)
static void FsrFrame(Proxy *p, ID3D12GraphicsCommandList *L, bool on, bool valid, bool srF, UINT bw, UINT bh, const sl::Constants &k) {
    if (!g_fsr.scOk) { g_fg.modeSet = 0; return; }
    ID3D12Resource *hdrHud = HdrHudReady();   // 9단계: HDR 이면 우리가 그린 HDR10 글자 없는 화면
    DXGI_FORMAT hudFmt = hdrHud ? DXGI_FORMAT_R10G10B10A2_UNORM : srF ? g_sr.outFmt : (g_fg.hud12 ? g_fg.hud12->GetDesc().Format : p->realFmt);
    if (hudFmt == DXGI_FORMAT_B8G8R8A8_TYPELESS) hudFmt = DXGI_FORMAT_B8G8R8A8_UNORM;
    if (hudFmt == DXGI_FORMAT_R8G8B8A8_TYPELESS) hudFmt = DXGI_FORMAT_R8G8B8A8_UNORM;
    if (valid) {
        UINT rw = g_fg.dw, rh = g_fg.dh;
        if (g_fsr.fg && (g_fsr.fgDw != bw || g_fsr.fgDh != bh || g_fsr.fgRw < rw || g_fsr.fgRh < rh || g_fsr.fgBb != p->realFmt || g_fsr.fgHud != hudFmt))
            FsrDropFg("크기·형식 바뀜");
        if (!g_fsr.fg && !g_fsr.fgFailed) FsrCreateFg(bw, bh, rw, rh, p->realFmt, hudFmt);
    }
    if (!g_fsr.fg) { g_fg.modeSet = 0; return; }
    bool interp = g_fgInterpOnly.load() == 1;
    ffxConfigureDescFrameGeneration c = {};
    c.header.type = FFX_API_CONFIGURE_DESC_TYPE_FRAMEGENERATION;
    c.swapChain = g_fsr.swap;
    c.frameGenerationCallback = on ? FsrFgCb : nullptr;
    c.frameGenerationCallbackUserContext = on ? &g_fsr.fg : nullptr;
    c.frameGenerationEnabled = on;
    c.allowAsyncWorkloads = false;   // 같은 줄(게임 줄)에서 계산 — 글자 없는 화면을 다음 프레임에 바로 다시 써도 됨
    if (on) c.HUDLessColor = hdrHud ? ffxApiGetResourceDX12(hdrHud, FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ)
                           : srF    ? ffxApiGetResourceDX12(g_sr.out12, FFX_API_RESOURCE_STATE_UNORDERED_ACCESS)
                                    : ffxApiGetResourceDX12(g_fg.hud12, FFX_API_RESOURCE_STATE_COMMON);
    c.flags = 0;
    c.onlyPresentGenerated = on && interp;
    c.generationRect = {0, 0, (int32_t)bw, (int32_t)bh};
    c.frameID = ++g_fsr.frameId;
    ffxReturnCode_t rc = g_ffx.configure(&g_fsr.fg, &c.header);
    g_fsr.lastCfg = (int)rc;
    bool ok = rc == FFX_API_RETURN_OK;
    if (!ok) { g_fsr.cfgFail++; if (g_fsr.cfgFail <= 10) LOG("FSR 설정 실패 (코드 %u)", rc); }
    if (on && ok) {
        int64_t now = Qpc();
        float dt = g_fsr.lastRecQpc ? (float)TicksMs(now - g_fsr.lastRecQpc) : 16.6f;
        g_fsr.lastRecQpc = now;
        float jx = g_jitApplied ? g_sr.vx : 0.f, jy = g_jitApplied ? g_sr.vy : 0.f;   // FSR 방향 = 카메라에 넣은 값 그대로
        ffxDispatchDescFrameGenerationPrepareV2 d = {};
        d.header.type = FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATION_PREPARE_V2;
        d.frameID = g_fsr.frameId;
        d.flags = 0;
        d.commandList = L;
        d.renderSize = {g_fg.dw, g_fg.dh};
        d.jitterOffset = {jx, jy};
        d.motionVectorScale = {1.0f, 1.0f};   // 움직임 = 그림 점 단위 (현재 → 앞 프레임)
        d.frameTimeDelta = dt;
        d.reset = g_fsr.resetNext || k.reset == sl::Boolean::eTrue;
        d.cameraNear = k.cameraNear;
        d.cameraFar = k.cameraFar;
        d.cameraFovAngleVertical = k.cameraFOV;
        d.viewSpaceToMetersFactor = 1.0f;
        d.depth = ffxApiGetResourceDX12(g_fg.dout12, FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);
        d.motionVectors = ffxApiGetResourceDX12(g_fg.mvec12, FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);
        d.cameraPosition[0] = k.cameraPos.x; d.cameraPosition[1] = k.cameraPos.y; d.cameraPosition[2] = k.cameraPos.z;
        d.cameraUp[0] = k.cameraUp.x; d.cameraUp[1] = k.cameraUp.y; d.cameraUp[2] = k.cameraUp.z;
        d.cameraRight[0] = k.cameraRight.x; d.cameraRight[1] = k.cameraRight.y; d.cameraRight[2] = k.cameraRight.z;
        d.cameraForward[0] = k.cameraFwd.x; d.cameraForward[1] = k.cameraFwd.y; d.cameraForward[2] = k.cameraFwd.z;
        ffxReturnCode_t rp = g_ffx.dispatch(&g_fsr.fg, &d.header);
        g_fsr.lastPrep = (int)rp;
        if (rp == FFX_API_RETURN_OK) { g_fsr.prepOk++; g_fsr.resetNext = false; }
        else { g_fsr.prepFail++; ok = false; if (g_fsr.prepFail <= 10) LOG("FSR 준비 계산 실패 (코드 %u)", rp); }
        if (g_fsr.prepOk == 1 && rp == FFX_API_RETURN_OK)
            LOG("FSR 첫 준비 계산: 그림 %ux%u, 화면 %ux%u, 글자 없는 화면 %s, 흔들기 %.3f %.3f, 가까운 면 %.1f 먼 면 %.0f", g_fg.dw, g_fg.dh, bw, bh,
                srF ? "DLSS 결과" : "게임 그림", jx, jy, k.cameraNear, k.cameraFar);
    } else {
        g_fsr.lastRecQpc = 0;
        if (!on) g_fsr.resetNext = true;
    }
    g_fg.modeSet = (on && ok) ? 1 : 0;
    g_fg.interpSet = (on && ok && interp) ? 1 : 0;
    if (g_fg.modeSet) g_fsr.framesOn++;
}
// Present 바로 앞 (PxLk 안)
static void FsrBeforePresent() {
    if (g_fgBackend == 2 && g_fg.modeSet == 1) Al2MarkEnd();
}
// Present 바로 뒤 (PxLk 안): 진짜 화면판에 올라간 장수
static void FsrAfterPresentLocked(Proxy *p) {
    if (g_fgBackend != 2 || !g_fsr.scOk || !p->slSwap) return;
    UINT pc = 0;
    if (FAILED(p->slSwap->GetLastPresentCount(&pc))) return;
    if (g_fsr.havePc) {
        UINT d = pc - g_fsr.lastPresentCount;
        g_fg.presentedLast = d > 16 ? 1 : d;
        g_fsr.presents += d > 16 ? 0 : d;
    } else {
        g_fg.presentedLast = 1;
    }
    g_fsr.lastPresentCount = pc;
    g_fsr.havePc = true;
    if (++g_fsr.okPresents == 600) FsrGuardClear("넘기기 600번 문제없음");
}
// 진짜 화면판 크기·전체 화면 바꾸기 전 (PxLk 안)
static void FgPause(const char *why) {
    FgSetMode(false, false);
    if (g_fgBackend == 2) FsrDropFg(why);
}
// 화면판 참조 놓기 (DropRealBuffers 다음, PxLk 안)
static void ReleaseSwapRefs(Proxy *p) {
    bool fsr = g_fsr.sc && p->slSwap && (void *)p->slSwap == (void *)g_fsr.swap;
    if (fsr) {
        FsrDropFg("화면판 놓기");
        ffxReturnCode_t r = g_ffx.destroy(&g_fsr.sc, nullptr);
        LOG("FSR 화면판 문맥 없앰 → %u", r);
        g_fsr.sc = nullptr;
        g_fsr.scOk = false;
        g_fsr.swap = nullptr;
        g_fsr.havePc = false;
        g_bbNoSrgbView = false;
    }
    if (p->slSwap) { if (p->real != p->slSwap) SafeRel(p->real); else p->real = nullptr; SafeRel(p->slSwap); } else SafeRel(p->real);
}
static std::string FsrStatStr() {
    return Fmt("FSR: 화면판 %s, 문맥 만듦 %llu번 / 없앰 %llu번%s, 설정 실패 %llu (마지막 %d), 준비 계산 %llu / 실패 %llu (마지막 %d), 만든 프레임 계산 %llu번 / 실패 %llu (마지막 %d), "
               "켜진 프레임 %llu, 진짜 화면판에 올린 장수 %llu",
               g_fsr.scOk ? "있음" : "없음", (unsigned long long)g_fsr.fgMade, (unsigned long long)g_fsr.fgDrops,
               g_fsr.fgFailed ? Fmt(" (만들기 실패 코드 %d)", g_fsr.fgFailCode).c_str() : "", (unsigned long long)g_fsr.cfgFail, g_fsr.lastCfg,
               (unsigned long long)g_fsr.prepOk, (unsigned long long)g_fsr.prepFail, g_fsr.lastPrep, (unsigned long long)g_fsr.cbCalls.load(),
               (unsigned long long)g_fsr.cbFail.load(), g_fsr.lastCb, (unsigned long long)g_fsr.framesOn, (unsigned long long)g_fsr.presents);
}
