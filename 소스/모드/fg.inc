// ======================================================================================
// 4단계 — 프레임 생성 (엔비디아 Streamline: DLSS-G + 리플렉스)  — layer.cpp 안에 포함됨
//
//  · Streamline 은 '직접 연결(manual hooking)' 방식: 우리 DX12 장치·팩토리만 Streamline 대리로 바꿈
//  · 게임 DX11 문맥의 자리 6개(바뀌지 않는 자리만)에 걸어 다음을 받음
//      - 3D 장면 깊이 버퍼(장면 그리기 때 묶이는 2560x1440 D32S8)
//      - 카메라 값(장면 그리기 때 VS 0번에 묶이는 80바이트 상수 버퍼, Map/Unmap 때 내용 복사)
//      - 글자 없는 화면(3D 화면을 화면판에 합친 직후 = 장면 뒤 처음 화면판을 그림판으로 묶은 다음 묶기 바뀔 때)
//  · 넘기기 때 DX12 에서 깊이로 카메라 움직임(움직임 벡터)을 계산해 Streamline 에 넘김
// ======================================================================================

// ---------------------------------------------------------------- Streamline 함수
struct SlApi {
    HMODULE mod = nullptr;
    PFun_slInit *init = nullptr;
    PFun_slShutdown *shutdown = nullptr;
    PFun_slIsFeatureSupported *isSupported = nullptr;
    PFun_slSetD3DDevice *setDevice = nullptr;
    PFun_slUpgradeInterface *upgrade = nullptr;
    PFun_slGetNativeInterface *getNative = nullptr;
    PFun_slGetFeatureFunction *getFn = nullptr;
    PFun_slGetNewFrameToken *newToken = nullptr;
    PFun_slSetConstants *setConsts = nullptr;
    PFun_slSetTagForFrame *setTag = nullptr;
    PFun_slGetFeatureRequirements *getReq = nullptr;
    PFun_slDLSSGSetOptions *gSetOpt = nullptr;
    PFun_slDLSSGGetState *gGetState = nullptr;
    PFun_slReflexSetOptions *rSetOpt = nullptr;
    PFun_slReflexSleep *rSleep = nullptr;
    PFun_slReflexGetState *rGetState = nullptr;
    PFun_slPCLSetMarker *pcl = nullptr;
};
static SlApi g_sl;
static bool g_srLoadedFlag = false;  // sl.dlss.dll 을 실었는지 (sr.inc 의 g_sr.loaded 로 옮김)
static void SrAfterSlAttach(const sl::AdapterInfo &ai);

struct FgState {
    // Streamline 상태
    bool slOk = false;           // slInit + 장치 등록 성공
    bool dlssgOk = false;        // 이 PC 에서 DLSS-G 지원
    bool reflexOk = false;
    std::string slWhy, dlssgWhy;
    ID3D12Device *proxyDev = nullptr;
    IDXGIFactory2 *proxyFac = nullptr;
    sl::FrameToken *token = nullptr;
    int modeSet = -1;            // Streamline 에 지금 걸린 모드 (-1 모름, 0 끔, 1 켬)
    int interpSet = 0;
    int framesSet = 1;           // 12단계 R3: 만드는 장 수 (1 = 2배, 2 = 3배, 3 = 4배)
    std::atomic<int> genMax{0};  // 이 그래픽카드가 만들 수 있는 최대 장 수 (DLSS-G 상태, 0 = 아직 모름 → 2배만, 5 = 6배)
    std::atomic<int> dynOk{-1};  // 12단계 R6: 자동 배수(동적 여러 장 생성) 되는지 (-1 모름, 0 안 됨, 1 됨 — RTX 50 + 드라이버 595.41 이상)
    int dynSet = 0;              // 스트림라인에 자동 배수로 걸었는지
    float dynTargetSet = -1;     // 그때 건 목표 fps (0 = 모니터 주사율)
    // 문맥 감시 (렌더 스레드에서만 씀)
    ID3D11Resource *sceneDepth = nullptr;
    DXGI_FORMAT sceneDepthFmt = DXGI_FORMAT_UNKNOWN;
    UINT dw = 0, dh = 0;
    ID3D11Buffer *camCB = nullptr;
    void *camMapPtr = nullptr;
    float camLast[20] = {};
    bool camLastOk = false;
    float camScene[20] = {};      // 이번 프레임 장면 깊이가 묶인 동안 마지막으로 바뀐 값
    bool camSceneOk = false;
    uint64_t camUnmaps = 0;
    uint32_t camUnmapsFrame = 0, camSceneFrame = 0;
    int camGood = 0, camBad = 0, camTries = 0;   // 찾은 버퍼 내용 검사
    void *camRejected[16] = {};
    uint32_t camCandFrames = 0, framesNoCam = 0;
    ID3D11ShaderResourceView *compSrv = nullptr;
    ID3D11Resource *lastRtRes = nullptr;   // 마지막으로 그림판 0에 묶인 '화면판 아닌' 그림 (비교만, 참조 안 잡음)
    ID3D11RenderTargetView *compRtv0 = nullptr;
    ID3D11DepthStencilView *compDsv = nullptr;
    UINT compN = 0;
    uint32_t validRun = 0;
    uint64_t tagOk = 0, tagFail = 0, constFail = 0;
    int tagLastErr = 0;
    // 구간 기록 (시험 뒤에도 계속): 1200프레임마다 실제·화면 프레임
    double winStartMs = 0;
    uint64_t winFrames = 0, winShown = 0, winFgFrames = 0;
    uint32_t winLogs = 0;
    uint64_t frameCount = 0;
    uint32_t camFrameLogged = 0;
    uint32_t compSrvChanges = 0, compLogFrames = 0;
    ID3D11DepthStencilView *lastDsv = nullptr;
    bool lastDsvScene = false;
    bool curDsvScene = false;
    ID3D11RenderTargetView *lastRtv0 = nullptr;
    bool lastRtv0Fake = false;
    ID3D11Resource *curRt0Res = nullptr;   // 9단계: 지금 그림판 0의 그림 (비교만)
    bool hudLate = false;                  // 9단계: 이번 프레임 글자 없는 화면을 넘기기 때 늦게 복사함
    bool hudFrame = false;                 // 9단계: 지난 넘기기의 글자 없는 화면이 제대로 잡힘 (HDR 장면/글자 나누기)
    // 이번 프레임
    bool sceneSeen = false, inComposite = false, hudDone = false, renderStarted = false;
    float camFrame[20] = {};
    bool camFrameOk = false;
    bool frameValid = false;
    // 누계
    uint64_t framesValid = 0, framesInvalid = 0, hudAtPresent = 0, hudNormal = 0, omCalls = 0;
    uint32_t compositeSrcLogged = 0;
    // 공유 텍스처 · DX12 계산
    ID3D11Texture2D *depth11 = nullptr;          // R32_FLOAT 공유 (DX11 계산 셰이더가 장면 깊이를 옮겨 씀)
    ID3D11ShaderResourceView *depthSrv11 = nullptr;   // 게임 장면 깊이를 읽는 보기
    ID3D11UnorderedAccessView *depthUav11 = nullptr;
    ID3D11ComputeShader *depthCs11 = nullptr;
    ID3D12Resource *depth12 = nullptr;
    DXGI_FORMAT depthSrvFmt = DXGI_FORMAT_UNKNOWN;
    ID3D11Texture2D *hud11 = nullptr;
    ID3D12Resource *hud12 = nullptr;
    ID3D12Resource *mvec12 = nullptr, *dout12 = nullptr;
    ID3D12RootSignature *rs = nullptr;
    ID3D12PipelineState *pso = nullptr;
    ID3D12DescriptorHeap *heap = nullptr;
    bool inputsOk = false, inputsTried = false;
    std::string inputsWhy;
    // 카메라
    double prevVP[16] = {};
    bool prevOk = false;
    bool transposed = false, orientDecided = false;
    double lastNear = 0, lastFar = 0, lastFovY = 0, lastAspect = 0;
    // 8단계: 합치기 직후 DLSS 때 미리 계산한 이번 프레임 상수·움직임 행렬
    sl::Constants kFrame{};
    float mvFrame[16] = {};
    bool kFrameOk = false, depthCopied = false;
    // 기록
    uint32_t presentedLast = 0;
    uint32_t statusLast = 0;
    int syncLogged = 0;
};
static FgState g_fg;
#include "sr_state.inc"
// 7단계: 프레임 생성 방식 (fsr.inc 에서 씀)
static int g_fgBackend = 0;                     // 정한 방식: 0 프레임 생성 없음, 1 DLSS, 2 FSR
static std::atomic<int> g_fgBackendWant{0};     // 바라는 방식: 0 자동, 1 DLSS, 2 FSR (fg_backend.txt / fg_backend_test.txt)
static std::atomic<int> g_simNoReflex{0};
static std::atomic<int> g_al2Want{1};      // 12단계 설정: AMD 안티랙 2 (fsr.inc)
static std::atomic<int> g_uiCapSel{0};     // 12단계 설정: 화면 프레임 제한 0 모니터에 맞춤 1 끔 2 60 3 120 4 144
static std::atomic<int> g_uiCapDirty{1};       // 시험: 리플렉스 없는 그래픽카드 흉내 (AMD·인텔 경로)
static bool g_fgBackendTestFile = false;        // fg_backend_test.txt 로 정함 (시험 끝나면 지움)
static bool g_bbNoSrgbView = false;             // 진짜 화면판 버퍼가 일반 텍스처(FSR 화면판) → sRGB 보기 못 만듦, 합치기에서 직접 부호화
struct Proxy;
static void FsrFrame(Proxy *p, ID3D12GraphicsCommandList *L, bool on, bool valid, bool srF, UINT bw, UINT bh, const sl::Constants &k);
static void FsrSleepPoint();
// 9단계 R5 지연 재기 (시험, 화면 재기의 짝): 키를 누른 뒤 카메라 값이 바뀐 진짜 프레임을 우리가 넘긴 때 (프레임 생성이 늦춰 보여 주는 몫은 안 셈)
struct LatProbe {
    std::atomic<int> state{0};   // 0 쉼, 1 누름(바뀌길 기다림), 2 잼
    int64_t t0 = 0;
    double ms = 0;
    float snap[20] = {};
    uint32_t still = 0;          // 카메라가 그대로인 넘기기 수
    float last[20] = {};
};
static LatProbe g_latp;
static int FsrReflexLimitUs();
static bool FgAvail();
// v1.1.1: 우리 파일(스트림라인·FSR)을 올릴 때 파일이 깨져 있으면 윈도우가 '잘못된 이미지' 창을 띄우고 게임을 그 자리에서 멈춤(확인을 누를 때까지)
//  → 이 스레드만 그 창을 끄고 올림. 실패하면 우리 오류 창(까닭·오류 번호)이 대신 뜸 (2026-12-06 검증 7번에서 8.8초 멈춤 확인)
static HMODULE LoadQuiet(const std::wstring &p) {
    DWORD old = 0;
    BOOL set = SetThreadErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX, &old);
    HMODULE m = LoadLibraryExW(p.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    DWORD e = GetLastError();
    if (set) SetThreadErrorMode(old, nullptr);
    SetLastError(e);
    return m;
}
static bool FsrUnusableEarly();   // fsr.inc (v1.1.1)
static bool g_dlssgSkipped = false;   // v1.1.1: FSR 을 골라서 DLSS 프레임 생성을 안 올림 (지원 안 함과 구별 — 그래픽 탭 DLSS 칸)
static void SrReset(const char *why);
static std::atomic<int> g_fgWant{0};        // 바라는 프레임 생성 (0 끔, 1 2배 … 5 6배, 6 자동 배수 — 12단계 R3·R6: RTX 50 의 여러 장 생성)
static std::atomic<int> g_fgInterpOnly{0};  // 1 이면 만든 프레임만 보이기 (확인용)
static std::atomic<int> g_fgBlock{0};       // 창 조작 중이면 1 (프레임 생성 잠깐 끔)
static std::atomic<int> g_reflexLimitWant{0};   // 리플렉스 프레임 상한 (마이크로초, 0 = 없음)
static bool g_keepModeFg = false;  // layer.cpp 의 늘 켜 두기 모드와 같음
// 6단계 정밀 리플렉스: 게임 한 바퀴 함수(FUN_140F41370, 가상표 칸 exe+0x16FF3D8)를 감쌈
typedef int64_t(*PFN_Loop)(int64_t, int64_t, int64_t, int64_t);  // 원래는 인자 2개·반환 없음, 안전하게 4개를 그대로 넘기고 반환값도 넘김
static PFN_Loop o_Loop;
static std::atomic<int> g_preciseWant{1};
static std::atomic<uint32_t> g_presentTid{0};
// 14단계 성능 측정 (perf.inc) — 평소엔 꺼짐
#ifdef SAN14_MEASURE
static std::atomic<int> g_pfMode{0};             // 0 끔, 1 측정, 2 자동 시험
#else
struct ConstOff { constexpr int load(std::memory_order = std::memory_order_seq_cst) const { return 0; } };
static constexpr ConstOff g_pfMode{};            // 정식판: 측정 없음 — 늘 0 이라 측정 갈래는 컴파일러가 통째로 뺌
#endif
static std::atomic<uint32_t> g_pfLogicTid{0};
static std::atomic<int64_t> g_pfLoopT0{0};       // 계산 줄이 지금 한 바퀴 안에 있으면 시작 시각
static void PfLoopDone(int64_t t0, int64_t t1);
static void PfBeforeLoop();
// 대화 창 동안 프레임 생성 잠깐 끔 (2026-12-05 제보: 대사·포로 처우·승진 칙서를 클릭할 때 반응이 한 박자 늦음)
//  계산 줄이 한 바퀴를 마칠 때마다 상태 쌓음 위 2칸 이름을 봄 → 대화류면 끔. 창이 사라진 뒤 2바퀴(0.02~0.03초)만 더 기다렸다 다시 켬
//  (대사를 넘길 때 창이 한 바퀴 닫혔다 다시 뜨는 정도는 이어 붙임 — 끊겼다 다시 뜨는 알림은 창마다 끄고 켬, 바뀌는 순간이 창이 열리고 닫히는 그 프레임)
static std::atomic<int> g_fgDlgHold{0};          // 남은 바퀴 수 (0 이면 켜도 됨)
static std::atomic<int64_t> g_fgDlgSeenAt{0};    // 처음 대화 창을 본 시각 (끄기까지 걸린 시간 재기용, 측정판)
static void FgDialogTick();                      // engine2.inc
#ifdef SAN14_WINTEST
static void WtLoopTick();                        // wintest.inc (v1.1.2 시험판만)
#else
static inline void WtLoopTick() {}
#endif
static inline bool FgDialogHold() { return g_fgDlgHold.load(std::memory_order_relaxed) > 0; }
static void EngSliceFrame();   // R27: 순 처리 동안만 몫 줄이기 (engine.inc)
static void PfMapCount(ID3D11Resource *r, D3D11_MAP t);
static void PfCtxHooks();   // S14-R13: 게임이 그리기 함수 자리를 외워 두기 전에 걸어야 셈
static uint32_t g_loopSincePresent = 0, g_loopLastTid = 0, g_loopSameRun = 0, g_loopMismatchLogged = 0;
static uint64_t g_loopCalls = 0, g_preciseFrames = 0;
static bool g_usePreciseNext = false, g_precisePrev = false, g_loopEnabledLogged = false;

static int g_reflexLimitSet = 0;
// 9단계 HDR (hdr.inc) · 지연 줄이기
static bool g_hdrTmArm = false;            // 톤맵 패스에서 게임 HDR 원본을 찾는 중
static bool HdrActive();
static ID3D12Resource *HdrHudReady();
static void HdrNoteTonemapOut(ID3D11Resource *r);
static void HdrOnOMSet(ID3D11Resource *rt0, bool fake);
static void HdrOnPSSetSRV(UINT start, UINT num, ID3D11ShaderResourceView *const *v);
static void HdrResetSource(const char *why);
static bool g_tmInPass = false;            // 9단계: 지금 톤맵 패스 안 (톤맵 결과 그림이 그림판 0)
static ID3D11PixelShader *g_tmPassPs = nullptr;   // 톤맵 패스에서 묶은 픽셀 셰이더 (비교만, 참조 안 잡음)
static ID3D11PixelShader *g_lastPsSet = nullptr;  // 마지막으로 묶은 픽셀 셰이더 (셰이더를 그림판보다 먼저 묶는 경우)


static void SlLogCb(sl::LogType t, const char *msg) {
    if (!msg) return;
    std::string s(msg);
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
    // 메뉴 화면 등에서 매 프레임 같은 경고가 나올 수 있어 종류마다 앞쪽만 (이후는 1000줄마다 한 줄)
    static std::atomic<int> n[3];
    int k = t == sl::LogType::eError ? 2 : t == sl::LogType::eWarn ? 1 : 0;
    int c = n[k]++;
    int cap = k == 0 ? 400 : 300;
    if (c >= cap && (c - cap) % 1000 != 0) return;
    LOG("[스트림라인 %s] %s", t == sl::LogType::eError ? "오류" : t == sl::LogType::eWarn ? "경고" : "정보", s.c_str());
}
static std::string SlRes(sl::Result r) { return Fmt("%d", (int)r); }

// 시스템 d3d11 장치 만들기 원래 함수 (layer.cpp 에 있음)
typedef HRESULT(WINAPI *PFN_CD)(IDXGIAdapter *, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL *, UINT, UINT,
                                ID3D11Device **, D3D_FEATURE_LEVEL *, ID3D11DeviceContext **);
static PFN_CD o_CreateDevice;
static void Key(WORD scan, bool down);

// 1) DX12 장치를 만들기 전에 부름: Streamline 올리기
static bool SlLoadAndInit() {
    std::wstring dir = g_gameDir + L"SAN14_DLSS";
    std::wstring ip = dir + L"\\sl.interposer.dll";
    if (GetFileAttributesW(ip.c_str()) == INVALID_FILE_ATTRIBUTES) { g_fg.slWhy = "sl.interposer.dll 없음"; return false; }
    g_sl.mod = LoadQuiet(ip);
    if (!g_sl.mod) { g_fg.slWhy = Fmt("sl.interposer.dll 못 올림 (오류 %lu)", GetLastError()); return false; }
#define SLF(field, name) g_sl.field = (decltype(g_sl.field))GetProcAddress(g_sl.mod, name)
    SLF(init, "slInit"); SLF(shutdown, "slShutdown"); SLF(isSupported, "slIsFeatureSupported");
    SLF(setDevice, "slSetD3DDevice"); SLF(upgrade, "slUpgradeInterface"); SLF(getNative, "slGetNativeInterface");
    SLF(getFn, "slGetFeatureFunction"); SLF(newToken, "slGetNewFrameToken"); SLF(setConsts, "slSetConstants");
    SLF(setTag, "slSetTagForFrame"); SLF(getReq, "slGetFeatureRequirements");
#undef SLF
    if (!g_sl.init || !g_sl.setDevice || !g_sl.upgrade || !g_sl.getNative || !g_sl.getFn || !g_sl.newToken ||
        !g_sl.setConsts || !g_sl.setTag || !g_sl.isSupported) {
        g_fg.slWhy = "sl.interposer.dll 함수가 모자람";
        return false;
    }
    static std::wstring s_dir;
    s_dir = dir;
    static const wchar_t *paths[1];
    paths[0] = s_dir.c_str();
    static std::wstring s_logDir;
    s_logDir = g_runDir;
    bool haveDlss = GetFileAttributesW((dir + L"\\sl.dlss.dll").c_str()) != INVALID_FILE_ATTRIBUTES &&
                    GetFileAttributesW((dir + L"\\nvngx_dlss.dll").c_str()) != INVALID_FILE_ATTRIBUTES;
    // 7단계: FSR 을 고르면 DLSS 프레임 생성은 안 올림 (리플렉스·DLSS 업스케일은 그대로)
    //  v1.1.1: 단 이번에 FSR 을 못 쓸 게 뻔하면(파일 없음·튕김 지킴이가 건너뜀) 올림 → RTX 40 이상이면 DLSS 프레임 생성으로 대신 켬
    static sl::Feature feats[4];
    int nf = 0;
    bool fsrNo = g_fgBackendWant.load() == 2 && FsrUnusableEarly();
    g_dlssgSkipped = g_fgBackendWant.load() == 2 && !fsrNo;
    if (!g_dlssgSkipped) feats[nf++] = sl::kFeatureDLSS_G;
    feats[nf++] = sl::kFeatureReflex;
    feats[nf++] = sl::kFeaturePCL;
    if (haveDlss) feats[nf++] = sl::kFeatureDLSS;
    sl::Preferences pref{};
    pref.showConsole = false;
    pref.logLevel = sl::LogLevel::eDefault;
    pref.pathsToPlugins = paths;
    pref.numPathsToPlugins = 1;
    pref.pathToLogsAndData = s_logDir.c_str();
    pref.logMessageCallback = SlLogCb;
    // eUseFrameBasedResourceTagging: slSetTagForFrame 을 쓰려면 꼭 필요 (S4-R2 에서 빠져서 입력이 전부 거절됨 → 만든 프레임 0)
    pref.flags = sl::PreferenceFlags::eDisableCLStateTracking | sl::PreferenceFlags::eUseManualHooking |
                 sl::PreferenceFlags::eUseDXGIFactoryProxy | sl::PreferenceFlags::eUseFrameBasedResourceTagging;
    pref.featuresToLoad = feats;
    pref.numFeaturesToLoad = (uint32_t)nf;
    pref.engine = sl::EngineType::eCustom;
    pref.engineVersion = "SAN14CE-KIDS-1.0.2";
    pref.projectId = "5f3a6c1e-9b2d-4e7a-8c41-2d6b9e0f7a13";
    pref.renderAPI = sl::RenderAPI::eD3D12;
    sl::Result r = g_sl.init(pref, sl::kSDKVersion);
    if (r != sl::Result::eOk) { g_fg.slWhy = "slInit 실패 " + SlRes(r); return false; }
    LOG("스트림라인 올림 (%s), DLSS 업스케일 파일 %s, DLSS 프레임 생성 %s", W2U(ip).c_str(), haveDlss ? "있음" : "없음",
        g_dlssgSkipped ? "안 올림(FSR 고름)" : fsrNo ? "올림(FSR 을 이번엔 못 써서 대신 쓸 수 있게)" : "올림");
    g_srLoadedFlag = haveDlss;
    return true;
}

// 2) DX12 장치를 만든 뒤: 장치 등록, 지원 확인, 대리 장치
static void SlAttachDevice(ID3D12Device *d12, const LUID &luid) {
    sl::Result r = g_sl.setDevice(d12);
    if (r != sl::Result::eOk) { g_fg.slWhy = "slSetD3DDevice 실패 " + SlRes(r); return; }
    sl::AdapterInfo ai{};
    ai.deviceLUID = (uint8_t *)&luid;
    ai.deviceLUIDSizeInBytes = sizeof(LUID);
    sl::Result rg = g_sl.isSupported(sl::kFeatureDLSS_G, ai);
    sl::Result rr = g_sl.isSupported(sl::kFeatureReflex, ai);
    g_fg.dlssgOk = rg == sl::Result::eOk;
    g_fg.reflexOk = rr == sl::Result::eOk;
    if (!g_fg.dlssgOk) {
        const char *w = "기타";
        switch (rg) {
        case sl::Result::eErrorOSOutOfDate: w = "윈도우가 너무 옛날 판"; break;
        case sl::Result::eErrorDriverOutOfDate: w = "그래픽 드라이버가 너무 옛날 판"; break;
        case sl::Result::eErrorNoSupportedAdapterFound: w = "지원 그래픽카드 아님"; break;
        case sl::Result::eErrorOSDisabledHWS: w = "윈도우 '하드웨어 가속 GPU 예약'이 꺼져 있음"; break;
        case sl::Result::eErrorFeatureNotSupported: w = "기능 지원 안 함"; break;
        case sl::Result::eErrorFeatureMissing: w = "sl.dlss_g.dll 또는 nvngx_dlssg.dll 없음"; break;
        default: break;
        }
        g_fg.dlssgWhy = g_dlssgSkipped ? std::string("FSR 을 골라서 안 올림") : Fmt("%s (코드 %d)", w, (int)rg);
    }
    LOG("DLSS-G 지원=%d %s, 리플렉스 지원=%d (코드 %d)", g_fg.dlssgOk, g_fg.dlssgWhy.c_str(), g_fg.reflexOk, (int)rr);
    SrAfterSlAttach(ai);
    if (g_sl.getReq) {
        sl::FeatureRequirements req{};
        if (g_sl.getReq(sl::kFeatureDLSS_G, req) == sl::Result::eOk)
            LOG("DLSS-G 요구: 플래그 0x%x, 최대 화면 %u", (unsigned)req.flags, req.maxNumViewports);
    }
    void *f = nullptr;
    if (g_sl.getFn(sl::kFeatureDLSS_G, "slDLSSGSetOptions", f) == sl::Result::eOk) g_sl.gSetOpt = (PFun_slDLSSGSetOptions *)f;
    f = nullptr;
    if (g_sl.getFn(sl::kFeatureDLSS_G, "slDLSSGGetState", f) == sl::Result::eOk) g_sl.gGetState = (PFun_slDLSSGGetState *)f;
    f = nullptr;
    if (g_sl.getFn(sl::kFeatureReflex, "slReflexSetOptions", f) == sl::Result::eOk) g_sl.rSetOpt = (PFun_slReflexSetOptions *)f;
    f = nullptr;
    if (g_sl.getFn(sl::kFeatureReflex, "slReflexSleep", f) == sl::Result::eOk) g_sl.rSleep = (PFun_slReflexSleep *)f;
    f = nullptr;
    if (g_sl.getFn(sl::kFeatureReflex, "slReflexGetState", f) == sl::Result::eOk) g_sl.rGetState = (PFun_slReflexGetState *)f;
    f = nullptr;
    if (g_sl.getFn(sl::kFeaturePCL, "slPCLSetMarker", f) == sl::Result::eOk) g_sl.pcl = (PFun_slPCLSetMarker *)f;
    LOG("스트림라인 기능 함수: DLSSG 설정=%d 상태=%d, 리플렉스 설정=%d 잠자기=%d, 표시=%d", !!g_sl.gSetOpt, !!g_sl.gGetState,
        !!g_sl.rSetOpt, !!g_sl.rSleep, !!g_sl.pcl);
    ID3D12Device *pd = d12;
    r = g_sl.upgrade((void **)&pd);
    if (r != sl::Result::eOk || !pd) { g_fg.slWhy = "DX12 장치 대리 실패 " + SlRes(r); return; }
    g_fg.proxyDev = pd;
    if (g_sl.rSetOpt) {
        sl::ReflexOptions ro{};
        ro.mode = sl::ReflexMode::eLowLatency;
        sl::Result rx = g_sl.rSetOpt(ro);
        LOG("리플렉스 켬 → %d", (int)rx);
    }
    sl::FrameToken *t = nullptr;
    if (g_sl.newToken(t, nullptr) == sl::Result::eOk) g_fg.token = t;
    g_fg.slOk = true;
}

// 3) 우리 팩토리에 자기 함수표 사본을 넣고(CreateSwapChain/ForHwnd = 원래 함수), Streamline 대리 팩토리를 받음
static void *g_facVt[48];
static void SlUpgradeFactory(IDXGIFactory4 *fac, void *csc, void *csch) {
    void **vt = *(void ***)fac;
    if (Readable(vt, 32 * sizeof(void *))) {
        memcpy(g_facVt, vt, 32 * sizeof(void *));
        if (csc) g_facVt[F_CreateSwapChain] = csc;
        if (csch) g_facVt[F_CreateSwapChainForHwnd] = csch;
        *(void ***)fac = g_facVt;
        LOG("우리 팩토리에 자기 함수표 사본을 넣음 (화면판 만들기 = 원래 함수)");
    }
    if (!g_fg.slOk) return;
    IDXGIFactory2 *pf = fac;
    sl::Result r = g_sl.upgrade((void **)&pf);
    if (r != sl::Result::eOk || !pf) { g_fg.slWhy = "팩토리 대리 실패 " + SlRes(r); g_fg.slOk = false; return; }
    g_fg.proxyFac = pf;
    LOG("스트림라인 대리 팩토리 받음");
}

static void Pcl(sl::PCLMarker m) {
    if (g_sl.pcl && g_fg.token) g_sl.pcl(m, *g_fg.token);
}
static int64_t Hk_Loop(int64_t a, int64_t b, int64_t c, int64_t d) {
    DWORD tid = GetCurrentThreadId();
    static bool first = true;
    if (first) { first = false; LOG("게임 한 바퀴 함수 첫 호출: 스레드 %lu (넘기기 스레드 %u)", tid, g_presentTid.load()); }
    g_loopCalls++;
    g_loopSincePresent++;
    g_loopLastTid = tid;
    EngSliceFrame();
    if (g_usePreciseNext && g_loopSincePresent == 1 && tid == g_presentTid.load() && g_fg.slOk && g_fg.token) {
        if (g_sl.rSleep) g_sl.rSleep(*g_fg.token);
        Pcl(sl::PCLMarker::eSimulationStart);
        g_preciseFrames++;
    }
    if (g_pfMode.load(std::memory_order_relaxed)) {   // 14단계: 한 바퀴 시간
        g_pfLogicTid.store(tid, std::memory_order_relaxed);
        PfBeforeLoop();   // 자동 시험: 이어하기·진행 누르기·하루 넘어감 (프레임 사이)
        int64_t t0 = Qpc();
        g_pfLoopT0.store(t0, std::memory_order_relaxed);
        int64_t r = o_Loop(a, b, c, d);
        int64_t t1 = Qpc();
        g_pfLoopT0.store(0, std::memory_order_relaxed);
        PfLoopDone(t0, t1);
        FgDialogTick();
        WtLoopTick();
        return r;
    }
    int64_t r = o_Loop(a, b, c, d);
    FgDialogTick();
    WtLoopTick();
    return r;
}
static void InstallLoopHook() {
    ResolveExeSigs();   // v1.0.1
    if (!g_loopExeOk || o_Loop) return;
    void **slot = (void **)(g_exeBase + g_rvLoopSlot);
    void *expect = (void *)(g_exeBase + g_rvLoopFn);
    if (!Readable(slot, 8)) { LOG("게임 한 바퀴 칸을 못 읽음 → 정밀 리플렉스 안 씀"); return; }
    void *cur = *slot;
    if (cur != expect) LOG("알림: 게임 한 바퀴 칸이 이미 바뀌어 있음 (%s) → 그 위에 이어 붙임", ModOf(cur).c_str());
    o_Loop = (PFN_Loop)cur;
    DWORD old;
    if (!VirtualProtect(slot, sizeof(void *), PAGE_READWRITE, &old)) { o_Loop = nullptr; LOG("게임 한 바퀴 칸 쓰기 실패"); return; }
    InterlockedExchangePointer(slot, (void *)Hk_Loop);
    VirtualProtect(slot, sizeof(void *), old, &old);
    LOG("게임 한 바퀴 함수 감쌈 (원래 %s) — 6단계 정밀 리플렉스", ModOf(cur).c_str());
}
static int FgFramesWant() {   // 바라는 배수 → 만들 장 수 (그래픽카드가 되는 만큼만, 자동 배수가 안 되는 카드에서 '자동'이면 되는 만큼 최대)
    int w = g_fgWant.load();
    w = w >= 6 ? 5 : std::max(1, std::min(5, w));
    int mx = std::max(1, g_fg.genMax.load());
    return std::min(w, mx);
}
static void FgSetMode(bool on, bool interpOnly) {
    if (!g_sl.gSetOpt || !g_fg.dlssgOk) return;
    int m = on ? 1 : 0, io = interpOnly ? 1 : 0, nf = interpOnly ? 1 : FgFramesWant();
    // R6: 자동 배수 — 목표는 화면 프레임 제한(리플렉스 상한)과 같게, 제한이 없으면 0 (= 모니터 주사율). 리플렉스 상한과 함께 쓰라는 게 엔비디아 안내
    int dyn = (on && !interpOnly && g_fgWant.load() >= 6 && g_fg.dynOk.load() == 1) ? 1 : 0;
    int lw = g_reflexLimitWant.load();
    float tgt = dyn ? (lw > 0 ? (float)(1e6 / lw) : 0.f) : -1.f;
    if (m == g_fg.modeSet && io == g_fg.interpSet && (!on || (nf == g_fg.framesSet && dyn == g_fg.dynSet && (!dyn || fabsf(tgt - g_fg.dynTargetSet) < 0.5f)))) return;
    sl::DLSSGOptions o{};
    o.mode = on ? (dyn ? sl::DLSSGMode::eDynamic : sl::DLSSGMode::eOn) : sl::DLSSGMode::eOff;
    o.numFramesToGenerate = (uint32_t)nf;     // 자동 배수면 스트림라인이 무시함
    o.flags = sl::DLSSGFlags::eRetainResourcesWhenOff;
    if (interpOnly) o.flags = o.flags | sl::DLSSGFlags::eShowOnlyInterpolatedFrame;
    if (dyn) o.dynamicTargetFrameRate = tgt;
    sl::Result r = g_sl.gSetOpt(sl::ViewportHandle(0u), o);
    static std::atomic<int> n{0};
    std::string how = !on ? "" : dyn ? (tgt > 0 ? Fmt(" 자동 배수(목표 %.0f fps)", tgt) : std::string(" 자동 배수(목표 모니터 주사율)")) : Fmt(" %d배", nf + 1);
    if (n++ < 40) LOG("프레임 생성 %s%s%s → %d", on ? "켬" : "끔", how.c_str(), interpOnly ? " (만든 프레임만 보이기)" : "", (int)r);
    g_fg.modeSet = m;
    g_fg.interpSet = io;
    g_fg.framesSet = nf;
    g_fg.dynSet = dyn;
    g_fg.dynTargetSet = tgt;
}

// ---------------------------------------------------------------- 게임 DX11 문맥 감시 (바뀌지 않는 자리 6개)
typedef void(STDMETHODCALLTYPE *PFN_VSSetCB)(ID3D11DeviceContext *, UINT, UINT, ID3D11Buffer *const *);
typedef void(STDMETHODCALLTYPE *PFN_PSSetSRV)(ID3D11DeviceContext *, UINT, UINT, ID3D11ShaderResourceView *const *);
typedef HRESULT(STDMETHODCALLTYPE *PFN_Map)(ID3D11DeviceContext *, ID3D11Resource *, UINT, D3D11_MAP, UINT, D3D11_MAPPED_SUBRESOURCE *);
typedef void(STDMETHODCALLTYPE *PFN_Unmap)(ID3D11DeviceContext *, ID3D11Resource *, UINT);
typedef void(STDMETHODCALLTYPE *PFN_OMSetRT)(ID3D11DeviceContext *, UINT, ID3D11RenderTargetView *const *, ID3D11DepthStencilView *);
typedef void(STDMETHODCALLTYPE *PFN_OMSetRTUAV)(ID3D11DeviceContext *, UINT, ID3D11RenderTargetView *const *, ID3D11DepthStencilView *, UINT,
                                                UINT, ID3D11UnorderedAccessView *const *, const UINT *);
typedef void(STDMETHODCALLTYPE *PFN_PSSetSmp)(ID3D11DeviceContext *, UINT, UINT, ID3D11SamplerState *const *);
typedef void(STDMETHODCALLTYPE *PFN_PSSetShader)(ID3D11DeviceContext *, ID3D11PixelShader *, ID3D11ClassInstance *const *, UINT);
static PFN_PSSetShader o_PSSetShader;
static PFN_PSSetSmp o_PSSetSamplers;
static PFN_VSSetCB o_VSSetCB;
static PFN_PSSetSRV o_PSSetSRV;
static PFN_Map o_Map;
static void (*g_saMapFn)(ID3D11DeviceContext *, ID3D11Resource *, int, int64_t, int64_t, const uintptr_t *) = nullptr;
static void (*g_ovMapFn)(ID3D11Resource *, int) = nullptr;   // S14-R38 E11: 지도 겹침 그림자 — 다른 길로 열림 보기
static void (*g_ovUnmapFn)(ID3D11Resource *) = nullptr;     // S14-R38 E11: 우리 임시 버퍼를 닫을 때 그림자 옮겨 쓰기   // S14-R35: Map 을 누가·어느 스레드에서 (시험 때만)
static PFN_Unmap o_Unmap;
static PFN_OMSetRT o_OMSetRT;
static PFN_OMSetRTUAV o_OMSetRTUAV;
static void **g_ctxVt;
static Proxy *volatile g_pxFg;  // 감시에서 가짜 화면을 알아보려고

static bool IsSceneDepthDesc(const D3D11_TEXTURE2D_DESC &d, UINT w, UINT h) {
    if (d.SampleDesc.Count != 1 || !w || !h) return false;
    // 화면판과 같은 크기가 기본. 게임이 내부 해상도를 따로 쓸 때를 위해 절반 이상·같은 가로세로 비율도 받음
    if (d.Width * 2 < w || d.Height * 2 < h || d.Width > w * 2 || d.Height > h * 2) return false;
    double ar = (double)d.Width / d.Height, br = (double)w / h;
    if (fabs(ar - br) > br * 0.02) return false;
    switch (d.Format) {
    case DXGI_FORMAT_R32G8X24_TYPELESS: case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:
    case DXGI_FORMAT_R24G8_TYPELESS: case DXGI_FORMAT_D24_UNORM_S8_UINT:
    case DXGI_FORMAT_R32_TYPELESS: case DXGI_FORMAT_D32_FLOAT: return true;
    default: return false;
    }
}
// 글자 없는 화면 잡기 (2단계 그리기 지도 기준)
//  이 게임은 패스마다 '화면판 + UI 깊이'를 기본으로 다시 묶어서(그리기 없이), 화면판이 묶였다는 것만으로는 합치기를 알 수 없음.
//  합치기 = 장면 뒤 화면판이 묶인 상태에서 PS 입력 0번에 화면 크기 부동소수 그림(3D 결과, R11G11B10F)이 묶이는 순간 → 바로 다음 그리기가 합치기.
//  그다음 '다른' 묶기가 오거나 PS 입력 0번이 다른 그림으로 바뀌면(글자·창 그리기 시작) 그때 가짜 화면을 복사.
static void SrAfterOM(ID3D11DeviceContext *c);
static void DoHudCopy(bool atPresent, bool fromOM = false) {
    Proxy *p = g_pxFg;
    if (!p || !p->fake || !g_fg.hud11) return;
    g_L.imm->CopyResource(g_fg.hud11, p->fake);
    (void)fromOM;
    if (!atPresent) { g_fg.hudDone = true; SrAfterOM(g_L.imm); }   // 합치기 뒤: 밉 샘플러 되돌림
    if (g_fg.compLogFrames < 4) {
        g_fg.compLogFrames++;
        LOG("글자 없는 화면 복사: %s", atPresent ? "넘기기 때(늦게 — 글자가 섞였을 수 있음)" : "합치기 그리기 직후");
    }
    g_fg.hudDone = true;
    g_fg.inComposite = false;
    if (atPresent) { g_fg.hudAtPresent++; g_fg.hudLate = true; } else g_fg.hudNormal++;
}
// 합치기 입력 = 바로 앞 패스가 그린 그림(그림판 0)을 화면판에 옮기는 것. 다음 패스 입력을 미리 묶는 경우와 구별하려고 '바로 앞에 그린 그림'인지 봄.
static bool IsSceneColorSrv(ID3D11ShaderResourceView *v, Proxy *p) {
    static ID3D11ShaderResourceView *lastV = nullptr;
    static ID3D11Resource *lastRt = nullptr;
    static bool lastR = false;
    if (v == lastV && g_fg.lastRtRes == lastRt) return lastR;
    lastV = v; lastRt = g_fg.lastRtRes; lastR = false;
    ID3D11Resource *r = nullptr;
    v->GetResource(&r);
    if (!r) return false;
    if (r != g_fg.lastRtRes) { r->Release(); return false; }
    ID3D11Texture2D *t = nullptr;
    if (SUCCEEDED(r->QueryInterface(__uuidof(ID3D11Texture2D), (void **)&t)) && t) {
        D3D11_TEXTURE2D_DESC d; t->GetDesc(&d);
        bool fl = d.Format == DXGI_FORMAT_R11G11B10_FLOAT || d.Format == DXGI_FORMAT_R16G16B16A16_FLOAT || d.Format == DXGI_FORMAT_R16G16B16A16_TYPELESS ||
                  d.Format == DXGI_FORMAT_R10G10B10A2_UNORM || d.Format == DXGI_FORMAT_R10G10B10A2_TYPELESS;
        UINT w = p->desc.BufferDesc.Width, h = p->desc.BufferDesc.Height;
        lastR = fl && d.Width * 2 >= w && d.Height * 2 >= h && d.Width <= w * 2 && d.Height <= h * 2;
        if (g_fg.compositeSrcLogged < 4 && lastR) {
            g_fg.compositeSrcLogged++;
            LOG("합치기 입력(3D 결과) 찾음: %ux%u 형식%d", d.Width, d.Height, (int)d.Format);
        }
        t->Release();
    }
    r->Release();
    return lastR;
}
static void ArmComposite(ID3D11ShaderResourceView *src) {
    g_fg.inComposite = true;
    g_fg.compSrv = src;
    HdrNoteTonemapOut(g_fg.lastRtRes);   // 9단계: 합치기 입력 = 톤맵 결과 → 다음 프레임 톤맵 패스에서 HDR 원본을 찾음
    if (g_fg.camGood > 0) {
        if (g_fg.camSceneOk) { memcpy(g_fg.camFrame, g_fg.camScene, sizeof(g_fg.camFrame)); g_fg.camFrameOk = true; }
        else if (g_fg.camLastOk) { memcpy(g_fg.camFrame, g_fg.camLast, sizeof(g_fg.camFrame)); g_fg.camFrameOk = true; }
    }
    if (g_fg.camFrameLogged < 6) {
        g_fg.camFrameLogged++;
        LOG("합치기 시작: 카메라 버퍼 이번 프레임 갱신 %u번(장면 중 %u번), 장면 중 값 사용=%d", g_fg.camUnmapsFrame, g_fg.camSceneFrame, g_fg.camSceneOk);
    }
}
static void OnOMSet(UINT n, ID3D11RenderTargetView *const *rtv, ID3D11DepthStencilView *dsv) {
    g_fg.omCalls++;
    ID3D11RenderTargetView *r0 = (n >= 1 && n <= 8 && rtv) ? rtv[0] : nullptr;
    if (g_fg.inComposite && !g_fg.hudDone && (r0 != g_fg.compRtv0 || dsv != g_fg.compDsv || n != g_fg.compN)) DoHudCopy(false, true);
    if (!g_fg.renderStarted) {
        g_fg.renderStarted = true;
        Pcl(sl::PCLMarker::eSimulationEnd);
        Pcl(sl::PCLMarker::eRenderSubmitStart);
    }
    Proxy *p = g_pxFg;
    // 깊이: 장면 깊이인지
    if (dsv != g_fg.lastDsv) {
        g_fg.lastDsv = dsv;
        g_fg.lastDsvScene = false;
        if (dsv) {
            ID3D11Resource *r = nullptr;
            dsv->GetResource(&r);
            if (r) {
                if (g_fg.sceneDepth) g_fg.lastDsvScene = r == g_fg.sceneDepth;
                else if (p && n >= 3) {
                    ID3D11Texture2D *t = nullptr;
                    if (SUCCEEDED(r->QueryInterface(__uuidof(ID3D11Texture2D), (void **)&t)) && t) {
                        D3D11_TEXTURE2D_DESC d; t->GetDesc(&d);
                        if (IsSceneDepthDesc(d, p->desc.BufferDesc.Width, p->desc.BufferDesc.Height)) {
                            g_fg.sceneDepth = r; r->AddRef();
                            g_fg.sceneDepthFmt = d.Format; g_fg.dw = d.Width; g_fg.dh = d.Height;
                            g_fg.lastDsvScene = true;
                            LOG("장면 깊이 버퍼 찾음: %ux%u 형식%d 묶음 그림판 %u장 (화면판 %ux%u)", d.Width, d.Height, (int)d.Format, n,
                                p->desc.BufferDesc.Width, p->desc.BufferDesc.Height);
                        }
                        t->Release();
                    }
                }
                r->Release();
            }
        }
    }
    g_fg.curDsvScene = g_fg.lastDsvScene;
    if (g_fg.curDsvScene) g_fg.sceneSeen = true;
    // 그림판 0: 가짜 화면(화면판)인지
    if (r0 != g_fg.lastRtv0) {
        g_fg.lastRtv0 = r0;
        g_fg.lastRtv0Fake = false;
        g_fg.curRt0Res = nullptr;
        if (r0 && p) {
            ID3D11Resource *r = nullptr;
            r0->GetResource(&r);
            if (r) {
                g_fg.lastRtv0Fake = r == (ID3D11Resource *)p->fake;
                if (!g_fg.lastRtv0Fake) g_fg.lastRtRes = r;
                g_fg.curRt0Res = r;
                r->Release();
            }
        }
    }
    g_fg.compRtv0 = r0; g_fg.compDsv = dsv; g_fg.compN = n;  // 지금 묶기 (합치기 시작하면 이걸 기준으로 '다른 묶기'를 봄)
    HdrOnOMSet(g_fg.curRt0Res, g_fg.lastRtv0Fake);           // 9단계: 톤맵 패스면 HDR 원본 복사(켰을 때) 또는 찾기
}

// ---- 문맥 함수표 걸기 · 다시 걸기
// d3d11 은 문맥 함수표 칸을 스스로 다른 구현으로 바꿔 씀(4단계 S4-R1 에서 OMSetRT·Unmap 칸이 바뀌어 감시가 끊김).
// 그래서 넘기기마다 + 우리 함수 안에서 칸을 확인해, d3d11 이 새로 쓴 값이면 그걸 원래 함수로 삼아 다시 걸음.
// 다른 모드(d3d11 밖의 모듈)가 위에 건 경우는 그대로 둠(그쪽이 우리를 부름).
extern "C" {
extern const int C_VSSetConstantBuffers, C_PSSetShaderResources, C_Map, C_Unmap, C_OMSetRenderTargets, C_OMSetRenderTargetsAndUAV;
extern const int C_RSSetViewports, C_RSSetScissorRects, C_RSGetViewports, C_RSGetScissorRects, C_Draw, C_ClearRenderTargetView,
    C_ClearDepthStencilView, C_PSSetSamplers, C_PSGetSamplers, C_PSSetShader, C_UpdateSubresource;
}
static HMODULE g_d3d11Mod;
static uintptr_t g_d3d11Lo = 0, g_d3d11Hi = 0;
static uint32_t g_ctxRepatch = 0, g_ctxRepatchLogged = 0, g_ctxForeignLogged = 0, g_ctxRepatchFrames = 0;
static bool g_ctxVtRW = false;
static bool PatchSlot(void **vt, int slot, void *fn, void **orig) {
    void *cur = vt[slot];
    if (cur == fn) return true;
    *orig = cur;
    if (vt == g_ctxVt && g_ctxVtRW) { InterlockedExchangePointer(&vt[slot], fn); return true; }
    MEMORY_BASIC_INFORMATION mbi = {};
    VirtualQuery(&vt[slot], &mbi, sizeof(mbi));
    if (mbi.Protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE)) {
        if (vt == g_ctxVt) g_ctxVtRW = true;
        InterlockedExchangePointer(&vt[slot], fn);
        return true;
    }
    DWORD old;
    if (!VirtualProtect(&vt[slot], sizeof(void *), PAGE_READWRITE, &old)) return false;
    InterlockedExchangePointer(&vt[slot], fn);
    VirtualProtect(&vt[slot], sizeof(void *), old, &old);
    return true;
}
static void STDMETHODCALLTYPE Hk_OMSetRT(ID3D11DeviceContext *, UINT, ID3D11RenderTargetView *const *, ID3D11DepthStencilView *);
static void STDMETHODCALLTYPE Hk_OMSetRTUAV(ID3D11DeviceContext *, UINT, ID3D11RenderTargetView *const *, ID3D11DepthStencilView *, UINT, UINT,
                                            ID3D11UnorderedAccessView *const *, const UINT *);
static void STDMETHODCALLTYPE Hk_VSSetCB(ID3D11DeviceContext *, UINT, UINT, ID3D11Buffer *const *);
static void STDMETHODCALLTYPE Hk_PSSetSRV(ID3D11DeviceContext *, UINT, UINT, ID3D11ShaderResourceView *const *);
static HRESULT STDMETHODCALLTYPE Hk_Map(ID3D11DeviceContext *, ID3D11Resource *, UINT, D3D11_MAP, UINT, D3D11_MAPPED_SUBRESOURCE *);
static void STDMETHODCALLTYPE Hk_Unmap(ID3D11DeviceContext *, ID3D11Resource *, UINT);
static void STDMETHODCALLTYPE Hk_PSSetSamplers(ID3D11DeviceContext *, UINT, UINT, ID3D11SamplerState *const *);
// 9단계: 톤맵 패스의 픽셀 셰이더 (게임이 그린 뒤 바로 떼어 버려서 묶는 순간에 봐야 함 — S9-R2 시험). S9-R4 진짜 HDR 은 여기서 바꿔 끼움
static void STDMETHODCALLTYPE Hk_PSSetShader(ID3D11DeviceContext *c, ID3D11PixelShader *ps, ID3D11ClassInstance *const *ci, UINT n) {
    if (c == g_L.imm) { g_lastPsSet = ps; if (g_tmInPass && ps) g_tmPassPs = ps; }
    o_PSSetShader(c, ps, ci, n);
}
typedef void(STDMETHODCALLTYPE *PFN_UpdSub)(ID3D11DeviceContext *, ID3D11Resource *, UINT, const D3D11_BOX *, const void *, UINT, UINT);
static PFN_UpdSub o_UpdSub;
static void STDMETHODCALLTYPE Hk_UpdSub(ID3D11DeviceContext *, ID3D11Resource *, UINT, const D3D11_BOX *, const void *, UINT, UINT);
#ifdef SAN14_MEASURE
static std::atomic<bool> g_saOn{false};
#else
static constexpr ConstOff g_saOn{};              // 정식판: 끊김 원인 재기 없음
#endif
static inline void SaAdd(int k, int64_t t0, uint64_t bytes);
struct CtxHook { const int *slot; void *fn; void **orig; const char *name; };
static CtxHook g_ctxHooks[] = {
    {&C_VSSetConstantBuffers, (void *)Hk_VSSetCB, (void **)&o_VSSetCB, "VSSetCB"},
    {&C_PSSetShaderResources, (void *)Hk_PSSetSRV, (void **)&o_PSSetSRV, "PSSetSRV"},
    {&C_Map, (void *)Hk_Map, (void **)&o_Map, "Map"},
    {&C_Unmap, (void *)Hk_Unmap, (void **)&o_Unmap, "Unmap"},
    {&C_OMSetRenderTargets, (void *)Hk_OMSetRT, (void **)&o_OMSetRT, "OMSetRT"},
    {&C_OMSetRenderTargetsAndUAV, (void *)Hk_OMSetRTUAV, (void **)&o_OMSetRTUAV, "OMSetRTUAV"},
    // 8단계 (3D 패스 밉 샘플러)
    {&C_PSSetSamplers, (void *)Hk_PSSetSamplers, (void **)&o_PSSetSamplers, "PSSetSamplers"},
    // 9단계 (톤맵 셰이더)
    {&C_PSSetShader, (void *)Hk_PSSetShader, (void **)&o_PSSetShader, "PSSetShader"},
    // (S11-R1 에 UpdateSubresource 를 넣었다가 d3d11 이 그 칸을 계속 바꿔 써서 매 프레임 다시 걸게 됨(6만 4천 번) → 뺌)
};
static inline bool CtxHooksIntact() {
    void **vt = *(void ***)g_L.imm;
    if (vt != g_ctxVt) return false;
    for (auto &h : g_ctxHooks) if (vt[*h.slot] != h.fn) return false;
    return true;
}
static bool RepatchCtx(const char *where) {
    if (!g_ctxVt || !g_L.imm) return false;
    void **vt = *(void ***)g_L.imm;
    bool any = false;
    if (vt != g_ctxVt) {
        LOG("게임 문맥 함수표 자체가 바뀜: %s → %s (%s)", ModOf(g_ctxVt).c_str(), ModOf(vt).c_str(), where);
        g_ctxVt = vt; g_ctxVtRW = false;
    }
    for (auto &h : g_ctxHooks) {
        void *cur = vt[*h.slot];
        if (cur == h.fn) continue;
        if (!((uintptr_t)cur >= g_d3d11Lo && (uintptr_t)cur < g_d3d11Hi)) {
            if (g_ctxForeignLogged < 6) { g_ctxForeignLogged++; LOG("문맥 %s 칸에 다른 모듈이 걸었음 (%s) — 그대로 둠", h.name, ModOf(cur).c_str()); }
            continue;
        }
        PatchSlot(vt, *h.slot, h.fn, h.orig);
        g_ctxRepatch++;
        any = true;
        if (g_ctxRepatchLogged < 24) { g_ctxRepatchLogged++; LOG("문맥 %s 칸을 d3d11 이 바꿔 씀 → 다시 걸음 (새 원래 함수 %s, %s)", h.name, ModOf(cur).c_str(), where); }
    }
    return any;
}
static inline void CtxCheck(const char *where) { if (!CtxHooksIntact()) RepatchCtx(where); }

static void STDMETHODCALLTYPE Hk_OMSetRT(ID3D11DeviceContext *c, UINT n, ID3D11RenderTargetView *const *rtv, ID3D11DepthStencilView *dsv) {
    if (c != g_L.imm) { o_OMSetRT(c, n, rtv, dsv); return; }
    OnOMSet(n, rtv, dsv);
    o_OMSetRT(c, n, rtv, dsv);
    SrAfterOM(c);
    CtxCheck("OMSetRT 뒤");
}
static void STDMETHODCALLTYPE Hk_OMSetRTUAV(ID3D11DeviceContext *c, UINT n, ID3D11RenderTargetView *const *rtv, ID3D11DepthStencilView *dsv,
                                            UINT us, UINT un, ID3D11UnorderedAccessView *const *uav, const UINT *cnt) {
    if (c != g_L.imm) { o_OMSetRTUAV(c, n, rtv, dsv, us, un, uav, cnt); return; }
    if (n != D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL) OnOMSet(n, rtv, dsv);
    o_OMSetRTUAV(c, n, rtv, dsv, us, un, uav, cnt);
    if (n != D3D11_KEEP_RENDER_TARGETS_AND_DEPTH_STENCIL) SrAfterOM(c);
    CtxCheck("OMSetRTUAV 뒤");
}
static void STDMETHODCALLTYPE Hk_VSSetCB(ID3D11DeviceContext *c, UINT start, UINT num, ID3D11Buffer *const *b) {
    if (c == g_L.imm && !g_fg.camCB && g_fg.camTries < 16 && start == 0 && num >= 1 && b && b[0] &&
        (g_fg.curDsvScene || (g_fg.sceneSeen && g_fg.framesNoCam > 60))) {
        bool rej = false;
        for (void *r : g_fg.camRejected) if (r == (void *)b[0]) rej = true;
        D3D11_BUFFER_DESC d;
        b[0]->GetDesc(&d);
        if (!rej && d.ByteWidth == 80 && (d.BindFlags & D3D11_BIND_CONSTANT_BUFFER)) {
            g_fg.camCB = b[0]; b[0]->AddRef();
            g_fg.camGood = g_fg.camBad = 0;
            g_fg.camCandFrames = 0;
            g_fg.camTries++;
            LOG("카메라 상수 버퍼 후보 %d 찾음 (80바이트, 사용법 %d, CPU 0x%x)", g_fg.camTries, (int)d.Usage, d.CPUAccessFlags);
        }
    }
    o_VSSetCB(c, start, num, b);
}
static void STDMETHODCALLTYPE Hk_PSSetSRV(ID3D11DeviceContext *c, UINT start, UINT num, ID3D11ShaderResourceView *const *v) {
    if (g_hdrTmArm && c == g_L.imm) HdrOnPSSetSRV(start, num, v);
    if (c == g_L.imm && start == 0 && num >= 1 && g_fg.lastRtv0Fake && g_fg.sceneSeen && !g_fg.hudDone) {
        ID3D11ShaderResourceView *s = v ? v[0] : nullptr;
        Proxy *p = g_pxFg;
        if (g_fg.inComposite) {
            if (s != g_fg.compSrv) DoHudCopy(false, false);  // 합치기 그리기가 끝나고 다른 그림(글자·창)을 묶음
        } else if (s && p && IsSceneColorSrv(s, p)) {
            ArmComposite(s);
        }
    }
    o_PSSetSRV(c, start, num, v);
}
static void SrCbMap(ID3D11Resource *r, D3D11_MAP t, D3D11_MAPPED_SUBRESOURCE *m);
static int SrCbFind(ID3D11Resource *r);
static void SrCbFinish(int i, bool isCam);
static void SrCamUpdated(const float *v);
static HRESULT STDMETHODCALLTYPE Hk_Map(ID3D11DeviceContext *c, ID3D11Resource *r, UINT sub, D3D11_MAP t, UINT fl, D3D11_MAPPED_SUBRESOURCE *m) {
    int64_t mt0 = g_saOn.load(std::memory_order_relaxed) ? Qpc() : 0;
    if (g_ovMapFn && r && (t == D3D11_MAP_READ || t == D3D11_MAP_WRITE || t == D3D11_MAP_READ_WRITE)) g_ovMapFn(r, (int)t);
    HRESULT hr = o_Map(c, r, sub, t, fl, m);
    if (mt0) SaAdd(SA_MAP, mt0, 0);
    if (mt0 && g_saMapFn) g_saMapFn(c, r, (int)t, mt0, Qpc(), (const uintptr_t *)__builtin_frame_address(0));
    if (g_pfMode.load(std::memory_order_relaxed) && SUCCEEDED(hr)) PfMapCount(r, t);
    if (c == g_L.imm && SUCCEEDED(hr) && r && sub == 0) SrCbMap(r, t, m);   // 8단계: 흔들기 중이면 우리 메모리를 줌
    if (r && r == (ID3D11Resource *)g_fg.camCB && c == g_L.imm && SUCCEEDED(hr) && m && t != D3D11_MAP_READ) g_fg.camMapPtr = m->pData;
    return hr;
}
static void STDMETHODCALLTYPE Hk_Unmap(ID3D11DeviceContext *c, ID3D11Resource *r, UINT sub) {
    int shadow = (c == g_L.imm && r) ? SrCbFind(r) : -1;
    bool isCam = r && r == (ID3D11Resource *)g_fg.camCB && c == g_L.imm;
    if (r && r == (ID3D11Resource *)g_fg.camCB && c == g_L.imm && g_fg.camMapPtr) {
        float v[20];
        memcpy(v, g_fg.camMapPtr, 80);
        g_fg.camMapPtr = nullptr;
        double nc = sqrt((double)v[3] * v[3] + (double)v[7] * v[7] + (double)v[11] * v[11]);
        double nr = sqrt((double)v[12] * v[12] + (double)v[13] * v[13] + (double)v[14] * v[14]);
        bool ok = fabs(nc - 1.0) < 0.02 || fabs(nr - 1.0) < 0.02;
        if (ok) {
            memcpy(g_fg.camLast, v, 80);
            g_fg.camLastOk = true;
            g_fg.camUnmaps++;
            g_fg.camUnmapsFrame++;
            if (g_fg.curDsvScene) { memcpy(g_fg.camScene, v, 80); g_fg.camSceneOk = true; g_fg.camSceneFrame++; }
            SrCamUpdated(v);
            if (g_fg.camGood++ == 0) LOG("카메라 값 확인됨 (보기 방향 길이 열 %.4f / 행 %.4f)", nc, nr);
        } else if (g_fg.camGood == 0 && ++g_fg.camBad >= 20) {
            LOG("카메라 후보 %d 은 카메라 값이 아님 (보기 방향 길이 열 %.3f / 행 %.3f) → 다른 후보 찾기", g_fg.camTries, nc, nr);
            g_fg.camRejected[(g_fg.camTries - 1) & 15] = (void *)g_fg.camCB;
            ID3D11Buffer *old = g_fg.camCB;
            g_fg.camCB = nullptr;
            old->Release();
        }
    }
    if (shadow >= 0) SrCbFinish(shadow, isCam);
    if (g_ovUnmapFn && r) g_ovUnmapFn(r);   // E11: 그림자 → 우리 임시 버퍼 (닫기 직전)
    o_Unmap(c, r, sub);
}
static void InstallCtxHooks() {
    if (!g_L.imm || g_ctxVt) return;
    g_d3d11Mod = GetModuleHandleW((std::wstring(g_sysDir) + L"\\d3d11.dll").c_str());
    if (g_d3d11Mod) {
        auto nt = (IMAGE_NT_HEADERS64 *)((uintptr_t)g_d3d11Mod + ((IMAGE_DOS_HEADER *)g_d3d11Mod)->e_lfanew);
        g_d3d11Lo = (uintptr_t)g_d3d11Mod;
        g_d3d11Hi = g_d3d11Lo + nt->OptionalHeader.SizeOfImage;
    }
    void **vt = *(void ***)g_L.imm;
    g_ctxVt = vt;
    std::string s;
    for (auto &h : g_ctxHooks) {
        bool ok = PatchSlot(vt, *h.slot, h.fn, h.orig);
        s += Fmt(" %s=%d(%s)", h.name, ok, ModOf(*h.orig).c_str());
    }
    LOG("게임 문맥 감시 자리 걸기: 함수표 %s,%s", ModOf(vt).c_str(), s.c_str());
    if (g_pfMode.load()) PfCtxHooks();   // 14단계 측정: 그리기 호출 세기 (R12 까진 첫 넘기기 때 걸어서 0 으로 나옴)
}
static void CheckCtxHooks() {}

// ---------------------------------------------------------------- 공유 텍스처·DX12 계산 준비
static bool MakeShared2(DXGI_FORMAT fmt, UINT w, UINT h, UINT bind, ID3D11Texture2D **t11, ID3D12Resource **t12, std::string &why) {
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = w; td.Height = h; td.MipLevels = 1; td.ArraySize = 1; td.Format = fmt; td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = bind;
    td.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
    HRESULT hr = g_L.createTex2D(g_L.dev, &td, nullptr, t11);
    if (FAILED(hr)) { why = Fmt("형식%d 묶기0x%x 만들기 실패 %s", (int)fmt, bind, HrStr(hr).c_str()); *t11 = nullptr; return false; }
    IDXGIResource1 *r1 = nullptr;
    HANDLE hd = nullptr;
    hr = (*t11)->QueryInterface(__uuidof(IDXGIResource1), (void **)&r1);
    if (SUCCEEDED(hr)) hr = r1->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, nullptr, &hd);
    SafeRel(r1);
    if (SUCCEEDED(hr)) hr = g_L.d12->OpenSharedHandle(hd, __uuidof(ID3D12Resource), (void **)t12);
    if (hd) CloseHandle(hd);
    if (FAILED(hr)) { why = Fmt("형식%d 공유 실패 %s", (int)fmt, HrStr(hr).c_str()); SafeRel(*t11); *t12 = nullptr; return false; }
    return true;
}
static ID3D12Resource *MkTex12(UINT w, UINT h, DXGI_FORMAT f) {
    D3D12_HEAP_PROPERTIES hp = {};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC rd = {};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    rd.Width = w; rd.Height = h; rd.DepthOrArraySize = 1; rd.MipLevels = 1; rd.Format = f;
    rd.SampleDesc.Count = 1;
    rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    ID3D12Resource *r = nullptr;
    if (FAILED(g_L.d12->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr,
                                                __uuidof(ID3D12Resource), (void **)&r)))
        return nullptr;
    return r;
}
static const char kMvecHlsl[] =
    "cbuffer C : register(b0) { row_major float4x4 M; float2 invSize; float2 size; float2 jit; float2 pad; };\n"
    "Texture2D<float> D : register(t0);\n"
    "RWTexture2D<float2> MV : register(u0);\n"
    "RWTexture2D<float> DO : register(u1);\n"
    "[numthreads(8, 8, 1)]\n"
    "void main(uint3 id : SV_DispatchThreadID) {\n"
    "  if (id.x >= (uint)size.x || id.y >= (uint)size.y) return;\n"
    "  float d = D.Load(int3(id.xy, 0));\n"
    "  float2 uv = (float2(id.xy) + 0.5 - jit) * invSize;\n"
    "  float4 c = float4(uv.x * 2 - 1, 1 - uv.y * 2, d, 1);\n"
    "  float4 p = mul(c, M);\n"
    "  float2 mv = 0;\n"
    "  if (abs(p.w) > 1e-8) { float2 puv = float2(p.x / p.w * 0.5 + 0.5, 0.5 - p.y / p.w * 0.5); mv = (puv - uv) * size; }\n"
    "  MV[id.xy] = mv;\n"
    "  DO[id.xy] = d;\n"
    "}\n";
static bool BuildMvecPipeline(std::string &why) {
    if (g_fg.pso) return true;
    HMODULE m = LoadCompiler();   // v1.0.2: 윈도우 것이 없으면 게임 폴더 것
    if (!m) { why = "셰이더 컴파일러(d3dcompiler_47/46) 없음"; return false; }
    typedef HRESULT(WINAPI * PFN_Compile)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO *, ID3DInclude *, LPCSTR, LPCSTR, UINT, UINT, ID3DBlob **, ID3DBlob **);
    auto comp = (PFN_Compile)GetProcAddress(m, "D3DCompile");
    if (!comp) { why = "D3DCompile 없음"; return false; }
    ID3DBlob *code = nullptr, *err = nullptr;
    HRESULT hr = comp(kMvecHlsl, sizeof(kMvecHlsl) - 1, "san14_mvec", nullptr, nullptr, "main", "cs_5_1", 1u << 15 /*OPTIMIZATION_LEVEL3*/, 0, &code, &err);
    if (FAILED(hr)) { why = "셰이더 컴파일 실패: " + std::string(err ? (const char *)err->GetBufferPointer() : ""); SafeRel(err); return false; }
    SafeRel(err);
    auto ser = (PFN_D3D12_SERIALIZE_ROOT_SIGNATURE)GetProcAddress(GetModuleHandleW((std::wstring(g_sysDir) + L"\\d3d12.dll").c_str()), "D3D12SerializeRootSignature");
    if (!ser) { SafeRel(code); why = "D3D12SerializeRootSignature 없음"; return false; }
    D3D12_DESCRIPTOR_RANGE ranges[2] = {};
    ranges[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; ranges[0].NumDescriptors = 1; ranges[0].BaseShaderRegister = 0;
    ranges[0].OffsetInDescriptorsFromTableStart = 0;
    ranges[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV; ranges[1].NumDescriptors = 2; ranges[1].BaseShaderRegister = 0;
    ranges[1].OffsetInDescriptorsFromTableStart = 1;
    D3D12_ROOT_PARAMETER params[2] = {};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[0].Constants.ShaderRegister = 0; params[0].Constants.Num32BitValues = 24;
    params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[1].DescriptorTable.NumDescriptorRanges = 2; params[1].DescriptorTable.pDescriptorRanges = ranges;
    params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    D3D12_ROOT_SIGNATURE_DESC rsd = {};
    rsd.NumParameters = 2; rsd.pParameters = params;
    ID3DBlob *rsb = nullptr;
    hr = ser(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &rsb, &err);
    if (FAILED(hr)) { SafeRel(code); SafeRel(err); why = "루트 서명 직렬화 실패"; return false; }
    SafeRel(err);
    hr = g_L.d12->CreateRootSignature(0, rsb->GetBufferPointer(), rsb->GetBufferSize(), __uuidof(ID3D12RootSignature), (void **)&g_fg.rs);
    SafeRel(rsb);
    if (FAILED(hr)) { SafeRel(code); why = "루트 서명 만들기 실패 " + HrStr(hr); return false; }
    D3D12_COMPUTE_PIPELINE_STATE_DESC pd = {};
    pd.pRootSignature = g_fg.rs;
    pd.CS.pShaderBytecode = code->GetBufferPointer();
    pd.CS.BytecodeLength = code->GetBufferSize();
    hr = g_L.d12->CreateComputePipelineState(&pd, __uuidof(ID3D12PipelineState), (void **)&g_fg.pso);
    SafeRel(code);
    if (FAILED(hr)) { why = "계산 파이프라인 만들기 실패 " + HrStr(hr); return false; }
    return true;
}
static DXGI_FORMAT DepthFamily(DXGI_FORMAT f, DXGI_FORMAT *srv) {
    switch (f) {
    case DXGI_FORMAT_R32G8X24_TYPELESS: case DXGI_FORMAT_D32_FLOAT_S8X24_UINT: *srv = DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS; return DXGI_FORMAT_R32G8X24_TYPELESS;
    case DXGI_FORMAT_R24G8_TYPELESS: case DXGI_FORMAT_D24_UNORM_S8_UINT: *srv = DXGI_FORMAT_R24_UNORM_X8_TYPELESS; return DXGI_FORMAT_R24G8_TYPELESS;
    case DXGI_FORMAT_R32_TYPELESS: case DXGI_FORMAT_D32_FLOAT: *srv = DXGI_FORMAT_R32_FLOAT; return DXGI_FORMAT_R32_TYPELESS;
    default: *srv = DXGI_FORMAT_UNKNOWN; return DXGI_FORMAT_UNKNOWN;
    }
}
static bool FgEnsureInputs(Proxy *p) {
    if (g_fg.inputsOk) return true;
    if (g_fg.inputsTried || !g_fg.sceneDepth || !p->fake) return false;
    g_fg.inputsTried = true;
    std::string why;
    UINT w = g_fg.dw, h = g_fg.dh;
    DXGI_FORMAT srv;
    DXGI_FORMAT fam = DepthFamily(g_fg.sceneDepthFmt, &srv);
    if (fam == DXGI_FORMAT_UNKNOWN) { g_fg.inputsWhy = "깊이 형식 모름"; LOG("프레임 생성 입력 준비 실패: %s", g_fg.inputsWhy.c_str()); return false; }
    // 깊이: 깊이 형식은 공유가 안 될 수 있어서, DX11 계산 셰이더로 R32_FLOAT 공유 텍스처에 옮겨 씀
    if (!MakeShared2(DXGI_FORMAT_R32_FLOAT, w, h, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS, &g_fg.depth11, &g_fg.depth12, why)) {
        g_fg.inputsWhy = "깊이 공유 텍스처 실패: " + why;
        LOG("프레임 생성 입력 준비 실패: %s", g_fg.inputsWhy.c_str());
        return false;
    }
    {
        D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
        sd.Format = srv; sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D; sd.Texture2D.MipLevels = 1;
        HRESULT hr = g_L.dev->CreateShaderResourceView(g_fg.sceneDepth, &sd, &g_fg.depthSrv11);
        if (FAILED(hr)) { g_fg.inputsWhy = "장면 깊이 읽기 보기 실패 " + HrStr(hr); LOG("프레임 생성 입력 준비 실패: %s", g_fg.inputsWhy.c_str()); return false; }
        D3D11_UNORDERED_ACCESS_VIEW_DESC ud = {};
        ud.Format = DXGI_FORMAT_R32_FLOAT; ud.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
        hr = g_L.dev->CreateUnorderedAccessView(g_fg.depth11, &ud, &g_fg.depthUav11);
        if (FAILED(hr)) { g_fg.inputsWhy = "깊이 쓰기 보기 실패 " + HrStr(hr); LOG("프레임 생성 입력 준비 실패: %s", g_fg.inputsWhy.c_str()); return false; }
        if (!g_fg.depthCs11) {
            static const char cs[] = "Texture2D<float> D : register(t0);\nRWTexture2D<float> O : register(u0);\n"
                                     "[numthreads(8, 8, 1)] void main(uint3 id : SV_DispatchThreadID) { O[id.xy] = D.Load(int3(id.xy, 0)); }\n";
            HMODULE m = LoadCompiler();
            typedef HRESULT(WINAPI * PFN_Compile)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO *, ID3DInclude *, LPCSTR, LPCSTR, UINT, UINT, ID3DBlob **, ID3DBlob **);
            auto comp = m ? (PFN_Compile)GetProcAddress(m, "D3DCompile") : nullptr;
            ID3DBlob *code = nullptr, *err = nullptr;
            hr = comp ? comp(cs, sizeof(cs) - 1, "san14_depth", nullptr, nullptr, "main", "cs_5_0", 0, 0, &code, &err) : E_FAIL;
            SafeRel(err);
            if (SUCCEEDED(hr)) hr = g_L.dev->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &g_fg.depthCs11);
            SafeRel(code);
            if (FAILED(hr)) { g_fg.inputsWhy = "깊이 옮기기 셰이더 실패 " + HrStr(hr); LOG("프레임 생성 입력 준비 실패: %s", g_fg.inputsWhy.c_str()); return false; }
        }
    }
    g_fg.depthSrvFmt = DXGI_FORMAT_R32_FLOAT;
    (void)fam;
    DXGI_FORMAT hf = FlipFormat(p->desc.BufferDesc.Format);  // 화면판(UNORM)과 같은 해석이 되게
    if (!MakeShared2(hf, p->desc.BufferDesc.Width, p->desc.BufferDesc.Height, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET, &g_fg.hud11, &g_fg.hud12, why)) {
        g_fg.inputsWhy = "글자 없는 화면 공유 실패: " + why;
        LOG("프레임 생성 입력 준비 실패: %s", g_fg.inputsWhy.c_str());
        return false;
    }
    g_fg.mvec12 = MkTex12(w, h, DXGI_FORMAT_R16G16_FLOAT);
    g_fg.dout12 = MkTex12(w, h, DXGI_FORMAT_R32_FLOAT);
    if (!g_fg.mvec12 || !g_fg.dout12) { g_fg.inputsWhy = "움직임/깊이 텍스처 못 만듦"; LOG("프레임 생성 입력 준비 실패: %s", g_fg.inputsWhy.c_str()); return false; }
    if (!BuildMvecPipeline(why)) { g_fg.inputsWhy = why; LOG("프레임 생성 입력 준비 실패: %s", why.c_str()); return false; }
    D3D12_DESCRIPTOR_HEAP_DESC hd = {};
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV; hd.NumDescriptors = 3; hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    if (FAILED(g_L.d12->CreateDescriptorHeap(&hd, __uuidof(ID3D12DescriptorHeap), (void **)&g_fg.heap))) { g_fg.inputsWhy = "설명자 힙 실패"; return false; }
    UINT inc = g_L.d12->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_CPU_DESCRIPTOR_HANDLE hc = g_fg.heap->GetCPUDescriptorHandleForHeapStart();
    D3D12_SHADER_RESOURCE_VIEW_DESC sd = {};
    sd.Format = g_fg.depthSrvFmt; sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D; sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    sd.Texture2D.MipLevels = 1;
    g_L.d12->CreateShaderResourceView(g_fg.depth12, &sd, hc);
    D3D12_UNORDERED_ACCESS_VIEW_DESC ud = {};
    ud.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
    ud.Format = DXGI_FORMAT_R16G16_FLOAT;
    hc.ptr += inc;
    g_L.d12->CreateUnorderedAccessView(g_fg.mvec12, nullptr, &ud, hc);
    ud.Format = DXGI_FORMAT_R32_FLOAT;
    hc.ptr += inc;
    g_L.d12->CreateUnorderedAccessView(g_fg.dout12, nullptr, &ud, hc);
    g_fg.inputsOk = true;
    LOG("프레임 생성 입력 준비 끝: 깊이 공유(형식%d), 글자 없는 화면 공유(형식%d), 움직임 RG16F, 깊이 R32F, 계산 셰이더", (int)fam, (int)hf);
    return true;
}

// 화면판 크기가 바뀌면 입력 텍스처를 버리고 다시 찾음 (DX12 가 다 끝난 뒤 부를 것)
static void FgResetInputs(const char *why) {
    HdrResetSource(why);
    if (!g_fg.inputsTried && !g_fg.sceneDepth) return;
    SafeRel(g_fg.depthSrv11); SafeRel(g_fg.depthUav11);
    SafeRel(g_fg.depth11); SafeRel(g_fg.depth12); SafeRel(g_fg.hud11); SafeRel(g_fg.hud12);
    SafeRel(g_fg.mvec12); SafeRel(g_fg.dout12); SafeRel(g_fg.heap);
    if (g_fg.sceneDepth) { g_fg.sceneDepth->Release(); g_fg.sceneDepth = nullptr; }
    g_fg.inputsOk = g_fg.inputsTried = false;
    g_fg.prevOk = false;
    g_fg.lastDsv = nullptr; g_fg.lastDsvScene = g_fg.curDsvScene = false;
    g_fg.sceneSeen = g_fg.inComposite = g_fg.hudDone = false;
    LOG("프레임 생성 입력 다시 찾기 (%s)", why);
    SrReset(why);
}

// ---------------------------------------------------------------- 카메라 값 → Streamline 상수
static bool Inv4(const double *m, double *o) {
    double a[4][8];
    for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++) { a[r][c] = m[r * 4 + c]; a[r][c + 4] = r == c; }
    for (int c = 0; c < 4; c++) {
        int piv = c;
        for (int r = c + 1; r < 4; r++) if (fabs(a[r][c]) > fabs(a[piv][c])) piv = r;
        if (fabs(a[piv][c]) < 1e-30) return false;
        if (piv != c) for (int k = 0; k < 8; k++) std::swap(a[c][k], a[piv][k]);
        double d = a[c][c];
        for (int k = 0; k < 8; k++) a[c][k] /= d;
        for (int r = 0; r < 4; r++) if (r != c) { double f = a[r][c]; if (f != 0) for (int k = 0; k < 8; k++) a[r][k] -= f * a[c][k]; }
    }
    for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++) o[r * 4 + c] = a[r][c + 4];
    return true;
}
static void Mul4(const double *a, const double *b, double *o) {
    for (int r = 0; r < 4; r++) for (int c = 0; c < 4; c++) {
        double s = 0;
        for (int k = 0; k < 4; k++) s += a[r * 4 + k] * b[k * 4 + c];
        o[r * 4 + c] = s;
    }
}
static void ToSl(const double *m, sl::float4x4 &o) {
    for (int r = 0; r < 4; r++) o.row[r] = sl::float4((float)m[r * 4], (float)m[r * 4 + 1], (float)m[r * 4 + 2], (float)m[r * 4 + 3]);
}
// 이번 카메라(행 벡터: clip = pos·VP)로 상수를 채움. mvM 에 계산 셰이더용 '이번 clip → 이전 clip' 행렬.
static bool FgCameraConstants(sl::Constants &k, float *mvM, bool &reset) {
    double vp[16];
    for (int i = 0; i < 16; i++) vp[i] = g_fg.camFrame[i];
    if (!g_fg.orientDecided) {
        double nc = sqrt(vp[3] * vp[3] + vp[7] * vp[7] + vp[11] * vp[11]);
        double nr = sqrt(vp[12] * vp[12] + vp[13] * vp[13] + vp[14] * vp[14]);
        g_fg.transposed = fabs(nr - 1.0) < fabs(nc - 1.0);
        g_fg.orientDecided = true;
        LOG("카메라 행렬 방향: 열3 길이 %.4f, 행3 길이 %.4f → %s", nc, nr, g_fg.transposed ? "뒤집어서 씀" : "그대로(행 벡터)");
        LOG("카메라 행렬 행0 %.5g %.5g %.5g %.5g | 행1 %.5g %.5g %.5g %.5g | 행2 %.5g %.5g %.5g %.5g | 행3 %.5g %.5g %.5g %.5g | 행4 %.5g %.5g %.5g %.5g",
            g_fg.camFrame[0], g_fg.camFrame[1], g_fg.camFrame[2], g_fg.camFrame[3], g_fg.camFrame[4], g_fg.camFrame[5], g_fg.camFrame[6],
            g_fg.camFrame[7], g_fg.camFrame[8], g_fg.camFrame[9], g_fg.camFrame[10], g_fg.camFrame[11], g_fg.camFrame[12], g_fg.camFrame[13],
            g_fg.camFrame[14], g_fg.camFrame[15], g_fg.camFrame[16], g_fg.camFrame[17], g_fg.camFrame[18], g_fg.camFrame[19]);
    }
    if (g_fg.transposed) for (int r = 0; r < 4; r++) for (int c = r + 1; c < 4; c++) std::swap(vp[r * 4 + c], vp[c * 4 + r]);
    // 보기(V)·투영(P) 나누기: VP 열3 = 보기 z축(단위), 열0 = 보기 x축·a, 열1 = 보기 y축·b
    double z[3] = {vp[3], vp[7], vp[11]};
    double zl = sqrt(z[0] * z[0] + z[1] * z[1] + z[2] * z[2]);
    if (zl < 1e-6) return false;
    double a = sqrt(vp[0] * vp[0] + vp[4] * vp[4] + vp[8] * vp[8]) / zl;
    double b = sqrt(vp[1] * vp[1] + vp[5] * vp[5] + vp[9] * vp[9]) / zl;
    double R[3][3];  // 열 = 보기 축(세계 좌표)
    for (int i = 0; i < 3; i++) { R[i][0] = vp[i * 4 + 0] / (a * zl); R[i][1] = vp[i * 4 + 1] / (b * zl); R[i][2] = vp[i * 4 + 3] / zl; }
    double tz = vp[15] / zl;
    double cc = (vp[2] * R[0][2] + vp[6] * R[1][2] + vp[10] * R[2][2]) / zl;
    double tx = vp[12] / (a * zl), ty = vp[13] / (b * zl);
    double dd = vp[14] / zl - tz * cc;
    // P (행 벡터): [[a,0,0,0],[0,b,0,0],[0,0,c,1],[0,0,d,0]]  (VP 를 길이 zl 로 나눠 V 가 강체가 되게)
    double P[16] = {a, 0, 0, 0, 0, b, 0, 0, 0, 0, cc, 1, 0, 0, dd, 0};
    double Pi[16];
    if (!Inv4(P, Pi)) return false;
    double nearZ = (1 - cc) != 0 ? dd / (1 - cc) : 0, farZ = cc != 0 ? -dd / cc : 1e9;
    double t[3] = {tx, ty, tz};
    double pos[3];
    for (int i = 0; i < 3; i++) pos[i] = -(t[0] * R[i][0] + t[1] * R[i][1] + t[2] * R[i][2]);
    double M[16], Mi[16], VPi[16];
    reset = !g_fg.prevOk;
    if (!Inv4(vp, VPi)) return false;
    if (g_fg.prevOk) Mul4(VPi, g_fg.prevVP, M);
    else for (int i = 0; i < 16; i++) M[i] = (i % 5 == 0);
    if (!Inv4(M, Mi)) for (int i = 0; i < 16; i++) Mi[i] = (i % 5 == 0);
    memcpy(g_fg.prevVP, vp, sizeof(vp));
    g_fg.prevOk = true;
    for (int i = 0; i < 16; i++) mvM[i] = (float)M[i];
    ToSl(P, k.cameraViewToClip);
    ToSl(Pi, k.clipToCameraView);
    double I[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    ToSl(I, k.clipToLensClip);
    ToSl(M, k.clipToPrevClip);
    ToSl(Mi, k.prevClipToClip);
    k.jitterOffset = sl::float2(0, 0);
    k.mvecScale = sl::float2(1.0f / g_fg.dw, 1.0f / g_fg.dh);
    k.cameraPinholeOffset = sl::float2(0, 0);
    k.cameraPos = sl::float3((float)pos[0], (float)pos[1], (float)pos[2]);
    k.cameraRight = sl::float3((float)R[0][0], (float)R[1][0], (float)R[2][0]);
    k.cameraUp = sl::float3((float)R[0][1], (float)R[1][1], (float)R[2][1]);
    k.cameraFwd = sl::float3((float)R[0][2], (float)R[1][2], (float)R[2][2]);
    k.cameraNear = (float)nearZ;
    k.cameraFar = (float)farZ;
    k.cameraFOV = (float)(2.0 * atan(1.0 / b));
    k.cameraAspectRatio = (float)(b / a);
    k.motionVectorsInvalidValue = sl::INVALID_FLOAT;
    k.depthInverted = sl::Boolean::eTrue;
    k.cameraMotionIncluded = sl::Boolean::eTrue;
    k.motionVectors3D = sl::Boolean::eFalse;
    k.reset = reset ? sl::Boolean::eTrue : sl::Boolean::eFalse;
    k.orthographicProjection = sl::Boolean::eFalse;
    k.motionVectorsDilated = sl::Boolean::eFalse;
    k.motionVectorsJittered = sl::Boolean::eFalse;
    g_fg.lastNear = nearZ; g_fg.lastFar = farZ; g_fg.lastFovY = 2.0 * atan(1.0 / b) * 180 / 3.14159265; g_fg.lastAspect = b / a;
    static int logged = 0;
    if (logged++ < 2)
        LOG("카메라 나누기: 가까운 면 %.1f, 먼 면 %.0f, 세로 시야 %.1f도, 가로세로 %.3f, 위치 (%.0f, %.0f, %.0f), 앞 (%.3f, %.3f, %.3f), 크기 보정 %.4f",
            nearZ, farZ, g_fg.lastFovY, b / a, pos[0], pos[1], pos[2], R[0][2], R[1][2], R[2][2], zl);
    return true;
}

// ---------------------------------------------------------------- 입력 진단 (한 프레임 읽어 그림으로)
struct InDiag {
    ID3D12Resource *rbHud[2] = {}, *rbFinal[2] = {}, *rbDepth[2] = {}, *rbMv[2] = {};
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fpHud = {}, fpFinal = {}, fpDepth = {}, fpMv = {};
    float M[2][16] = {};
    bool reset[2] = {};
    int idx = 0;
    uint64_t doneVal = 0;
    std::atomic<int> state{0};  // 1 요청(이어진 두 프레임), 3 두 장 다 기록함, 2 GPU 에 올림(doneVal)
};
static InDiag g_inDiag;
static void CopyToRb(ID3D12GraphicsCommandList *L, ID3D12Resource *src, ID3D12Resource *rb, const D3D12_PLACED_SUBRESOURCE_FOOTPRINT &fp) {
    D3D12_TEXTURE_COPY_LOCATION a = {}, b = {};
    a.pResource = rb; a.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; a.PlacedFootprint = fp;
    b.pResource = src; b.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; b.SubresourceIndex = 0;
    L->CopyTextureRegion(&a, 0, 0, 0, &b, nullptr);
}

// 게임 계산 셰이더 상태를 저장 → 장면 깊이를 공유 텍스처로 옮김 → 되돌림 (게임 그리기에 영향 없게)
static void CopyDepth11() {
    ID3D11DeviceContext *c = g_L.imm;
    ID3D11ComputeShader *ocs = nullptr; ID3D11ClassInstance *oci[16] = {}; UINT nci = 16;
    ID3D11ShaderResourceView *osrv = nullptr; ID3D11UnorderedAccessView *ouav = nullptr;
    c->CSGetShader(&ocs, oci, &nci);
    c->CSGetShaderResources(0, 1, &osrv);
    c->CSGetUnorderedAccessViews(0, 1, &ouav);
    ID3D11UnorderedAccessView *nullU = nullptr;
    c->CSSetShader(g_fg.depthCs11, nullptr, 0);
    c->CSSetShaderResources(0, 1, &g_fg.depthSrv11);
    c->CSSetUnorderedAccessViews(0, 1, &g_fg.depthUav11, nullptr);
    c->Dispatch((g_fg.dw + 7) / 8, (g_fg.dh + 7) / 8, 1);
    c->CSSetUnorderedAccessViews(0, 1, &nullU, nullptr);
    c->CSSetShader(ocs, oci, nci);
    c->CSSetShaderResources(0, 1, &osrv);
    c->CSSetUnorderedAccessViews(0, 1, &ouav, nullptr);
    SafeRel(ocs); SafeRel(osrv); SafeRel(ouav);
    for (UINT i = 0; i < nci && i < 16; i++) SafeRel(oci[i]);
}
// DX12: 깊이 + 카메라로 움직임 계산 (jx, jy = 이번 프레임 흔들기, 게임 그림 점 단위)
static void RecordMvec(ID3D12GraphicsCommandList *L, const float *M, float jx, float jy) {
    Bar(L, g_fg.depth12, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    ID3D12DescriptorHeap *heaps[] = {g_fg.heap};
    L->SetDescriptorHeaps(1, heaps);
    L->SetComputeRootSignature(g_fg.rs);
    L->SetPipelineState(g_fg.pso);
    float cst[24] = {};
    memcpy(cst, M, 16 * sizeof(float));
    cst[16] = 1.0f / g_fg.dw; cst[17] = 1.0f / g_fg.dh; cst[18] = (float)g_fg.dw; cst[19] = (float)g_fg.dh;
    cst[20] = jx; cst[21] = jy;
    L->SetComputeRoot32BitConstants(0, 24, cst, 0);
    L->SetComputeRootDescriptorTable(1, g_fg.heap->GetGPUDescriptorHandleForHeapStart());
    L->Dispatch((g_fg.dw + 7) / 8, (g_fg.dh + 7) / 8, 1);
    D3D12_RESOURCE_BARRIER ub[2] = {};
    ub[0].Type = ub[1].Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    ub[0].UAV.pResource = g_fg.mvec12; ub[1].UAV.pResource = g_fg.dout12;
    L->ResourceBarrier(2, ub);
    Bar(L, g_fg.depth12, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON);
}
static void SrEndFrame(ID3D11DeviceContext *c);
static void SrArm(Proxy *p);
static void SrReset(const char *why);

// ---------------------------------------------------------------- 넘기기 때 (렌더 스레드, PresentB 안)
// DX11 쪽: 신호 전에 — 글자 없는 화면 늦은 복사, 깊이 복사, 이번 프레임 판정
static void FgPreSignal(Proxy *p) {
    g_pxFg = p;
    ++g_fg.frameCount;
    if (!CtxHooksIntact()) { g_ctxRepatchFrames++; RepatchCtx("넘기기 때"); }
    if ((g_fg.frameCount % 1200) == 0 && g_fg.frameCount <= 36000)
        LOG("감시 상태 (%llu프레임): 다시 걸기 %u번(넘기기 때 걸린 프레임 %u), 입력 갖춘 %llu / 못 갖춘 %llu, 글자 없는 화면 직후 %llu / 늦게 %llu",
            (unsigned long long)g_fg.frameCount, g_ctxRepatch, g_ctxRepatchFrames, (unsigned long long)g_fg.framesValid,
            (unsigned long long)g_fg.framesInvalid, (unsigned long long)g_fg.hudNormal, (unsigned long long)g_fg.hudAtPresent);
    if (!g_fg.camCB && g_fg.sceneSeen) g_fg.framesNoCam++;
    if (g_fg.camCB && g_fg.camGood == 0 && ++g_fg.camCandFrames > 90) {
        LOG("카메라 후보 %d 은 90프레임 동안 카메라 값이 안 들어옴 → 다른 후보 찾기", g_fg.camTries);
        g_fg.camRejected[(g_fg.camTries - 1) & 15] = (void *)g_fg.camCB;
        ID3D11Buffer *old = g_fg.camCB;
        g_fg.camCB = nullptr;
        old->Release();
    }
    if (!g_fg.renderStarted) { Pcl(sl::PCLMarker::eSimulationEnd); Pcl(sl::PCLMarker::eRenderSubmitStart); }
    Pcl(sl::PCLMarker::eRenderSubmitEnd);
    if (g_fg.inComposite && !g_fg.hudDone) DoHudCopy(true);
    FgEnsureInputs(p);
    g_fg.frameValid = g_fg.inputsOk && g_fg.sceneSeen && g_fg.hudDone && g_fg.camFrameOk;
    g_fg.hudFrame = g_fg.inputsOk && g_fg.sceneSeen && g_fg.hudDone && !g_fg.hudLate;
    if (g_fg.frameValid) {
        if (!g_fg.depthCopied) CopyDepth11();
        g_fg.framesValid++;
    } else {
        g_fg.framesInvalid++;
        g_fg.prevOk = false;
    }
    // 다음 프레임 준비
    g_fg.sceneSeen = g_fg.inComposite = g_fg.hudDone = g_fg.renderStarted = false;
    g_fg.compSrv = nullptr;
    g_fg.camFrameOk = false;
    g_fg.camSceneOk = false;
    g_fg.camUnmapsFrame = g_fg.camSceneFrame = 0;
    g_fg.lastRtv0 = nullptr; g_fg.lastRtv0Fake = false; g_fg.curRt0Res = nullptr; g_fg.hudLate = false;
    g_fg.lastDsv = nullptr; g_fg.lastDsvScene = false; g_fg.curDsvScene = false;
    SrEndFrame(g_L.imm);
}
// DX12 쪽: 명령 목록에 — 움직임 계산, Streamline 에 입력·상수 넘김, 모드
static void FgRecord(Proxy *p, ID3D12GraphicsCommandList *L) {
    bool srF = g_sr.frameDone;          // 8단계: 이번 프레임 DLSS 끝 → 글자 없는 화면 = DLSS 결과(출력 크기)
    bool pre = g_fg.kFrameOk;           // 상수·움직임은 합치기 직후에 이미 계산·전달함
    bool fsr = g_fgBackend == 2;        // 7단계: FSR 방식
    UINT bw = p->outW ? p->outW : p->desc.BufferDesc.Width, bh = p->outH ? p->outH : p->desc.BufferDesc.Height;
    ID3D12Resource *hdrHud = HdrHudReady();   // 9단계: HDR 이면 글자 없는 화면 = 우리가 그린 HDR10 출력 크기
    bool sizeOk = hdrHud || srF || (bw == p->desc.BufferDesc.Width && bh == p->desc.BufferDesc.Height);  // 그냥 늘린 프레임은 크기가 안 맞아 생성 안 함
    if (HdrActive() && !hdrHud) sizeOk = false;   // HDR 화면판에 SDR 글자 없는 화면을 넘기면 안 됨
    bool valid = g_fg.frameValid && sizeOk && (fsr ? true : (g_fg.slOk && g_fg.token != nullptr));
    bool dlgHold = FgDialogHold();   // 대화 창 동안은 끔 — 화면이 거의 안 움직여 이득은 없고 클릭 반응만 늦어짐
    bool want = g_fgWant.load() >= 1 && !g_fgBlock.load() && FgAvail() && !dlgHold;
    bool camOkAll = false;
    sl::Constants k{};
    if (g_inDiag.state.load() == 1 && !g_fg.frameValid && g_inDiag.idx == 1) g_inDiag.idx = 0;  // 이어진 두 프레임이 아니면 다시
    bool diag = g_inDiag.state.load() == 1 && g_fg.frameValid && !pre && sizeOk;
    int di = g_inDiag.idx;
    if (g_fg.frameValid) {
        float M[16];
        bool reset = false;
        bool camOk;
        if (pre) { k = g_fg.kFrame; memcpy(M, g_fg.mvFrame, sizeof(M)); camOk = true; }
        else camOk = FgCameraConstants(k, M, reset);
        camOkAll = camOk;
        if (diag) {
            memcpy(g_inDiag.M[di], M, sizeof(M));
            g_inDiag.reset[di] = reset;
            Bar(L, g_fg.hud12, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_SOURCE);
            CopyToRb(L, g_fg.hud12, g_inDiag.rbHud[di], g_inDiag.fpHud);
            Bar(L, g_fg.hud12, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON);
            if (p->fake12) {
                Bar(L, p->fake12, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_SOURCE);
                CopyToRb(L, p->fake12, g_inDiag.rbFinal[di], g_inDiag.fpFinal);
                Bar(L, p->fake12, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON);
            }
        }
        if (!pre) RecordMvec(L, M, 0, 0);
        if (diag) {
            Bar(L, g_fg.dout12, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
            CopyToRb(L, g_fg.dout12, g_inDiag.rbDepth[di], g_inDiag.fpDepth);
            Bar(L, g_fg.dout12, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            Bar(L, g_fg.mvec12, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
            CopyToRb(L, g_fg.mvec12, g_inDiag.rbMv[di], g_inDiag.fpMv);
            Bar(L, g_fg.mvec12, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            if (++g_inDiag.idx >= 2) g_inDiag.state = 3;  // 신호 값은 PresentB 가 채움
        }
        if (reset) k.reset = sl::Boolean::eTrue;
        if (valid && camOk && !fsr) {
            bool hudBar = !srF && !hdrHud;
            if (hudBar) Bar(L, g_fg.hud12, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE);
            sl::Extent full{0, 0, g_fg.dw, g_fg.dh};
            sl::Extent fullC{0, 0, bw, bh};
            sl::Resource rDepth(sl::ResourceType::eTex2d, g_fg.dout12, nullptr, nullptr, (uint32_t)D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            sl::Resource rMv(sl::ResourceType::eTex2d, g_fg.mvec12, nullptr, nullptr, (uint32_t)D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            sl::Resource rHud = hdrHud ? sl::Resource(sl::ResourceType::eTex2d, hdrHud, nullptr, nullptr, (uint32_t)D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE)
                              : srF ? sl::Resource(sl::ResourceType::eTex2d, g_sr.out12, nullptr, nullptr, (uint32_t)D3D12_RESOURCE_STATE_UNORDERED_ACCESS)
                                    : sl::Resource(sl::ResourceType::eTex2d, g_fg.hud12, nullptr, nullptr, (uint32_t)D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE);
            sl::ResourceTag tags[4] = {
                sl::ResourceTag(&rDepth, sl::kBufferTypeDepth, sl::ResourceLifecycle::eOnlyValidNow, &full),
                sl::ResourceTag(&rMv, sl::kBufferTypeMotionVectors, sl::ResourceLifecycle::eOnlyValidNow, &full),
                sl::ResourceTag(&rHud, sl::kBufferTypeHUDLessColor, sl::ResourceLifecycle::eOnlyValidNow, &fullC),
                sl::ResourceTag(nullptr, sl::kBufferTypeBackbuffer, sl::ResourceLifecycle::eValidUntilPresent, &fullC),  // 화면판 전체(크기만 알림)
            };
            sl::Result rt = g_sl.setTag(*g_fg.token, sl::ViewportHandle(0u), tags, 4, (sl::CommandBuffer *)L);
            if (hudBar) Bar(L, g_fg.hud12, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON);
            sl::Result rc = pre ? sl::Result::eOk : g_sl.setConsts(k, *g_fg.token, sl::ViewportHandle(0u));
            static std::atomic<int> n{0};
            if (rt == sl::Result::eOk) g_fg.tagOk++; else { g_fg.tagFail++; g_fg.tagLastErr = (int)rt; camOkAll = false; }
            if (rc != sl::Result::eOk) { g_fg.constFail++; camOkAll = false; }
            if ((rt != sl::Result::eOk || rc != sl::Result::eOk) && n++ < 10) LOG("스트림라인 입력 넘기기 결과: 표시 %d, 상수 %d", (int)rt, (int)rc);
        }
    }
    g_fg.kFrameOk = false;
    g_fg.depthCopied = false;
    valid = valid && camOkAll;
    if (valid) g_fg.validRun++; else g_fg.validRun = 0;
    // 켤 때는 입력이 3프레임 이어서 갖춰진 뒤, 끌 때는 바로
    bool on = want && valid && (g_fg.modeSet == 1 || g_fg.validRun >= 3);
#ifdef SAN14_MEASURE
    {   // 측정판: 대화 창을 본 뒤 몇 번째 넘기기에서 꺼졌나 (0 이면 같은 프레임)
        static int64_t seen0 = 0; static int waitN = 0, logN = 0;
        int64_t s = g_fgDlgSeenAt.load();
        if (s && s != seen0) { seen0 = s; waitN = 0; }
        if (seen0 && waitN >= 0) {
            if (g_fg.modeSet == 1 && !on) { if (logN++ < 60) LOG("대화 창 → 프레임 생성 끔: %d번째 넘기기, %.1fms", waitN, TicksMs(Qpc() - seen0)); waitN = -1; }
            else if (g_fg.modeSet != 1) waitN = -1;   // 원래 꺼져 있었음
            else if (++waitN > 30) { if (logN++ < 60) LOG("대화 창 → 프레임 생성 끔: 30번 넘기도록 안 꺼짐"); waitN = -1; }
        }
        // 대화 창 때문에 끄고 켤 때: 바뀐 직후 넘기기 간격 3개 (튀는지 보기)
        static int64_t lastQ = 0; static int after = 0, togN = 0; static bool prevOn = true; static std::string iv;
        int64_t q = Qpc(); double gap = lastQ ? TicksMs(q - lastQ) : 0; lastQ = q;
        if (after > 0) { iv += Fmt(" %.1f", gap); if (--after == 0 && togN++ < 80) LOG("대화 창 끄고 켜기 뒤 넘기기 간격(ms):%s", iv.c_str()); }
        bool nowOn = on;
        if (nowOn != prevOn && (dlgHold || g_fgDlgSeenAt.load())) { after = 3; iv = nowOn ? " 켬→" : " 끔→"; }
        prevOn = nowOn;
    }
#endif
    if (fsr) FsrFrame(p, L, on, valid, srF, bw, bh, k);
    else FgSetMode(on, g_fgInterpOnly.load() == 1);
}
// 넘기기 직후: 상태 읽기, 다음 프레임 표 받기, 리플렉스 잠자기
static void FgAfterPresent() {
    Pcl(sl::PCLMarker::ePresentEnd);
    SrArm(g_pxFg);
    if (g_ctxVt && !CtxHooksIntact()) RepatchCtx("넘긴 뒤");
    if (g_sl.gGetState && g_fg.dlssgOk) {
        sl::DLSSGState st{};
        if (g_sl.gGetState(sl::ViewportHandle(0u), st, nullptr) == sl::Result::eOk) {
            g_fg.presentedLast = st.numFramesActuallyPresented;
            if ((int)st.numFramesToGenerateMax != g_fg.genMax.load()) {
                g_fg.genMax = (int)st.numFramesToGenerateMax;
                LOG("이 그래픽카드의 프레임 생성 최대: %u장 (= %u배)", st.numFramesToGenerateMax, st.numFramesToGenerateMax + 1);
            }
            int dk = st.bIsDynamicMFGSupported == sl::Boolean::eTrue ? 1 : 0;
            if (dk != g_fg.dynOk.load()) { g_fg.dynOk = dk; LOG("자동 배수(동적 여러 장 생성): %s", dk ? "됨" : "안 됨 (RTX 50 + 드라이버 595.41 이상에서 됨)"); }
            if ((uint32_t)st.status != g_fg.statusLast) {
                LOG("DLSS-G 상태 바뀜: 0x%x (만들 수 있는 최대 %u, 수직동기 지원 %d)", (unsigned)st.status, st.numFramesToGenerateMax, (int)st.bIsVsyncSupportAvailable);
                g_fg.statusLast = (uint32_t)st.status;
            }
        }
    }
    {
        double now = TicksMs(Qpc() - g_t0);
        if (g_fg.winStartMs == 0) g_fg.winStartMs = now;
        g_fg.winFrames++;
        bool on = g_fg.modeSet == 1;
        g_fg.winShown += on ? std::max<uint32_t>(1, g_fg.presentedLast) : 1;
        g_fg.winFgFrames += on;
        if (g_fg.winFrames >= 1200 && now > g_fg.winStartMs) {
            double sec = (now - g_fg.winStartMs) / 1000.0;
            Proxy *p = g_pxFg;
            if (g_fg.winLogs++ < 600)
                LOG("구간 프레임 (%.1f초, 화면 %ux%u): 실제 %.1f fps → 화면에 %.1f fps, 프레임 생성 켜진 프레임 %.0f%%, 입력 표시 성공 %llu / 실패 %llu (마지막 오류 %d)",
                    sec, p ? p->desc.BufferDesc.Width : 0, p ? p->desc.BufferDesc.Height : 0, g_fg.winFrames / sec, g_fg.winShown / sec,
                    100.0 * g_fg.winFgFrames / g_fg.winFrames, (unsigned long long)g_fg.tagOk, (unsigned long long)g_fg.tagFail, g_fg.tagLastErr);
            g_fg.winStartMs = now; g_fg.winFrames = g_fg.winShown = g_fg.winFgFrames = 0;
        }
    }
    // 늘 켜 두기 모드: 화면이 모니터 주사율을 넘지 않게 리플렉스 상한 = 주사율 - 3 (G-SYNC 범위 안, 찢어짐 방지)
    // 12단계: 설정 창의 '화면 프레임 제한'(모니터에 맞춤 = 주사율 - 3 / 끔 / 60 / 120 / 144) — 바뀔 때만 다시 셈
    if (g_fg.validRun > 10 && g_uiCapDirty.exchange(0)) {   // R3: 시험으로 켠 때도 설정 창 값대로 (예전엔 늘 켜 두기 때만)
        int sel = g_uiCapSel.load();
        double cap = sel == 2 ? 60 : sel == 3 ? 120 : sel == 4 ? 144 : 0;
        DWORD hz = 0;
        if (sel == 0) {
            HWND hw = g_pxFg ? g_pxFg->hwnd : nullptr;
            HMONITOR mon = hw ? MonitorFromWindow(hw, MONITOR_DEFAULTTONEAREST) : nullptr;
            MONITORINFOEXW mi = {}; mi.cbSize = sizeof(mi);
            DEVMODEW dm = {}; dm.dmSize = sizeof(dm);
            if (mon && GetMonitorInfoW(mon, &mi) && EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency >= 60) {
                hz = dm.dmDisplayFrequency; cap = hz - 3.0;
            }
        }
        g_reflexLimitWant = cap > 0 ? (int)(1e6 / cap + 0.5) : 0;
        LOG("화면 프레임 제한(설정 %d%s): %s", sel, hz ? Fmt(", 모니터 %luHz", hz).c_str() : "", cap > 0 ? Fmt("%.0f fps (리플렉스)", cap).c_str() : "없음");
    }
    {
        // 7단계: FSR 방식이면 리플렉스 상한 = FSR 진짜 프레임 상한 (프레임 생성 중 (주사율-3)/2), 리플렉스 없는 카드 흉내면 리플렉스 끔
        static int modeSetR = -1;
        int lw = g_fgBackend == 2 ? FsrReflexLimitUs() : g_reflexLimitWant.load();
        int rm = g_simNoReflex.load() ? 0 : 1;   // 9단계 측정: 부스트는 지연 이득 없음(+1.0ms) → 안 씀
        if (rm == 0) lw = 0;
        if ((lw != g_reflexLimitSet || rm != modeSetR) && g_sl.rSetOpt && g_fg.reflexOk) {
            sl::ReflexOptions ro{};
            ro.mode = rm ? sl::ReflexMode::eLowLatency : sl::ReflexMode::eOff;
            ro.frameLimitUs = (uint32_t)lw;
            sl::Result rr = g_sl.rSetOpt(ro);
            LOG("리플렉스 %s, 프레임 상한 %s → %d", rm ? "켬" : "끔(설정)", lw ? Fmt("%.1f fps", 1e6 / lw).c_str() : "없음", (int)rr);
            g_reflexLimitSet = lw;
            modeSetR = rm;
        }
    }
    // 6단계: 게임 한 바퀴 함수가 넘기기와 같은 스레드에서 프레임마다 딱 1번 불리는 게 30프레임 이어지면
    //        리플렉스 잠자기·흉내 시작 표시를 그 함수 입구로 옮김(정밀). 아니면 넘긴 직후(기본).
    {
        DWORD tid = GetCurrentThreadId();
        g_presentTid = tid;
        uint32_t lc = g_loopSincePresent;
        g_loopSincePresent = 0;
        bool ok = lc == 1 && g_loopLastTid == tid;
        if (ok) { if (g_loopSameRun < 1000000) g_loopSameRun++; }
        else {
            if (g_loopSameRun >= 30 && g_loopMismatchLogged < 8) {
                g_loopMismatchLogged++;
                LOG("정밀 리플렉스 잠깐 멈춤: 넘기기 사이 게임 한 바퀴 %u번, 스레드 %s", lc, g_loopLastTid == tid ? "같음" : "다름");
            }
            g_loopSameRun = 0;
        }
        if (g_loopSameRun == 30 && !g_loopEnabledLogged) { g_loopEnabledLogged = true; LOG("정밀 리플렉스 쓸 수 있음 (게임 한 바퀴 = 넘기기 스레드, 프레임마다 1번)"); }
    }
    if (g_fg.slOk) {
        sl::FrameToken *t = nullptr;
        if (g_sl.newToken(t, nullptr) == sl::Result::eOk && t) g_fg.token = t;
        g_usePreciseNext = g_preciseWant.load() == 1 && g_loopSameRun >= 30 && o_Loop;
        if (!g_usePreciseNext) {
            if (g_sl.rSleep && g_fg.token) g_sl.rSleep(*g_fg.token);
            Pcl(sl::PCLMarker::eSimulationStart);
        }
        g_precisePrev = g_usePreciseNext;
    }
    FsrSleepPoint();   // 7단계: FSR 방식이면 안티랙 2 또는 우리 프레임 제한
    if (!g_keepMode) {   // 9단계 R5 지연 재기 (시험만): 카메라 값이 바뀐 첫 넘기기
        bool same = memcmp(g_latp.last, g_fg.camFrame, sizeof(g_latp.last)) == 0;
        if (same) { if (g_latp.still < 100000) g_latp.still++; } else { g_latp.still = 0; memcpy(g_latp.last, g_fg.camFrame, sizeof(g_latp.last)); }
        if (g_latp.state.load() == 1 && memcmp(g_latp.snap, g_fg.camFrame, sizeof(g_latp.snap)) != 0) {
            g_latp.ms = TicksMs(Qpc() - g_latp.t0);
            g_latp.state = 2;
        }
    }
}

// ---------------------------------------------------------------- 5·6단계 진단 (글자 번짐 · 지연 · 프레임 상한)
static std::vector<uint8_t> g_uiMask;   // 마지막 입력 점검의 글자·창 자리 (렌더 크기)
static UINT g_uiMaskW = 0, g_uiMaskH = 0;
struct LatStat { int n = 0; double pcMs = 0, simMs = 0, queueMs = 0, gpuMs = 0; };
static LatStat ReflexLatency() {
    LatStat r;
    if (!g_sl.rGetState) return r;
    static sl::ReflexState st;  // 크니까 정적
    st = sl::ReflexState{};
    if (g_sl.rGetState(st) != sl::Result::eOk || !st.latencyReportAvailable) return r;
    for (auto &f : st.frameReport) {
        if (!f.simStartTime || f.gpuRenderEndTime <= f.simStartTime || f.gpuRenderEndTime - f.simStartTime > 1000000) continue;
        r.n++;
        r.pcMs += (f.gpuRenderEndTime - f.simStartTime) / 1000.0;
        if (f.simEndTime > f.simStartTime) r.simMs += (f.simEndTime - f.simStartTime) / 1000.0;
        if (f.gpuRenderStartTime > f.presentEndTime && f.presentEndTime) r.queueMs += (f.gpuRenderStartTime - f.presentEndTime) / 1000.0;
        r.gpuMs += f.gpuActiveRenderTimeUs / 1000.0;
    }
    if (r.n) { r.pcMs /= r.n; r.simMs /= r.n; r.queueMs /= r.n; r.gpuMs /= r.n; }
    return r;
}
static std::string LatStr(const LatStat &l) {
    if (!l.n) return "측정값 없음";
    return Fmt("PC 지연(흉내 시작→그래픽카드 끝) %.1fms, 흉내 %.1fms, 넘긴 뒤 그래픽카드 대기 %.1fms, 그래픽카드 일 %.1fms (%d프레임 평균)", l.pcMs, l.simMs,
               l.queueMs, l.gpuMs, l.n);
}
static double g_refreshHz = 0;
static std::string DisplayInfo(HWND hw) {
    std::string s;
    typedef HRESULT(WINAPI * PFN_DwmTiming)(HWND, void *);
    struct DWM_TIMING { UINT32 cbSize; UINT32 rn, rd; UINT64 qpcRefreshPeriod; UINT32 cn, cd; UINT64 rest[40]; } ti = {};
    ti.cbSize = 292;  // DWM_TIMING_INFO 크기 (윈도우 헤더 기준, 1바이트 정렬)
    HMODULE dm = LoadLibraryW(L"dwmapi.dll");
    auto f = dm ? (PFN_DwmTiming)GetProcAddress(dm, "DwmGetCompositionTimingInfo") : nullptr;
    if (f && SUCCEEDED(f(nullptr, &ti)) && ti.rd) s += Fmt("윈도우 화면 합성 %.2fHz", (double)ti.rn / ti.rd);
    else s += "윈도우 화면 합성 주사율 모름";
    HMONITOR mon = hw ? MonitorFromWindow(hw, MONITOR_DEFAULTTONEAREST) : nullptr;
    MONITORINFOEXW mi = {};
    mi.cbSize = sizeof(mi);
    if (mon && GetMonitorInfoW(mon, &mi)) {
        DEVMODEW dmw = {};
        dmw.dmSize = sizeof(dmw);
        if (EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dmw)) {
            s += Fmt(", 모니터 지금 %lux%lu %luHz", dmw.dmPelsWidth, dmw.dmPelsHeight, dmw.dmDisplayFrequency);
            g_refreshHz = dmw.dmDisplayFrequency;
        }
    }
    return s;
}
// 엔비디아 제어판 설정 읽기 (바꾸지 않음): 최대 프레임 속도·수직 동기·G-SYNC
static std::string NvDrsInfo() {
    HMODULE m = LoadLibraryW(L"nvapi64.dll");
    if (!m) return "nvapi64 없음";
    typedef void *(__cdecl * PFN_QI)(unsigned int);
    auto qi = (PFN_QI)GetProcAddress(m, "nvapi_QueryInterface");
    if (!qi) return "nvapi 함수 없음";
    auto Init = (int(__cdecl *)())qi(0x0150E828);
    auto Create = (int(__cdecl *)(void **))qi(0x0694D52E);
    auto Destroy = (int(__cdecl *)(void *))qi(0xDAD9CFF8);
    auto Load = (int(__cdecl *)(void *))qi(0x375DBD6B);
    auto Base = (int(__cdecl *)(void *, void **))qi(0xDA8466A0);
    auto Global = (int(__cdecl *)(void *, void **))qi(0x617BFF9F);
    auto FindApp = (int(__cdecl *)(void *, wchar_t *, void **, void *))qi(0xEEE566B2);
    auto GetSet = (int(__cdecl *)(void *, void *, unsigned, void *))qi(0x73BF8338);
    if (!Init || !Create || !Destroy || !Load || !GetSet) return "nvapi 설정 함수 없음";
    if (Init() != 0) return "nvapi 시작 실패";
    void *ses = nullptr;
    if (Create(&ses) != 0 || !ses) return "설정 열기 실패";
    std::string out;
    if (Load(ses) == 0) {
        std::vector<uint8_t> buf(32768);
        auto get = [&](void *prof, unsigned id, uint32_t &val, int &loc) -> int {
            memset(buf.data(), 0, buf.size());
            *(uint32_t *)buf.data() = 12320u | (1u << 16);  // NVDRS_SETTING_VER1
            int r = GetSet(ses, prof, id, buf.data());
            if (r == 0) { val = *(uint32_t *)(buf.data() + 8220); loc = (int)*(uint32_t *)(buf.data() + 4108); }
            return r;
        };
        void *app = nullptr, *glob = nullptr, *base = nullptr;
        if (FindApp) {
            std::vector<uint8_t> ab(32768);
            *(uint32_t *)ab.data() = 12296u | (1u << 16);  // NVDRS_APPLICATION_VER1
            wchar_t name[2048] = {};
            wchar_t exe[MAX_PATH]; GetModuleFileNameW(nullptr, exe, MAX_PATH);
            const wchar_t *bn = wcsrchr(exe, L'\\'); wcsncpy(name, bn ? bn + 1 : exe, 2047);
            int r = FindApp(ses, name, &app, ab.data());
            if (r != 0) app = nullptr;
            out += Fmt("이 게임 전용 설정 %s", app ? "있음" : "없음");
        }
        if (Global) Global(ses, &glob);
        if (Base) Base(ses, &base);
        struct { unsigned id; const char *name; } ids[] = {{0x10835002, "최대 프레임 속도"}, {0x00A879CF, "수직 동기"}, {0x10A879CF, "G-SYNC 앱 설정"}, {0x1194F158, "G-SYNC 모드"}, {0x007BA09E, "미리 렌더링 프레임"}};
        for (auto &e : ids) {
            uint32_t v = 0; int loc = -1, r = -1;
            const char *where = "";
            if (app && (r = get(app, e.id, v, loc)) == 0) where = "게임 전용";
            else if (glob && (r = get(glob, e.id, v, loc)) == 0) where = "전체(지금)";
            else if (base && (r = get(base, e.id, v, loc)) == 0) where = "기본";
            if (r == 0) {
                std::string vs = Fmt("0x%08X", v);
                if (e.id == 0x10835002) vs = v ? Fmt("%u fps", v) : "끔(제한 없음)";
                if (e.id == 0x00A879CF) vs = v == 0x60925292 ? "앱이 정함" : v == 0x08416747 ? "강제 끔" : v == 0x47814940 ? "강제 켬" : v == 0x18888888 ? "빠름" : vs;
                out += Fmt(", %s=%s(%s)", e.name, vs.c_str(), where);
            } else {
                out += Fmt(", %s=못 읽음(%d)", e.name, r);
            }
        }
    } else out += "설정 불러오기 실패";
    Destroy(ses);
    return out;
}

// ---------------------------------------------------------------- 화면 녹화 (윈도우 화면 복제로 실제로 보인 프레임을 잡음)
static const GUID kCLSID_WICImagingFactory = {0xcacaf262, 0x9370, 0x4615, {0xa1, 0x3b, 0x9f, 0x55, 0x39, 0xda, 0x4c, 0x0a}};
static const GUID kGUID_ContainerFormatPng = {0x1b7cfaf4, 0x713f, 0x473c, {0xbb, 0xcd, 0x61, 0x37, 0x42, 0x5f, 0xae, 0xaf}};
static const GUID kGUID_WICPixelFormat24bppBGR = {0x6fddc324, 0x4e03, 0x4bfe, {0xb1, 0x85, 0x3d, 0x77, 0x76, 0x8d, 0xc9, 0x0c}};
static const GUID kIID_IWICImagingFactory = {0xec5ec8a9, 0xc395, 0x4314, {0x9c, 0x77, 0x54, 0xd7, 0xa9, 0x35, 0xff, 0x70}};
static bool SavePng(const std::wstring &name, const uint8_t *bgr, UINT w, UINT h) {
    IWICImagingFactory *f = nullptr;
    if (FAILED(CoCreateInstance(kCLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, kIID_IWICImagingFactory, (void **)&f)) || !f) return false;
    bool ok = false;
    IWICStream *s = nullptr;
    IWICBitmapEncoder *e = nullptr;
    IWICBitmapFrameEncode *fr = nullptr;
    std::wstring path = g_runDir + name;
    if (SUCCEEDED(f->CreateStream(&s)) && SUCCEEDED(s->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) &&
        SUCCEEDED(f->CreateEncoder(kGUID_ContainerFormatPng, nullptr, &e)) && SUCCEEDED(e->Initialize(s, WICBitmapEncoderNoCache)) &&
        SUCCEEDED(e->CreateNewFrame(&fr, nullptr)) && SUCCEEDED(fr->Initialize(nullptr)) && SUCCEEDED(fr->SetSize(w, h))) {
        WICPixelFormatGUID pf = kGUID_WICPixelFormat24bppBGR;
        if (SUCCEEDED(fr->SetPixelFormat(&pf)) && SUCCEEDED(fr->WritePixels(h, w * 3, w * 3 * h, (BYTE *)bgr)) && SUCCEEDED(fr->Commit()) &&
            SUCCEEDED(e->Commit()))
            ok = true;
    }
    SafeRel(fr); SafeRel(e); SafeRel(s); SafeRel(f);
    return ok;
}
static inline float HalfToFloat(uint16_t h) {
    uint32_t s = (h >> 15) & 1, e = (h >> 10) & 31, m = h & 1023, v;
    if (e == 0) { if (!m) v = s << 31; else { e = 1; while (!(m & 1024)) { m <<= 1; e--; } m &= 1023; v = (s << 31) | ((e + 112) << 23) | (m << 13); } }
    else if (e == 31) v = (s << 31) | 0x7F800000 | (m << 13);
    else v = (s << 31) | ((e + 112) << 23) | (m << 13);
    float f; memcpy(&f, &v, 4); return f;
}
static inline uint8_t LinToSrgb8(float x) {
    if (!(x > 0)) return 0;
    if (x >= 1) return 255;
    float s = x <= 0.0031308f ? x * 12.92f : 1.055f * powf(x, 1.0f / 2.4f) - 0.055f;
    return (uint8_t)(s * 255.0f + 0.5f);
}
struct CapResult { int frames = 0; double spanMs = 0, avgMs = 0, minMs = 0, maxMs = 0; int accum = 0; std::string fmt, why; };
// 게임 창 가운데 crop 을 n 장 잡아 PNG 로 저장. hold 키를 누른 채로 잡음. full=true 면 창 전체 한 장 더.
// allFull: 가운데 자르기 대신 창 전체를 n장 (글자 번짐 확인용). keep 이 있으면 바꾼 그림(BGR)을 돌려줌.
static CapResult CaptureFrames(const wchar_t *prefix, int n, WORD holdScan, bool full, bool allFull = false,
                               std::vector<std::vector<uint8_t>> *keep = nullptr, UINT *keepW = nullptr, UINT *keepH = nullptr, int saveMax = 99) {
    // 화면 복제는 DPI 를 아는 스레드여야 좌표·복제가 맞음
    typedef DPI_AWARENESS_CONTEXT(WINAPI * PFN_SetTDAC)(DPI_AWARENESS_CONTEXT);
    auto setTdac = (PFN_SetTDAC)GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetThreadDpiAwarenessContext");
    DPI_AWARENESS_CONTEXT oldDpi = setTdac ? setTdac(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2) : nullptr;
    struct DpiBack { PFN_SetTDAC f; DPI_AWARENESS_CONTEXT o; ~DpiBack() { if (f && o) f(o); } } dpiBack{setTdac, oldDpi};
    CapResult cr;
    HWND hw = g_px ? g_px->hwnd : nullptr;
    if (!hw || !o_CreateDevice || !g_L.adp) { cr.why = "준비 안 됨"; return cr; }
    ID3D11Device *dev = nullptr; ID3D11DeviceContext *ctx = nullptr;
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    HRESULT hr = o_CreateDevice(g_L.adp, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &dev, nullptr, &ctx);
    if (FAILED(hr)) { cr.why = "녹화용 장치 실패 " + HrStr(hr); return cr; }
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
    IDXGIOutputDuplication *dup = nullptr;
    if (out) {
        IDXGIOutput5 *o5 = nullptr;
        if (SUCCEEDED(out->QueryInterface(__uuidof(IDXGIOutput5), (void **)&o5)) && o5) {
            DXGI_FORMAT fmts[2] = {DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_B8G8R8A8_UNORM};
            hr = o5->DuplicateOutput1(dev, 0, 2, fmts, &dup);
            o5->Release();
        }
        if (!dup) {
            IDXGIOutput1 *o1 = nullptr;
            if (SUCCEEDED(out->QueryInterface(__uuidof(IDXGIOutput1), (void **)&o1)) && o1) { hr = o1->DuplicateOutput(dev, &dup); o1->Release(); }
        }
    }
    SafeRel(out);
    if (!dup) { cr.why = "화면 복제 실패 " + HrStr(hr); SafeRel(ctx); SafeRel(dev); return cr; }
    DXGI_OUTDUPL_DESC dd; dup->GetDesc(&dd);
    DXGI_FORMAT fmt = dd.ModeDesc.Format;
    cr.fmt = fmt == DXGI_FORMAT_R16G16B16A16_FLOAT ? "FP16(HDR 바탕화면)" : Fmt("형식%d", (int)fmt);
    int bpp = fmt == DXGI_FORMAT_R16G16B16A16_FLOAT ? 8 : 4;
    LONG ox = tl.x - od.DesktopCoordinates.left, oy = tl.y - od.DesktopCoordinates.top;
    UINT cw = std::min<UINT>(1280, wr.right - wr.left), ch = std::min<UINT>(720, wr.bottom - wr.top);
    if (allFull) { cw = wr.right - wr.left; ch = wr.bottom - wr.top; full = false; }
    LONG cx = ox + ((wr.right - wr.left) - (LONG)cw) / 2, cy = oy + ((wr.bottom - wr.top) - (LONG)ch) / 2;
    D3D11_BOX box = {(UINT)std::max<LONG>(0, cx), (UINT)std::max<LONG>(0, cy), 0, (UINT)std::max<LONG>(0, cx) + cw, (UINT)std::max<LONG>(0, cy) + ch, 1};
    std::vector<ID3D11Texture2D *> st(n + 1, nullptr);
    D3D11_TEXTURE2D_DESC sd = {};
    sd.Width = cw; sd.Height = ch; sd.MipLevels = 1; sd.ArraySize = 1; sd.Format = fmt; sd.SampleDesc.Count = 1;
    sd.Usage = D3D11_USAGE_STAGING; sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    for (int i = 0; i < n; i++) dev->CreateTexture2D(&sd, nullptr, &st[i]);
    UINT fw = wr.right - wr.left, fh = wr.bottom - wr.top;
    if (full) { sd.Width = fw; sd.Height = fh; dev->CreateTexture2D(&sd, nullptr, &st[n]); }
    std::vector<int64_t> times;
    if (holdScan) { Key(holdScan, true); Sleep(350); }
    int64_t t0 = Qpc();
    int k = 0;
    // 쌓인 프레임 비우기
    for (int i = 0; i < 4; i++) { DXGI_OUTDUPL_FRAME_INFO fi; IDXGIResource *r = nullptr; if (SUCCEEDED(dup->AcquireNextFrame(5, &fi, &r))) { SafeRel(r); dup->ReleaseFrame(); } }
    while (k < n && TicksMs(Qpc() - t0) < 4000) {
        DXGI_OUTDUPL_FRAME_INFO fi; IDXGIResource *r = nullptr;
        hr = dup->AcquireNextFrame(50, &fi, &r);
        if (hr == DXGI_ERROR_WAIT_TIMEOUT) continue;
        if (FAILED(hr)) { cr.why = "프레임 받기 실패 " + HrStr(hr); break; }
        if (fi.LastPresentTime.QuadPart != 0 && r) {
            ID3D11Texture2D *tx = nullptr;
            if (SUCCEEDED(r->QueryInterface(__uuidof(ID3D11Texture2D), (void **)&tx)) && tx) {
                if (st[k]) ctx->CopySubresourceRegion(st[k], 0, 0, 0, 0, tx, 0, &box);
                tx->Release();
                times.push_back(fi.LastPresentTime.QuadPart);
                if (k > 0) cr.accum += (int)fi.AccumulatedFrames;  // 첫 장 앞에 쌓인 건 뺌
                k++;
            }
        }
        SafeRel(r);
        dup->ReleaseFrame();
    }
    if (holdScan) Key(holdScan, false);
    if (full && st[n]) {
        D3D11_BOX fb = {(UINT)std::max<LONG>(0, ox), (UINT)std::max<LONG>(0, oy), 0, (UINT)std::max<LONG>(0, ox) + fw, (UINT)std::max<LONG>(0, oy) + fh, 1};
        for (int tries = 0; tries < 40; tries++) {
            DXGI_OUTDUPL_FRAME_INFO fi; IDXGIResource *r = nullptr;
            if (FAILED(dup->AcquireNextFrame(50, &fi, &r))) continue;
            bool got = false;
            if (fi.LastPresentTime.QuadPart != 0 && r) {
                ID3D11Texture2D *tx = nullptr;
                if (SUCCEEDED(r->QueryInterface(__uuidof(ID3D11Texture2D), (void **)&tx)) && tx) { ctx->CopySubresourceRegion(st[n], 0, 0, 0, 0, tx, 0, &fb); tx->Release(); got = true; }
            }
            SafeRel(r);
            dup->ReleaseFrame();
            if (got) break;
        }
    }
    cr.frames = k;
    if (times.size() >= 2) {
        LARGE_INTEGER f; QueryPerformanceFrequency(&f);
        double mn = 1e9, mx = 0;
        for (size_t i = 1; i < times.size(); i++) { double d = (times[i] - times[i - 1]) * 1000.0 / f.QuadPart; mn = std::min(mn, d); mx = std::max(mx, d); }
        cr.spanMs = (times.back() - times.front()) * 1000.0 / f.QuadPart;
        cr.avgMs = cr.spanMs / (times.size() - 1);
        cr.minMs = mn; cr.maxMs = mx;
    }
    // 밝기 기준: 첫 장에서 밝은 쪽 99.5% 값을 흰색으로 (HDR 바탕화면이면)
    float expo = 1.0f;
    auto convert = [&](ID3D11Texture2D *t, UINT w, UINT h, std::vector<uint8_t> &bgr, bool decideExpo) -> bool {
        D3D11_MAPPED_SUBRESOURCE m;
        if (FAILED(ctx->Map(t, 0, D3D11_MAP_READ, 0, &m))) return false;
        bgr.resize((size_t)w * h * 3);
        if (bpp == 8) {
            if (decideExpo) {
                std::vector<float> lum;
                for (UINT y = 0; y < h; y += 4) {
                    const uint16_t *row = (const uint16_t *)((const uint8_t *)m.pData + (size_t)y * m.RowPitch);
                    for (UINT x = 0; x < w; x += 4) {
                        float r = HalfToFloat(row[x * 4]), g = HalfToFloat(row[x * 4 + 1]), b = HalfToFloat(row[x * 4 + 2]);
                        lum.push_back(0.2126f * r + 0.7152f * g + 0.0722f * b);
                    }
                }
                if (!lum.empty()) {
                    std::sort(lum.begin(), lum.end());
                    float hi = lum[(size_t)(lum.size() * 0.995)];
                    expo = hi > 0.01f ? 1.0f / hi : 1.0f;
                }
            }
            for (UINT y = 0; y < h; y++) {
                const uint16_t *row = (const uint16_t *)((const uint8_t *)m.pData + (size_t)y * m.RowPitch);
                uint8_t *o = &bgr[(size_t)y * w * 3];
                for (UINT x = 0; x < w; x++) {
                    o[x * 3 + 2] = LinToSrgb8(HalfToFloat(row[x * 4]) * expo);
                    o[x * 3 + 1] = LinToSrgb8(HalfToFloat(row[x * 4 + 1]) * expo);
                    o[x * 3 + 0] = LinToSrgb8(HalfToFloat(row[x * 4 + 2]) * expo);
                }
            }
        } else {
            for (UINT y = 0; y < h; y++) {
                const uint8_t *row = (const uint8_t *)m.pData + (size_t)y * m.RowPitch;
                uint8_t *o = &bgr[(size_t)y * w * 3];
                for (UINT x = 0; x < w; x++) { o[x * 3] = row[x * 4]; o[x * 3 + 1] = row[x * 4 + 1]; o[x * 3 + 2] = row[x * 4 + 2]; }
            }
        }
        ctx->Unmap(t, 0);
        return true;
    };
    std::vector<uint8_t> bgr;
    int saved = 0;
    for (int i = 0; i < k; i++) {
        if (!st[i] || !convert(st[i], cw, ch, bgr, i == 0)) continue;
        std::wstring nm = std::wstring(prefix) + L"_" + std::to_wstring(i / 10) + std::to_wstring(i % 10) + L".png";
        if (i < saveMax && SavePng(nm, bgr.data(), cw, ch)) saved++;
        else if (i >= saveMax) saved++;
        if (keep) keep->push_back(bgr);
    }
    if (k && !saved) cr.why += " (PNG 저장 실패)";
    if (keepW) *keepW = cw;
    if (keepH) *keepH = ch;
    if (full && st[n] && convert(st[n], fw, fh, bgr, false)) {
        std::wstring nm = std::wstring(prefix) + L"_창전체.png";
        if (!SavePng(nm, bgr.data(), fw, fh)) LOG("창 전체 그림 저장 실패");
    }
    for (auto t : st) SafeRel(t);
    SafeRel(dup); SafeRel(ctx); SafeRel(dev);
    return cr;
}

#include "sr.inc"
#include "fsr.inc"
#include "hdr.inc"
#include "stutter.inc"
#include "tmdump.inc"
#include "assets.inc"
#include "engine.inc"   // 14단계: 엔진 성능 향상 (설정 탭 항목이 씀)
#include "settings_ui.inc"
