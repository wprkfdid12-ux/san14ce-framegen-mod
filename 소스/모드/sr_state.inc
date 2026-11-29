// 8단계 상태 (fg.inc 앞부분에서 포함 — 감시 함수가 씀)
struct SrApi {
    PFun_slDLSSGetOptimalSettings *getOpt = nullptr;
    PFun_slDLSSSetOptions *setOpt = nullptr;
    PFun_slDLSSGetState *getState = nullptr;
    PFun_slEvaluateFeature *evaluate = nullptr;
    PFun_slFreeResources *freeRes = nullptr;
};
static SrApi g_sra;

struct SrState {
    bool loaded = false;           // sl.dlss.dll 를 스트림라인에 실음
    bool supported = false;
    std::string why;
    // 크기
    UINT rw = 0, rh = 0, ow = 0, oh = 0;
    bool upscale = false;
    sl::DLSSMode mode = sl::DLSSMode::eOff;
    std::string modeName = "끔";
    UINT optW = 0, optH = 0;
    bool optSet = false;
    sl::DLSSMode setMode = sl::DLSSMode::eOff;
    UINT setOw = 0, setOh = 0;
    int setPreset = -1;            // 12단계 R6: 스트림라인에 건 모델 (g_srPresetWant 값)
    DXGI_FORMAT gameFmt = DXGI_FORMAT_UNKNOWN, unormFmt = DXGI_FORMAT_UNKNOWN;
    // 자원
    ID3D12Resource *out12 = nullptr;   // DLSS 결과 (O, 글자 없음) = 프레임 생성의 글자 없는 화면
    DXGI_FORMAT outFmt = DXGI_FORMAT_UNKNOWN;
    bool resOk = false, resTried = false;
    std::string resWhy;
    ID3D12QueryHeap *qh = nullptr;
    ID3D12Resource *tsRb = nullptr;
    // 이번 프레임
    bool armed = false;      // 이번 프레임은 흔들기·DLSS 할 생각 (넘긴 뒤 정함)
    bool frameDone = false;  // 이번 프레임 DLSS 끝 (넘기기 때 합치기)
    float vx = 0, vy = 0;    // 이번 프레임 흔들기 (게임 그림 점 단위, 오른쪽·아래가 +)
    uint32_t phase = 0, phases = 8;
    float bias = 0;
    // 카메라 행렬 흔들기
    float vpCur[16] = {};    // 이번 카메라 행렬 (게임이 쓴 그대로)
    float vpJit[16] = {};    // 흔든 행렬
    bool vpOk = false, jitReady = false;
    // 통계
    uint64_t runs = 0, evalFail = 0, skipped = 0, composed = 0, stretched = 0;
    uint64_t cbShadow = 0, cbPatched = 0, cbPatchedCam = 0, cbOtherSize = 0;
    uint64_t smpClones = 0, smpSwitch = 0;
    int lastEval = 0, lastTag = 0, lastConst = 0;
    double gpuMsSum = 0;
    uint32_t gpuMsN = 0;
    uint32_t logged = 0;
};
static SrState g_sr;
static std::atomic<int> g_srRunWant{1};   // 0 이면 DLSS 없이 그냥 키움 (시험의 '지금 방식' 비교용)
static std::atomic<int> g_srDlaaWant{0};  // 게임 해상도 = 출력일 때 DLAA
static std::atomic<int> g_srPresetWant{0};  // 12단계 R6: DLSS 화질(모델) (0 자동 = 엔비디아 권장, 1 가볍게 K, 2 선명하게 M, 3 더 선명하게 L)
static std::atomic<int> g_srJitWant{1};
static std::atomic<int> g_srBiasWant{1};
static std::atomic<int> g_srCasPct{0};    // 선명화 0~100 (0 = 안 함)
static std::atomic<int> g_srSignX{-1}, g_srSignY{-1};  // DLSS 에 알리는 흔들기 방향 (시험이 맞춰 저장)
static std::atomic<int> g_srRecheck{0};    // 화면판 크기 다시 보기 요청 (12단계 설정 창도 씀)
static bool g_srOff = false;              // SAN14_DLSS\sr_off.txt 가 있으면 8단계 전부 끔
static int g_smpMode = 0;                 // 0 그대로, 1 3D 밉 낮춤
