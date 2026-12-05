// =============================================================================================
// S14-R24: 턴 시간 나눠 보기 — 순이 바뀌는 날(평균 3.6초, 게임 시간의 55%)이 어디에 쓰이는지 잼. 시험판(자동 시험)에서만.
//  1) 매 프레임 상태 목록을 보고 시간을 순 처리·전략(세력 사이)·컴퓨터 세력 차례·내 차례·날짜 진행·그 밖으로 나눔 (순마다 한 줄)
//  2) 컴퓨터 세력 생각(4403E0 = 세력 하나의 판단표 전체, 순마다 세력당 한 번, 작업 큐 스레드에서 돎 — 대도서관 ai/schedule.md):
//     벽시계 시간과 그 스레드가 실제로 쓴 CPU 시간, 동시에 몇 개가 도는지
//  3) 길찾기(185710 경유점 묶음, 186950 한도, 184D60 한 구간 A*, 9DA10 이동 비용 묻기): 횟수·시간, 부르는 함수별·스레드별·때별
//  4) 전략 화면 들어가기(44BAD0)·그 안 거점 평가(B6CF0)·내 차례 화면 들어가기(44C340) 시간
//  걸기: 타이틀(세이브 보호 거는 그 프레임)에서 한 번 — 이때는 이 함수들이 안 돎. 다른 모드가 첫머리에 jmp 를 걸어 뒀으면 이어 붙임.
//  모든 인자를 8개까지 그대로 넘김(실수 인자는 없는 함수들 — 대도서관 모양 확인).
// =============================================================================================
static const uintptr_t kTpAiJob = 0x4403E0, kTpAiJob2 = 0x440B30, kTpPath = 0x185710, kTpPathLim = 0x186950, kTpAstar = 0x184D60, kTpMoveCost = 0x9DA10,
                       kTpStratEnter = 0x44BAD0, kTpBaseEval = 0xB6CF0, kTpUserEnter = 0x44C340;
typedef int64_t (*Tp8)(int64_t, int64_t, int64_t, int64_t, int64_t, int64_t, int64_t, int64_t);
enum { TPF_AI, TPF_AI2, TPF_PATH, TPF_PATHLIM, TPF_ASTAR, TPF_MOVECOST, TPF_STRAT, TPF_BASE, TPF_USER, TPF_N };
static const char *const kTpFnName[TPF_N] = {"컴퓨터 세력 생각 (4403E0)", "위임 군단 다시 생각 (440B30)", "길찾기 경유점 묶음 (185710)", "한도 있는 길찾기 (186950)",
                                             "길찾기 한 구간 A* (184D60)", "이동 비용 묻기 (9DA10)", "전략 화면 들어가기 (44BAD0)", "그 안 순 시작 거점 평가 (B6CF0)",
                                             "내 차례 화면 들어가기 (44C340)"};
static const uintptr_t kTpFnRva[TPF_N] = {kTpAiJob, kTpAiJob2, kTpPath, kTpPathLim, kTpAstar, kTpMoveCost, kTpStratEnter, kTpBaseEval, kTpUserEnter};
static IHook g_tpHook[TPF_N];
static Tp8 o_tp[TPF_N];
static bool g_tpTried = false;
enum { TPB_TURN, TPB_STRAT, TPB_AI, TPB_USER, TPB_PROG, TPB_OTHER, TPB_N };
static const char *const kTpBucketName[TPB_N] = {"순 처리", "전략 (세력 사이·화면 들어가기)", "컴퓨터 세력 차례", "내 차례", "날짜 진행", "그 밖 (사건·대화 등)"};
static std::atomic<int> g_tpBucket{TPB_OTHER};
enum { TPK_MAIN, TPK_AI, TPK_OTHER, TPK_N };
static const char *const kTpKindName[TPK_N] = {"계산 줄", "세력 생각 스레드", "그 밖 스레드"};
static thread_local int t_tpInAi = 0;
struct TpFnStat {
    std::atomic<uint64_t> n{0}, us{0}, mx{0}, cpuUs{0};
    std::atomic<uint64_t> kindN[TPK_N], kindUs[TPK_N], bucketN[TPB_N], bucketUs[TPB_N];
    std::atomic<uint64_t> abN[4], abUs[4], abCpu[4];   // R28: 순마다 번갈아 켤 때 설정별
};
static TpFnStat g_tpFn[TPF_N];
static std::atomic<int> g_tpAiLive{0}, g_tpAiLiveMax{0};
static std::atomic<uint64_t> g_tpAiOverlap{0};
// 길찾기 부르는 함수별
struct TpCaller { uint32_t fn; uint32_t which; uint64_t n, us, mx, targets, kindN[TPK_N], bucketN[TPB_N]; uint32_t slots, flags; uint64_t dupSame, dupDiff, dupUs; };
// R25: 세력 생각 하나 안에서 185710 이 같은 질문(부대·세력·시작·목적지·플래그)을 다시 받는지, 받으면 답(칸 수·비용·칸 목록)도 같은지 — 다시 쓰기 가능성
struct TpDupEnt { uint64_t key, res; };
static thread_local TpDupEnt *t_tpDup = nullptr;
static thread_local uint64_t *t_tpDist = nullptr;
static thread_local int t_tpPathDepth = 0;           // R29: 길찾기 함수 안 깊이
static thread_local uint64_t t_tpPathOuterUs = 0;    // R29: 이 스레드가 바깥 길찾기에 쓴 시간 합 (세력 생각 나눠 보기용)   // R28: 세력 생각 하나 동안 본 목적지 (목적지·개수·플래그·부대 있음)
static std::atomic<uint64_t> g_tpDistCalls[2], g_tpDistKeys[2];
static std::atomic<uint64_t> g_tpDupSeen{0}, g_tpDupSame{0}, g_tpDupDiff{0}, g_tpDupSameUs{0}, g_tpDupFull{0};
static SRWLOCK g_tpCallerLock = SRWLOCK_INIT;
static TpCaller g_tpCaller[512];
static int g_tpCallerN = 0;
static uint64_t g_tpCallerDrop = 0;
static uint32_t g_tpRaCacheKey[2048], g_tpRaCacheFn[2048];
// 순마다 한 줄
struct TpTurn { double s[TPB_N]; int aiInst, armies, aiJobs; double aiWall, aiCpu, pathUs, stratMs, userMs; int ab; };
static TpTurn g_tpTurn[600];
static int g_tpTurnN = 0;
static bool g_tpInTurn = false;   // 지금 순 하나를 세는 중 (CTurnState 가 처음 보인 때부터 다음 CTurnState 까지)
static int64_t g_tpLastQpc = 0;
static uint8_t *g_tpLastAiState = nullptr;
static double g_tpBucketTot[TPB_N];
static uint64_t g_tpBucketFrames[TPB_N];
static std::atomic<uint64_t> g_tpTurnAiJobs{0}, g_tpTurnAiWallUs{0}, g_tpTurnAiCpuUs{0}, g_tpTurnPathUs{0}, g_tpTurnStratUs{0}, g_tpTurnUserUs{0};

static inline int TpKind() {
    if (t_tpInAi) return TPK_AI;
    return GetCurrentThreadId() == g_loopLastTid ? TPK_MAIN : TPK_OTHER;
}
static inline uint64_t TpThreadCpuUs() {
    FILETIME c, e, k, u;
    if (!GetThreadTimes(GetCurrentThread(), &c, &e, &k, &u)) return 0;
    ULARGE_INTEGER a, b; a.LowPart = k.dwLowDateTime; a.HighPart = k.dwHighDateTime; b.LowPart = u.dwLowDateTime; b.HighPart = u.dwHighDateTime;
    return (a.QuadPart + b.QuadPart) / 10;
}
static inline void TpMax(std::atomic<uint64_t> &m, uint64_t v) {
    uint64_t o = m.load(std::memory_order_relaxed);
    while (v > o && !m.compare_exchange_weak(o, v, std::memory_order_relaxed)) {}
}
// R27: 실행 파일 밖에서 부른 건 DLL 마다 따로 셈 (R26b 에서 'FUN_140935E90' 으로 잘못 붙던 것 — 실제는 실행 파일 밖)
static SRWLOCK g_tpModLock = SRWLOCK_INIT;
static uintptr_t g_tpModBase[63];
static int g_tpModN = 0;
static uint32_t TpModIdx(uintptr_t a) {
    HMODULE h = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)a, &h) || !h) return 63;
    uintptr_t b = (uintptr_t)h;
    AcquireSRWLockShared(&g_tpModLock);
    for (int i = 0; i < g_tpModN; i++) if (g_tpModBase[i] == b) { ReleaseSRWLockShared(&g_tpModLock); return (uint32_t)i; }
    ReleaseSRWLockShared(&g_tpModLock);
    AcquireSRWLockExclusive(&g_tpModLock);
    int i = 0;
    for (; i < g_tpModN; i++) if (g_tpModBase[i] == b) break;
    if (i == g_tpModN && g_tpModN < 63) g_tpModBase[g_tpModN++] = b;
    ReleaseSRWLockExclusive(&g_tpModLock);
    return i < 63 ? (uint32_t)i : 63;
}
static std::string TpModName(uint32_t i) {
    if (i >= 63 || i >= (uint32_t)g_tpModN) return "[실행 파일 밖 — 모듈 모름]";
    wchar_t w[MAX_PATH] = {};
    GetModuleFileNameW((HMODULE)g_tpModBase[i], w, MAX_PATH);
    const wchar_t *nm = wcsrchr(w, L'\\'); nm = nm ? nm + 1 : w;
    char u[MAX_PATH * 3] = {};
    WideCharToMultiByte(CP_UTF8, 0, nm, -1, u, sizeof(u), nullptr, nullptr);
    return std::string("[") + u + "]";
}
static uint32_t TpCallerFn(void *ra) {   // 돌아갈 자리 → 부른 함수 시작(실행 파일 안이면 RVA, 밖이면 0x80000000 | DLL 번호)
    uintptr_t a = (uintptr_t)ra;
    if (a < g_exeBase || a >= g_exeBase + g_exeSize) return 0x80000000u | TpModIdx(a);
    uint32_t rva = (uint32_t)(a - g_exeBase), h = (rva * 2654435761u) >> 21;
    if (g_tpRaCacheKey[h] == rva) return g_tpRaCacheFn[h];
    DWORD64 ib = 0;
    PRUNTIME_FUNCTION rf = RtlLookupFunctionEntry(a, &ib, nullptr);
    uint32_t fn = (rf && ib == g_exeBase) ? rf->BeginAddress : rva;
    g_tpRaCacheFn[h] = fn; g_tpRaCacheKey[h] = rva;   // 짧은 경합은 다음에 다시 찾을 뿐
    return fn;
}
static void TpCallerAdd(uint32_t which, uint32_t fn, uint64_t us, int kind, int bucket, int64_t targets, int64_t flags, int64_t slot, int dup = 0) {
    AcquireSRWLockExclusive(&g_tpCallerLock);
    TpCaller *c = nullptr;
    for (int i = 0; i < g_tpCallerN; i++) if (g_tpCaller[i].fn == fn && g_tpCaller[i].which == which) { c = &g_tpCaller[i]; break; }
    if (!c && g_tpCallerN < 512) { c = &g_tpCaller[g_tpCallerN++]; memset(c, 0, sizeof(*c)); c->fn = fn; c->which = which; }
    if (c) {
        c->n++; c->us += us; if (us > c->mx) c->mx = us;
        if (targets > 0 && targets < 1000) c->targets += (uint64_t)targets;
        c->kindN[kind]++; c->bucketN[bucket]++;
        if (slot >= 0 && slot < 32) c->slots |= 1u << slot;
        c->flags |= (uint32_t)flags & 0xFFFF;
        if (dup == 1) { c->dupSame++; c->dupUs += us; } else if (dup == 2) c->dupDiff++;
    } else g_tpCallerDrop++;
    ReleaseSRWLockExclusive(&g_tpCallerLock);
}
static inline void TpFnAdd(int f, uint64_t us, int kind) {
    TpFnStat &s = g_tpFn[f];
    s.n.fetch_add(1, std::memory_order_relaxed); s.us.fetch_add(us, std::memory_order_relaxed); TpMax(s.mx, us);
    s.kindN[kind].fetch_add(1, std::memory_order_relaxed); s.kindUs[kind].fetch_add(us, std::memory_order_relaxed);
    int b = g_tpBucket.load(std::memory_order_relaxed);
    if (kind == TPK_AI) b = TPB_AI;
    s.bucketN[b].fetch_add(1, std::memory_order_relaxed); s.bucketUs[b].fetch_add(us, std::memory_order_relaxed);
    int ab = g_pfAB.load(std::memory_order_relaxed) & 3;
    s.abN[ab].fetch_add(1, std::memory_order_relaxed); s.abUs[ab].fetch_add(us, std::memory_order_relaxed);
}
template <int F>
static int64_t TpThunk(int64_t a, int64_t b, int64_t c, int64_t d, int64_t e, int64_t f, int64_t g, int64_t h) {
    void *ra = __builtin_return_address(0);
    bool ai = F == TPF_AI || F == TPF_AI2;
    int live = 0;
    uint64_t c0 = 0;
    if (ai) {
        t_tpInAi++;
        live = ++g_tpAiLive;
        int mx = g_tpAiLiveMax.load();
        while (live > mx && !g_tpAiLiveMax.compare_exchange_weak(mx, live)) {}
        if (live > 1) g_tpAiOverlap++;
        c0 = TpThreadCpuUs();
        if (!t_tpDup) t_tpDup = (TpDupEnt *)VirtualAlloc(nullptr, sizeof(TpDupEnt) * 16384, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        else memset(t_tpDup, 0, sizeof(TpDupEnt) * 16384);
        if (!t_tpDist) t_tpDist = (uint64_t *)VirtualAlloc(nullptr, 4096 * 8, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        else memset(t_tpDist, 0, 4096 * 8);
    }
    int kind = TpKind();
    const bool pathFn = F == TPF_PATH || F == TPF_PATHLIM || F == TPF_ASTAR || F == TPF_MOVECOST;
    if (pathFn) t_tpPathDepth++;
    int64_t t0 = Qpc();
    int64_t r = o_tp[F](a, b, c, d, e, f, g, h);
    uint64_t us = (uint64_t)(TicksMs(Qpc() - t0) * 1000.0);
    if (pathFn && --t_tpPathDepth == 0) t_tpPathOuterUs += us;   // R29: 바깥 길찾기만 (안에서 부른 길찾기는 겹쳐 세지 않음)
    TpFnAdd(F, us, kind);
    if (ai) {
        uint64_t cpu = TpThreadCpuUs() - c0;
        g_tpFn[F].cpuUs.fetch_add(cpu, std::memory_order_relaxed);
        g_tpFn[F].abCpu[g_pfAB.load(std::memory_order_relaxed) & 3].fetch_add(cpu, std::memory_order_relaxed);
        g_tpTurnAiJobs++; g_tpTurnAiWallUs += us; g_tpTurnAiCpuUs += cpu;
        --g_tpAiLive;
        t_tpInAi--;
        if (!t_tpInAi && t_tpDup) { VirtualFree(t_tpDup, 0, MEM_RELEASE); t_tpDup = nullptr; }
        if (!t_tpInAi && t_tpDist) { VirtualFree(t_tpDist, 0, MEM_RELEASE); t_tpDist = nullptr; }
    }
    if (F == TPF_PATH || F == TPF_PATHLIM) {   // 185710(결과, 문맥, 시작, 목적지 목록, 개수, 플래그, 슬롯[, 한도])
        g_tpTurnPathUs += us;
        int b2 = kind == TPK_AI ? TPB_AI : g_tpBucket.load(std::memory_order_relaxed);
        int dup = 0;
        if (F == TPF_PATH && kind == TPK_AI && t_tpDup && b && c >= 0) {
            auto fnv = [](uint64_t h, uint64_t v) { for (int k = 0; k < 8; k++) { h ^= (v >> (k * 8)) & 0xFF; h *= 1099511628211ull; } return h; };
            uint64_t key = 1469598103934665603ull;
            key = fnv(key, *(uint64_t *)b); key = fnv(key, *(uint64_t *)(b + 8)); key = fnv(key, (uint32_t)c); key = fnv(key, (uint64_t)f);
            int nt = (int)e; if (nt < 0 || nt > 5) nt = 0;
            key = fnv(key, (uint64_t)nt);
            for (int k = 0; k < nt && d; k++) key = fnv(key, ((uint32_t *)d)[k]);
            uint64_t res = fnv(1469598103934665603ull, (uint64_t)r);
            if (r && a) {
                int cnt = *(int32_t *)(a + 8), cost = *(int32_t *)(a + 0xC);
                res = fnv(fnv(res, (uint64_t)(uint32_t)cnt), (uint64_t)(uint32_t)cost);
                const uint32_t *cells = *(const uint32_t **)a;
                if (cells && cnt > 0 && cnt <= 1320) for (int k = 0; k < cnt; k++) res = fnv(res, cells[k]);
            }
            uint32_t h = (uint32_t)(key >> 20) & 16383;
            for (int k = 0; k < 32; k++, h = (h + 1) & 16383) {
                TpDupEnt &en = t_tpDup[h];
                if (!en.key) { en.key = key | 1; en.res = res; break; }
                if (en.key == (key | 1)) {
                    g_tpDupSeen++;
                    if (en.res == res) { g_tpDupSame++; g_tpDupSameUs += us; dup = 1; } else { g_tpDupDiff++; en.res = res; dup = 2; }
                    break;
                }
                if (k == 31) g_tpDupFull++;
            }
        }
        uint32_t cfn = TpCallerFn(ra);
        TpCallerAdd(F, cfn, us, kind, b2, e, f, g, dup);
        // R28: 같은 목적지를 여러 출발점에서 묻는지 — 목적지 하나에서 거꾸로 한 번 퍼지는 거리표(한 번에 여러 출발점)로 바꿀 값어치가 있나
        if (kind == TPK_AI && t_tpDist && d && (int)e >= 1 && (int)e <= 5) {
            int w = -1;
            if (F == TPF_PATHLIM && cfn == 0xAF520) w = 0;                 // 조건 '경로 비용 ≤ n'
            else if (F == TPF_PATH && (cfn & 0x80000000u)) w = 1;         // 실행 파일 밖(맵 확장)
            if (w >= 0) {
                uint64_t key = (uint64_t)((uint32_t *)d)[0] | ((uint64_t)((uint32_t)e & 7) << 32) | ((uint64_t)((uint32_t)f & 0xFFFF) << 35) |
                               ((b && *(int64_t *)b) ? (1ull << 51) : 0) | ((uint64_t)w << 52) | (1ull << 63);
                g_tpDistCalls[w]++;
                uint32_t hh = (uint32_t)((key * 0x9E3779B97F4A7C15ull) >> 52) & 4095;
                for (int k = 0; k < 64; k++, hh = (hh + 1) & 4095) {
                    if (t_tpDist[hh] == key) break;
                    if (!t_tpDist[hh]) { t_tpDist[hh] = key; g_tpDistKeys[w]++; break; }
                }
            }
        }
    } else if (F == TPF_MOVECOST) {
        TpCallerAdd(F, TpCallerFn(ra), us, kind, kind == TPK_AI ? TPB_AI : g_tpBucket.load(std::memory_order_relaxed), 1, 0, -1);
    }
    if (F == TPF_STRAT) g_tpTurnStratUs += us;
    if (F == TPF_USER) g_tpTurnUserUs += us;
    return r;
}
static const void *const kTpThunk[TPF_N] = {(void *)TpThunk<0>, (void *)TpThunk<1>, (void *)TpThunk<2>, (void *)TpThunk<3>, (void *)TpThunk<4>,
                                            (void *)TpThunk<5>, (void *)TpThunk<6>, (void *)TpThunk<7>, (void *)TpThunk<8>};
// ---- R29: 세력 생각(4403E0) 안 나눠 보기 — 동시 생각을 어떻게 할지 정하려고 어느 부분이 시간을 먹는지 잼 (시험 때만)
//  4403E0 안의 부름 자리(E8 call)만 바꿔 우리 중계로 돌림 → 원래 함수 주소를 그대로 부르므로 다른 모드가 그 함수 머리에 걸었어도 그대로 거침.
//  (CombatAI·Convenience 등 모드팩 계열 표에 D4D00·D4D70·D4DE0·D4E20 주소가 있어 함수 머리는 안 건드림)
struct TpSubSite { uint32_t site, target; const char *name; };
static const TpSubSite kTpSub[] = {
    {0x440441, 0xC1840, "세력마다 ① (C1840)"},  {0x440455, 0xD4DE0, "세력마다 ② (D4DE0)"},   {0x4404C2, 0xC1790, "군단마다 ① (C1790)"},
    {0x4404D2, 0xD4D70, "군단마다 ② (D4D70)"},  {0x44058F, 0x22BB50, "도시마다 목록 (22BB50)"}, {0x44079D, 0xD4E20, "도시마다 (D4E20)"},
    {0x4407A9, 0x224B80, "도시 부대 목록 (224B80)"}, {0x440840, 0xB9920, "부대마다 ① (B9920)"},  {0x440858, 0xD41C0, "부대마다 ② (D41C0)"},
    {0x440868, 0xC1740, "부대마다 ③ (C1740)"},  {0x440878, 0xD4D00, "부대마다 ④ (D4D00)"},   {0x440888, 0xD4C40, "부대마다 ⑤ (D4C40)"},
    {0x440A96, 0xD4C80, "군단 끝 (D4C80)"},     {0x440ADE, 0xD4CC0, "세력 끝 (D4CC0)"},      {0x440AFB, 0xB2D30, "세력 생각 마지막 (B2D30)"},
};
static const int kTpSubN = (int)(sizeof(kTpSub) / sizeof(kTpSub[0]));
struct TpSubStat { std::atomic<uint64_t> n{0}, us{0}, pathUs{0}, cpuUs{0}; };
static TpSubStat g_tpSub[16];
static int g_tpSubOk = 0;
static std::string g_tpSubBad;
template <int I>
static int64_t TpSubThunk(int64_t a, int64_t b, int64_t c, int64_t d, int64_t e, int64_t f, int64_t g, int64_t h) {
    uint64_t p0 = t_tpPathOuterUs, c0 = TpThreadCpuUs();
    int64_t t0 = Qpc();
    int64_t r = ((Tp8)(g_exeBase + kTpSub[I].target))(a, b, c, d, e, f, g, h);
    uint64_t us = (uint64_t)(TicksMs(Qpc() - t0) * 1000.0);
    TpSubStat &st = g_tpSub[I];
    st.n.fetch_add(1, std::memory_order_relaxed); st.us.fetch_add(us, std::memory_order_relaxed);
    st.pathUs.fetch_add(t_tpPathOuterUs - p0, std::memory_order_relaxed); st.cpuUs.fetch_add(TpThreadCpuUs() - c0, std::memory_order_relaxed);
    return r;
}
static void *const kTpSubThunk[15] = {(void *)TpSubThunk<0>, (void *)TpSubThunk<1>, (void *)TpSubThunk<2>, (void *)TpSubThunk<3>, (void *)TpSubThunk<4>,
                                      (void *)TpSubThunk<5>, (void *)TpSubThunk<6>, (void *)TpSubThunk<7>, (void *)TpSubThunk<8>, (void *)TpSubThunk<9>,
                                      (void *)TpSubThunk<10>, (void *)TpSubThunk<11>, (void *)TpSubThunk<12>, (void *)TpSubThunk<13>, (void *)TpSubThunk<14>};
static void TpSubInstall() {
    for (int i = 0; i < kTpSubN && i < 15; i++) {
        std::string how;
        if (EngPatchCall(kTpSub[i].site, kTpSub[i].target, kTpSubThunk[i], how)) g_tpSubOk++;
        else g_tpSubBad += " " + how;
    }
    LOG("14단계 세력 생각 나눠 보기(R29): %d/%d 자리 걸음%s", g_tpSubOk, kTpSubN, g_tpSubBad.empty() ? "" : (" · 못 건 것" + g_tpSubBad).c_str());
}
// ---- R31: 순 단계 78 '세계 정리'(FUN_14042AE20 → FUN_1403271F0) 안 나눠 보기 — R30 에서 순마다 평균 0.22초·가장 김 1.5초
//  FUN_1403271F0 은 세계의 표 43개를 돌며 물건마다 칸 7(FUN_14031ED34 = vt+0x38)을 부르고, 끝에 목록에서 몇 가지를 빼냄(FUN_14021A350).
//  부르는 자리(E8) 43곳 + 빼내기 1곳을 우리 중계로 → 표마다 시간. 원래 함수 주소를 그대로 부르므로 결과는 같음 (시험 때만)
static const uint32_t kTp78Site[43] = {0x327233, 0x327257, 0x32727B, 0x3272A3, 0x3272C7, 0x3272EB, 0x327308, 0x327333, 0x327353, 0x327377, 0x327394,
                                       0x3273B8, 0x3273D5, 0x3273F9, 0x327416, 0x32743A, 0x327457, 0x327475, 0x327494, 0x3274BB, 0x3274E3, 0x327508,
                                       0x327523, 0x327547, 0x327564, 0x327583, 0x3275A3, 0x3275B9, 0x3275E3, 0x327603, 0x327623, 0x327643, 0x327663,
                                       0x327687, 0x3276A4, 0x3276C3, 0x3276E3, 0x327703, 0x327723, 0x327743, 0x327763, 0x327783, 0x3277A3};
static const uint32_t kTp78Tab[43] = {0x6CAF0, 0x7E838, 0xDD38, 0xE0D0, 0x78CF8, 0x73958, 0xDF30, 0x77428, 0xDED8, 0x79118, 0xE270,
                                      0x77B18, 0x78168, 0x79E90, 0x79210, 0x6DA98, 0x7DD18, 0x73A50, 0x78D50, 0x80880, 0x784F8, 0x7F7E0,
                                      0x78490, 0xDC20, 0xDC80, 0x774D0, 0x73860, 0x7F8D8, 0x83A98, 0x83C20, 0x84BC8, 0x84D60, 0x84DA0,
                                      0x85250, 0x85898, 0x85990, 0x85A20, 0x85A48, 0x85A90, 0x85DB8, 0x85DF0, 0x85E28, 0x85F20};
struct Tp78Stat { std::atomic<uint64_t> n{0}, us{0}, mx{0}; };
static Tp78Stat g_tp78[44];   // 43 = 빼내기
static int g_tp78Ok = 0;
typedef int64_t (*Tp4)(int64_t, int64_t, int64_t, int64_t);
static inline void Tp78Add(int i, uint64_t us) {
    Tp78Stat &t = g_tp78[i];
    t.n.fetch_add(1, std::memory_order_relaxed); t.us.fetch_add(us, std::memory_order_relaxed);
    uint64_t m = t.mx.load(std::memory_order_relaxed);
    while (us > m && !t.mx.compare_exchange_weak(m, us)) {}
}
static int64_t Tp78Vt7(int64_t a, int64_t b, int64_t c, int64_t d) {
    uint32_t site = (uint32_t)((uintptr_t)__builtin_return_address(0) - 5 - g_exeBase);
    int lo = 0, hi = 42, idx = -1;
    while (lo <= hi) { int m = (lo + hi) / 2; if (kTp78Site[m] == site) { idx = m; break; } if (kTp78Site[m] < site) lo = m + 1; else hi = m - 1; }
    int64_t t0 = Qpc();
    int64_t r = ((Tp4)(g_exeBase + 0x31ED34))(a, b, c, d);
    if (idx >= 0) Tp78Add(idx, (uint64_t)(TicksMs(Qpc() - t0) * 1000.0));
    return r;
}
static int64_t Tp78Rm(int64_t a, int64_t b, int64_t c, int64_t d) {
    int64_t t0 = Qpc();
    int64_t r = ((Tp4)(g_exeBase + 0x21A350))(a, b, c, d);
    Tp78Add(43, (uint64_t)(TicksMs(Qpc() - t0) * 1000.0));
    return r;
}
static void Tp78Install() {
    std::string bad;
    for (int i = 0; i < 43; i++) { std::string how; if (EngPatchCall(kTp78Site[i], 0x31ED34, (void *)Tp78Vt7, how)) g_tp78Ok++; else bad += " " + how; }
    { std::string how; if (EngPatchCall(0x327963, 0x21A350, (void *)Tp78Rm, how)) g_tp78Ok++; else bad += " " + how; }
    LOG("14단계 세계 정리 나눠 보기(R31): %d/44 자리 걸음%s", g_tp78Ok, bad.empty() ? "" : (" · 못 건 것" + bad).c_str());
}
static void TpInstall() {   // 타이틀에서 한 번 (계산 줄)
    if (g_tpTried || !g_exeOk) return;
    g_tpTried = true;
    std::string ok, bad;
    for (int f = 0; f < TPF_N; f++) {
        IHook &h = g_tpHook[f];
        h.name = kTpFnName[f];
        if (InstallInline(h, (void *)(g_exeBase + kTpFnRva[f]), (void *)kTpThunk[f])) {
            o_tp[f] = (Tp8)h.tramp;
            ok += Fmt(" %llX(%s)", (unsigned long long)kTpFnRva[f], h.how.c_str());
        } else bad += Fmt(" %llX(%s)", (unsigned long long)kTpFnRva[f], h.how.c_str());
    }
    LOG("14단계 턴 시간 재기(R24): 걸음%s%s%s", ok.c_str(), bad.empty() ? "" : " · 못 건 것", bad.c_str());
    TpSubInstall();
    Tp78Install();
}
static void TpTurnClose() {
    if (!g_tpInTurn || g_tpTurnN >= 600) return;
    TpTurn &t = g_tpTurn[g_tpTurnN];
    t.armies = g_pfArmies.load();
    t.aiJobs = (int)g_tpTurnAiJobs.exchange(0); t.aiWall = g_tpTurnAiWallUs.exchange(0) / 1e6; t.aiCpu = g_tpTurnAiCpuUs.exchange(0) / 1e6;
    t.pathUs = (double)g_tpTurnPathUs.exchange(0); t.stratMs = g_tpTurnStratUs.exchange(0) / 1000.0; t.userMs = g_tpTurnUserUs.exchange(0) / 1000.0;
    g_tpTurnN++;   // R29: 켬·끔 표시는 순을 열 때 붙임(t.ab) — R28 은 닫을 때 붙여서 순마다 반대로 적혔음(순 첫날에 이미 다음 순 값으로 바뀐 뒤라)
}
static bool g_tpPrevTurn = false;
static void TpFrame(uint8_t **stk, int n, int64_t now) {   // 자동 시험 진행 중 매 프레임 (계산 줄)
    double dt = g_tpLastQpc ? TicksMs(now - g_tpLastQpc) / 1000.0 : 0.0;
    g_tpLastQpc = now;
    int b = TPB_OTHER;
    uint8_t *ai = nullptr;
    bool turn = false;
    for (int i = n - 1; i >= 0; i--) {   // 맨 위에서부터 처음 아는 상태가 이 프레임의 몫
        uint8_t *s = stk[i];
        int k = -1;
        if (PfIsState(s, "COtherStrategyState")) { k = TPB_AI; if (!ai) ai = s; }
        else if (PfIsState(s, "CUserStrategyState")) k = TPB_USER;
        else if (PfIsState(s, "CTurnState")) { k = TPB_TURN; turn = true; }
        else if (PfIsState(s, "CStrategyState")) k = TPB_STRAT;
        else if (PfIsState(s, "CProgressState")) k = TPB_PROG;
        if (k >= 0 && b == TPB_OTHER) b = k;
    }
    if (turn && !g_tpPrevTurn) {   // 새 순: CTurnState 가 새로 나타남
        TpTurnClose();
        if (g_tpTurnN < 600) { memset(&g_tpTurn[g_tpTurnN], 0, sizeof(TpTurn)); g_tpTurn[g_tpTurnN].ab = g_pfAB.load() & 3; g_tpInTurn = true; }
        else g_tpInTurn = false;
    }
    g_tpPrevTurn = turn;
    g_tpBucket.store(b, std::memory_order_relaxed);
    g_tpBucketTot[b] += dt; g_tpBucketFrames[b]++;
    if (g_tpInTurn && g_tpTurnN < 600) {
        TpTurn &t = g_tpTurn[g_tpTurnN];
        t.s[b] += dt;
        if (ai && ai != g_tpLastAiState) t.aiInst++;
    }
    g_tpLastAiState = ai;
}
static std::string TpReport() {
    std::string r = "\r\n[턴 시간 나눠 보기 (R24) — 순이 바뀌는 날이 어디에 쓰이나]\r\n";
    double tot = 0; for (int i = 0; i < TPB_N; i++) tot += g_tpBucketTot[i];
    if (tot <= 0) return r + "  · 기록 없음\r\n";
    r += "  전체 시간 중:";
    for (int i = 0; i < TPB_N; i++) r += Fmt(" %s %.1f초(%.0f%%)%s", kTpBucketName[i], g_tpBucketTot[i], 100.0 * g_tpBucketTot[i] / tot, i + 1 < TPB_N ? " ·" : "");
    r += "\r\n";
    // 순마다 (첫 순·마지막 순은 덜 셌을 수 있어 뺌)
    int a = 1, z = g_tpTurnN - 1;
    auto avgRow = [&](int lo, int hi, const char *label, int abOnly = -1) {
        int k = 0; TpTurn s = {};
        for (int i = a; i < z; i++) {
            const TpTurn &t = g_tpTurn[i];
            if (t.armies < lo || t.armies > hi) continue;
            if (abOnly >= 0 && t.ab != abOnly) continue;
            k++;
            for (int j = 0; j < TPB_N; j++) s.s[j] += t.s[j];
            s.aiInst += t.aiInst; s.aiJobs += t.aiJobs; s.aiWall += t.aiWall; s.aiCpu += t.aiCpu; s.pathUs += t.pathUs; s.stratMs += t.stratMs; s.userMs += t.userMs;
        }
        if (!k) { r += Fmt("  · %s: 순 없음\r\n", label); return; }
        double bound = s.s[TPB_TURN] + s.s[TPB_STRAT] + s.s[TPB_AI] + s.s[TPB_USER] + s.s[TPB_OTHER];
        r += Fmt("  · %s (순 %d번) 순 하나 평균: 날짜 진행 %.2f초 · 순 경계 %.2f초 = 순 처리 %.2f + 전략 %.2f + 컴퓨터 세력 %.2f + 내 차례 %.2f + 그 밖 %.2f\r\n", label, k,
                 s.s[TPB_PROG] / k, bound / k, s.s[TPB_TURN] / k, s.s[TPB_STRAT] / k, s.s[TPB_AI] / k, s.s[TPB_USER] / k, s.s[TPB_OTHER] / k);
        r += Fmt("      컴퓨터 세력 차례 %.1f번 (한 번 %.0fms) · 세력 생각 %.1f번, 벽시계 합 %.2f초, 그 스레드가 실제 쓴 CPU 합 %.2f초 · 길찾기 합 %.2f초 · 전략 화면 들어가기 %.0fms · 내 차례 화면 들어가기 %.0fms\r\n",
                 (double)s.aiInst / k, s.aiInst ? 1000.0 * s.s[TPB_AI] / s.aiInst : 0.0, (double)s.aiJobs / k, s.aiWall / k, s.aiCpu / k, s.pathUs / 1e6 / k, s.stratMs / k, s.userMs / k);
    };
    avgRow(-1000000, 1000000, "모든 순");
    avgRow(-1000000, 59, "부대 60개 아래");
    avgRow(60, 89, "부대 60~89개");
    avgRow(90, 1000000, "부대 90개 이상");
    if (g_pfAltOnOff) {   // R28 → R38: 같은 판 안에서 순마다 4가지 번갈아 — 판 순서·온도 차이 없이 비교
        r += "  같은 판 안 번갈아 (순마다 E10 끔 ↔ 켬):\r\n";
        for (int a = 2; a < 4; a++) avgRow(-1000000, 1000000, kPfAbName[a], a);
        for (int a = 2; a < 4; a++) {
            avgRow(-1000000, 59, (std::string(kPfAbName[a]) + " · 부대 60개 아래").c_str(), a);
            avgRow(60, 1000000, (std::string(kPfAbName[a]) + " · 부대 60개 이상").c_str(), a);
        }
        for (int f : {TPF_AI, TPF_PATHLIM, TPF_PATH, TPF_ASTAR, TPF_MOVECOST}) {
            const TpFnStat &st = g_tpFn[f];
            r += Fmt("    · %s 한 번:", kTpFnName[f]);
            for (int a = 0; a < 4; a++) r += Fmt(" %s %.3fms (%llu번)%s", a == 0 ? "끔" : a == 1 ? "기존" : a == 2 ? "+E11" : "모두", st.abN[a].load() ? st.abUs[a].load() / 1000.0 / st.abN[a].load() : 0.0,
                                                 (unsigned long long)st.abN[a].load(), a < 3 ? " /" : "");
            r += "\r\n";
        }
    }
    // 함수별
    r += "  함수별 (모든 스레드):\r\n";
    for (int f = 0; f < TPF_N; f++) {
        const TpFnStat &s = g_tpFn[f];
        uint64_t n = s.n.load();
        r += Fmt("  · %s: %s", kTpFnName[f], g_tpHook[f].on ? "" : ("못 걺 — " + g_tpHook[f].how + " ").c_str());
        if (!n) { r += "안 불림\r\n"; continue; }
        r += Fmt("%llu번, 합 %.2f초, 한 번 평균 %.2fms, 가장 김 %.0fms", (unsigned long long)n, s.us.load() / 1e6, s.us.load() / 1000.0 / n, s.mx.load() / 1000.0);
        if (f == TPF_AI || f == TPF_AI2)
            r += Fmt(", 그 스레드가 실제 쓴 CPU %.2f초 (%.0f%%)", s.cpuUs.load() / 1e6, s.us.load() ? 100.0 * s.cpuUs.load() / s.us.load() : 0.0);
        r += "\r\n      누가:";
        for (int k = 0; k < TPK_N; k++) if (s.kindN[k].load()) r += Fmt(" %s %llu번 %.2f초", kTpKindName[k], (unsigned long long)s.kindN[k].load(), s.kindUs[k].load() / 1e6);
        r += " · 언제:";
        for (int k = 0; k < TPB_N; k++) if (s.bucketN[k].load()) r += Fmt(" %s %llu번 %.2f초", kTpBucketName[k], (unsigned long long)s.bucketN[k].load(), s.bucketUs[k].load() / 1e6);
        r += "\r\n";
    }
    {
        const char *nm[2] = {"조건 '경로 비용 ≤ n'(AF520 → 186950)", "맵 확장 쪽 길찾기(실행 파일 밖 → 185710)"};
        for (int w = 0; w < 2; w++) {
            uint64_t n = g_tpDistCalls[w].load(), k = g_tpDistKeys[w].load();
            r += Fmt("  · %s: 세력 생각 안에서 %llu번, 세력 생각마다 다른 목적지 %llu곳 → 목적지 하나에 평균 %.1f번 (높을수록 목적지에서 거꾸로 한 번 퍼지는 거리표가 이득)\r\n",
                     nm[w], (unsigned long long)n, (unsigned long long)k, k ? (double)n / k : 0.0);
        }
    }
    if (g_tpSubOk) {   // R29
        uint64_t jobs = g_tpFn[TPF_AI].n.load(), jobUs = g_tpFn[TPF_AI].us.load(), sum = 0;
        r += Fmt("  세력 생각(4403E0) 안 나눠 보기 — 세력 생각 %llu번, 한 번 평균 %.1fms (안의 부분끼리는 겹치지 않음, 길찾기는 그 부분 안에 든 시간):\r\n",
                 (unsigned long long)jobs, jobs ? jobUs / 1000.0 / jobs : 0.0);
        for (int i = 0; i < kTpSubN && i < 16; i++) {
            uint64_t n = g_tpSub[i].n.load(), us = g_tpSub[i].us.load(), pu = g_tpSub[i].pathUs.load(), cu = g_tpSub[i].cpuUs.load();
            sum += us;
            if (!n) continue;
            r += Fmt("  · %s: %llu번, 세력 생각 한 번에 %.2fms (%.0f%%) · 그 안 길찾기 %.2fms · CPU %.0f%%\r\n", kTpSub[i].name, (unsigned long long)n,
                     jobs ? us / 1000.0 / jobs : 0.0, jobUs ? 100.0 * us / jobUs : 0.0, jobs ? pu / 1000.0 / jobs : 0.0, us ? 100.0 * cu / us : 0.0);
        }
        r += Fmt("  · 위에 안 든 나머지(목록 돌기·잠금·작은 부름): 세력 생각 한 번에 %.2fms (%.0f%%)\r\n", jobs && jobUs > sum ? (jobUs - sum) / 1000.0 / jobs : 0.0,
                 jobUs && jobUs > sum ? 100.0 * (jobUs - sum) / jobUs : 0.0);
    }
    if (g_tp78Ok) {   // R31
        uint64_t tot = 0; for (int i = 0; i < 44; i++) tot += g_tp78[i].us.load();
        r += Fmt("  순 단계 78 세계 정리 안 나눠 보기 — 표 43개 칸 7 + 빼내기, 합 %.2f초 (표마다 합 큰 순 12개):\r\n", tot / 1e6);
        std::vector<int> ix; for (int i = 0; i < 44; i++) if (g_tp78[i].n.load()) ix.push_back(i);
        std::sort(ix.begin(), ix.end(), [](int x, int y) { return g_tp78[x].us.load() > g_tp78[y].us.load(); });
        int k = 0;
        for (int i : ix) {
            if (k++ >= 12) break;
            uint64_t n = g_tp78[i].n.load(), us = g_tp78[i].us.load();
            if (i == 43) r += Fmt("  · 목록에서 빼내기 (FUN_14021A350): %llu번, 합 %.2f초, 한 번 평균 %.3fms, 가장 김 %.1fms\r\n", (unsigned long long)n, us / 1e6, us / 1000.0 / n, g_tp78[i].mx.load() / 1000.0);
            else r += Fmt("  · 표 +0x%05X (자리 %06X): %llu번, 합 %.2f초, 한 번 평균 %.3fms, 가장 김 %.1fms\r\n", kTp78Tab[i], kTp78Site[i], (unsigned long long)n, us / 1e6, us / 1000.0 / n, g_tp78[i].mx.load() / 1000.0);
        }
    }
    r += Fmt("  · 컴퓨터 세력 생각이 동시에 돈 최대 개수 %d, 다른 생각과 겹쳐 시작한 번 %llu\r\n", g_tpAiLiveMax.load(), (unsigned long long)g_tpAiOverlap.load());
    r += Fmt("  · 세력 생각 안 185710 같은 질문 다시 받음 %llu번 — 답도 같음 %llu번(그 시간 %.2f초), 답이 달라짐 %llu번, 표가 차서 못 셈 %llu번\r\n", (unsigned long long)g_tpDupSeen.load(),
             (unsigned long long)g_tpDupSame.load(), g_tpDupSameUs.load() / 1e6, (unsigned long long)g_tpDupDiff.load(), (unsigned long long)g_tpDupFull.load());
    // 길찾기 부르는 함수
    AcquireSRWLockShared(&g_tpCallerLock);
    std::vector<TpCaller> v(g_tpCaller, g_tpCaller + g_tpCallerN);
    uint64_t drop = g_tpCallerDrop;
    ReleaseSRWLockShared(&g_tpCallerLock);
    std::sort(v.begin(), v.end(), [](const TpCaller &x, const TpCaller &y) { return x.us > y.us; });
    r += Fmt("  길찾기·이동 비용을 부른 함수 (합 큰 순 25개%s):\r\n", drop ? Fmt(", 표가 차서 못 센 %llu번", (unsigned long long)drop).c_str() : "");
    for (size_t i = 0; i < v.size() && i < 25; i++) {
        const TpCaller &c = v[i];
        std::string nm = (c.fn & 0x80000000u) ? TpModName(c.fn & 0x3F) : Fmt("FUN_%09llX", (unsigned long long)(0x140000000ull + c.fn));
        r += Fmt("  · %s → %s: %llu번, 합 %.2f초, 한 번 %.2fms, 가장 김 %.0fms", nm.c_str(), c.which == TPF_PATH ? "185710" : c.which == TPF_PATHLIM ? "186950" : "9DA10",
                 (unsigned long long)c.n, c.us / 1e6, c.n ? c.us / 1000.0 / c.n : 0.0, c.mx / 1000.0);
        if (c.which != TPF_MOVECOST) r += Fmt(", 목적지 평균 %.1f곳, 슬롯 %X, 플래그 %X", c.n ? (double)c.targets / c.n : 0.0, c.slots, c.flags);
        if (c.dupSame || c.dupDiff) r += Fmt(", 같은 질문·같은 답 %llu번(%.2f초)·답 달라짐 %llu번", (unsigned long long)c.dupSame, c.dupUs / 1e6, (unsigned long long)c.dupDiff);
        r += " ·";
        for (int k = 0; k < TPK_N; k++) if (c.kindN[k]) r += Fmt(" %s %llu", kTpKindName[k], (unsigned long long)c.kindN[k]);
        r += " ·";
        for (int k = 0; k < TPB_N; k++) if (c.bucketN[k]) r += Fmt(" %s %llu", kTpBucketName[k], (unsigned long long)c.bucketN[k]);
        r += "\r\n";
    }
    // 순마다 처음 몇 줄 (흐름 보기)
    r += "  순마다 (처음 12번 · 날짜 진행/순 처리/전략/컴퓨터 세력/내 차례/그 밖 초 · 세력 차례 수 · 세력 생각 벽시계/CPU 초 · 부대):\r\n";
    for (int i = 0; i < g_tpTurnN && i < 12; i++) {
        const TpTurn &t = g_tpTurn[i];
        r += Fmt("    %2d: %.2f / %.2f / %.2f / %.2f / %.2f / %.2f · %d · %.2f / %.2f · %d\r\n", i, t.s[TPB_PROG], t.s[TPB_TURN], t.s[TPB_STRAT], t.s[TPB_AI], t.s[TPB_USER], t.s[TPB_OTHER],
                 t.aiInst, t.aiWall, t.aiCpu, t.armies);
    }
    return r;
}
