// ======================================================================================
// 14단계 — 게임 엔진 성능 향상 (성능만, 화질은 안 건드림 — 2026-12-02 YOO)
//
//  · 모든 개선은 그래픽 탭 설정 항목. 끄면 원작과 똑같이 돎. 11월 5일판 실행 파일에서만 켜짐.
//  · 성능 시험(perf.inc)은 순마다 g_engAB 를 0/1 로 바꿔 한 번 실행으로 개선 끔·켬을 같이 잼.
//
//  E1 공용 잠금 회전 대기 (eng_lock) — 기드라(11월 5일판)
//     게임 메모리 할당기: FUN_1403f90e0(할당)·FUN_1403f9170(해제)이 할당기 객체(FUN_1403fddb0, exe+0x27D4060)의
//       잠금 exe+0x27D40C8 을 모든 할당·해제마다 잡음 (InitializeCriticalSection — 회전 없음)
//     목록 풀: 목록 만들기·지우기(FUN_140018d50·FUN_1400186d0 등, 1만8천 곳)가 exe+0x27D4108 잠금을 잡음 (exe+0x27D4100 이 켜졌을 때)
//     세력 AI 스레드(FUN_14044dd30 이 띄움)와 다음 칸 스레드(FUN_14017bed0 'UpdateNextHexIDThread' — 부대마다 경로 다시 만들기
//       FUN_140303ea0)가 프레임과 따로 돌면서 이 두 잠금을 쉬지 않고 잡았다 놓음 → 게임 계산 줄은 잠들었다 깨기를 반복하고,
//       윈도우 잠금은 순서를 지키지 않아 늦게 깬 쪽이 계속 밀림 → 부대가 많을수록 프레임 멈칫이 길어짐
//       (R13b 멈칫 표본: 해제 FUN_1403F9170 포함 27%, 목록 지우기 FUN_1400186D0 16%, ntdll 69%)
//     고침: 두 잠금에 회전 수 4000 (윈도우 힙과 같은 값) — 잠깐 기다릴 때 잠들지 않고 그 자리에서 잡음.
//       게임 코드·계산·순서는 하나도 안 바뀜 (잠금 구조체의 회전 수 칸만 씀). 끄면 원래 값으로 되돌림.
//
//  E2 순 처리 한 프레임 일 시간 (eng_slice) — 기드라(11월 5일판)
//     순 처리·차례 화면 단계 기계(FUN_14042fdc0)·날짜 기계(FUN_14044dee0)·FUN_14044cec0·FUN_140508270 은
//       일을 조각조각 하면서 조각 사이마다 FUN_1403350c0(시작 시각, 지금)으로 "이번 프레임 몫을 다 썼나"를 봄.
//       몫 = 게임 프레임 설정이 60이면 11ms, 30이면 22ms (mov edi,0x16 / mov edi,0xb 두 곳)
//     게임 계산 줄은 그 일을 작업 스레드에 맡기고 끝날 때까지 기다림 → 순 처리 프레임 = 몫 11ms + 그 밖 약 5ms
//       = 약 16.7ms = 진짜 60 (R16 순 처리 평균 59.9 와 맞음) → 프레임 생성 기준 120 에 딱 걸림
//     고침: 몫을 줄임 (두 즉시값의 낮은 바이트 1개씩만 씀). 일의 양·순서·결과는 그대로, 더 여러 프레임에 나눠 할 뿐
//       대가: 순 처리가 끝나기까지 걸리는 시간이 조금 늘 수 있음 (성능 시험이 순 한 번 걸린 시간을 A/B 로 잼)
//     R17 시험: DllMain 때 함수 머리를 읽어 "원작과 다름"으로 잘못 판단해 안 걸림(실행 파일 코드가 아직 안 풀렸던 것으로 봄)
//       → R18: 게임이 뜬 뒤 1초마다 다시 봄, 끝까지 다르면 그 바이트를 기록에 남김
//
//  E3 순 시작 무거운 계산을 화면과 따로 (eng_async) — 기드라(11월 5일판)
//     R17 측정: 순마다 단계 기계(FUN_14042fdc0, 처리기 표 exe+0x1A64050)의 단계 하나가 한 번에 40~100ms (78 세계 정리 100ms·
//       48 이벤트 평가 66ms·39 거점 수입 45ms·36 병참 42ms·75 인기도 39ms), 달·해 첫 순엔 0.5~1.6초짜리도 있음 →
//       단계는 작업 스레드에서 돌지만 계산 줄이 끝나길 기다리므로(FUN_140573040) 그동안 화면이 멈춤
//     게임 엔진에 원래 있는 '작업이 잠시 비키기' 장치를 그대로 씀:
//       비키기 FUN_140574750(상태): 수 FUN_140575870(exe+0x1A652C0,-1,0) → 칸(상태+0x50) +0x78 멈춤 표시=1 → 끝 신호(칸+0x60) 켬 → 다시 시작 신호 기다림
//       풀기 FUN_1405746f0(상태): 수 +1 → 멈춤 표시=0 → 끝 신호 끔 (자식 장면이 끝날 때 계산 줄이 부름)
//       계산 줄은 멈춤 표시가 켜진 상태의 작업을 건너뛰고 다음 프레임을 그림
//     고침: 무거운 단계에 들어갈 때 비키기의 앞 절반(표시·신호)만 하고 단계는 그 자리(작업 스레드)에서 계속 → 끝나면 풀기 + 다시 시작 기다림
//       그동안 계산 줄은 상태 관리자(FUN_140573040)를 통째로 건너뜀 → 상태 요청 목록·다른 상태 작업이 단계와 겹치지 않음
//       단계 안에서 게임이 스스로 비키기(장면 띄우기 등)를 부르면 그 순간 원래 방식으로 돌아감(우리 따로 하기 끝)
//     조건: 맨 위 상태가 CTurnState 이고 작업 스레드에서 돌 때만. 아니면 원래대로. 켠 채 튕기면 다음부터 저절로 끔.
// ======================================================================================
static const uintptr_t kEngAllocCs = 0x27D40C8, kEngListCs = 0x27D4108;
static const ULONG_PTR kEngSpin = 4000;
static std::atomic<int> g_engLockWant{0};   // E1 — 2026-12-02 R15·R16 시험: 효과 없음(게임 잠금은 원래 회전 2000이 켜져 있었고, 잠든 횟수 하루 0~7번) → 설정 항목에서 빼고 늘 끔
static std::atomic<int> g_engAB{0x1FF};        // 성능 시험 번갈아 켜기 — 비트 0: E2 몫, 1: E3 따로 하기, 2: E4 날짜 밀림, 4: E7 전략 화면 준비 따로, 5: E8 세력 차례 표시 빠르게, 6: E9 세력 넘어갈 때 기다림 줄이기, 7: E10 그리기 자료 올리기 빠르게 (평소 0xFF = 설정대로, 비트 3은 R28부터 안 씀)
static ULONG_PTR g_engCsOrig[2];
static bool g_engCsSeen[2];
static SRWLOCK g_engLock = SRWLOCK_INIT;
static inline bool EngOn(const std::atomic<int> &want) { return g_exeOk && want.load(std::memory_order_relaxed) && g_engAB.load(std::memory_order_relaxed); }
static CRITICAL_SECTION *EngCs(int i) { return (CRITICAL_SECTION *)(g_exeBase + (i ? kEngListCs : kEngAllocCs)); }
static bool EngCsReady(CRITICAL_SECTION *cs) { return Readable(cs, sizeof(*cs)) && cs->DebugInfo != nullptr; }
static int EngLockApply() {   // 돌려줌: 손댄(또는 이미 맞는) 잠금 수
    if (!g_exeOk) return 0;
    AcquireSRWLockExclusive(&g_engLock);
    bool on = EngOn(g_engLockWant);
    int n = 0;
    static const char *nm[2] = {"메모리 할당기", "목록 풀"};
    for (int i = 0; i < 2; i++) {
        CRITICAL_SECTION *cs = EngCs(i);
        if (!EngCsReady(cs)) continue;
        if (!g_engCsSeen[i]) {
            g_engCsOrig[i] = cs->SpinCount;
            g_engCsSeen[i] = true;
            LOG("14단계 엔진: %s 잠금 원래 회전 칸 %08llX (회전 수 %llu)", nm[i], (unsigned long long)g_engCsOrig[i], (unsigned long long)(g_engCsOrig[i] & 0x00FFFFFF));
        }
        ULONG_PTR want = on ? ((g_engCsOrig[i] & ~(ULONG_PTR)0x00FFFFFF) | kEngSpin) : g_engCsOrig[i];
        if (cs->SpinCount != want) InterlockedExchange64((volatile LONG64 *)&cs->SpinCount, (LONG64)want);
        n++;
    }
    ReleaseSRWLockExclusive(&g_engLock);
    return n;
}
// ---- E2
static const uintptr_t kEngSliceFn = 0x3350C0;
static const uint8_t kEngSliceHead[0x36] = {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x57, 0x48, 0x83, 0xEC, 0x20, 0x8B, 0xF2, 0x8B, 0xD9,
    0xBF, 0x16, 0x00, 0x00, 0x00, 0xE8, 0xD3, 0xBE, 0xCD, 0xFF, 0x48, 0x8B, 0xC8, 0xE8, 0x1B, 0x29, 0x60, 0x00, 0x0F, 0x2E, 0x05, 0x7C, 0xC8, 0x07, 0x01,
    0x7A, 0x07, 0x75, 0x05, 0xBF, 0x0B, 0x00, 0x00, 0x00, 0x2B};
static const int kEngSliceImm30 = 0x14, kEngSliceImm60 = 0x31;   // 바이트 위치 (원래 0x16, 0x0B)
static const int kEngSliceMs[4] = {0, 8, 5, 0};   // 끔(게임 기본) / 약하게 / 강하게 / 프레임 맞춤(R29 — 값은 g_engSliceFitMs)
// R29: R28 같은 판 번갈아 시험 — 강하게(5ms)를 순 첫날까지 쓰니 순 처리 프레임은 좋아졌지만(가장 느린 1% 16.0 → 20.1, 33ms 넘은 장 4.46% → 1.37%)
//  순 하나가 약 5% 늦어짐(날짜 진행 4.76 → 5.13초). → '프레임 맞춤': 계산 줄이 한 바퀴에 실제로 쓴 CPU 시간을 보고 몫을 4~11ms 사이에서 조절.
//  CPU 가 여유 있으면(그래픽카드가 느린 때 포함) 원작에 가깝게 빨리, CPU 가 꽉 차면 잘게 — 초당 60장(프레임 생성 켜면 120장)을 지킬 만큼만 나눔.
static std::atomic<int> g_engSliceFitMs{8};
static std::atomic<uint64_t> g_engFitFrames{0}, g_engFitMsSum{0}, g_engFitChanges{0}, g_engFitAtMin{0}, g_engFitAtMax{0};
static double g_engFitCpuEma = 0.0;
static std::atomic<int> g_engSliceWant{3};     // 설정 (끔·약하게·강하게) — R19: 기본 강하게 (R18b 시험: 보통 날 가장 느린 1% 47.5→52.5, 0.1% 26→39.5, 가장 긴 간격 242→28ms, 진행 속도 그대로)
static std::atomic<int> g_engSliceBench{-1};   // 성능 시험이 B 순에 쓸 값 (-1 = 설정 그대로) — 설정 파일엔 안 씀
static std::atomic<int> g_engSliceOk{-1};      // -1 아직 확인 안 함(또는 아직 다름 — 다시 봄), 0 끝까지 다름(안 건드림), 1 됨
static std::string g_engSliceSeen;              // 마지막으로 본 다른 바이트 (기록용)
static std::atomic<int> g_engSliceNow{0};      // 지금 쓰인 ms (0 = 게임 기본)
// R28: R27 시험에서 순 처리 동안 가장 느린 1%가 41 → 17로 돌아감 — 무거운 쪽이 순 첫날의 날짜 기계 일이었음 → 순 첫날도 줄인 몫.
// R27: 몫 함수(FUN_1403350C0)는 순 처리(CTurnState 단계 기계)만이 아니라 보통 날 날짜 기계(44DEE0)·부대 등장(44CEC0)도 씀.
//  R26b 비교 시험: 줄인 몫이 보통 날에도 걸려 부대 60~89개 때 순 하나의 날짜 진행 3.78 → 4.71초(+25%), 10분에 960 → 880일.
//  → 줄인 몫은 맨 위 상태가 CTurnState(순 처리)일 때만 쓰고, 그 밖엔 원작 값. 계산 줄 한 바퀴 직전(Hk_Loop)에 맨 위 상태를 보고 바뀔 때만 바이트를 씀.
static std::atomic<bool> g_engSliceInTurn{false};
static uint8_t *g_engTurnVt = nullptr;          // CTurnState 가상표 (처음 이름으로 확인한 뒤 주소로만 비교)
static bool EngSliceCheck(bool final = false) {
    int ok = g_engSliceOk.load();
    if (ok >= 0) return ok == 1;
    const uint8_t *f = (const uint8_t *)(g_exeBase + kEngSliceFn);
    bool same = Readable(f, sizeof(kEngSliceHead));
    if (same) for (size_t i = 0; i < sizeof(kEngSliceHead); i++) {
        if ((int)i == kEngSliceImm30 || (int)i == kEngSliceImm60) continue;   // 우리가 바꿔 둔 값이어도 맞게
        if (f[i] != kEngSliceHead[i]) { same = false; break; }
    }
    if (same) { g_engSliceOk = 1; LOG("14단계 엔진: 순 처리 몫 함수 확인됨"); return true; }
    std::string hex;
    if (Readable(f, sizeof(kEngSliceHead))) for (size_t i = 0; i < sizeof(kEngSliceHead); i++) hex += Fmt("%02X", f[i]);
    if (hex != g_engSliceSeen) { g_engSliceSeen = hex; LOG("14단계 엔진: 순 처리 몫 함수 머리가 원작과 다름 (지금 %s) — 다시 봄", hex.c_str()); }
    if (final) { g_engSliceOk = 0; LOG("14단계 엔진: 순 처리 몫 함수가 끝까지 원작과 달라(다른 모드가 고침?) 건드리지 않음"); }
    return false;
}
static void EngSliceApply() {
    if (!g_exeOk || !EngSliceCheck()) return;
    int b = g_engSliceBench.load();
    int sel = std::max(0, std::min(3, b >= 0 ? b : g_engSliceWant.load()));
    int ms = (sel && (g_engAB.load(std::memory_order_relaxed) & 1) && g_engSliceInTurn.load(std::memory_order_relaxed)) ? (sel == 3 ? g_engSliceFitMs.load() : kEngSliceMs[sel]) : 0;
    uint8_t want30 = ms ? (uint8_t)ms : 0x16, want60 = ms ? (uint8_t)ms : 0x0B;
    uint8_t *f = (uint8_t *)(g_exeBase + kEngSliceFn);
    if (f[kEngSliceImm30] == want30 && f[kEngSliceImm60] == want60) { g_engSliceNow = ms; return; }
    DWORD old;
    if (!VirtualProtect(f, 0x40, PAGE_EXECUTE_READWRITE, &old)) { LOG("14단계 엔진: 순 처리 몫 바꾸기 실패 (VirtualProtect %lu)", GetLastError()); return; }
    *(volatile uint8_t *)(f + kEngSliceImm30) = want30;   // 바이트 하나씩 — 다른 스레드가 이 함수를 도는 중이어도 옛 값·새 값 중 하나만 봄
    *(volatile uint8_t *)(f + kEngSliceImm60) = want60;
    VirtualProtect(f, 0x40, old, &old);
    FlushInstructionCache(GetCurrentProcess(), f, 0x40);
    g_engSliceNow = ms;
    static int s_logN = 0;
    if (++s_logN <= 4) LOG("14단계 엔진: 순 처리 한 프레임 몫 %s%s", ms ? Fmt("%dms (원작 60프레임 설정 11ms·30프레임 설정 22ms)", ms).c_str() : "원작대로",
                           s_logN == 4 ? " — 이 뒤로는 순 처리가 시작·끝날 때마다 바뀌어서 기록 안 함" : "");
}
static void EngSliceFit(bool turn) {   // R29 프레임 맞춤 — 계산 줄 한 바퀴의 CPU 시간(기다림 빼고)을 보고 몫을 1ms씩 조절
    static ULONG64 s_cyc = 0; static int64_t s_q0 = 0; static uint64_t s_t0 = 0; static double s_tscPerMs = 0.0; static int s_frame = 0;
    int b = g_engSliceBench.load();
    int sel = b >= 0 ? b : g_engSliceWant.load();
    if (sel != 3 || !(g_engAB.load(std::memory_order_relaxed) & 1)) { s_cyc = 0; return; }   // 프레임 맞춤이 아닐 땐 아무것도 안 잼
    ULONG64 cyc = 0;
    if (!QueryThreadCycleTime(GetCurrentThread(), &cyc)) return;
    ULONG64 dc = s_cyc ? cyc - s_cyc : 0;
    s_cyc = cyc;
    if (s_tscPerMs <= 0.0) {   // 한 번만: 시간 기준 맞추기 (0.5초 동안 TSC 가 몇 번 도는지)
        int64_t q = Qpc(); uint64_t t = __rdtsc();
        if (!s_q0) { s_q0 = q; s_t0 = t; return; }
        double ms = TicksMs(q - s_q0);
        if (ms < 500.0) return;
        s_tscPerMs = (double)(t - s_t0) / ms;
        LOG("14단계 엔진: 프레임 맞춤 시간 기준 %.0f 회/ms", s_tscPerMs);
        return;
    }
    if (!turn || !dc) return;
    double cpu = (double)dc / s_tscPerMs;
    if (cpu > 200.0) return;   // 불러오기 등 한 번 튐
    g_engFitCpuEma = g_engFitCpuEma > 0.0 ? g_engFitCpuEma * 0.75 + cpu * 0.25 : cpu;
    int cur = g_engSliceFitMs.load(), want = cur;
    if (++s_frame & 1) {
        if (g_engFitCpuEma > 14.5 && cur > 4) want = cur - 1;          // 초당 60장(16.7ms) 넘을 듯 → 잘게
        else if (g_engFitCpuEma < 11.5 && cur < 11) want = cur + 1;    // 여유 → 원작(11ms) 쪽으로
    }
    g_engFitFrames.fetch_add(1, std::memory_order_relaxed); g_engFitMsSum.fetch_add((uint64_t)cur, std::memory_order_relaxed);
    if (cur <= 4) g_engFitAtMin.fetch_add(1, std::memory_order_relaxed);
    if (cur >= 11) g_engFitAtMax.fetch_add(1, std::memory_order_relaxed);
    if (want != cur) { g_engSliceFitMs = want; g_engFitChanges.fetch_add(1, std::memory_order_relaxed); EngSliceApply(); }
}
static void EngSliceFrame() {   // 계산 줄, 한 바퀴 직전 — 맨 위 상태가 순 처리인지 보고 몫을 바꿈
    if (!g_exeOk || g_engSliceOk.load(std::memory_order_relaxed) != 1) return;
    const uint8_t *mgr = (const uint8_t *)(g_exeBase + 0x1B65100);   // 상태 관리자 (kEngMgr 와 같음)
    uint64_t n = *(const uint64_t *)(mgr + 0x10);
    uint8_t *const *arr = *(uint8_t *const *const *)(mgr + 0x20);
    bool turn = false;
    // S14-R33: 예전엔 매 프레임 Readable(VirtualQuery)을 두세 번 불렀음 — 게임 큰 힙 안 주소는 윈도우가 덩어리 크기를 매번 다시 세서
    //  한 번에 수 ms. R32 시험: 계산 줄 표본의 36%가 이 확인 안 (켬·끔 순 모두 똑같이 돌아 번갈아 비교로는 안 보였음).
    //  → 주소가 지난번에 확인한 것과 같으면 다시 묻지 않음 (계산 줄에서만 불리고, 관리자가 가리키는 동안은 살아 있는 객체). 바뀔 때만 확인.
    static uint8_t *const *s_arr = nullptr;
    static uint64_t s_arrN = 0;
    static uint8_t *s_top = nullptr;
    static uintptr_t s_g = 0;
    if (n && n <= 24 && arr) {
        bool arrOk = arr == s_arr && n <= s_arrN;
        if (!arrOk && Readable(arr, (size_t)n * 8)) { s_arr = arr; s_arrN = n; arrOk = true; }
        uint8_t *top = arrOk ? arr[n - 1] : nullptr;
        bool topOk = top && top == s_top;
        if (top && !topOk && Readable(top, 0x98)) { s_top = top; topOk = true; }
        if (topOk) {
            uint8_t *vt = *(uint8_t **)top;
            if (g_engTurnVt) turn = vt == g_engTurnVt;
            else if (!strncmp((const char *)top + 0x70, "CTurnState", 11)) { g_engTurnVt = vt; turn = true; }
            if (!turn && vt == (uint8_t *)(g_exeBase + 0x13D9700)) {   // R28: 날짜 기계(CProgressState)가 순 첫날(1·11·21일)을 하는 동안도
                uintptr_t w = *(const uintptr_t *)(g_exeBase + 0x2780F60), g = w ? *(const uintptr_t *)(w + 0x871E8) : 0;
                bool gOk = g && g == s_g;
                if (g && !gOk && Readable((void *)(g + 0x34), 4)) { s_g = g; gOk = true; }
                if (gOk) { int dd = *(const uint8_t *)(g + 0x37); turn = dd == 1 || dd == 11 || dd == 21; }
            }
        }
    }
    if (turn != g_engSliceInTurn.load(std::memory_order_relaxed)) {
        g_engSliceInTurn = turn;
        if (turn) { g_engSliceFitMs = 8; g_engFitCpuEma = 0.0; }
        EngSliceApply();
    }
    EngSliceFit(turn);
}
// ---- 공통: 시간 재기 · 성능 시험 집중 표본 표지 (값은 평소에도 쌓이지만 순마다 몇 번뿐이라 부담 없음 — 보고서는 성능 시험에서만)
struct PfTime { std::atomic<uint64_t> n{0}, us{0}, n33{0}, n100{0}; std::atomic<uint32_t> mx{0}; };
static inline void PfTimeAdd(PfTime &t, int64_t t0) {
    uint64_t us = (uint64_t)(TicksMs(Qpc() - t0) * 1000.0);
    t.n++; t.us += us; if (us >= 33000) t.n33++; if (us >= 100000) t.n100++;
    uint32_t m = t.mx.load();
    while (us > m && !t.mx.compare_exchange_weak(m, (uint32_t)std::min<uint64_t>(us, 0xFFFFFFFFu))) {}
}
static const int kPfSteps = 79;            // 순 시작 단계 수 (0..78 할 일, 79..157 조건)
typedef int64_t (*PFN_PfStep)(int64_t);
static PFN_PfStep g_pfStepOrig[kPfSteps * 2];
static PfTime g_pfStepT[kPfSteps * 2];
// 집중 표본 (R18): 무거운 곳 안에서 어느 함수가 시간을 먹나 — 0 계산 줄, 1 그 밖 스레드
enum { FOC_STRAT = 0, FOC_USTRAT, FOC_CURSOR, FOC_S48, FOC_S78, FOC_S36, FOC_S39, FOC_SLOW, FOC_HOLD, FOC_DAY, FOC_N };
static const char *const kFocName[FOC_N] = {"전략 화면 들어갈 때 (CStrategyState 칸 1, FUN_14044BAD0)", "내 차례 화면 들어갈 때 (CUserStrategyState 칸 1, FUN_14044C340)",
                                            "마우스 칸 정보 (매 프레임, FUN_14018D750 안 정보 공급자)", "순 단계 48 이벤트 평가 (FUN_14042ABC0)", "순 단계 78 세계 정리 (FUN_14042AE20)",
                                            "순 단계 36 병참 (FUN_140429050)", "순 단계 39 거점 수입 (FUN_140431820)",
                                            "그 밖 따로 하기 순 단계 (6·7·14·21·73·74·75·76·4 등 — R33)", "순 단계가 공용 목록 잠금을 기다릴 때 그 잠금을 쥔 스레드 (R33)",
                                            "날짜 기계가 한 번에 30ms 넘게 걸릴 때 — 30ms 지난 뒤 표본만 (보통 날 긴 프레임, R35)"};
static std::atomic<int64_t> g_pfDayEnter{0};   // R35: 날짜 기계 한 번이 시작된 때 (0 = 안 도는 중)
static std::atomic<uint32_t> g_pfFocTid[2];
static std::atomic<int> g_pfFocId[2] = {{-1}, {-1}};
static inline int PfFocSlot() { return GetCurrentThreadId() == g_loopLastTid ? 0 : 1; }
static inline int PfFocEnter(int id) {
    if (!g_pfMode.load(std::memory_order_relaxed) || id < 0) return -2;
    int sl = PfFocSlot();
    int prev = g_pfFocId[sl].load();
    g_pfFocTid[sl] = GetCurrentThreadId();
    g_pfFocId[sl] = id;
    return prev;
}
static inline void PfFocLeave(int prev) {
    if (prev == -2) return;
    g_pfFocId[PfFocSlot()] = prev;
}
static inline int PfFocOfStep(int i) { return i == 48 ? FOC_S48 : i == 78 ? FOC_S78 : i == 36 ? FOC_S36 : i == 39 ? FOC_S39 : -1; }
static inline int PfFocOfRunStep(int i) { int f = PfFocOfStep(i); return f >= 0 ? f : FOC_SLOW; }   // R33: 따로 하기 단계 모두 (78 말고 나머지는 한데 묶음)

// ---- E3
static const uintptr_t kEngStepTab = 0x1A64050, kEngMgr = 0x1B65100, kEngMgrUpd = 0x573040, kEngYieldFn = 0x574750, kEngUnpauseFn = 0x5746F0,
                       kEngCntFn = 0x575870, kEngCntObj = 0x1A652C0, kEngSigFn = 0x9359A0;
static const uint8_t kEngMgrHead[17] = {0x40, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x8D, 0x6C, 0x24, 0x90};
static const uint8_t kEngYieldHead[16] = {0x40, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x83, 0x79, 0x50, 0x00, 0x48, 0x8B, 0xD9, 0x74, 0x59};
static const uint8_t kEngUnpauseHead[16] = {0x40, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x83, 0x79, 0x50, 0x00, 0x48, 0x8B, 0xD9, 0x74, 0x49};
struct EngStepDef { int idx; uint32_t rva; };
//  무거운 단계 (R17 측정: 한 번 평균 10ms 넘거나 가장 김 100ms 넘은 할 일) — 표 칸이 이 원래 함수를 가리킬 때만
static const EngStepDef kEngAsyncDef[] = {{2, 0x429030}, {4, 0x42D870}, {6, 0x42D600}, {7, 0x429C70}, {14, 0x42ABA0}, {21, 0x429000}, {36, 0x429050},
                                          {39, 0x431820}, {48, 0x42ABC0}, {73, 0x42A110}, {74, 0x42A030}, {75, 0x42A0A0}, {76, 0x42A180}, {78, 0x42AE20}};
static std::atomic<int> g_engAsyncWant{1};      // 설정 (끔·켬) — R19: 기본 켬 (R18b 시험: 순 처리 가장 느린 1% 12.9→42.6, 33ms 넘은 장 7.3%→0.2%, 순 처리 시간 +10%)
static std::atomic<int> g_engAsyncBench{-1};    // 성능 시험이 쓸 값 (-1 = 설정대로) — 설정 파일엔 안 씀
static std::atomic<int> g_engAsyncOff{0};       // 1 = 지난번 켠 채 게임이 튕겨 저절로 끔
static std::atomic<int> g_engAsyncOk{-1};       // 걸기: -1 아직, 0 못 걺, 1 걺
static std::atomic<int> g_engAsyncActive{0};    // 지금 단계 하나를 화면과 따로 하는 중
static std::atomic<uint32_t> g_engAsyncTid{0};
static std::atomic<int> g_engAsyncStep{-1};
static std::atomic<int> g_engInnerYield{0};
static std::atomic<int> g_engAsyncLight{1};       // R21: 따로 하는 동안 화면 쪽 상태 일 돌리기 (깜빡임 고침)
static std::atomic<uint64_t> g_engMgrSeq{0};      // R18b: 계산 줄이 상태 관리자에서 나온 횟수 (건너뛴 프레임 포함)
static std::atomic<uint64_t> g_engEndWaitSince{0}; // R18b: 따로 하기를 끝내고 다시 시작을 기다리기 시작한 때 (0 = 안 기다림)
static bool g_engAsyncStepOn[kPfSteps];
struct EngAsyncStat {
    std::atomic<uint64_t> runs{0}, inner{0}, skip{0}, sync{0}, refused[6]{}, light{0};
    std::atomic<uint64_t> usSum{0};
    std::atomic<uint32_t> usMax{0};
};
static EngAsyncStat g_engAsyncStat;
static const wchar_t *kEngAsyncOffFile = L"SAN14_DLSS\\엔진_따로하기_튕김.txt";
static inline bool EngAsyncOn() {
    if (!g_exeOk || g_engAsyncOk.load() != 1 || g_engAsyncOff.load()) return false;
    int b = g_engAsyncBench.load();
    int w = b >= 0 ? b : g_engAsyncWant.load();
    return w && (g_engAB.load(std::memory_order_relaxed) & 2);
}
typedef void (*PFN_EngYield)(int64_t);
typedef int64_t (*PFN_EngMgr)(int64_t, int64_t, int64_t, int64_t);
static PFN_EngYield o_engYield;
static PFN_EngMgr o_engMgr;
static IHook g_engHkYield, g_engHkMgr;
static inline void EngCnt(int d) { ((void (*)(void *, int, int))(g_exeBase + kEngCntFn))((void *)(g_exeBase + kEngCntObj), d, 0); }
struct EngAsyncCtx { uint8_t *st = nullptr, *slot = nullptr; HANDLE resumeEvt = nullptr; int64_t t0 = 0; uint64_t seq0 = 0; };
static bool EngAsyncBegin(int i, EngAsyncCtx &c) {   // 작업 스레드 (단계 기계 안)
    if (!EngAsyncOn() || !g_engAsyncStepOn[i]) return false;
    // R18b: 짧은 단계는 그냥 함 — 따로 하면 한 프레임을 더 쓰므로. 두 번 재 본 뒤 가장 김이 8ms 아래면 그냥 (한 번이라도 길어지면 그다음부터 따로)
    if (g_pfStepT[i].n.load() >= 2 && g_pfStepT[i].mx.load() < 8000) { g_engAsyncStat.refused[5]++; return false; }
    uint32_t tid = GetCurrentThreadId();
    if (tid == g_loopLastTid || g_engAsyncActive.load()) { g_engAsyncStat.refused[0]++; return false; }
    const uint8_t *mgr = (const uint8_t *)(g_exeBase + kEngMgr);
    uint64_t n = *(const uint64_t *)(mgr + 0x10);
    uint8_t *const *arr = *(uint8_t *const *const *)(mgr + 0x20);
    if (!n || n > 24 || !arr) { g_engAsyncStat.refused[1]++; return false; }
    uint8_t *st = arr[n - 1];   // 맨 위 상태가 순 시작 상태일 때만 (위에 다른 상태가 있으면 그 작업이 단계와 겹치므로)
    if (!st || strncmp((const char *)st + 0x70, "CTurnState", 11)) { g_engAsyncStat.refused[2]++; return false; }
    uint8_t *slot = *(uint8_t **)(st + 0x50);
    uint8_t *lock = slot ? *(uint8_t **)(slot + 0x10) : nullptr, *thr = slot ? *(uint8_t **)(slot + 0x8) : nullptr;
    if (!slot || !lock || !thr) { g_engAsyncStat.refused[3]++; return false; }
    CRITICAL_SECTION *cs = (CRITICAL_SECTION *)(lock + 0x10);
    EngCnt(-1);
    EnterCriticalSection(cs);
    bool ok = *(volatile int *)(slot + 0x78) == 0 && *(volatile int *)(slot + 0x58) == 0;
    uint64_t seq0 = g_engMgrSeq.load();   // 계산 줄은 지금 상태 관리자 안에서 이 작업을 기다리는 중 — 신호를 보고 나오면 이 값이 바뀜
    if (ok) {
        *(volatile int *)(slot + 0x78) = 1;   // 멈춤 표시 — 계산 줄은 이 상태 작업을 건너뜀
        g_engAsyncTid = tid; g_engInnerYield = 0; g_engAsyncStep = i; g_engAsyncActive = 1;
        ((void (*)(void *))(g_exeBase + kEngSigFn))(slot + 0x60);   // 끝 신호 — 기다리던 계산 줄이 깨어남
    }
    LeaveCriticalSection(cs);
    if (!ok) { EngCnt(1); g_engAsyncStat.refused[4]++; return false; }
    c.st = st; c.slot = slot; c.resumeEvt = *(HANDLE *)(thr + 0x20); c.t0 = Qpc(); c.seq0 = seq0;
    // R18c: 계산 줄이 표시를 보고 상태 관리자에서 나올 때까지 기다린 뒤, '지금 상태'(상태 관리자 +0x48, FUN_140572480 이 돌려줌)를 되살림
    //   계산 줄은 멈춤 표시를 보고 건너뛸 때 +0x48 을 0 으로 지움 — 원래는 그동안 단계가 안 돌지만, 따로 하기에선 단계가 계속 돌며
    //   이 값을 씀 (장면 띄우기·비키기의 부모 상태). R18b 시험: 통합패치 R43 장면 건너뛰기(SAN14_SceneSkip)가 턴 끝 결과 창을 띄우다
    //   "지금 상태 없음"으로 실패 → 작은 나레이션 창으로 대신함. 게임 자신의 비키기도 이 값을 쓰므로 반드시 되살려야 함
    for (int k = 0; g_engMgrSeq.load() == seq0; k++) { if (k < 64) SwitchToThread(); else Sleep(1); }
    *(uint8_t *volatile *)((uint8_t *)mgr + 0x48) = st;   // 계산 줄은 이제 상태 관리자를 건너뛰는 중이라 이 값을 안 건드림
    g_engAsyncStat.runs++;
    return true;
}
static void EngAsyncEnd(EngAsyncCtx &c) {   // 작업 스레드, 단계가 끝난 뒤
    uint64_t us = (uint64_t)(TicksMs(Qpc() - c.t0) * 1000.0);
    g_engAsyncStat.usSum += us;
    uint32_t m = g_engAsyncStat.usMax.load();
    while (us > m && !g_engAsyncStat.usMax.compare_exchange_weak(m, (uint32_t)std::min<uint64_t>(us, 0xFFFFFFFFu))) {}
    g_engAsyncStep = -1;
    if (g_engInnerYield.load()) {   // 단계 안에서 게임이 스스로 비킴 → 그때 원래 방식으로 돌아왔고, 계산 줄이 지금 이 작업을 기다리는 중
        EngCnt(1);                  // 우리가 시작 때 뺀 수만 되돌림
        g_engInnerYield = 0;
        return;
    }
    // R18b 고침: 계산 줄이 멈춤 표시를 '본 뒤'에만 풀기. 단계가 아주 짧으면(예: 첫해 자연사 판정) 계산 줄이 깨어 표시를 보기 전에
    //   풀어 버려서, 계산 줄은 끝 신호를 다시 기다리고 이쪽은 다시 시작을 기다리는 서로 기다림(멈춤)이 났음 (R18 시험, 202년 7월 1일)
    //   계산 줄이 상태 관리자에서 한 번 나왔다 = 표시를 보고 건너뛰었다 (끝 표시가 0이라 다른 길로는 못 나옴)
    for (int k = 0; g_engMgrSeq.load() == c.seq0; k++) { if (k < 64) SwitchToThread(); else Sleep(1); }
    ((void (*)(void *))(g_exeBase + kEngUnpauseFn))(c.st);   // 풀기 (게임 함수 그대로): 수 +1, 멈춤 표시 0, 끝 신호 끔
    g_engAsyncActive = 0;                                      // 계산 줄이 다음 프레임에 상태 관리자를 돌려 이 작업을 다시 시작함
    g_engEndWaitSince = GetTickCount64();
    WaitForSingleObject(c.resumeEvt, INFINITE);                // 비키기의 뒤 절반 — 원래 방식으로 돌아감
    g_engEndWaitSince = 0;
}
static void Eng_Yield(int64_t st) {   // FUN_140574750 — 단계 안에서 게임이 스스로 비킬 때
    if (g_engAsyncActive.load() && GetCurrentThreadId() == g_engAsyncTid.load()) {
        g_engInnerYield = 1;
        g_engAsyncActive = 0;   // 계산 줄이 상태 관리자를 다시 돌려 띄운 장면을 처리하게
        g_engAsyncStat.inner++;
    }
    o_engYield(st);
}
// R21: 따로 하는 동안에도 화면 쪽 상태 일(맨 위 순 시작 상태 아래 — CRootState·CMotorGameState·CGameState)은 매 프레임 돌림
//   R19 시험(YOO): 턴 진행 끝날 때 성·거점·2D 부대가 모두 깜빡임 — 상태 관리자를 통째로 건너뛰는 동안 CGameState 매 프레임 일
//   (FUN_14044d210: 화면 객체 프레임 갱신 400BF0, 부대 표시물 1CCCC0·유닛 관리자 1C84E0 등 인스턴싱 등록)이 멈춰 그 프레임엔 지도 물체가
//   안 그려졌음. 게임 일꾼 대신 계산 줄에서 같은 규칙(FUN_1405747f0: 칸 6 '바쁨'이 0이고 +0x68 이 0이면 +0x6c=3 뒤 칸 5)으로 부름.
//   상태 요청 목록 처리·맨 위 상태 일은 여전히 건너뜀 (단계와 겹치지 않게)
static void EngLightFrame(int64_t b, int64_t c, int64_t d) {
    uint8_t *mgr = (uint8_t *)(g_exeBase + kEngMgr);
    uint64_t n = *(uint64_t *)(mgr + 0x10);
    uint8_t **arr = *(uint8_t ***)(mgr + 0x20);
    if (!n || n > 24 || !arr) return;
    uint8_t *top = arr[n - 1];
    {   // FUN_140573040 이 상태 일을 돌리기 직전에 하는 화면 목록 처리 (원작 LAB_14057447b: FUN_140010f20()+0x18C 가 0이면 4065D0·4065C0)
        int64_t g = ((int64_t (*)())(g_exeBase + 0x10F20))();
        void *ui = *(void **)(g_exeBase + 0x27D5718);
        if (g && ui && *(int *)(g + 0x18C) == 0) { ((void (*)(void *))(g_exeBase + 0x4065D0))(ui); ((void (*)(void *))(g_exeBase + 0x4065C0))(ui); }
    }
    for (uint64_t i = 0; i + 1 < n; i++) {   // 맨 위(따로 하는 상태)는 뺌
        uint8_t *st = arr[i];
        if (!st || st == top) continue;
        void **vt = *(void ***)st;
        if (((int (*)(void *))vt[6])(st) != 0 || *(int *)(st + 0x68) != 0) continue;
        *(int *)(st + 0x6C) = 3;
        ((void (*)(void *, int64_t, int64_t, int64_t))vt[5])(st, b, c, d);
        g_engAsyncStat.light++;
    }
}
// R28: E6(세력 차례 빨리 넘기기)는 뺌 — R27 시험에서 상태 관리자를 더 돌린 게 10분에 49번뿐, 43번은 안 나감.
//  세력 사이 시간(순마다 0.7초)은 55·75프레임 어디서나 같아 프레임 낭비가 아니라 상태 바뀔 때의 화면 전환 기다림
//  (상태 칸 6 = FUN_1405727C0: +0x60 전환 패널·+0x6c 1/4 일 때 FUN_140871260·1408714C0 를 기다림)이었음.
static uint8_t *EngTopState() {
    const uint8_t *mgr = (const uint8_t *)(g_exeBase + kEngMgr);
    uint64_t n = *(const uint64_t *)(mgr + 0x10);
    uint8_t *const *arr = *(uint8_t *const *const *)(mgr + 0x20);
    if (!n || n > 24 || !arr || !Readable(arr + n - 1, 8)) return nullptr;
    uint8_t *top = arr[n - 1];
    return (top && Readable(top, 0x4F8)) ? top : nullptr;
}
// ---------------- E9 (R31): 세력 넘어갈 때 기다림 줄이기 — 같은 화면 안에서 이어서 처리
//  R30 시험: 화면 움직임 기다림(칸 6 '바쁨')은 컴퓨터 세력 차례에 한 번도 없었음(끈 순 0프레임) → 세력 사이 시간은 움직임이 아니라
//   '상태 바꾸기가 화면 1장에 하나씩'인 탓: 세력 생각 끝 → 꺼내기 요청(그 장 끝) → 다음 장에 꺼내기 + 전략 상태가 다음 세력 올리기 요청(끝)
//   → 다음 장에 올리기 + 세력 생각 맡기기. 세력마다 2장이 그냥 흘러감 (R29·R30: 세력마다 약 3장, 순마다 약 0.5초).
//  고침: 상태 관리자(FUN_140573040)가 돌아왔을 때 요청이 딱 하나 남아 있고 그게
//   (가) 맨 위 COtherStrategyState 의 꺼내기(종류 1) 또는 (나) 맨 위 CStrategyState 가 COtherStrategyState 를 올리는 것(종류 0)이고, 아무 상태도 바쁘지 않으면
//   같은 장 안에서 상태 관리자를 한 번 더 부름(최대 2번). 그때 전략 상태 아래 상태들(CRootState·CMotorGameState·CGameState)의 매 프레임 일은 건너뜀
//   (이 장에서 이미 했으므로 — 화면·카메라가 두 번 움직이지 않게). 내 차례 올리기·전략 끝 꺼내기·사건 창은 원작대로.
typedef int64_t (*PFN_Eng8)(int64_t, int64_t, int64_t, int64_t, int64_t, int64_t, int64_t, int64_t);
static const uintptr_t kEngVtStrat9 = 0x13DA3B8, kEngVtOther9 = 0x13DA440;
static std::atomic<int> g_engHopWant{1}, g_engHopOk{-1};
static std::string g_engHopWhy;
static std::atomic<bool> g_engChainSkipLower{false};
static std::atomic<bool> g_engStratWrapped{false};   // E7 이 CStrategyState 칸 5를 걸었나 (E9 의 중복 요청 막기가 그 칸을 씀)
static std::atomic<uint64_t> g_engChainPop{0}, g_engChainPush{0}, g_engChainBusy{0}, g_engChainLowerSkip{0};
static PFN_Eng8 o_engLowerUpd[4];
static void **g_engLowerVt[4];
static int g_engLowerN = 0;
static inline bool EngHopOn() { return g_exeOk && g_engHopOk.load(std::memory_order_relaxed) == 1 && g_engHopWant.load(std::memory_order_relaxed) && (g_engAB.load(std::memory_order_relaxed) & 64); }
template <int I>
static int64_t Eng_LowerUpd(int64_t a, int64_t b, int64_t c, int64_t d, int64_t e, int64_t f, int64_t g, int64_t h) {
    if (g_engChainSkipLower.load(std::memory_order_acquire)) { g_engChainLowerSkip.fetch_add(1, std::memory_order_relaxed); return 0; }
    return o_engLowerUpd[I](a, b, c, d, e, f, g, h);
}
static void *const kEngLowerThunk[4] = {(void *)Eng_LowerUpd<0>, (void *)Eng_LowerUpd<1>, (void *)Eng_LowerUpd<2>, (void *)Eng_LowerUpd<3>};
// 이어서 부른 상태 관리자가 (바쁨 등으로) 요청을 처리 못 했으면 맨 위 상태들이 같은 요청을 또 내지 않게 — 요청이 남아 있으면 칸 5를 건너뜀
static inline bool EngChainHold() {
    return g_engChainSkipLower.load(std::memory_order_acquire) && *(const volatile uint64_t *)(g_exeBase + 0x1B65100 + 0x30) != 0;
}
static PFN_Eng8 o_engOtherUpd = nullptr;
static int64_t Eng_OtherUpd(int64_t a, int64_t b, int64_t c, int64_t d, int64_t e, int64_t f, int64_t g, int64_t h) {   // COtherStrategyState 칸 5
    if (EngChainHold()) { g_engChainLowerSkip.fetch_add(1, std::memory_order_relaxed); return 0; }
    return o_engOtherUpd(a, b, c, d, e, f, g, h);
}
// 전략 상태 아래 상태들의 칸 5를 우리 함수로 (처음 컴퓨터 세력 차례를 볼 때 한 번) — 칸이 실행 파일 밖을 가리키면(다른 모드) 이 기능 끔
static bool EngChainLower(uint8_t *const *arr, int idx) {
    for (int i = 0; i < idx; i++) {
        void **vt = *(void ***)arr[i];
        if (!vt || !Readable(vt + 5, 8)) { g_engHopWhy = "아래 상태 가상표를 못 읽음"; return false; }
        bool done = false;
        for (int j = 0; j < g_engLowerN; j++) if (g_engLowerVt[j] == vt) done = true;
        if (done) continue;
        if (g_engLowerN >= 4) { g_engHopWhy = "아래 상태가 너무 많음"; return false; }
        void *cur = vt[5];
        if ((uintptr_t)cur < g_exeBase || (uintptr_t)cur >= g_exeBase + g_exeSize) { g_engHopWhy = "아래 상태 매 프레임 칸을 다른 모드가 바꿈(" + ModOf(cur) + ")"; return false; }
        void *o = nullptr;
        if (!PatchSlot(vt, 5, kEngLowerThunk[g_engLowerN], &o)) { g_engHopWhy = "칸 바꾸기 실패"; return false; }
        o_engLowerUpd[g_engLowerN] = (PFN_Eng8)o; g_engLowerVt[g_engLowerN] = vt; g_engLowerN++;
    }
    return true;
}
// 지금 남은 요청을 같은 장에서 처리해도 되나 — 1 꺼내기 · 2 올리기 · 0 안 됨
static int EngChainReady(int64_t mgrP) {
    const uint8_t *mgr = (const uint8_t *)mgrP;
    if (!mgr || mgrP != (int64_t)(g_exeBase + 0x1B65100)) return 0;
    if (*(const uint64_t *)(mgr + 0x30) != 1) return 0;                       // 요청 딱 하나
    const uint8_t *req = *(const uint8_t *const *)(mgr + 0x40);
    uint64_t n = *(const uint64_t *)(mgr + 0x10);
    uint8_t *const *arr = *(uint8_t *const *const *)(mgr + 0x20);
    if (!req || !arr || n < 2 || n > 24) return 0;
    const uint8_t *top = arr[n - 1];
    if (!top) return 0;
    const uint8_t *tvt = *(const uint8_t *const *)top;
    int kind = *(const int *)req;
    const uint8_t *ns = *(const uint8_t *const *)(req + 8);
    int what = 0;
    if (kind == 1 && !ns && tvt == (const uint8_t *)(g_exeBase + kEngVtOther9)) what = 1;
    else if (kind == 0 && ns && tvt == (const uint8_t *)(g_exeBase + kEngVtStrat9) && *(const uint8_t *const *)ns == (const uint8_t *)(g_exeBase + kEngVtOther9)) what = 2;
    if (!what) return 0;
    int idx = -1;   // 전략 상태 자리
    for (int i = (int)n - 1; i >= 0; i--) if (arr[i] && *(const uint8_t *const *)arr[i] == (const uint8_t *)(g_exeBase + kEngVtStrat9)) { idx = i; break; }
    if (idx < 1) return 0;
    if (g_engHopOk.load() < 0) {   // 처음: 아래 상태 칸 걸기 + 세력 생각 상태 칸 5
        bool ok = EngChainLower(arr, idx);
        if (ok && !g_engStratWrapped.load()) { ok = false; g_engHopWhy = "전략 화면 매 프레임 칸이 안 걸려 있음(전략 화면 멈칫 없애기가 못 걸림)"; }
        if (ok) {
            void **vo = (void **)(g_exeBase + kEngVtOther9);
            void *o = nullptr;
            if (vo[5] != (void *)(g_exeBase + 0x44DD30)) { ok = false; g_engHopWhy = "세력 생각 상태 매 프레임 칸을 다른 모드가 바꿈(" + ModOf(vo[5]) + ")"; }
            else if (!PatchSlot(vo, 5, (void *)Eng_OtherUpd, &o)) { ok = false; g_engHopWhy = "칸 바꾸기 실패"; }
            else o_engOtherUpd = (PFN_Eng8)o;
        }
        g_engHopOk = ok ? 1 : 0;
        LOG("14단계 엔진: 세력 넘어갈 때 기다림 줄이기(같은 화면 안에서 이어서) %s%s", ok ? "걺 — 아래 상태 " : "못 걺 → 끔 — ", ok ? Fmt("%d개", g_engLowerN).c_str() : g_engHopWhy.c_str());
        if (!ok) return 0;
        if (!EngHopOn()) return 0;
    } else {
        for (int i = 0; i < idx; i++) {   // 아래 상태가 바뀌었으면(새 상태) 그것도 걸어야 함 — 못 걸면 이번엔 안 함
            void **vt = *(void ***)arr[i];
            bool done = false;
            for (int j = 0; j < g_engLowerN; j++) if (g_engLowerVt[j] == vt) done = true;
            if (!done && !EngChainLower(arr, idx)) return 0;
        }
    }
    for (uint64_t i = 0; i < n; i++) {   // 아무 상태도 바쁘지 않을 때만 (원작이 다음 장에 할 때와 같은 조건)
        uint8_t *st = arr[i];
        if (!st) return 0;
        typedef int64_t (*PFN_Busy)(uint8_t *);
        PFN_Busy busy = *(PFN_Busy *)(*(uint8_t **)st + 0x30);
        if (busy(st)) { g_engChainBusy.fetch_add(1, std::memory_order_relaxed); return 0; }
    }
    return what;
}
static int64_t Eng_Mgr(int64_t a, int64_t b, int64_t c, int64_t d) {   // FUN_140573040 — 계산 줄, 매 프레임
    if (g_engAsyncActive.load(std::memory_order_acquire)) {
        g_engAsyncStat.skip++;
        if (g_engAsyncLight.load(std::memory_order_relaxed)) EngLightFrame(b, c, d);
        g_engMgrSeq++;
        return 0;
    }
    int64_t r = o_engMgr(a, b, c, d);
    g_engMgrSeq++;
    if (g_exeOk && g_engHopOk.load(std::memory_order_relaxed) != 0 && g_engHopWant.load(std::memory_order_relaxed) && (g_engAB.load(std::memory_order_relaxed) & 64)) {
        for (int k = 0; k < 2; k++) {   // E9: 같은 장 안에서 이어서 (꺼내기 → 다음 세력 올리기)
            int what = EngChainReady(a);
            if (!what || !EngHopOn()) break;
            g_engChainSkipLower.store(true, std::memory_order_release);
            o_engMgr(a, b, c, d);
            g_engChainSkipLower.store(false, std::memory_order_release);
            (what == 1 ? g_engChainPop : g_engChainPush).fetch_add(1, std::memory_order_relaxed);
        }
    }
    return r;
}
// S14-R32: 성능 시험일 때만 — 몸통(단계 함수 자체)의 벽시계·CPU 를 따로 잼 (따로 하기 넘겨받기 기다림·알림 창 기다림과 계산을 가름)
static void (*g_engStepRecFn)(int step, int64_t wallQ, int64_t bodyQ, uint64_t cyc, bool async) = nullptr;
static int64_t EngStepRun(int i, int64_t p) {
    int fo = PfFocEnter(PfFocOfRunStep(i));
    int64_t t0 = Qpc(), r;
    EngAsyncCtx c;
    bool meas = g_engStepRecFn && g_pfMode.load(std::memory_order_relaxed) == 2;
    bool as = EngAsyncBegin(i, c);
    ULONG64 c0 = 0, c1 = 0;
    int64_t b0 = 0, b1 = 0;
    if (meas) { QueryThreadCycleTime(GetCurrentThread(), &c0); b0 = Qpc(); }
    r = g_pfStepOrig[i](p);
    if (meas) { b1 = Qpc(); QueryThreadCycleTime(GetCurrentThread(), &c1); }
    if (as) EngAsyncEnd(c);
    else g_engAsyncStat.sync++;
    PfTimeAdd(g_pfStepT[i], t0);
    if (meas) g_engStepRecFn(i, Qpc() - t0, b1 - b0, c1 - c0, as);
    PfFocLeave(fo);
    return r;
}
template <int N> static int64_t EngStepThunk(int64_t p) { return EngStepRun(N, p); }
template <size_t... I> static std::array<void *, sizeof...(I)> EngStepThunks(std::index_sequence<I...>) { return {{(void *)&EngStepThunk<(int)I>...}}; }
static const std::array<void *, kPfSteps> g_engStepThunk = EngStepThunks(std::make_index_sequence<kPfSteps>{});
static bool EngHeadIs(uintptr_t rva, const uint8_t *h, size_t n) {
    const uint8_t *f = (const uint8_t *)(g_exeBase + rva);
    if (!Readable(f, n)) return false;
    if (f[0] == 0xE9) return true;   // 다른 모드가 이미 건 자리 — InstallInline 이 이어 붙임
    return !memcmp(f, h, n);
}
static void EngAsyncInstall() {   // 엔진 스레드, 실행 파일 코드가 풀린 뒤 한 번
    if (g_engAsyncOk.load() >= 0) return;
    if (!EngHeadIs(kEngMgrUpd, kEngMgrHead, sizeof(kEngMgrHead)) || !EngHeadIs(kEngYieldFn, kEngYieldHead, sizeof(kEngYieldHead)) ||
        !EngHeadIs(kEngUnpauseFn, kEngUnpauseHead, sizeof(kEngUnpauseHead))) return;   // 아직 안 풀렸거나 다름 — 다음에 다시
    void **tab = (void **)(g_exeBase + kEngStepTab);
    if (!Readable(tab, kPfSteps * 8)) return;
    int have = 0;
    for (auto &d : kEngAsyncDef) if (tab[d.idx] == (void *)(g_exeBase + d.rva) || tab[d.idx] == g_engStepThunk[d.idx]) have++;
    if (have == 0) return;
    g_engHkYield.name = "비키기"; g_engHkMgr.name = "상태 관리자";
    if (!InstallInline(g_engHkYield, (void *)(g_exeBase + kEngYieldFn), (void *)Eng_Yield)) {
        LOG("14단계 엔진: 순 계산 따로 하기 — 비키기 함수 걸기 실패 (%s) → 이 기능 끔", g_engHkYield.how.c_str()); g_engAsyncOk = 0; return;
    }
    o_engYield = (PFN_EngYield)g_engHkYield.tramp;
    if (!InstallInline(g_engHkMgr, (void *)(g_exeBase + kEngMgrUpd), (void *)Eng_Mgr)) {
        LOG("14단계 엔진: 순 계산 따로 하기 — 상태 관리자 걸기 실패 (%s) → 이 기능 끔 (비키기 걸기는 그대로 두지만 하는 일 없음)", g_engHkMgr.how.c_str()); g_engAsyncOk = 0; return;
    }
    o_engMgr = (PFN_EngMgr)g_engHkMgr.tramp;
    std::string got, skip;
    for (auto &d : kEngAsyncDef) {
        if (tab[d.idx] != (void *)(g_exeBase + d.rva)) { skip += Fmt(" %d", d.idx); continue; }   // 다른 모드가 건 칸은 안 건드림
        g_pfStepOrig[d.idx] = (PFN_PfStep)tab[d.idx];
        void *o = nullptr;
        if (PatchSlot(tab, d.idx, g_engStepThunk[d.idx], &o)) { g_engAsyncStepOn[d.idx] = true; got += Fmt(" %d", d.idx); }
        else skip += Fmt(" %d", d.idx);
    }
    g_engAsyncOk = got.empty() ? 0 : 1;
    LOG("14단계 엔진: 순 계산 따로 하기 걸음 — 단계%s (건너뜀%s) · 비키기 %s · 상태 관리자 %s · 지금 %s", got.c_str(), skip.empty() ? " 없음" : skip.c_str(),
        g_engHkYield.how.c_str(), g_engHkMgr.how.c_str(), EngAsyncOn() ? "켬" : "끔");
}
#include "engine2.inc"   // S14-R25: E4 날짜 진행 밀림 없애기 · E5 길찾기 결과 다시 쓰기
static void EngOffFileWrite(const wchar_t *rel, const std::string &why);
static void EngCrashHook(DWORD code) {   // CrashVeh 에서 — 따로 하는 중 튕기면 다음부터 끔
    if (g_engUpIn.load() > 0 && (code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_ILLEGAL_INSTRUCTION || code == 0xC0000409 || code == 0xC0000374)) {   // E10 (R36)
        std::string s = Fmt("그리기 자료 올리기 빠르게 하는 중 예외 0x%08lX (스레드 %lu) — 다음 실행부터 이 기능을 끔. 모드를 새 판으로 업데이트하면 다시 켜짐.\r\n", code, GetCurrentThreadId());
        EngOffFileWrite(kEngUpOffFile, s);
    }
    if (g_engOvIn.load() > 0 && (code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_ILLEGAL_INSTRUCTION || code == 0xC0000409 || code == 0xC0000374)) {   // E11 (R38)
        std::string s = Fmt("지도 겹침 자료 올리기 빠르게 하는 중 예외 0x%08lX (스레드 %lu) — 다음 실행부터 이 기능을 끔. 모드를 새 판으로 업데이트하면 다시 켜짐.\r\n", code, GetCurrentThreadId());
        EngOffFileWrite(kEngOvOffFile, s);
    }
    int st = g_engAsyncStep.load();
    if (st < 0 && !g_engAsyncActive.load()) return;
    if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_ILLEGAL_INSTRUCTION && code != 0xC0000409 && code != 0xC0000374) return;
    std::string s = Fmt("순 계산 따로 하기 중 예외 0x%08lX (단계 %d, 스레드 %lu) — 다음 실행부터 이 기능을 끔. 모드를 새 판으로 업데이트하면 다시 켜짐.\r\n", code, st, GetCurrentThreadId());
    EngOffFileWrite(kEngAsyncOffFile, s);
}
static void EngUpSet(int v) {   // 설정 탭 — E10
    g_engUpWant = v;
    if (v && g_engUpOff.load()) { DeleteFileW((g_gameDir + kEngUpOffFile).c_str()); g_engUpOff = 0; LOG("14단계 엔진: 그리기 자료 올리기 빠르게 — 본인이 다시 켬(튕김 표시 지움)"); }
}
static void EngOvSet(int v) {   // 설정 탭 — E11
    g_engOvWant = v;
    if (v && g_engOvOff.load()) { DeleteFileW((g_gameDir + kEngOvOffFile).c_str()); g_engOvOff = 0; LOG("14단계 엔진: 지도 겹침 자료 올리기 빠르게 — 본인이 다시 켬(튕김 표시 지움)"); }
}
static void EngAsyncSet(int v) {   // 설정 탭
    g_engAsyncWant = v;
    if (v && g_engAsyncOff.load()) { DeleteFileW((g_gameDir + kEngAsyncOffFile).c_str()); g_engAsyncOff = 0; LOG("14단계 엔진: 순 계산 따로 하기 — 본인이 다시 켬(튕김 표시 지움)"); }
}
static void EngApplyAll() { EngLockApply(); EngSliceApply(); EngBarApply(); }
// 설정 탭 '엔진 성능 향상' 하나 — 7가지를 한꺼번에 (E10 은 늘 끔)
static std::atomic<int> g_engAllWant{1};
static std::atomic<int> g_engStartOff{0};   // v1.1.1: 끈 채로 시작해서 아무것도 안 걺 (켜도 다음 실행부터)
static std::atomic<int> g_engThreadUp{0};   // v1.1.1: 엔진 스레드가 켬으로 시작함 (그 전엔 설정 파일을 읽어도 게임 코드에 손대지 않음)
static void EngAllSet(int v) {
    v = v ? 1 : 0;
    if (g_engAllWant.exchange(v) == v) return;   // 바뀐 게 없으면 아무것도 안 함 — 시작 때 설정 파일을 읽을 때도 여기서 끝나 튕김 표시가 그대로 남음
    if (g_engStartOff.load() || !g_engThreadUp.load()) {   // v1.1.1: 끈 채로 시작한 실행(또는 시작 때 설정 파일 읽기) — 바람만 바꿔 둠, 게임 코드엔 손 안 댐
        g_engSliceWant = v ? 3 : 0; g_engPrepWant = v; g_engHopWant = v; g_engPaceWant = v; g_engBarWant = v;
        if (v) { EngAsyncSet(1); EngOvSet(1); } else { g_engAsyncWant = 0; g_engOvWant = 0; }
        LOG("14단계 엔진: 엔진 성능 향상 %s (%s)", v ? "켬" : "끔", g_engStartOff.load() ? "설정 탭 — 끈 채로 시작한 실행이라 다음 실행부터" : "시작 때 설정 파일 — 게임 코드엔 아직 손 안 댐");
        return;
    }
    g_engSliceWant = v ? 3 : 0; g_engSliceFitMs = 8; EngSliceApply();
    g_engPrepWant = v; g_engHopWant = v; g_engPaceWant = v;
    g_engBarWant = v; EngBarApply();
    if (v) { EngAsyncSet(1); EngOvSet(1); }   // 본인이 끔 → 켬으로 바꿨을 때만 튕김 표시를 지우고 다시 켬
    else { g_engAsyncWant = 0; g_engOvWant = 0; }
    LOG("14단계 엔진: 엔진 성능 향상 %s (설정 탭)", v ? "켬" : "끔 — 7가지 모두 원작대로");
}
// 두 잠금이 만들어질 때까지만 1초마다 확인하고 끝남 (그 뒤엔 설정·시험이 바꿀 때만 다시 씀)
static DWORD WINAPI EngThread(void *) {   // 1초마다: E2 몫 함수 확인·적용, E3 걸기 (실행 파일 코드가 풀린 뒤) — 다 되면 끝
    bool lockDone = false;
    for (int t = 0; t < 600; t++) {
        Sleep(1000);
        if (t == 0 && !g_engAllWant.load()) {   // v1.1.1: 설정 탭에서 끈 채로 켬 → 게임 코드에 아무것도 안 걺 (원작 그대로 — 다른 모드와 부딪히는지 가려 볼 때)
            g_engStartOff = 1;
            g_engSliceOk = 0; g_engAsyncOk = 0; g_engHopOk = 0; g_engPaceOk = 0; g_engPrepOk = 0; g_engBarOk = 0; g_engUpOk = 0; g_engOvOk = 0;
            LOG("14단계 엔진: '엔진 성능 향상' 끔으로 시작 — 게임 코드에 아무것도 걸지 않음 (원작 그대로 · 켜면 다음 실행부터)");
            return 0;
        }
        if (t == 0) {
            g_engThreadUp = 1;
            // 시작 때 설정 파일이 바꾼 바람을 이제 적용 (끔이 아니니 기본값 그대로 — 몫 함수는 아래 EngSliceApply 가 확인하며 씀)
        }
        if (!lockDone && EngLockApply() >= 2) lockDone = true;
        if (g_engSliceOk.load() < 0) EngSliceApply();
        if (g_engAsyncOk.load() < 0) EngAsyncInstall();
        if (g_engPaceOk.load() < 0 || g_engPrepOk.load() < 0 || g_engBarOk.load() < 0 || g_engUpOk.load() < 0) Eng2Install();
        if (g_engSliceOk.load() >= 0 && g_engAsyncOk.load() >= 0 && g_engPaceOk.load() >= 0 && g_engPrepOk.load() >= 0 && g_engBarOk.load() >= 0 && g_engUpOk.load() >= 0) { LOG("14단계 엔진: 확인 끝 (%d초)", t + 1); break; }
        if (t == 29) {   // 30초면 게임은 벌써 떠 있음 — 그래도 다르면 다른 모드가 고친 것으로 보고 그만 봄 (바이트는 기록)
            if (g_engSliceOk.load() < 0) EngSliceCheck(true);
            if (g_engAsyncOk.load() < 0) {
                auto hx = [](uintptr_t rva, int n) { std::string h; const uint8_t *f = (const uint8_t *)(g_exeBase + rva); if (Readable(f, n)) for (int i = 0; i < n; i++) h += Fmt("%02X", f[i]); return h; };
                LOG("14단계 엔진: 순 계산 따로 하기 자리가 30초 동안 원작과 달라 끔 — 상태 관리자 %s · 비키기 %s · 풀기 %s", hx(kEngMgrUpd, 17).c_str(), hx(kEngYieldFn, 16).c_str(), hx(kEngUnpauseFn, 16).c_str());
                g_engAsyncOk = 0;
            }
        }
    }
    if (g_engSliceOk.load() < 0) EngSliceCheck(true);
    if (g_engAsyncOk.load() < 0) { g_engAsyncOk = 0; LOG("14단계 엔진: 10분 안에 순 계산 따로 하기 자리를 확인 못 함 → 끔"); }
    if (g_engPaceOk.load() < 0) { g_engPaceOk = 0; LOG("14단계 엔진: 10분 안에 타이틀을 못 봐서 '날짜 진행 밀림 없애기' 끔"); }
    if (g_engPrepOk.load() < 0) { g_engPrepOk = 0; LOG("14단계 엔진: 10분 안에 타이틀을 못 봐서 '전략 화면 들어갈 때 멈칫 없애기' 끔"); }
    if (g_engBarOk.load() < 0) { g_engBarOk = 0; LOG("14단계 엔진: 10분 안에 타이틀을 못 봐서 '세력 차례 표시 빠르게' 끔"); }
    if (g_engUpOk.load() < 0) { g_engUpOk = 0; LOG("14단계 엔진: 10분 안에 타이틀을 못 봐서 '그리기 자료 올리기 빠르게' 끔"); }
    // R18b 안전장치: 따로 하기를 끝내고 15초가 넘도록 계산 줄이 다시 시작해 주지 않으면 서로 기다림으로 보고 다음 실행부터 끔
    if (g_engAsyncOk.load() == 1) {
        for (bool fired = false; !fired;) {
            Sleep(2000);
            uint64_t w = g_engEndWaitSince.load();
            if (w && GetTickCount64() - w > 15000) {
                fired = true;
                std::string s = "순 계산 따로 하기가 끝난 뒤 15초 넘게 게임이 다시 이어 가지 않음(서로 기다림) — 다음 실행부터 이 기능을 끔. 모드를 새 판으로 업데이트하면 다시 켜짐.\r\n";
                EngOffFileWrite(kEngAsyncOffFile, s);
                LOG("14단계 엔진: 순 계산 따로 하기 — 멈춤 감지, 다음 실행부터 끔");
            }
        }
    }
    return 0;
}
// 튕김 표시 파일: 첫 줄에 모드 판을 적음. 켬·끔 칸이 없으므로(12월 5일) 모드를 새 판으로 바꾸면 표시를 지우고 다시 켬
static bool EngOffFileStillValid(const wchar_t *rel) {
    std::wstring p = g_gameDir + rel;
    HANDLE h = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    char b[256] = {}; DWORD rd = 0; ReadFile(h, b, sizeof(b) - 1, &rd, nullptr); CloseHandle(h);
    std::string first(b, rd); size_t e = first.find_first_of("\r\n"); if (e != std::string::npos) first.resize(e);
    if (first == std::string("판 ") + LAYER_VERSION) return true;
    DeleteFileW(p.c_str());
    LOG("14단계 엔진: 예전 판에서 남은 튕김 표시(%s)를 지우고 다시 켬", W2U(rel).c_str());
    return false;
}
static void EngOffFileWrite(const wchar_t *rel, const std::string &why) {
    std::string s = std::string("판 ") + LAYER_VERSION + "\r\n" + why;
    HANDLE h = CreateFileW((g_gameDir + rel).c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) { DWORD w = 0; WriteFile(h, s.data(), (DWORD)s.size(), &w, nullptr); CloseHandle(h); }
}
static void EngInit() {   // DllMain (로그 열린 뒤)
    if (!g_exeOk) { LOG("14단계 엔진: 11월 5일판이 아니라 엔진 개선은 모두 꺼짐"); return; }
    if (EngOffFileStillValid(kEngAsyncOffFile)) {
        g_engAsyncOff = 1;
        LOG("14단계 엔진: 지난번 '순 계산 따로 하기'를 켠 채 게임이 튕겨 이 기능을 꺼 둠 (모드를 새 판으로 업데이트하면 다시 켜짐)");
    }
    if (EngOffFileStillValid(kEngUpOffFile)) {
        g_engUpOff = 1;
        LOG("14단계 엔진: 지난번 '그리기 자료 올리기 빠르게'를 켠 채 게임이 튕겨 이 기능을 꺼 둠 (모드를 새 판으로 업데이트하면 다시 켜짐)");
    }
    if (EngOffFileStillValid(kEngOvOffFile)) {
        g_engOvOff = 1;
        LOG("14단계 엔진: 지난번 '지도 겹침 자료 올리기 빠르게'를 켠 채 게임이 튕겨 이 기능을 꺼 둠 (모드를 새 판으로 업데이트하면 다시 켜짐)");
    }
    g_crashHook = EngCrashHook;
    // E2·E3 는 실행 파일 코드가 풀린 뒤(엔진 스레드에서) 확인 — R17: DllMain 때 읽으면 원작과 다르게 보였음
    HANDLE th = CreateThread(nullptr, 0, EngThread, nullptr, 0, nullptr);
    if (th) CloseHandle(th);
}
// 성능 시험 보고용: 잠금에서 기다린(잠든) 횟수 — 잠금 디버그 정보가 있을 때만
static bool EngContention(int i, uint32_t *out) {
    CRITICAL_SECTION *cs = EngCs(i);
    if (!EngCsReady(cs)) return false;
    RTL_CRITICAL_SECTION_DEBUG *d = (RTL_CRITICAL_SECTION_DEBUG *)cs->DebugInfo;
    if ((ULONG_PTR)d == (ULONG_PTR)-1 || !Readable(d, sizeof(*d))) return false;
    *out = d->ContentionCount;
    return true;
}
