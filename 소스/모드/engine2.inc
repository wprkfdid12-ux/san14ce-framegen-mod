// =============================================================================================
// 14단계 엔진 성능 향상 (2) — S14-R25
//  E4 날짜 진행 밀림 없애기: 날짜 기계(CProgressState 칸 5 = FUN_14044DEE0)는 하루마다 'fpd 프레임 기다리기'(+0x470 셈, case 0 에서만 셈)를
//     한 뒤 그날 일(case 0~0x1F)을 몫(FUN_1403350C0) 안에서 함. 몫을 넘겨 다음 프레임으로 밀린 일은 기다림에 안 들어가 하루가 그만큼 길어짐
//     (R23: '순 처리 부드럽게' 5ms 로 보통 날 0.327 → 0.365초). 밀린 일을 한 프레임도 다음 날 기다림에 셈 → 하루 = max(fpd, 일한 프레임).
//     날짜 계산 내용·순서는 그대로, 일을 몰아서 하던 프레임 수만큼 기다림이 줄어듦. 기드라 2026-12-03: 셈 +0x470, 칸 +0x484, fpd = DAT_141A4AC10.
//  E5 길찾기 결과 다시 쓰기: 컴퓨터 세력 생각(4403E0, R24: 한 번 평균 103ms, CPU 99%, 세력끼리 한 줄로) 안에서 같은 출발·도착 비용을
//     여러 번 길찾기로 구함 — 이동 비용 묻기 9DA10(R24: 5.4초)과 조건 '경로 비용 ≤ n' AF520 → 186950(R24: 22.2초).
//     세력 생각 하나가 도는 동안만(게임도 지역 비용 표 DAT_141B9D4F0+0xC0 를 세력마다 지우고 그동안은 다시 씀) 같은 질문의 답을 기억해 다시 씀.
//     8번에 한 번은 실제로도 구해 맞는지 검사(틀리면 실제 답을 쓰고 셈). 결과 모양: 186950(결과{칸 목록*, 칸 수, 비용}, 문맥{부대, 세력, …}, 시작, 목적지*, 개수, 플래그, 슬롯, 한도)
// =============================================================================================
// R25b: 처음 판(R25)은 함수 첫머리를 1초 만에 바꿔서, 그 뒤에 같은 함수를 거는 다른 모드(통합패치 '진행속도 확장' — 날짜 기계 첫머리 검사)가
//  "준비 검사 실패"로 빠지고 게임이 턴 진행하자마자 꺼졌음(2026-12-03 20:05). → 함수 몸은 안 건드림:
//  날짜 기계는 CProgressState 가상표 5번 칸(포인터)만 바꾸고, 길찾기·세력 생각은 그 함수를 부르는 자리(call/jmp 의 거리 4바이트)만 바꿈.
//  우리 쪽은 원래 함수 주소를 부르므로, 다른 모드가 그 함수 첫머리를 언제 걸든 그대로 거침.
// R27: E5(길찾기 결과 다시 쓰기)는 뺌 — R26b 비교 시험에서 다시 쓴 비율 2~3%, 10분에 1.2초뿐(검사 197번 중 틀림 0).
//  세력 생각 안의 '같은 질문·같은 답' 길찾기는 대부분 실행 파일 밖(맵 확장 쪽으로 보임)이 부르는 것이라 우리 자리가 아님.
static const uintptr_t kEngDateFn = 0x44DEE0, kEngDateFpd = 0x1A4AC10, kEngProgVt = 0x13D9700;
// ---------------- E4
static std::atomic<int> g_engPaceWant{1}, g_engPaceOk{-1};
static IHook g_engHkDate;
static PFN_Eng8 o_engDate;
static std::atomic<uint64_t> g_engPaceSpill{0}, g_engPaceAdd{0};
static inline bool EngPaceOn() { return g_exeOk && g_engPaceWant.load(std::memory_order_relaxed) && (g_engAB.load(std::memory_order_relaxed) & 4); }
// E7 이 FUN_1400B6CF0 을 따로 돌리는 동안 날 처리(부대 이동·점령)가 진행되면 안 됨 (맵 확장 쪽 조건, 2026-12-03).
//  구조상: 전략 중 상태 목록은 CRootState>CMotorGameState>CGameState>CStrategyState — 날짜 기계(CProgressState)는 목록에 없음.
//  그래도 지켜 둠: 날짜 기계가 불리면 그 계산이 끝날 때까지 기다린 뒤 진행 (원작처럼 그 계산 뒤에 날 처리).
static std::atomic<int> g_engPrepPending{0};
static HANDLE g_engPrepThr = nullptr;
static std::atomic<uint64_t> g_engPrepDateWait{0};
static int64_t Eng_Date(int64_t st, int64_t b, int64_t c, int64_t d, int64_t e, int64_t f, int64_t g, int64_t h) {   // 날짜 기계 (상태 작업 스레드)
    if (g_engPrepPending.load(std::memory_order_acquire)) {
        HANDLE t = g_engPrepThr;
        if (t && WaitForSingleObject(t, 0) != WAIT_OBJECT_0) { g_engPrepDateWait.fetch_add(1, std::memory_order_relaxed); WaitForSingleObject(t, INFINITE); }
    }
    int cs0 = -1;
    if (st && EngPaceOn()) cs0 = *(volatile int *)(st + 0x484);
    int64_t r = o_engDate(st, b, c, d, e, f, g, h);
    if (cs0 > 0 && cs0 < 0x20 && *(volatile int *)(st + 0x484) != cs0) {   // 앞 프레임에서 밀린 그날 일을 이번 프레임에 함
        g_engPaceSpill.fetch_add(1, std::memory_order_relaxed);
        int fpd = *(volatile int *)(g_exeBase + kEngDateFpd);
        volatile int *cnt = (volatile int *)(st + 0x470);
        if (fpd > 1 && *cnt >= 0 && *cnt < fpd) { (*cnt)++; g_engPaceAdd.fetch_add(1, std::memory_order_relaxed); }
    }
    return r;
}

static bool EngPatchCall(uintptr_t siteRva, uintptr_t targetRva, void *fn, std::string &how) {   // call/jmp rel32 자리의 거리만 바꿈
    uint8_t *s = (uint8_t *)(g_exeBase + siteRva);
    if (!Readable(s, 5) || (s[0] != 0xE8 && s[0] != 0xE9)) { how = Fmt("%llX 바이트가 다름", (unsigned long long)siteRva); return false; }
    uintptr_t cur = (uintptr_t)(s + 5 + *(int32_t *)(s + 1));
    if (cur != g_exeBase + targetRva) { how = Fmt("%llX 은 다른 모드가 이미 바꾼 자리(%s)", (unsigned long long)siteRva, ModOf((void *)cur).c_str()); return false; }
    static uint8_t *s_page = nullptr; static int s_used = 0;   // 중계 칸 16바이트씩, 한 쪽(4KB)을 나눠 씀
    if (!s_page || s_used + 16 > 4096) { s_page = AllocNearAddr((uintptr_t)s); s_used = 0; }
    if (!s_page) { how = "가까운 메모리 없음"; return false; }
    uint8_t *stub = s_page + s_used;
    s_used += 16;
    stub[0] = 0xFF; stub[1] = 0x25; *(int32_t *)(stub + 2) = 0; *(void **)(stub + 6) = fn;
    FlushInstructionCache(GetCurrentProcess(), stub, 16);
    int64_t rel = (int64_t)(intptr_t)stub - ((int64_t)(intptr_t)s + 5);
    if (rel != (int32_t)rel) { how = "중계 거리 초과"; return false; }
    DWORD old;
    if (!VirtualProtect(s, 8, PAGE_EXECUTE_READWRITE, &old)) { how = "보호 바꾸기 실패"; return false; }
    int32_t r32 = (int32_t)rel;
    uintptr_t p = (uintptr_t)(s + 1), al = p & ~(uintptr_t)7;
    if (p - al + 4 <= 8) {
        uint64_t q = *(volatile uint64_t *)al;
        memcpy((uint8_t *)&q + (p - al), &r32, 4);
        InterlockedExchange64((volatile LONG64 *)al, (LONG64)q);
    } else memcpy(s + 1, &r32, 4);
    VirtualProtect(s, 8, old, &old);
    FlushInstructionCache(GetCurrentProcess(), s, 8);
    return true;
}

// ---------------- E7 (R27): 전략 화면 들어갈 때 멈칫 없애기
//  기드라 2026-12-03: CStrategyState 들어가기(가상표 0x13DA3B8 칸 1 = FUN_14044BAD0)가 끝 무렵 FUN_1400B6CF0(AI 관리자)를 부름
//  (0x44C0E7) — 순 시작 거점 평가(FUN_140332C70 · CF840 · CFEB0), R24·R26b 에서 순마다 81~90ms 한 번에 → 그 프레임이 통째로 멈춤(멈칫 표 맨 위 133~154ms).
//  그 결과는 세력 생각(COtherStrategyState)이 씀 — 세력 생각은 CStrategyState 칸 5(FUN_14044E8B0)가 세력을 올려야 시작함.
//  들어가기 뒤의 나머지(FUN_14043C8F0 알림, FUN_1404466E0 사건 준비)는 이 결과를 안 씀(기드라 확인).
//  고침: 그 부름을 우리 스레드에서 돌리고 바로 돌아옴 → CStrategyState 칸 5는 그게 끝날 때까지 아무것도 안 하고 넘김(화면은 계속 그림).
//  세력 생각이 원래처럼 일꾼 스레드에서 AI 관리자·길찾기를 쓰는 것과 같은 방식이라, 끝난 뒤 순서·결과는 원작과 같음.
static const uintptr_t kEngPrepSite = 0x44C0E7, kEngPrepFn = 0xB6CF0, kEngStratVt = 0x13DA3B8, kEngStratUpd = 0x44E8B0;
static std::atomic<int> g_engPrepWant{1}, g_engPrepOk{-1};
static std::atomic<uint64_t> g_engPrepRuns{0}, g_engPrepWaitFrames{0}, g_engPrepUs{0}, g_engPrepSync{0};
static std::atomic<uint32_t> g_engPrepUsMax{0};
typedef int64_t (*PFN_EngPrep)(int64_t);
static PFN_Eng8 o_engStratUpd = nullptr;
static inline bool EngPrepOn() { return g_exeOk && g_engPrepOk.load(std::memory_order_relaxed) == 1 && g_engPrepWant.load(std::memory_order_relaxed) && (g_engAB.load(std::memory_order_relaxed) & 16); }
static DWORD WINAPI EngPrepThread(void *mgr) {
    int64_t t0 = Qpc();
    ((PFN_EngPrep)(g_exeBase + kEngPrepFn))((int64_t)mgr);   // 원래 함수 주소 — 다른 모드가 첫머리에 걸었으면 그대로 거침
    uint64_t us = (uint64_t)(TicksMs(Qpc() - t0) * 1000.0);
    g_engPrepUs.fetch_add(us, std::memory_order_relaxed);
    uint32_t m = g_engPrepUsMax.load();
    while (us > m && !g_engPrepUsMax.compare_exchange_weak(m, (uint32_t)std::min<uint64_t>(us, 0xFFFFFFFFu))) {}
    return 0;
}
static void Eng_Prep(int64_t mgr) {   // 계산 줄 (상태 관리자 안, CStrategyState 들어가기)
    if (EngPrepOn() && !g_engPrepPending.load() && mgr) {
        HANDLE h = CreateThread(nullptr, 1 << 20, EngPrepThread, (void *)mgr, 0, nullptr);
        if (h) { g_engPrepThr = h; g_engPrepPending = 1; g_engPrepRuns.fetch_add(1, std::memory_order_relaxed); return; }
    }
    g_engPrepSync.fetch_add(1, std::memory_order_relaxed);
    ((PFN_EngPrep)(g_exeBase + kEngPrepFn))(mgr);
}
static int64_t Eng_StratUpd(int64_t st, int64_t b, int64_t c, int64_t d, int64_t e, int64_t f, int64_t g, int64_t h) {   // CStrategyState 칸 5 (상태 일꾼)
    if (EngChainHold()) { g_engChainLowerSkip.fetch_add(1, std::memory_order_relaxed); return 0; }   // E9: 이어서 부른 관리자가 요청을 못 처리했으면 또 내지 않음
    if (g_engPrepPending.load(std::memory_order_acquire)) {
        HANDLE t = g_engPrepThr;
        if (t && WaitForSingleObject(t, 0) != WAIT_OBJECT_0) { g_engPrepWaitFrames.fetch_add(1, std::memory_order_relaxed); return 0; }   // 아직 — 이번 프레임은 넘김
        if (t) CloseHandle(t);
        g_engPrepThr = nullptr;
        g_engPrepPending.store(0, std::memory_order_release);
    }
    return o_engStratUpd(st, b, c, d, e, f, g, h);
}

// ---------------- E8 (R28): 세력 차례 표시 빠르게
//  R27: '세력 사이'(맨 위가 CStrategyState 인 시간)가 순마다 0.70초 — 55·75프레임 어디서나 같아 프레임이 아니라 시간에 묶임.
//  기드라 2026-12-03: 상태 관리자는 어느 상태든 칸 6(FUN_1405727C0)이 '바쁨'이면 상태 바꾸기 요청(세력 올리기·꺼내기)을 미룸.
//  바쁨 = 들어가기/나가기 동안 보이는 UI 가 애니메이션 중(FUN_140871270 → 위젯 가상표 +0x110/+0x118).
//  세력이 넘어갈 때마다 위쪽 세력 순서 막대(6칸)가 FUN_14088FF50 에서 칸마다 애니메이션을 틀고(FUN_14088F350 → FUN_140AE1F40 재생 속도),
//  재생 속도는 공용 상수 6.0(0x1345C28, 다른 UI 47곳도 씀)을 0x890115 의 movss xmm6,[rip+..] 로 읽음.
//  고침: 그 한 명령의 거리만 우리 상수를 가리키게 함(켬 24.0 = 4배 빠르게, 끔 6.0 = 원작). 다른 UI·게임 계산은 그대로.
static const uintptr_t kEngBarSite = 0x890115, kEngBarConst = 0x1345C28;
static std::atomic<int> g_engBarWant{1}, g_engBarOk{-1};
static float *g_engBarRate = nullptr;
static inline bool EngBarOn() { return g_exeOk && g_engBarOk.load(std::memory_order_relaxed) == 1 && g_engBarWant.load(std::memory_order_relaxed) && (g_engAB.load(std::memory_order_relaxed) & 32); }
static void EngBarApply() { if (g_engBarRate) *(volatile float *)g_engBarRate = EngBarOn() ? 24.0f : 6.0f; }
static void EngBarInstall() {
    uint8_t *s = (uint8_t *)(g_exeBase + kEngBarSite);
    std::string how;
    // 명령 길이 8바이트(F3 0F 10 35 + 거리 4) — 거리는 다음 명령(s+8)부터 셈. R28 은 s+9 로 잘못 세어 '다른 모드가 바꿈'으로 보고 안 걸었음.
    if (!Readable(s, 8) || s[0] != 0xF3 || s[1] != 0x0F || s[2] != 0x10 || s[3] != 0x35) how = "명령 바이트가 다름";
    else if ((uintptr_t)(s + 8 + *(int32_t *)(s + 4)) != g_exeBase + kEngBarConst) how = "읽는 자리를 다른 모드가 이미 바꿈";
    else if (*(float *)(g_exeBase + kEngBarConst) != 6.0f) how = "원래 속도 값이 6이 아님";
    if (how.empty()) {
        uint8_t *pg = AllocNearAddr((uintptr_t)s);
        if (!pg) how = "가까운 메모리 없음";
        else {
            g_engBarRate = (float *)pg; *g_engBarRate = 6.0f;
            int64_t rel = (int64_t)(intptr_t)pg - ((int64_t)(intptr_t)s + 8);
            DWORD old;
            if (rel != (int32_t)rel) how = "거리 초과";
            else if (!VirtualProtect(s, 16, PAGE_EXECUTE_READWRITE, &old)) how = "보호 바꾸기 실패";
            else {
                int32_t r32 = (int32_t)rel;
                memcpy(s + 4, &r32, 4);   // 한 캐시 줄 안(0x119~0x11C) — 한 번에 바뀜
                VirtualProtect(s, 16, old, &old);
                FlushInstructionCache(GetCurrentProcess(), s, 16);
            }
        }
    }
    g_engBarOk = how.empty() ? 1 : 0;
    EngBarApply();
    LOG("14단계 엔진: 세력 차례 표시 빠르게 %s%s", how.empty() ? "걺" : "못 걺 → 끔 — ", how.c_str());
}

// ---------------- E10 (S14-R36): 그리기 자료 올리기 빠르게 — 그래픽카드가 하던 일을 다 끝낼 때까지 기다리던 것 없앰
//  R35 측정: 넘기는 줄(그리기 줄)이 Map 에서 막힌 시간(세션 465초)의 거의 다가 FUN_14096b0f0(버퍼 잠그기) 방식 2(읽고쓰기)에서 —
//    새 스테이징 버퍼를 만들고(CreateBuffer) CopyResource(그래픽 버퍼 → 스테이징) 뒤 Map(READ_WRITE) → 그래픽카드가 그 버퍼를 쓰는 일을
//    다 끝낼 때까지 기다림(한 번 평균 약 0.9ms, 5ms 넘는 것 1만 6천 번). 풀기 FUN_14096b410 은 Unmap 뒤 CopySubresourceRegion(스테이징 [off,off+n) → 버퍼).
//  기드라 2026-12-04: 두 자리(FUN_140d386c0 의 0xD38DEF/0xD38E10, FUN_140d2dcd0 의 0xD2EDD3/0xD2EDF3)는 잠근 곳에 memcpy(n) 만 하고 읽지 않음
//    → 읽어 오기는 쓸모가 없음. 잠그기·풀기 호출 거리만 우리 함수로 바꿔, 잠그기는 우리 메모리를 주고 풀기는 UpdateSubresource(버퍼, 상자 [off,off+n)) 한 번.
//    버퍼에 들어가는 바이트와 명령 순서는 같음(그래픽카드 쪽 복사가 같은 자리에 들어감). 못 쓰는 경우(동적·스테이징 버퍼, 상수 버퍼 일부,
//    지연 문맥, 이미 잠긴 버퍼 등)는 원래 함수로. 두 함수 몸·다른 호출 자리는 안 건드림(다른 모드가 건 자리면 안 걺).
static const uintptr_t kEngUpLock = 0x96B0F0, kEngUpUnlock = 0x96B410, kEngUpRend = 0x27DF718, kEngUpMapTab = 0x14C1980, kEngUpCpuTab = 0x14C1990;
static const uintptr_t kEngUpLockSite[2] = {0xD38DEF, 0xD2EDD3}, kEngUpUnlockSite[2] = {0xD38E10, 0xD2EDF3};
// R37: R36 시험에서 두 자리의 버퍼가 모두 동적 버퍼라(우리 조건 '기본 사용 버퍼만'에 걸려) 한 번도 안 바뀌었음(원래대로 14만 6천 번).
//  → 방식을 바꿈: 게임 잠그기 함수가 하는 일을 그대로 따라 하되(같은 스테이징 버퍼 만들기·같은 잠금·같은 Map 방식·같은 표시),
//    '그래픽 버퍼 → 스테이징 복사(CopyResource)' 한 줄만 뺌. 그 복사가 끝나길 Map 이 기다리던 것이 막힘의 전부.
//    풀기는 게임 함수 그대로(스테이징 [off,off+n) → 버퍼) — 그 구간은 두 자리가 memcpy 로 전부 덮어쓰므로 빠진 복사가 결과에 닿지 않음.
//    버퍼 종류(기본·동적)와 상관없이 게임과 같은 길로 버퍼에 들어감.
static std::atomic<int> g_engUpWant{0}, g_engUpOk{-1}, g_engUpOff{0};   // R43 판정(2026-12-05): 기본 끔 — 끊김·속도 모두 확실한 이득 없음, 설정에서 켤 수 있음
static std::atomic<int> g_engUpIn{0};
static std::atomic<uint64_t> g_engUpFast{0}, g_engUpBytes{0}, g_engUpUs{0}, g_engUpWhy[8];
static std::string g_engUpHow = "아직";
static const wchar_t *kEngUpOffFile = L"SAN14_DLSS\\엔진_자료올리기_튕김.txt";
// R38: E11 — 지도 겹침(세력 색·이동 범위 등) 자료 올리기 기다림 없애기. R37 시험: E10 만 켜니 그리기 줄 기다림은 123초 → 13초로 줄었지만,
//  게임 계산 줄의 지도 겹침 잠그기(같은 '가져오기 → 기다림' 모양, 매 프레임 1번)가 한 번 1.9ms → 4.7ms 로 늘어 보통 날 프레임이 오히려 나빠짐
//  (33ms 넘은 장 켬 8.1% / 끔 1.2%). 그래픽카드와 맞추는 곳이 그 한 곳으로 몰린 것 → 둘을 같이 없애야 이득. 그래서 E10 은 E11 이 켜졌을 때만.
static std::atomic<int> g_engOvWant{1}, g_engOvOk{-1}, g_engOvOff{0};
static inline bool EngOvOn() { return g_exeOk && g_engOvOk.load(std::memory_order_relaxed) == 1 && g_engOvWant.load(std::memory_order_relaxed) && !g_engOvOff.load(std::memory_order_relaxed) && (g_engAB.load(std::memory_order_relaxed) & 256); }
static std::atomic<int64_t> g_engOvLiveQpc{0};   // R39: E11 이 실제로 그림자로 잠근 마지막 때 — E10 은 E11 이 실제로 돌 때만 (R38: E11 이 한 번도 안 돌았는데 E10 만 돌아 R37 처럼 나빠짐)
static std::atomic<int64_t> g_engOvSeenQpc{0};   // R42: 지도 겹침 잠그기(그래픽카드를 기다리는 그 자리)가 실제로 온 마지막 때
static std::atomic<uint64_t> g_engOvSeenOn{0};   // R42: E11 이 켜진 순에 그 잠그기가 온 횟수
static inline bool EngOvLive() { int64_t q = g_engOvLiveQpc.load(std::memory_order_relaxed); return q && TicksMs(Qpc() - q) < 1500.0; }
// R42: 지도 겹침 잠그기가 아예 안 오는 상황(R41: 계절 모드 판이 바뀐 뒤 그 잠그기가 매 프레임 오지 않음)에서는 기다림이 옮겨 갈 자리가 없으므로 E10 혼자도 됨.
//  그 잠그기가 1.5초 안에 왔는데 E11 이 못 돌고 있으면(R38) 그때만 E10 을 막음.
static inline bool EngOvBlocking() { int64_t q = g_engOvSeenQpc.load(std::memory_order_relaxed); return q && TicksMs(Qpc() - q) < 1500.0; }
static inline bool EngUpOn() { return g_exeOk && g_engUpOk.load(std::memory_order_relaxed) == 1 && g_engUpWant.load(std::memory_order_relaxed) && !g_engUpOff.load(std::memory_order_relaxed) && (g_engAB.load(std::memory_order_relaxed) & 128) && EngOvOn() && (EngOvLive() || !EngOvBlocking()); }
typedef void (*PFN_EngUpLock)(int64_t, int64_t *, int, int64_t, int64_t);
static void EngUpReport(uint8_t *rend, int hr) {   // 게임이 실패를 알리는 곳 (렌더러 +0x2F40 의 칸 1) — 원래 함수와 같게
    int64_t *rep = *(int64_t **)(rend + 0x2F40);
    if (rep) { int v = hr; ((void (*)(int64_t *, int *))(*(void ***)rep)[1])(rep, &v); }
}
static void Eng_UpLock(int64_t obj, int64_t *out, int type, int64_t off, int64_t n) {   // 잠그기 자리 (그리기 줄) — FUN_14096B0F0 에서 복사 한 줄만 뺀 것
    uint8_t *rend = *(uint8_t **)(g_exeBase + kEngUpRend);
    int why = 0;
    if (!EngUpOn()) why = 1;
    else if (type != 2 || !out || !obj || !rend || off < 0) why = 2;
    else if (n == 0) why = 2;   // 크기 0(버퍼 전체) 은 원래 함수가 따로 다룸 — 두 자리는 늘 크기를 줌
    if (why) {
        g_engUpWhy[why].fetch_add(1, std::memory_order_relaxed);
        ((PFN_EngUpLock)(g_exeBase + kEngUpLock))(obj, out, type, off, n);
        return;
    }
    int64_t t0 = Qpc();
    *out = 0;
    g_engUpIn.fetch_add(1);
    ID3D11DeviceContext *ctx = *(ID3D11DeviceContext **)(rend + 0x10);
    ID3D11Device *dev = *(ID3D11Device **)(rend + 0x3078);
    bool mt = *(volatile char *)(rend + 0x2F85) != 0;
    ID3D11Buffer *buf = *(ID3D11Buffer **)(obj + 0x10);
    D3D11_BUFFER_DESC bd;
    buf->GetDesc(&bd);
    D3D11_BUFFER_DESC sd = {};
    sd.ByteWidth = bd.ByteWidth; sd.Usage = D3D11_USAGE_STAGING; sd.BindFlags = 0;
    sd.CPUAccessFlags = *(const UINT *)(g_exeBase + kEngUpCpuTab + (uintptr_t)type * 4); sd.MiscFlags = 0; sd.StructureByteStride = 0;
    ID3D11Buffer **stg = (ID3D11Buffer **)(obj + 0x38);
    HRESULT hr = dev->CreateBuffer(&sd, nullptr, stg);
    if (FAILED(hr)) { EngUpReport(rend, (int)hr); g_engUpIn.fetch_sub(1); g_engUpWhy[7].fetch_add(1); return; }
    CRITICAL_SECTION *cs = (mt && *(int64_t *)(rend + 0x30)) ? (CRITICAL_SECTION *)(*(int64_t *)(rend + 0x30) + 0x10) : nullptr;
    if (cs) EnterCriticalSection(cs);
    // (원래 함수는 여기서 CopyResource(스테이징, 버퍼) — 뺌)
    D3D11_MAPPED_SUBRESOURCE m = {};
    hr = ctx->Map(*stg, 0, (D3D11_MAP) * (const UINT *)(g_exeBase + kEngUpMapTab + (uintptr_t)type * 4), 0, &m);
    if (cs) LeaveCriticalSection(cs);
    if (FAILED(hr)) {
        EngUpReport(rend, (int)hr);
        if (*stg) { (*stg)->Release(); *stg = nullptr; }
        g_engUpIn.fetch_sub(1); g_engUpWhy[7].fetch_add(1);
        return;
    }
    *out = (int64_t)m.pData + off;
    *(int *)(obj + 0x34) = type; *(int *)(obj + 0x2C) = (int)off; *(int *)(obj + 0x30) = (int)n;
    g_engUpIn.fetch_sub(1);
    g_engUpFast.fetch_add(1, std::memory_order_relaxed);
    g_engUpBytes.fetch_add((uint64_t)n, std::memory_order_relaxed);
    g_engUpUs.fetch_add((uint64_t)(TicksMs(Qpc() - t0) * 1000.0), std::memory_order_relaxed);
}
static void EngUpInstall() {
    std::string how;
    auto check = [&](uintptr_t site, uintptr_t target) -> bool {
        const uint8_t *s = (const uint8_t *)(g_exeBase + site);
        if (!Readable(s, 5) || s[0] != 0xE8) { how = Fmt("%llX 바이트가 다름", (unsigned long long)site); return false; }
        uintptr_t cur = (uintptr_t)(s + 5 + *(const int32_t *)(s + 1));
        if (cur != g_exeBase + target) { how = Fmt("%llX 은 다른 모드가 이미 바꾼 자리(%s)", (unsigned long long)site, ModOf((void *)cur).c_str()); return false; }
        return true;
    };
    // 두 자리(잠그기·memcpy·풀기가 붙어 있는 모양)를 확인하고 잠그기 자리만 바꿈 — 풀기는 게임 함수 그대로
    const uint8_t *tab = (const uint8_t *)(g_exeBase + kEngUpMapTab);
    bool ok = Readable(tab, 0x20) && *(const UINT *)(tab + 8) == 3 && *(const UINT *)(tab + 0x10 + 8) == 0x30000;   // 방식 2 = 읽고쓰기 · CPU 읽기+쓰기
    if (!ok) how = "잠그기 방식 표가 다름";
    for (int i = 0; i < 2 && ok; i++) ok = check(kEngUpLockSite[i], kEngUpLock) && check(kEngUpUnlockSite[i], kEngUpUnlock);
    int done = 0;
    if (ok) for (int i = 0; i < 2; i++) if (EngPatchCall(kEngUpLockSite[i], kEngUpLock, (void *)Eng_UpLock, how)) done++;
    g_engUpOk = done > 0 ? 1 : 0;
    g_engUpHow = done == 2 ? "두 자리 걺" : done == 1 ? "한 자리만 걺 — " + how : "못 걺 — " + how;
    LOG("14단계 엔진: 그리기 자료 올리기 빠르게 %s", g_engUpHow.c_str());
}

// ---------------- E11 (R38): 지도 겹침 자료 올리기 기다림 없애기 — 그림자 메모리
//  기드라 2026-12-04: 지도 겹침(세력 색·지역 색·이동 범위·강조 7겹) 버퍼는 FUN_14018EB00 이 매 프레임 '버퍼 통째 잠그기'
//  (토막 FUN_14095E3E0 → FUN_14095E400, 방식 1 = 쓰기)로 열고 FUN_14095E760 으로 닫음. 잠그기는 임시 버퍼를 새로 만들고
//  그래픽 버퍼 내용을 그리로 가져온 뒤(CopyResource) Map(쓰기) — 가져오기가 끝날 때까지 그래픽카드를 기다림.
//  가져오는 까닭: 쓰는 쪽이 바뀐 겹만 씀(맵 확장 overlay.h 도 바뀐 겹만 씀) → 안 바뀐 겹은 그래픽 버퍼 내용이 그대로 있어야 함.
//  고침: 그 버퍼의 내용을 우리 메모리(그림자)에 늘 똑같이 들고 있음. 잠그기는 그림자를 주고(가져오기·기다림 없음),
//  게임 풀기가 임시 버퍼를 닫는 순간(Unmap) 그림자를 임시 버퍼에 통째로 옮겨 씀 → 게임 풀기가 원래대로 그래픽 버퍼로 복사.
//  그래픽 버퍼에 들어가는 바이트는 원작과 같음. 그림자를 처음 만들 때·1800번마다 한 번은 원래처럼 가져와서 채우고 맞는지 스스로 봄(자가진단).
//  다른 길로 그 버퍼가 바뀌면(다른 잠그기, 버퍼 직접 열기, 같은 크기 임시 버퍼를 다른 길로 열기) 그림자를 버리고 다음에 다시 채움.
//  바꾸는 곳: 토막 안 call 한 자리(0x95E3F0)의 거리만. 잠그기·풀기 함수 몸은 안 건드림(맵 확장이 부르는 함수 그대로).
static const uintptr_t kEngOvCallSite = 0x95E3F0, kEngOvLock = 0x95E400, kEngOvUnlock = 0x95E760;
static const uint64_t kEngOvMin = 256 * 1024, kEngOvMax = 64ull << 20;
static const uint32_t kEngOvVerifyEvery = 1800;
static std::atomic<int> g_engOvIn{0};
static std::atomic<uint64_t> g_engOvFast{0}, g_engOvInit{0}, g_engOvVer{0}, g_engOvBad{0}, g_engOvUs{0}, g_engOvCopyUs{0}, g_engOvBytes{0}, g_engOvInval[4], g_engOvWhy[8], g_engOvMiss{0};
static std::string g_engOvCtxInfo;
// R40: 임시 버퍼 돌려 쓰기 · 잠그기 단계별 시간 (번갈아 4가지별) — R39: 잠그기 한 번 1.7ms 중 그래픽카드 기다림은 0.06ms 뿐
static std::atomic<uint64_t> g_engOvRingHit{0}, g_engOvRingBusy{0}, g_engOvRingNew{0}, g_engOvRingWait{0};
static std::atomic<uint64_t> g_engOvPh[4][4], g_engOvPhN[4];   // [번갈아][만들기·가져오기, 잠금 기다림, 열기, 닫을 때 옮겨 쓰기] us
static inline int EngArmOf() { int ab = g_engAB.load(std::memory_order_relaxed); return (ab & 256) ? ((ab & 128) ? 3 : 2) : ((ab & 0x7F) ? 1 : 0); }   // R39: 게임 문맥 함수표가 어느 모듈인지 (R38: 우리 걸기 칸이 아니어서 한 번도 못 씀)
static std::string g_engOvHow = "아직";
static const wchar_t *kEngOvOffFile = L"SAN14_DLSS\\엔진_지도겹침_튕김.txt";
static const GUID kEngOvGuid = {0x3e9b51d2, 0x6c47, 0x4a18, {0x9d, 0x05, 0x71, 0xc2, 0x8e, 0x33, 0xb4, 0x6a}};
struct EngOvEnt {
    std::atomic<int64_t> obj{0};
    std::atomic<ID3D11Buffer *> G{nullptr}, st{nullptr};
    uint8_t *shadow = nullptr, *mapped = nullptr;
    uint64_t size = 0, off = 0, n = 0;
    uint32_t locks = 0, gen = 0, miss = 0;
    std::atomic<bool> valid{false}, bad{false}, mapSeen{false};
    ID3D11Buffer *ring[4] = {};   // R40: 돌려 쓰는 임시 버퍼 (우리가 하나씩 쥠 — 게임 풀기는 자기 몫 하나만 놓음)
    uint32_t ringN = 0, ringPos = 0;
};
static EngOvEnt g_engOv[4];
static SRWLOCK g_engOvLk = SRWLOCK_INIT;
static std::atomic<int> g_engOvN{0};
static void EngOvFree(int i, uint32_t gen) {   // 그래픽 버퍼가 지워질 때 (우리 표시가 풀리며) — gen 이 다르면 그 칸은 이미 다른 버퍼 것
    AcquireSRWLockExclusive(&g_engOvLk);
    EngOvEnt &E = g_engOv[i];
    if (E.obj.load() && E.gen == gen) {
        E.valid = false; E.st = nullptr; E.G = nullptr; E.obj = 0;
        for (uint32_t k = 0; k < E.ringN; k++) if (E.ring[k]) { E.ring[k]->Release(); E.ring[k] = nullptr; }
        E.ringN = 0; E.ringPos = 0;
        if (E.shadow) VirtualFree(E.shadow, 0, MEM_RELEASE);
        E.shadow = nullptr; E.mapped = nullptr; E.size = 0; E.locks = 0; E.bad = false;
        g_engOvN.fetch_sub(1);
    }
    ReleaseSRWLockExclusive(&g_engOvLk);
}
struct EngOvOwner final : public IUnknown {
    volatile LONG rc = 1;
    int slot = -1;
    uint32_t gen = 0;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **pp) override {
        if (!pp) return E_POINTER;
        if (IsEqualIID(id, __uuidof(IUnknown))) { *pp = static_cast<IUnknown *>(this); AddRef(); return S_OK; }
        *pp = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return (ULONG)InterlockedIncrement(&rc); }
    ULONG STDMETHODCALLTYPE Release() override {
        LONG r = InterlockedDecrement(&rc);
        if (!r) { if (slot >= 0) EngOvFree(slot, gen); delete this; }
        return (ULONG)r;
    }
};
static inline int EngOvFind(int64_t obj) {
    if (!g_engOvN.load(std::memory_order_relaxed)) return -1;
    for (int i = 0; i < 4; i++) if (g_engOv[i].obj.load(std::memory_order_relaxed) == obj) return i;
    return -1;
}
static inline void EngOvInval(int i, int why) {
    if (g_engOv[i].valid.exchange(false)) g_engOvInval[why & 3].fetch_add(1, std::memory_order_relaxed);
}
static int EngOvAdd(int64_t obj, ID3D11Buffer *G, uint64_t n) {
    uint8_t *mem = (uint8_t *)VirtualAlloc(nullptr, (SIZE_T)n, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!mem) return -1;
    int slot = -1;
    uint32_t gen = 0;
    static uint32_t s_gen = 0;
    AcquireSRWLockExclusive(&g_engOvLk);
    for (int i = 0; i < 4; i++) if (!g_engOv[i].obj.load()) { slot = i; break; }
    if (slot >= 0) {
        EngOvEnt &E = g_engOv[slot];
        E.shadow = mem; E.size = n; E.locks = 0; E.valid = false; E.bad = false; E.st = nullptr; E.mapped = nullptr;
        E.gen = gen = ++s_gen;
        E.G = G; E.obj = obj;
        g_engOvN.fetch_add(1);
    }
    ReleaseSRWLockExclusive(&g_engOvLk);
    if (slot < 0) { VirtualFree(mem, 0, MEM_RELEASE); return -1; }
    EngOvOwner *o = new (std::nothrow) EngOvOwner();
    if (!o) { EngOvFree(slot, gen); return -1; }
    o->slot = slot; o->gen = gen;
    if (FAILED(G->SetPrivateDataInterface(kEngOvGuid, o))) { o->slot = -1; o->Release(); EngOvFree(slot, gen); return -1; }
    o->Release();   // 이제 그래픽 버퍼가 들고 있음 — 버퍼가 지워지면 EngOvFree
    return slot;
}
typedef uint64_t (*PFN_EngOvLock)(int64_t, int64_t *, int, int64_t, uint64_t);
static uint64_t Eng_OvLock(int64_t obj, int64_t *pp, int type, int64_t off, uint64_t n) {   // 토막 FUN_14095E3E0 안 call 자리 — 버퍼 통째 잠그기
    PFN_EngOvLock orig = (PFN_EngOvLock)(g_exeBase + kEngOvLock);
    int e = obj ? EngOvFind(obj) : -1;
    uint8_t *rend = *(uint8_t **)(g_exeBase + kEngUpRend);
    int why = 0;
    const bool shape = type == 1 && pp && obj && off == 0 && n >= kEngOvMin && n <= kEngOvMax && rend && *(const int *)(obj + 0x4C) != 3 && *(ID3D11Buffer **)(obj + 0x18);
    const bool on = EngOvOn();
    if (shape) {   // R42: 지도 겹침 같은 큰 버퍼 통째 쓰기 잠그기가 실제로 오는지 — E10 허락·일찍 끝내기 판단에 씀
        g_engOvSeenQpc.store(Qpc(), std::memory_order_relaxed);
        if (on) g_engOvSeenOn.fetch_add(1, std::memory_order_relaxed);
    }
    if (!on) why = 1;
    else if (!shape) why = 2;
    else if (e >= 0 && g_engOv[e].bad.load()) why = 6;
    if (why) {
        if (e >= 0) EngOvInval(e, 0);   // 그림자가 있는 버퍼를 다른 길로 잠금 → 그림자를 버리고 다음에 다시 채움
        if (why != 2) g_engOvWhy[why].fetch_add(1, std::memory_order_relaxed);
        return orig(obj, pp, type, off, n);
    }
    ID3D11DeviceContext *ctx = *(ID3D11DeviceContext **)(rend + 0x10);
    ID3D11Device *dev = *(ID3D11Device **)(rend + 0x3078);
    ID3D11Buffer *G = *(ID3D11Buffer **)(obj + 0x18);
    if (!ctx || !dev) { g_engOvWhy[2].fetch_add(1, std::memory_order_relaxed); if (e >= 0) EngOvInval(e, 0); return orig(obj, pp, type, off, n); }
    if (g_engOvCtxInfo.empty()) {   // R39: 진단 — 게임이 쓰는 문맥 함수표가 어디 것인지 한 번 적음
        void **vt = *(void ***)ctx;
        g_engOvCtxInfo = Fmt("함수표 %s · 열기 칸 %s · 닫기 칸 %s", ModOf(vt).c_str(), ModOf(vt[C_Map]).c_str(), ModOf(vt[C_Unmap]).c_str());
        LOG("14단계 엔진: 지도 겹침 — 게임 문맥 %s", g_engOvCtxInfo.c_str());
    }
    D3D11_BUFFER_DESC bd;
    G->GetDesc(&bd);
    if (bd.ByteWidth < n || (bd.BindFlags & (D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_RENDER_TARGET | D3D11_BIND_STREAM_OUTPUT))) {
        g_engOvWhy[2].fetch_add(1, std::memory_order_relaxed); if (e >= 0) EngOvInval(e, 0); return orig(obj, pp, type, off, n);
    }
    if (e >= 0 && (g_engOv[e].G.load() != G || g_engOv[e].size != n)) { EngOvFree(e, g_engOv[e].gen); e = -1; }
    if (e < 0) e = EngOvAdd(obj, G, n);
    if (e < 0) { g_engOvWhy[4].fetch_add(1, std::memory_order_relaxed); return orig(obj, pp, type, off, n); }
    EngOvEnt &E = g_engOv[e];
    int64_t t0 = Qpc();
    g_engOvIn.fetch_add(1);
    bool mt0 = *(volatile char *)(rend + 0x2F85) != 0;
    CRITICAL_SECTION *cs0 = (mt0 && *(int64_t *)(rend + 0x30)) ? (CRITICAL_SECTION *)(*(int64_t *)(rend + 0x30) + 0x10) : nullptr;
    if (E.st.load() && E.valid.load()) {
        // 지난번 우리 잠그기의 닫기를 우리 걸기가 못 봄(그 사이 함수표가 바뀜 등) → 그때 그래픽 버퍼에 그림자 내용이 안 들어갔음.
        // 그림자 내용을 담은 임시 버퍼를 만들어 그래픽 버퍼에 통째로 다시 넣음 (Map 없이 처음 값으로) — 한 프레임 늦게 맞춰짐.
        E.st = nullptr; E.mapped = nullptr;
        g_engOvMiss.fetch_add(1);
        D3D11_BUFFER_DESC gd; G->GetDesc(&gd);
        D3D11_BUFFER_DESC rd = {}; rd.ByteWidth = gd.ByteWidth; rd.Usage = D3D11_USAGE_STAGING; rd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        uint8_t *full = E.shadow;
        std::vector<uint8_t> pad;
        if (gd.ByteWidth > E.size) { pad.assign(gd.ByteWidth, 0); memcpy(pad.data(), E.shadow, (size_t)E.size); full = pad.data(); }
        D3D11_SUBRESOURCE_DATA sdat = {full, 0, 0};
        ID3D11Buffer *fix = nullptr;
        bool fixed = false;
        if (gd.ByteWidth == E.size && SUCCEEDED(dev->CreateBuffer(&rd, &sdat, &fix)) && fix) {
            if (cs0) EnterCriticalSection(cs0);
            ctx->CopyResource(G, fix);
            if (cs0) LeaveCriticalSection(cs0);
            fix->Release();
            fixed = true;
        }
        if (++E.miss >= 3 || !fixed) {   // 자꾸 놓치면(또는 바로잡기 실패) 이 버퍼는 원래대로 — 원래 잠그기는 그래픽 버퍼를 읽어 오므로 이 뒤로는 원작과 같음
            E.bad = true; E.valid = false;
            LOG("14단계 엔진: 지도 겹침 — 닫기를 %u번 못 봄%s → 이 버퍼는 원래대로", E.miss, fixed ? "" : "(바로잡기 실패)");
            g_engOvIn.fetch_sub(1);
            return orig(obj, pp, type, off, n);
        }
    }
    *pp = 0;
    bool fill = !E.valid.load(), verify = !fill && (++E.locks % kEngOvVerifyEvery) == 0;
    bool mt = *(volatile char *)(rend + 0x2F85) != 0;
    const int arm = EngArmOf();
    CRITICAL_SECTION *cs = (mt && *(int64_t *)(rend + 0x30)) ? (CRITICAL_SECTION *)(*(int64_t *)(rend + 0x30) + 0x10) : nullptr;
    ID3D11Buffer **stg = (ID3D11Buffer **)(obj + 0x30);
    D3D11_MAPPED_SUBRESOURCE m = {};
    HRESULT hr = E_FAIL;
    bool seen = false;
    int64_t tCreate = 0, tCs = 0, tMap = 0;
    const D3D11_MAP mtype = (D3D11_MAP) * (const UINT *)(g_exeBase + kEngUpMapTab + (uintptr_t)type * 4);
    auto mapOne = [&](ID3D11Buffer *b, D3D11_MAP mt2, UINT fl, bool copyFirst) -> HRESULT {   // 우리 임시 버퍼 열기 (게임과 같은 잠금 안에서)
        E.st.store(b, std::memory_order_release);   // 우리 것 — Map 걸기가 '다른 길'로 보지 않게 먼저 적음
        E.mapSeen = false;
        int64_t a = Qpc();
        if (cs) EnterCriticalSection(cs);
        int64_t c = Qpc(); tCs += c - a;
        if (copyFirst) ctx->CopyResource(b, G);   // 처음·자가진단 때만 원래처럼 가져옴 (이때만 기다림)
        HRESULT r = ctx->Map(b, 0, mt2, fl, &m);
        seen = E.mapSeen.load();
        if (SUCCEEDED(r) && m.pData && !seen) { E.st = nullptr; E.mapped = nullptr; ctx->Unmap(b, 0); }   // R39: 이 열기가 우리 걸기를 안 거침 → 닫기도 못 볼 것
        if (cs) LeaveCriticalSection(cs);
        tMap += Qpc() - c;
        if (FAILED(r)) E.st = nullptr;
        return r;
    };
    if (fill || verify) {   // 처음 채움·자가진단: 읽을 수 있는 임시 버퍼를 새로 만들어 원래처럼 가져옴
        D3D11_BUFFER_DESC sd = {};
        sd.ByteWidth = bd.ByteWidth; sd.Usage = D3D11_USAGE_STAGING; sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ | D3D11_CPU_ACCESS_WRITE;
        int64_t a = Qpc();
        hr = dev->CreateBuffer(&sd, nullptr, stg);
        tCreate += Qpc() - a;
        if (FAILED(hr) || !*stg) { EngUpReport(rend, (int)hr); g_engOvIn.fetch_sub(1); g_engOvWhy[7].fetch_add(1); return 0; }
        hr = mapOne(*stg, D3D11_MAP_READ_WRITE, 0, true);
    } else {
        // R40: 임시 버퍼를 매 프레임 새로 만들지 않고 몇 개를 돌려 씀. 그래픽카드가 아직 그 버퍼를 읽는 중이면(기다리지 않기 표시로 확인) 다음 것.
        //  다 바쁘고 4개를 다 만들었으면 그때만 기다림. 내용은 닫을 때 그림자를 통째로 옮겨 쓰므로 무엇이 들어 있었든 상관없음.
        ID3D11Buffer *S = nullptr;
        for (uint32_t k = 0; k < E.ringN && !S; k++) {
            uint32_t idx = (E.ringPos + k) % E.ringN;
            hr = mapOne(E.ring[idx], mtype, D3D11_MAP_FLAG_DO_NOT_WAIT, false);
            if (hr == DXGI_ERROR_WAS_STILL_DRAWING) { g_engOvRingBusy.fetch_add(1, std::memory_order_relaxed); continue; }
            if (FAILED(hr) || !m.pData || !seen) break;
            S = E.ring[idx]; E.ringPos = (idx + 1) % E.ringN; g_engOvRingHit.fetch_add(1, std::memory_order_relaxed);
        }
        if (!S && (hr == DXGI_ERROR_WAS_STILL_DRAWING || E.ringN == 0) && E.ringN < 4) {
            D3D11_BUFFER_DESC sd = {};
            sd.ByteWidth = bd.ByteWidth; sd.Usage = D3D11_USAGE_STAGING; sd.CPUAccessFlags = *(const UINT *)(g_exeBase + kEngUpCpuTab + (uintptr_t)type * 4);
            ID3D11Buffer *nb = nullptr;
            int64_t a = Qpc();
            hr = dev->CreateBuffer(&sd, nullptr, &nb);
            tCreate += Qpc() - a;
            if (SUCCEEDED(hr) && nb) {
                E.ring[E.ringN++] = nb;
                g_engOvRingNew.fetch_add(1, std::memory_order_relaxed);
                hr = mapOne(nb, mtype, 0, false);
                if (SUCCEEDED(hr) && m.pData && seen) S = nb;
            }
        }
        if (!S && hr == DXGI_ERROR_WAS_STILL_DRAWING && E.ringN) {   // 다 바쁨 — 이번만 기다림
            g_engOvRingWait.fetch_add(1, std::memory_order_relaxed);
            uint32_t idx = E.ringPos % E.ringN;
            hr = mapOne(E.ring[idx], mtype, 0, false);
            if (SUCCEEDED(hr) && m.pData && seen) { S = E.ring[idx]; E.ringPos = (idx + 1) % E.ringN; }
        }
        if (S) { S->AddRef(); *stg = S; }   // 게임 풀기가 놓을 몫 하나 (우리 몫은 고리에 남음)
    }
    if (SUCCEEDED(hr) && m.pData && !seen) {
        if (*stg && (fill || verify)) { (*stg)->Release(); *stg = nullptr; }
        g_engOvWhy[3].fetch_add(1);
        g_engOvIn.fetch_sub(1);
        return orig(obj, pp, type, off, n);
    }
    if (FAILED(hr) || !m.pData || !*stg) {
        EngUpReport(rend, FAILED(hr) ? (int)hr : (int)E_FAIL);
        E.st = nullptr;
        if (*stg && (fill || verify)) { (*stg)->Release(); }
        *stg = nullptr;
        g_engOvIn.fetch_sub(1); g_engOvWhy[7].fetch_add(1);
        return 0;
    }
    g_engOvPh[arm][0].fetch_add((uint64_t)(TicksMs(tCreate) * 1000.0), std::memory_order_relaxed);
    g_engOvPh[arm][1].fetch_add((uint64_t)(TicksMs(tCs) * 1000.0), std::memory_order_relaxed);
    g_engOvPh[arm][2].fetch_add((uint64_t)(TicksMs(tMap) * 1000.0), std::memory_order_relaxed);
    g_engOvPhN[arm].fetch_add(1, std::memory_order_relaxed);
    if (fill) { memcpy(E.shadow, m.pData, (size_t)n); E.valid = true; g_engOvInit.fetch_add(1, std::memory_order_relaxed); }
    else if (verify) {
        g_engOvVer.fetch_add(1, std::memory_order_relaxed);
        if (memcmp(E.shadow, m.pData, (size_t)n) != 0) {
            size_t k = 0; while (k < n && E.shadow[k] == ((const uint8_t *)m.pData)[k]) k++;
            g_engOvBad.fetch_add(1);
            E.bad = true;   // 우리가 모르는 길로 버퍼가 바뀜 → 이 버퍼는 앞으로 원래대로
            memcpy(E.shadow, m.pData, (size_t)n);
            LOG("14단계 엔진: 지도 겹침 자료 자가진단 — 그림자가 그래픽 버퍼와 다름(%llu바이트째부터, 크기 %llu) → 이 버퍼는 원래대로 돌림",
                (unsigned long long)k, (unsigned long long)n);
        }
    }
    E.mapped = (uint8_t *)m.pData; E.off = 0; E.n = n;
    *pp = (int64_t)E.shadow;
    *(int *)(obj + 0x48) = type; *(int64_t *)(obj + 0x38) = off; *(uint64_t *)(obj + 0x40) = n;
    g_engOvIn.fetch_sub(1);
    g_engOvLiveQpc.store(Qpc(), std::memory_order_relaxed);
    if (!fill && !verify) g_engOvFast.fetch_add(1, std::memory_order_relaxed);
    g_engOvBytes.fetch_add(n, std::memory_order_relaxed);
    g_engOvUs.fetch_add((uint64_t)(TicksMs(Qpc() - t0) * 1000.0), std::memory_order_relaxed);
    return n & 0xFFFFFFFFull;
}
static void EngOvOnUnmap(ID3D11Resource *r) {   // fg.inc Hk_Unmap 에서 — 모든 Unmap 마다라 가볍게
    if (!g_engOvN.load(std::memory_order_relaxed)) return;
    for (int i = 0; i < 4; i++) {
        EngOvEnt &E = g_engOv[i];
        if ((ID3D11Resource *)E.st.load(std::memory_order_acquire) == r) {   // 게임 풀기가 우리 임시 버퍼를 닫음 → 그림자를 통째로 옮겨 씀
            g_engOvIn.fetch_add(1);
            int64_t t0 = Qpc();
            if (E.mapped && E.shadow) memcpy(E.mapped + E.off, E.shadow + E.off, (size_t)E.n);
            E.mapped = nullptr;
            E.st.store(nullptr, std::memory_order_release);
            uint64_t cu = (uint64_t)(TicksMs(Qpc() - t0) * 1000.0);
            g_engOvCopyUs.fetch_add(cu, std::memory_order_relaxed);
            g_engOvPh[EngArmOf()][3].fetch_add(cu, std::memory_order_relaxed);
            g_engOvIn.fetch_sub(1);
            return;
        }
        if ((ID3D11Resource *)E.G.load(std::memory_order_relaxed) == r) EngOvInval(i, 1);   // 그래픽 버퍼를 직접 열었다 닫음 → 내용이 바뀌었을 수 있음
    }
}
static void EngOvOnMap(ID3D11Resource *r, int t) {   // fg.inc Hk_Map 에서 (읽기·쓰기·읽고쓰기만)
    if (!g_engOvN.load(std::memory_order_relaxed)) return;
    UINT bw = 0; int stg = -1;
    for (int i = 0; i < 4; i++) {
        EngOvEnt &E = g_engOv[i];
        if (!E.obj.load(std::memory_order_relaxed)) continue;
        if ((ID3D11Resource *)E.st.load(std::memory_order_acquire) == r) { E.mapSeen = true; return; }   // 우리 것 — 우리 열기가 걸기를 거쳤다는 표시
        if ((ID3D11Resource *)E.G.load(std::memory_order_relaxed) == r) { EngOvInval(i, 1); continue; }
        if (!E.valid.load(std::memory_order_relaxed)) continue;
        if (stg < 0) {
            stg = 0;
            D3D11_RESOURCE_DIMENSION dim = D3D11_RESOURCE_DIMENSION_UNKNOWN;
            r->GetType(&dim);
            if (dim == D3D11_RESOURCE_DIMENSION_BUFFER) { D3D11_BUFFER_DESC d; ((ID3D11Buffer *)r)->GetDesc(&d); if (d.Usage == D3D11_USAGE_STAGING) { stg = 1; bw = d.ByteWidth; } }
        }
        if (stg == 1 && bw == E.size) EngOvInval(i, 2);   // 같은 크기 임시 버퍼를 다른 길로 열음 = 그 버퍼를 원래 잠그기로 연 것일 수 있음
    }
    (void)t;
}
static void EngOvInstall() {
    std::string how;
    const uint8_t *th = (const uint8_t *)(g_exeBase + 0x95E3E0), *lk = (const uint8_t *)(g_exeBase + kEngOvLock), *ul = (const uint8_t *)(g_exeBase + kEngOvUnlock);
    static const uint8_t kTh[16] = {0x48, 0x83, 0xEC, 0x38, 0x48, 0x8B, 0x41, 0x10, 0x45, 0x33, 0xC9, 0x48, 0x89, 0x44, 0x24, 0x20};
    static const uint8_t kLk[14] = {0x40, 0x53, 0x57, 0x41, 0x54, 0x41, 0x57, 0x48, 0x81, 0xEC, 0x98, 0x00, 0x00, 0x00};
    static const uint8_t kUl[8] = {0x4C, 0x8B, 0xDC, 0x53, 0x48, 0x83, 0xEC, 0x70};
    const uint8_t *tab = (const uint8_t *)(g_exeBase + kEngUpMapTab);
    if (!Readable(th, 32) || memcmp(th, kTh, 16) != 0) how = "토막 바이트가 다름";
    else if (!Readable(lk, 16) || memcmp(lk, kLk, 14) != 0) how = "잠그기 함수 첫머리를 다른 모드가 바꿈";
    else if (!Readable(ul, 16) || memcmp(ul, kUl, 8) != 0) how = "풀기 함수 첫머리를 다른 모드가 바꿈";
    else if (!Readable(tab, 0x20) || *(const UINT *)(tab + 4) != 2 || *(const UINT *)(tab + 0x10 + 4) != 0x10000) how = "잠그기 방식 표가 다름";
    else if (!o_Unmap || !o_Map) how = "그래픽 열기·닫기 걸기가 없음";
    bool ok = how.empty() && EngPatchCall(kEngOvCallSite, kEngOvLock, (void *)Eng_OvLock, how);
    if (ok) { g_ovMapFn = EngOvOnMap; g_ovUnmapFn = EngOvOnUnmap; }
    g_engOvOk = ok ? 1 : 0;
    g_engOvHow = ok ? "걺" : "못 걺 — " + how;
    LOG("14단계 엔진: 지도 겹침 자료 올리기 빠르게 %s", g_engOvHow.c_str());
}

// ---------------- 걸기 (엔진 스레드) — 함수 몸은 안 건드림, 타이틀이 뜬 뒤에 (다른 모드들이 시작할 때 거는 게 다 끝난 뒤)
static bool g_eng2Seen = false;
static bool Eng2Ready() {   // 타이틀이 떴거나, 게임 안인데 세력 생각이 안 도는 때
    if (g_eng2Seen) return true;
    if (!g_exeOk) return false;
    const uint8_t *mgr = (const uint8_t *)(g_exeBase + kEngMgr);
    if (!Readable(mgr, 0x28)) return false;
    uint64_t n = *(const uint64_t *)(mgr + 0x10);
    uint8_t *const *arr = *(uint8_t *const *const *)(mgr + 0x20);
    if (!n || n > 24 || !arr || !Readable(arr, (size_t)n * 8)) return false;
    bool title = false, game = false, strat = false;
    for (uint64_t i = 0; i < n; i++) {
        const uint8_t *st = arr[i];
        if (!st || !Readable(st + 0x70, 40)) continue;
        char nm[40]; memcpy(nm, st + 0x70, 39); nm[39] = 0;
        if (!strcmp(nm, "CTitleState")) title = true;
        if (!strcmp(nm, "CGameState")) game = true;
        if (strstr(nm, "Strategy")) strat = true;
    }
    if (title || (game && !strat)) { g_eng2Seen = true; LOG("14단계 엔진: %s — 날짜 진행 밀림 없애기를 지금 걺", title ? "타이틀이 뜸" : "게임 안(세력 생각 안 도는 때)"); }
    return g_eng2Seen;
}
static void Eng2Install() {
    if (!Eng2Ready()) return;
    if (g_engPaceOk.load() < 0) {
        void **vt = (void **)(g_exeBase + kEngProgVt);
        if (Readable(vt + 5, 8)) {
            void *cur = vt[5];
            if (cur == (void *)(g_exeBase + kEngDateFn)) {
                void *o = nullptr;
                if (PatchSlot(vt, 5, (void *)Eng_Date, &o)) { o_engDate = (PFN_Eng8)o; g_engPaceOk = 1; } else g_engPaceOk = 0;
                LOG("14단계 엔진: 날짜 진행 밀림 없애기 %s (CProgressState 가상표 5번 칸)", g_engPaceOk.load() == 1 ? "걸음" : "칸 바꾸기 실패 → 끔");
            } else if (cur != (void *)Eng_Date && g_exeOk) {
                g_engPaceOk = 0;
                LOG("14단계 엔진: 날짜 기계 칸을 다른 모드가 이미 바꿈(%s) → 날짜 진행 밀림 없애기 끔", ModOf(cur).c_str());
            }
        }
    }
    if (g_engBarOk.load() < 0) EngBarInstall();   // E8 — 타이틀
    if (g_engUpOk.load() < 0) { if (g_engUpWant.load()) EngUpInstall(); else g_engUpOk = 0; }   // E10 (R36) — 타이틀. R43 판정으로 늘 끔 → 호출 자리를 아예 안 바꿈(원작 그대로)
    if (g_engOvOk.load() < 0) EngOvInstall();     // E11 (R38) — 타이틀
    if (g_engPrepOk.load() < 0 && g_engPaceOk.load() >= 0) {   // E7 — E4 와 같은 때(타이틀)
        void **vt = (void **)(g_exeBase + kEngStratVt);
        std::string how;
        if (!Readable(vt + 5, 8) || vt[1] != (void *)(g_exeBase + 0x44BAD0)) how = "가상표 모양이 다름";
        else if (vt[5] != (void *)(g_exeBase + kEngStratUpd)) how = "전략 화면 매 프레임 칸을 다른 모드가 이미 바꿈(" + ModOf(vt[5]) + ")";
        if (how.empty()) {
            void *o = nullptr;
            if (!PatchSlot(vt, 5, (void *)Eng_StratUpd, &o)) how = "칸 바꾸기 실패";
            else {
                o_engStratUpd = (PFN_Eng8)o;
                if (!EngPatchCall(kEngPrepSite, kEngPrepFn, (void *)Eng_Prep, how)) { void *x = nullptr; PatchSlot(vt, 5, o, &x); o_engStratUpd = nullptr; }
                else g_engStratWrapped = true;
            }
        }
        g_engPrepOk = how.empty() ? 1 : 0;
        LOG("14단계 엔진: 전략 화면 들어갈 때 멈칫 없애기 %s%s", how.empty() ? "걺" : "못 걺 → 끔 — ", how.c_str());
    }
}
static std::string Eng2Report() {
    std::string r;
    {
        static const char *kW[8] = {"", "꺼짐(설정·끔 순)", "모양이 다름", "", "", "", "", "만들기·열기 실패"};
        uint64_t f = g_engUpFast.load();
        std::string w;
        for (int i = 1; i < 8; i++) if (g_engUpWhy[i].load()) w += Fmt(" %s %llu", kW[i], (unsigned long long)g_engUpWhy[i].load());
        r += Fmt("  · E10 그리기 자료 올리기 빠르게(R37 — 가져오기 없이 잠그기, R38부터 E11 과 함께만): 걸기 %s · 바꾼 잠그기 %llu번 (한 번 평균 %.3fms, 합 %.0fMB) · 원래대로 넘김:%s\r\n", g_engUpHow.c_str(), (unsigned long long)f,
                 f ? g_engUpUs.load() / 1000.0 / f : 0.0, g_engUpBytes.load() / 1048576.0, w.empty() ? " 없음" : w.c_str());
    }
    {
        static const char *kW[8] = {"", "꺼짐(설정·끔 순)", "", "열기가 우리 걸기를 안 거침", "그림자 칸 없음", "", "자가진단 불일치·닫기 놓침으로 끈 버퍼", "만들기·열기 실패"};
        uint64_t f = g_engOvFast.load(), all = f + g_engOvInit.load() + g_engOvVer.load();
        std::string w;
        for (int i = 1; i < 8; i++) if (g_engOvWhy[i].load() && kW[i][0]) w += Fmt(" %s %llu", kW[i], (unsigned long long)g_engOvWhy[i].load());
        r += Fmt("  · E11 지도 겹침 자료 올리기 빠르게(R38 — 그림자 메모리): 걸기 %s · 기다림 없이 잠금 %llu번 · 처음 채움 %llu번 · 자가진단 %llu번 중 다름 %llu번 · 잠그기 한 번 평균 %.3fms · 닫을 때 옮겨 쓰기 한 번 %.3fms · 합 %.0fMB\r\n",
                 g_engOvHow.c_str(), (unsigned long long)f, (unsigned long long)g_engOvInit.load(), (unsigned long long)g_engOvVer.load(), (unsigned long long)g_engOvBad.load(),
                 all ? g_engOvUs.load() / 1000.0 / all : 0.0, all ? g_engOvCopyUs.load() / 1000.0 / all : 0.0, g_engOvBytes.load() / 1048576.0);
        r += Fmt("    그림자 버림(다음에 다시 채움): 다른 길로 잠금 %llu · 그래픽 버퍼 직접 열림 %llu · 같은 크기 임시 버퍼 열림 %llu · 닫기 놓쳐 바로잡음 %llu · 원래대로 넘김:%s\r\n",
                 (unsigned long long)g_engOvInval[0].load(), (unsigned long long)g_engOvInval[1].load(), (unsigned long long)g_engOvInval[2].load(), (unsigned long long)g_engOvMiss.load(), w.empty() ? " 없음" : w.c_str());
        r += Fmt("    지도 겹침 잠그기가 E11 켠 순에 온 횟수(R42): %llu번 — 0이면 이번 판에는 그 기다림 자리가 없었음(E11 이 할 일 없음, E10 은 혼자 돎)\r\n", (unsigned long long)g_engOvSeenOn.load());
        r += Fmt("    임시 버퍼 돌려 쓰기(R40): 다시 씀 %llu · 그래픽카드가 아직 읽는 중이라 다음 것 %llu · 새로 만듦 %llu · 다 바빠서 기다림 %llu\r\n",
                 (unsigned long long)g_engOvRingHit.load(), (unsigned long long)g_engOvRingBusy.load(), (unsigned long long)g_engOvRingNew.load(), (unsigned long long)g_engOvRingWait.load());
        static const char *kArm[4] = {"원작", "기존 개선", "기존 + E11", "모두 켬"};
        for (int a = 2; a < 4; a++) {
            uint64_t pn = g_engOvPhN[a].load();
            if (!pn) continue;
            r += Fmt("    %s 순 잠그기 한 번: 만들기 %.3fms · 잠금 기다림 %.3fms · 열기 %.3fms · 닫을 때 옮겨 쓰기 %.3fms (%llu번)\r\n", kArm[a],
                     g_engOvPh[a][0].load() / 1000.0 / pn, g_engOvPh[a][1].load() / 1000.0 / pn, g_engOvPh[a][2].load() / 1000.0 / pn, g_engOvPh[a][3].load() / 1000.0 / pn, (unsigned long long)pn);
        }
        if (!g_engOvCtxInfo.empty()) r += "    게임 문맥: " + g_engOvCtxInfo + "\r\n";
    }
    r += Fmt("  · E9 세력 넘어갈 때 기다림 줄이기(R31 — 같은 화면 안에서 이어서): 걸기 %s · 이어서 처리 %llu번(내리기 %llu·올리기 %llu) · 바쁨이라 안 함 %llu · 아래 상태 매 프레임 일 건너뜀 %llu번\r\n",
             g_engHopOk.load() == 1 ? "됨" : g_engHopOk.load() == 0 ? ("못 함 — " + g_engHopWhy).c_str() : "아직(전략 화면을 아직 못 봄)", (unsigned long long)(g_engChainPop.load() + g_engChainPush.load()),
             (unsigned long long)g_engChainPop.load(), (unsigned long long)g_engChainPush.load(), (unsigned long long)g_engChainBusy.load(), (unsigned long long)g_engChainLowerSkip.load());
    r += Fmt("  · E8 세력 차례 표시 빠르게: 걸기 %s · 지금 속도 %.0f\r\n", g_engBarOk.load() == 1 ? "됨" : g_engBarOk.load() == 0 ? "못 함" : "아직", g_engBarRate ? *g_engBarRate : 0.0f);
    r += Fmt("  · E4 날짜 진행 밀림 없애기: 걸기 %s · 밀린 일 한 프레임 %llu번 중 기다림에 셈 %llu번\r\n", g_engPaceOk.load() == 1 ? "됨" : g_engPaceOk.load() == 0 ? "못 함" : "아직",
             (unsigned long long)g_engPaceSpill.load(), (unsigned long long)g_engPaceAdd.load());
    {
        uint64_t n = g_engPrepRuns.load();
        r += Fmt("  · E7 전략 화면 들어갈 때 멈칫 없애기: 걸기 %s · 따로 한 번 %llu (한 번 평균 %.1fms, 가장 김 %.1fms), 그동안 넘긴 프레임 %llu, 그냥 한 번 %llu, 그 계산 도중 날 처리 불림 %llu번(0이어야 함 — 불리면 끝날 때까지 기다림)\r\n",
                 g_engPrepOk.load() == 1 ? "됨" : g_engPrepOk.load() == 0 ? "못 함" : "아직", (unsigned long long)n, n ? g_engPrepUs.load() / 1000.0 / n : 0.0,
                 g_engPrepUsMax.load() / 1000.0, (unsigned long long)g_engPrepWaitFrames.load(), (unsigned long long)g_engPrepSync.load(), (unsigned long long)g_engPrepDateWait.load());
    }
    return r;
}

// ---------------- 대화 창·목록 창 동안 프레임 생성 잠깐 끔 (2026-12-05 대화 창, v1.1.2 2026-12-11 목록·명령 창) — fg.inc FgDialogHold 가 씀
//  게임 자신도 '대화 창이 떠 있나'를 이 이름들로 봄: FUN_140499b80 → FUN_140572490(상태 관리자, 이름) = 상태 +0x70 이름 비교
//  (CCmnYesNoState · CWaitState · CCmnNarrationState · CCmnPersonSerifState). 여기에 포로 처우·승진·등용 대화·사건 창을 더함. CWaitState(기다림)는 뺌.
static const char *const kFgDlgNames[] = {
    "CCmnPersonSerifState", "CCmnNarrationState", "CCmnYesNoState", "CCmnYesNoCustomState", "CCmnYesNoWaitState",
    "CTreatPrisonerState", "CStrategyCreditRankupState", "CStrategyEmployTalkState", "CStrategyFirstExplainTalkState",
    "CEventPlaybackState", "CEventNarrationState", "CEventModalState", "CEventResultState", "CPoemEventState"};
//  v1.1.2 (제보 12.11 '등용창·무장 일람 창이 뜰 때 원본보다 끊김'): 지도를 뒤에 흐리게 깔고 뜨는 목록·명령 창.
//  프레임 생성이 켜져 있으면 창(글자·창 층)은 진짜 프레임에서만 움직이고 진짜 프레임 상한도 절반 → 창이 뜨는 움직임이 원본보다 거칢.
//  엔비디아 안내도 '화면 대부분을 덮는 메뉴·반투명 창에선 프레임 생성을 끄라'고 함. 그래서 이 창이 맨 위에 있는 동안 끔.
//  · CDataSelectState<Data>: 무장 일람 등 모든 목록 창(CDataSelectDlgBase<T> 36가지)이 쓰는 상태 — 기드라 FUN_140244f20 가 이 이름으로 쌓음
//  · 명령 창: HUD 값 → 상태 표(대도서관 ui_native 4.x, FUN_140451550). 지도에서 고르는 단계(출정·계략·군단 신설의 도시 고르기·이동 등)는 넣지 않음
//    — 그 단계는 지도가 움직여 프레임 생성이 이득이고, 창 상태 위에 지도 고르기 상태가 쌓이므로 '맨 위'만 봄(대화 창은 위 2칸)
//  · 환경설정(CConfigDlgState)은 뺌 — 프레임 생성 설정을 바꾸며 화면 수치를 보는 곳이라 꺼지면 헷갈림
static const char *const kFgWinNames[] = {
    "CDataSelectState<Data>", "CPersonSelectState",
    "CInfoMenuState", "CInfoDlgState", "CInfoBelongingsState", "CInfoDestinyState", "CHistoryLogState", "CChronologyState",
    "CEventLogState", "CTodoState", "CHelpCommandState", "CSaveLoadState", "CSaveState", "CInputStringState",
    "CStrategyGovernmentState", "CSelectGovernmentSlotState", "CStrategyPostState", "CStrategyDoctrinePanelState",
    "CStrategyEditDistrictState", "CStrategyNewDistrictSetupState", "CStrategyPersonGroupEditState",
    "CStrategySearchState", "CStrategyEmployState", "CStrategyHireState", "CStrategyItemState", "CStrategyRewardState",
    "CStrategyBanishState", "CStrategyLearnState", "CStrategyMediationState", "CStrategyCreditGiveState",
    "CStrategyDiplomacyState", "CTreatDiplomacyState", "CStrategyTradeState", "CProposalAdoptState", "CEventCommandState",
    "CStrategyAdviceState", "CStrategyUnitMakeState", "CStrategyTransportState", "CStrategyMerchantState", "CMerchantState",
    "CEditInGameMenuState", "CEditInGameSingleEditState", "CEditInGameForceEditState", "CEditInGameForceDiplomacyState",
    "CEditInGameForceDoctrinePointState", "CEditInGameCityEditState", "CEditInGameCityResourceState", "CEditInGameAreaEditState",
    "CEditInGameAreaDevelopmentState", "CItemEditInGameState"};
static std::atomic<bool> g_fgWinOn{true};      // 목록 창 끄기 (자동 시험이 예전 방식과 번갈아 비교할 때만 끔)
static std::atomic<int> g_fgHoldKind{0};       // 지금 끈 까닭: 1 대화 창, 2 목록·명령 창 (기록용)
static const char *g_fgHoldName = nullptr;     // 그 상태 이름 (기록용, 게임 한 바퀴 스레드만 씀)
static void FgDialogTick() {   // 계산 줄, 게임 한 바퀴가 끝난 직후 (상태 쌓음을 바꾸는 바로 그 스레드라 겹침 없음)
    if (!g_exeOk || g_fgWant.load(std::memory_order_relaxed) < 1) { g_fgDlgHold.store(0, std::memory_order_relaxed); return; }
    const char *hit = nullptr;
    int kind = 0;
    const uint8_t *mgr = (const uint8_t *)(g_exeBase + kEngMgr);
    uint64_t n = *(const uint64_t *)(mgr + 0x10);
    uint8_t *const *arr = *(uint8_t *const *const *)(mgr + 0x20);
    if (n && n <= 24 && arr) {
        for (uint64_t k = 0; k < 2 && k < n && !hit; k++) {   // 대화 창: 맨 위와 그 아래 한 칸 (창 위에 잠깐 뜨는 작은 상태가 있어도 놓치지 않게)
            const uint8_t *st = arr[n - 1 - k];
            if (!st) continue;
            const char *nm = (const char *)(st + 0x70);
            if (nm[0] != 'C') continue;
            for (const char *d : kFgDlgNames) if (!strncmp(nm, d, 39)) { hit = d; kind = 1; break; }
        }
        if (!hit && g_fgWinOn.load(std::memory_order_relaxed)) {   // 목록·명령 창: 맨 위만 (CWaitState 기다림은 건너뛰고 그 아래)
            for (uint64_t k = 0; k < 2 && k < n; k++) {
                const uint8_t *st = arr[n - 1 - k];
                if (!st) break;
                const char *nm = (const char *)(st + 0x70);
                if (!strncmp(nm, "CWaitState", 39)) continue;
                if (nm[0] == 'C') for (const char *d : kFgWinNames) if (!strncmp(nm, d, 39)) { hit = d; kind = 2; break; }
                break;
            }
        }
    }
    int h = g_fgDlgHold.load(std::memory_order_relaxed);
    static int64_t s_lastHit = 0;
    int64_t now = Qpc();
    if (!hit) {   // 창이 사라진 뒤 0.15초 + 2바퀴 지나면 0 — 창이 바뀌는 사이(창 → 기다림 → 다음 창)에 켰다 껐다 하지 않게
        if (h > 0 && TicksMs(now - s_lastHit) >= 150.0) g_fgDlgHold.store(h - 1, std::memory_order_relaxed);
        return;
    }
    s_lastHit = now;
    g_fgDlgHold.store(3, std::memory_order_relaxed);
    g_fgHoldKind.store(kind, std::memory_order_relaxed);
    g_fgHoldName = hit;
    if (h == 0) {
        g_fgDlgSeenAt.store(now);
        static std::atomic<int> logN{0};
        if (logN++ < 40) LOG("%s(%s) — 창이 떠 있는 동안 프레임 생성 잠깐 끔", kind == 1 ? "대화 창" : "목록·명령 창", hit);
    }
}
