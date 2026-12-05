// ---------------------------------------------------------------- 14단계: 엔진 성능 측정 · 자동 시험
// 평소엔 꺼져 있음. 켜는 법 (시험 도구가 파일을 만들고 끝나면 지움):
//   SAN14_DLSS\성능측정.txt  — 측정만 (게임을 평소처럼 켜 두면 기록)
//   SAN14_DLSS\성능시험.txt  — 자동 시험: 타이틀에서 '이어하기' → 진행 버튼 자동 → 정해진 시간 측정 → 게임 끔
// 재는 것
//   ① 게임 스레드마다 어느 함수에서 시간을 쓰는지 (스레드를 잠깐 세워 실행 위치와 스택을 봄, 2ms마다)
//   ② 게임 계산 줄(한 바퀴 함수)·그리기 줄(넘기기) 프레임 시간과 멈칫
//   ③ 그리기 호출 수·CPU 가 매 프레임 올려보내는 데이터 양 (그래픽카드로 옮길 거리)
//   ④ 게임 날짜가 하루 넘어가는 데 걸린 실제 시간 + 하루마다 지문(날짜·난수) — 바꾸기 전후 결과 대조용
// 안전
//   · 자동 시험은 저장·자동 저장을 막음 (게임 설정의 자동 저장 끔 비트 + 세이브 폴더 쓰기 막기, 끝나면 되돌림)
//   · 스레드를 세운 동안에는 메모리 할당·잠금·기록을 안 함 (멈춘 스레드가 잡은 잠금을 기다리지 않게)
//   · 11월 5일판(실행 파일 6AD06F53)에서만 자동 시험 — 다른 판은 측정만
#include <tlhelp32.h>
#include <array>
#include <utility>
extern "C" {
extern const int C_DrawIndexed, C_DrawIndexedInstanced, C_DrawInstanced, C_Dispatch, C_ExecuteCommandList;
}
static std::atomic<uint32_t> g_pfRenderTid{0};
// S14-R13 측정 보강: 지금 게임이 뭘 하는 중인지 (계산 줄이 매 바퀴 정함) — 표본·프레임·그래픽카드 기록을 나눠 봄
static std::atomic<int> g_pfPhaseNow{2};   // 0 날짜 진행(보통 날) 1 순 첫날·순 처리 2 그 밖(차례 화면·타이틀·불러오기)
static const char *const kPfPhaseName[3] = {"날짜 진행 — 보통 날", "순 첫날·순 처리", "그 밖 — 차례 화면·타이틀·불러오기"};
static std::atomic<int> g_pfDom{0};        // 지금 날짜의 '일' (1·11·21 = 순 첫날)
static std::atomic<bool> g_pfFinishing{false};
// S14-R14: 부대 수 구간 · 번갈아 켜기(순마다 A/B) — 개선 기능은 B(1)일 때만 켜짐 (기준 측정에서는 둘 다 같은 원작 → 측정 흔들림 크기)
static std::atomic<int> g_pfArmies{-1};   // 지금 부대 수 (하루 한 번 셈)
static bool g_pfAltOnOff = false;   // R28: 비교 시험 2번째 — 순마다 모두 켬 ↔ 모두 끔 번갈아 (같은 판 안에서 설정별 비교)
static std::atomic<int> g_pfAB{0};        // R18: 0..3 = 비트 0 E2 몫 줄이기, 비트 1 E3 순 계산 따로 하기 (순마다 1씩 → 2×2 번갈아)
static const int kPfAbN = 4;
// R19: 시험 내내 개선 모두 켬 (번갈아 켜기 안 함) — 통합패치 충돌 고침 확인 + 개선을 켠 채 게임이 흘러간 모습(부대 수 등)을
//      원작으로만 돈 R15·R16·R17 과 같은 날짜끼리 비교 (YOO: 출병이 준 게 개선 때문인지)
static const bool kPfAllOn = true;
// R20: 측정을 R16 수준으로 가볍게 — 상태 함수·순 단계 감싸기와 집중 표본을 끔 (정식판과 가장 가깝게: 개선 켬 + 표본만)
//      R18b·R19(측정 장치 많음)에서 부대 수가 원작 시험(R15~R17)보다 1년 뒤부터 15~25% 적었음 → 측정 장치 탓인지 개선 탓인지 가림
static const bool kPfLight = true;
// R22: 원작 기준 시험 — 시험 도구 2번이 성능시험.txt 에 "bench orig" 를 씀 → 개선 둘 다 끈 채 같은 시험 (맵 확장 등 다른 모드가 바뀌면
//      원작 쪽 부대 수 기준도 바뀌므로, 같은 모드 구성에서 원작 한 번을 다시 재어 개선 켠 시험과 비교)
static bool g_pfBenchOrig = false;
// R23: 비교 시험 — 시험 도구 1번이 같은 세이브로 원작 10분(pair1) → 개선 10분(pair2)을 연달아 돌림 (맵 확장이 바뀌어도 같은 구성끼리 비교)
//  pair1: 시작할 때 세이브 표시(날짜·씨앗)를 성능시험_짝.txt 에 적음. pair2: 타이틀에서 '이어하기'를 저절로 누르고, 열린 세이브가
//  1번째와 같은지 시작할 때 확인 — 다르면 시험 안 하고 끔(결과 again → 시험 도구가 다시 켜서 사용자가 직접 열게 함)
//  끝까지 돌면 보고서를 SAN14_기록\DLSS_기록\비교시험\1_원작_*, 2_개선_* 로 복사. 결과 표시 SAN14_DLSS\성능시험_결과.txt (ok·again·fail-…)
static int g_pfPair = 0;
static bool g_pfPairManual = false;
static std::string g_pfResult;
static int64_t g_pfTitleIdle2 = 0, g_pfContAt = 0;
static bool g_pfContTried = false;
static std::wstring PfMine(const wchar_t *n) { return g_gameDir + L"SAN14_DLSS\\" + n; }
static void PfWriteSmall(const std::wstring &p, const std::string &t) {
    HANDLE h = CreateFileW(p.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD w = 0; WriteFile(h, t.data(), (DWORD)t.size(), &w, nullptr); CloseHandle(h);
}
static std::string PfReadSmall(const std::wstring &p) {
    HANDLE h = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return "";
    char buf[256] = {}; DWORD rd = 0; ReadFile(h, buf, sizeof(buf) - 1, &rd, nullptr); CloseHandle(h);
    std::string r(buf, rd);
    while (!r.empty() && (r.back() == '\r' || r.back() == '\n' || r.back() == ' ')) r.pop_back();
    return r;
}
static bool PfCopyShared(const std::wstring &src, const std::wstring &dst) {   // 쓰는 중인 기록.log 도 복사되게 (쓰기 공유로 읽음)
    HANDLE a = CreateFileW(src.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (a == INVALID_HANDLE_VALUE) return false;
    HANDLE b = CreateFileW(dst.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (b == INVALID_HANDLE_VALUE) { CloseHandle(a); return false; }
    static char buf[1 << 16]; DWORD rd = 0, w = 0; bool ok = true;
    while (ReadFile(a, buf, sizeof(buf), &rd, nullptr) && rd) { if (!WriteFile(b, buf, rd, &w, nullptr) || w != rd) { ok = false; break; } }
    CloseHandle(a); CloseHandle(b);
    return ok;
}
static const char *const kPfAbName[kPfAbN] = {"원작 (모두 끔)", "기존 개선만", "E10 끔 (나머지 모두 켬)", "E10 켬 (나머지 모두 켬)"};   // R43: E10 켬/끔만 비교
static const int kPfArmAB[kPfAbN] = {0, 0x7F, 0x17F, 0x1FF};   // R38: 순마다 4가지 번갈아 — g_engAB 비트 (7 = E10, 8 = E11)
// R43: E10 켬/끔 둘만, 순마다 번갈아. 한 달 3순이라 달 첫 순은 저절로 번갈아 가고, 1년 36순(짝수)이라 해 첫 순이 한쪽에 몰리지 않게 해마다 한 칸 뒤집음.
//  (R42 실수: 3가지를 순마다 돌려 '모두 켬'이 늘 매달 첫 순에만 걸림.) 1,700일로 미리 계산: 날 860/840, 상·중·하순 28~29씩, 달 첫 순 29/28, 해 첫 순 3/2.
static inline int PfArmFor(int y, int m, int d) { int jun = (d - 1) / 10; if (jun > 2) jun = 2; if (jun < 0) jun = 0; long J = ((long)y * 12 + (m - 1)) * 3 + jun; return ((J + y) & 1) ? 3 : 2; }
struct PfBlk2 { int arm; bool yearStart; std::vector<float> g[2]; };   // 순 묶음별 넘긴 간격 (0 보통 날, 1 순 첫날·순 처리) — 흔들림 범위(묶음 다시 뽑기)용
static std::vector<PfBlk2> g_pfBlk2;
static const char *const kPfBkName[4] = {"부대 0~49", "부대 50~99", "부대 100~149", "부대 150 이상"};
struct PfMemPt { float sec, wsMB, privMB; int armies, days, ab; float vLocMB, vSysMB; };
static std::vector<PfMemPt> g_pfMem;
static inline int PfBucket(int n) { return n < 0 ? -1 : n < 50 ? 0 : n < 100 ? 1 : n < 150 ? 2 : 3; }
static int64_t g_pfStartQpc = 0;
static uintptr_t g_pfSelfLo = 0, g_pfSelfHi = 0, g_pfTextLo = 0, g_pfTextHi = 0;
// S14-R16: 읽어도 되는지 확인을 싸게 — R15 까지는 프레임마다 Readable(VirtualQuery)을 여러 번 불렀는데,
//  게임 객체는 게임 자체 힙(0xB800000 바이트 한 덩어리) 안에 있어서 윈도우가 그 큰 덩어리 크기를 매번 다시 세느라 한 번에 1ms 가까이 걸림
//  → 측정판 게임 계산 줄 시간의 56%가 이 확인이었음(프레임마다 약 10ms). 측정 숫자를 망가뜨림.
//  이제: 실행 파일 이미지·게임 힙 안이면 바로 통과, 그 밖은 한 번 확인한 페이지를 기억.
static uintptr_t g_pfHeapLo = 0, g_pfHeapHi = 0;
static bool g_pfHeapTried = false;
static volatile uintptr_t g_pfPageOk[256];
static volatile LONG g_pfPageN = 0;
static void PfHeapInit() {
    if (g_pfHeapTried || !g_exeOk) return;
    uintptr_t b = *(volatile uintptr_t *)(g_exeBase + 0x27D40C0);   // 게임 힙 시작 (FUN_1403fddb0 이 DAT_1427d40c0 에 넣음)
    if (!b) return;
    g_pfHeapTried = true;
    MEMORY_BASIC_INFORMATION m;
    if (VirtualQuery((void *)b, &m, sizeof(m)) && m.State == MEM_COMMIT && !(m.Protect & (PAGE_GUARD | PAGE_NOACCESS)) &&
        (uintptr_t)m.BaseAddress + m.RegionSize >= b + 0xB800000) {
        g_pfHeapLo = b; g_pfHeapHi = b + 0xB800000;
        LOG("14단계 측정: 게임 힙 %llX~%llX — 이 안은 읽기 확인 없이 읽음", (unsigned long long)g_pfHeapLo, (unsigned long long)g_pfHeapHi);
    } else LOG("14단계 측정: 게임 힙이 한 덩어리로 다 잡혀 있지 않음 → 페이지 기억만 씀");
}
static bool PfReadable(const void *p, size_t n) {
    uintptr_t a = (uintptr_t)p, e = a + n;
    if (!a || e < a) return false;
    if (a >= g_exeBase && e <= g_exeBase + g_exeSize) return true;
    if (!g_pfHeapTried) PfHeapInit();
    if (g_pfHeapLo && a >= g_pfHeapLo && e <= g_pfHeapHi) return true;
    uintptr_t p0 = a >> 12, p1 = (e - 1) >> 12;
    bool ok0 = false, ok1 = false;
    for (int i = 0; i < 256; i++) { uintptr_t v = g_pfPageOk[i]; if (v == p0) ok0 = true; if (v == p1) ok1 = true; }
    if (ok0 && ok1) return true;
    if (!Readable(p, n)) return false;
    g_pfPageOk[InterlockedIncrement(&g_pfPageN) & 255] = p0;
    if (p1 != p0) g_pfPageOk[InterlockedIncrement(&g_pfPageN) & 255] = p1;
    return true;
}

// 11월 5일판 자리 (대도서관 docs/orig rules_time.md·build_addresses.md 기준판 = 이 판, 기드라로 확인)
static const uintptr_t kPfStateMgrGet = 0x11040;     // FUN_140011040 → 상태 관리자 (DAT_141b65100)
static const uintptr_t kPfStateFind = 0x572490;      // FUN_140572490(관리자, 이름) → 상태
static const uintptr_t kPfStateIsTop = 0x572670;     // FUN_140572670(상태) → 맨 위인지
static const uintptr_t kPfContinue = 0x4A6410;       // FUN_1404a6410(타이틀) — 타이틀 메뉴 1000번 '이어하기' (CLoadState)
static const uintptr_t kPfTitleVt = 0x13E7E98, kPfTitleUpd = 0x50DEC0;       // CTitleState 가상표 · 칸 5 (갱신)
static const uintptr_t kPfUserVt = 0x13D9430, kPfUserUpd = 0x44ED30;         // CUserStrategyState 가상표 · 칸 5
static const uintptr_t kPfCfgGet = 0x3EC1A0;         // FUN_1403ec1a0 → 설정 (+0x7A0 비트 7 = AUTOSAVE_DISABLE, FUN_1403f2f40)
static const uintptr_t kPfDateAdv = 0x33EB20;        // FUN_14033eb20 — 날짜 2시간 넘기기 (하루 = 12번) — 코드가 풀렸는지 확인용으로만 읽음
static const uintptr_t kPfRng = 0x1A4AB80;           // DAT_141a4ab80 — 게임 난수 (32비트, FUN_1403fdff0)
static const uintptr_t kPfStateMgr = 0x1B65100;      // 상태 관리자 (+0x10 개수, +0x20 상태 배열, 상태 이름 +0x70)

// ---- ① 표본 표 (스레드를 세운 동안엔 할당 없이 이 표에만 씀)
enum { PF_LOGIC = 0, PF_RENDER, PF_OTHER, PF_HITCH, PF_DAY1, PF_HL, PF_HR, PF_HO, PF_K };   // R17: 멈칫 동안 계산 줄만(HL)·그리기 줄만(HR)·다른 스레드만(HO)   // PF_DAY1: 순 첫날·순 처리 동안 (계산 줄 + 다른 스레드) — S14-R13
struct PfEnt { uint32_t key; uint32_t self[PF_K]; uint32_t incl[PF_K]; };
static const uint32_t kPfTab = 1u << 17;
static PfEnt *g_pfTab;
static uint32_t g_pfTabUsed, g_pfTabFull;
static uint64_t g_pfSamp[PF_K], g_pfSampExe[PF_K];
struct PfMod { uintptr_t lo, hi; char name[48]; uint32_t cnt[PF_K]; bool sys; };
static const int kPfModMax = 256;   // R34: 128 → 256 (모드·드라이버 DLL 이 많으면 128 을 넘어 그 뒤 모듈이 '못 찾음'이 될 수 있었음)
static PfMod g_pfMods[kPfModMax];
static std::atomic<int> g_pfModCapHit{0};
static int g_pfModN;
static uint8_t g_pfStk[8192];   // 4096 만 채움 — 되감기(메모리 확인 호출자)가 조금 넘어 읽어도 안전하게 여유
static PfEnt *PfSlot(uint32_t key) {
    uint32_t h = (key * 2654435761u) & (kPfTab - 1);
    for (uint32_t i = 0; i < 128; i++) {
        PfEnt &e = g_pfTab[(h + i) & (kPfTab - 1)];
        if (e.key == key) return &e;
        if (e.key == 0) {
            if (g_pfTabUsed > kPfTab * 3 / 4) { g_pfTabFull++; return nullptr; }
            e.key = key; g_pfTabUsed++; return &e;
        }
    }
    g_pfTabFull++;
    return nullptr;
}
static int PfModOf(uintptr_t a) {
    for (int i = 0; i < g_pfModN; i++) if (a >= g_pfMods[i].lo && a < g_pfMods[i].hi) return i;
    return -1;
}
static void PfModsRefresh() {   // 스레드를 세우지 않은 때에만
    HMODULE ms[512]; DWORD need = 0;
    if (!EnumProcessModules(GetCurrentProcess(), ms, sizeof(ms), &need)) return;
    int n = (int)std::min<DWORD>(need / sizeof(HMODULE), 512);
    for (int i = 0; i < n; i++) {
        MODULEINFO mi = {};
        if (!GetModuleInformation(GetCurrentProcess(), ms[i], &mi, sizeof(mi))) continue;
        uintptr_t lo = (uintptr_t)mi.lpBaseOfDll;
        bool have = false;
        for (int k = 0; k < g_pfModN; k++) if (g_pfMods[k].lo == lo) { have = true; break; }
        if (have) continue;
        if (g_pfModN >= kPfModMax) { g_pfModCapHit.fetch_add(1); continue; }   // R34: 한도 넘음 — 보고서에 적음
        PfMod &m = g_pfMods[g_pfModN];
        memset(&m, 0, sizeof(m));
        m.lo = lo; m.hi = lo + mi.SizeOfImage;
        wchar_t p[MAX_PATH]; GetModuleFileNameW(ms[i], p, MAX_PATH);
        const wchar_t *b = p; for (const wchar_t *q = p; *q; ++q) if (*q == L'\\') b = q + 1;
        std::string u = W2U(b); snprintf(m.name, sizeof(m.name), "%s", u.c_str());
        {   // R17: 윈도우 폴더 안 DLL = 시스템
            wchar_t wd[MAX_PATH] = {}; UINT wn = GetSystemWindowsDirectoryW(wd, MAX_PATH);
            m.sys = wn && !_wcsnicmp(p, wd, wn);
        }
        g_pfModN++;
    }
}
static inline bool PfIsRet(uintptr_t v) {   // 실행 파일 코드 안이고 바로 앞이 call 명령이면 돌아갈 자리
    if (v < g_pfTextLo + 8 || v >= g_pfTextHi) return false;
    const uint8_t *p = (const uint8_t *)v;
    if (p[-5] == 0xE8) return true;                                              // call rel32
    if (p[-6] == 0xFF && p[-5] == 0x15) return true;                             // call [rip+x]
    if (p[-2] == 0xFF && (p[-1] & 0xF8) == 0xD0) return true;                    // call reg
    if (p[-3] == 0x41 && p[-2] == 0xFF && (p[-1] & 0xF8) == 0xD0) return true;   // call r8~r15
    if (p[-3] == 0xFF && (p[-2] & 0xF8) == 0x50) return true;                    // call [reg+d8]
    if (p[-4] == 0xFF && (p[-3] & 0xF8) == 0x50 && (p[-2] & 7) == 4) return true;   // call [reg+sib+d8]
    if (p[-6] == 0xFF && (p[-5] & 0xF8) == 0x90) return true;                    // call [reg+d32]
    if (p[-7] == 0xFF && (p[-6] & 0xF8) == 0x90) return true;                    // call [reg+sib+d32]
    if (p[-2] == 0xFF && (p[-1] & 0xF8) == 0x10 && (p[-1] & 7) != 4 && (p[-1] & 7) != 5) return true;   // call [reg]
    return false;
}
// ---- S14-R14: 자주 불리는 '메모리 확인'(ntdll NtQueryVirtualMemory) 호출자 — 표본 실행 위치가 그 함수 안이면
//      복사해 둔 스택으로 되감아 ntdll·kernelbase·kernel32 밖 첫 함수를 셈 (스레드는 이미 다시 돎 — 복사본만 읽음)
static uintptr_t g_pfQvmLo = 0, g_pfQvmHi = 0;
static uintptr_t g_pfSysLo[3], g_pfSysHi[3];
struct PfQvm { int16_t mod; uint32_t fn; uint32_t n[PF_K]; uintptr_t raw; };   // R34: raw = 이름 없는 코드면 그 주소 그대로 (풀이용)
static PfQvm g_pfQvm[128];
static int g_pfQvmN;
static uint64_t g_pfQvmSamp[PF_K], g_pfQvmLost;
static inline bool PfSysPc(uintptr_t a) {
    for (int i = 0; i < 3; i++) if (a >= g_pfSysLo[i] && a < g_pfSysHi[i]) return true;
    return false;
}
static void PfQvmCaller(const CONTEXT &c0, SIZE_T got, int cls, bool hitch, bool d1) {
    g_pfQvmSamp[cls]++;
    if (hitch) g_pfQvmSamp[PF_HITCH]++;
    if (d1) g_pfQvmSamp[PF_DAY1]++;
    alignas(16) CONTEXT c = c0;
    uintptr_t base = (uintptr_t)g_pfStk, orig = c0.Rsp;
    auto inCopy = [&](uintptr_t a) { return a >= base && a + 8 <= base + got; };
    c.Rsp = base;
    if (c0.Rbp >= orig && c0.Rbp < orig + got) c.Rbp = base + (c0.Rbp - orig);
    for (int f = 0; f < 10; f++) {
        uintptr_t pc = c.Rip;
        if (!pc) break;
        if (f > 0 && !PfSysPc(pc)) {
            int mi = PfModOf(pc);
            DWORD64 ib = 0;
            PRUNTIME_FUNCTION rf = RtlLookupFunctionEntry(pc, &ib, nullptr);
            uint32_t fn = rf ? rf->BeginAddress : (mi >= 0 ? (uint32_t)(pc - g_pfMods[mi].lo) : (uint32_t)pc);
            int k = -1;
            for (int i = 0; i < g_pfQvmN; i++) if (g_pfQvm[i].mod == mi && g_pfQvm[i].fn == fn) { k = i; break; }
            if (k < 0 && g_pfQvmN < 128) { k = g_pfQvmN++; g_pfQvm[k].mod = (int16_t)mi; g_pfQvm[k].fn = fn; memset(g_pfQvm[k].n, 0, sizeof(g_pfQvm[k].n)); g_pfQvm[k].raw = (mi < 0 && !rf) ? pc : 0; }
            if (k >= 0) { g_pfQvm[k].n[cls]++; if (hitch) g_pfQvm[k].n[PF_HITCH]++; if (d1) g_pfQvm[k].n[PF_DAY1]++; }
            return;
        }
        if (!inCopy(c.Rsp)) break;
        DWORD64 ib = 0;
        PRUNTIME_FUNCTION rf = RtlLookupFunctionEntry(pc, &ib, nullptr);
        if (!rf) { c.Rip = *(const uint64_t *)c.Rsp; c.Rsp += 8; }
        else {
            PVOID hd = nullptr; DWORD64 est = 0;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, ib, pc, rf, &c, &hd, &est, nullptr);
        }
    }
    g_pfQvmLost++;
}
// ---- S14-R15: ntdll 안 어디서 시간을 쓰나 (기다림·잠금·힙) — 실행 위치가 ntdll 이면 그 함수 시작으로 묶음, 이름은 내보낸 이름이 있을 때만
struct PfNt { uint32_t fn; uint32_t n[PF_K]; };
static PfNt g_pfNt[512];
static int g_pfNtN;
static uint64_t g_pfNtSamp[PF_K];
static std::vector<std::pair<uint32_t, const char *>> g_pfNtExp;   // (RVA, 이름) — PfInit 에서 만듦, 그 뒤엔 읽기만
static void PfNtInit() {
    HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    if (!nt) return;
    auto *dos = (IMAGE_DOS_HEADER *)nt;
    auto *nh = (IMAGE_NT_HEADERS64 *)((uint8_t *)nt + dos->e_lfanew);
    auto &dd = nh->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (!dd.VirtualAddress) return;
    auto *ed = (IMAGE_EXPORT_DIRECTORY *)((uint8_t *)nt + dd.VirtualAddress);
    const uint32_t *fns = (const uint32_t *)((uint8_t *)nt + ed->AddressOfFunctions);
    const uint32_t *nms = (const uint32_t *)((uint8_t *)nt + ed->AddressOfNames);
    const uint16_t *ords = (const uint16_t *)((uint8_t *)nt + ed->AddressOfNameOrdinals);
    g_pfNtExp.reserve(ed->NumberOfNames);
    for (DWORD i = 0; i < ed->NumberOfNames; i++) {
        uint32_t rva = fns[ords[i]];
        if (rva >= dd.VirtualAddress && rva < dd.VirtualAddress + dd.Size) continue;   // 넘겨주기
        g_pfNtExp.push_back({rva, (const char *)nt + nms[i]});
    }
    std::sort(g_pfNtExp.begin(), g_pfNtExp.end(), [](auto &a, auto &b) { return a.first < b.first || (a.first == b.first && strcmp(a.second, b.second) < 0); });
}
static const char *PfNtName(uint32_t rva, bool exact) {
    auto it = std::upper_bound(g_pfNtExp.begin(), g_pfNtExp.end(), std::make_pair(rva, (const char *)"\xff\xff"),
                               [](auto &a, auto &b) { return a.first < b.first; });
    if (it == g_pfNtExp.begin()) return nullptr;
    --it;
    if (exact && it->first != rva) return nullptr;
    uint32_t r0 = it->first;
    while (it != g_pfNtExp.begin() && (it - 1)->first == r0) --it;   // 같은 자리 이름 중 첫째 (Nt/Zw 는 Nt 가 앞)
    return it->second;
}
static inline void PfNtCount(uintptr_t rip, int cls, bool hitch, bool d1) {
    if (rip < g_pfSysLo[0] || rip >= g_pfSysHi[0]) return;
    g_pfNtSamp[cls]++; if (hitch) g_pfNtSamp[PF_HITCH]++; if (d1) g_pfNtSamp[PF_DAY1]++;
    DWORD64 ib = 0;
    PRUNTIME_FUNCTION rf = RtlLookupFunctionEntry(rip, &ib, nullptr);
    uint32_t fn = rf ? rf->BeginAddress : (uint32_t)(rip - g_pfSysLo[0]) | 0x80000000u;   // 끝 비트 = 잎 함수(시스템 호출 문 등)
    int k = -1;
    for (int i = 0; i < g_pfNtN; i++) if (g_pfNt[i].fn == fn) { k = i; break; }
    if (k < 0) { if (g_pfNtN >= 512) return; k = g_pfNtN++; g_pfNt[k].fn = fn; memset(g_pfNt[k].n, 0, sizeof(g_pfNt[k].n)); }
    g_pfNt[k].n[cls]++; if (hitch) g_pfNt[k].n[PF_HITCH]++; if (d1) g_pfNt[k].n[PF_DAY1]++;
}
// R17: 모드 DLL(시스템·실행 파일 밖) 안 함수별 표본 — 멈칫 동안 다른 모드가 무엇을 하나
struct PfModFn { int16_t mod; uint32_t fn; uint32_t n[PF_K]; };
static PfModFn g_pfModFn[512];
static int g_pfModFnN;
static void PfModFnCount(uintptr_t rip, int mi, int cls, bool hitch, bool day1, int hx) {
    if (mi < 0 || g_pfMods[mi].sys) return;
    DWORD64 ib = 0;
    PRUNTIME_FUNCTION rf = RtlLookupFunctionEntry(rip, &ib, nullptr);
    uint32_t fn = rf ? rf->BeginAddress : (uint32_t)((rip - g_pfMods[mi].lo) & ~0xFFFull) | 1u;   // 함수 표가 없으면 4KB 단위(끝 1 = 어림)
    int k = -1;
    for (int i = 0; i < g_pfModFnN; i++) if (g_pfModFn[i].mod == mi && g_pfModFn[i].fn == fn) { k = i; break; }
    if (k < 0) { if (g_pfModFnN >= 512) return; k = g_pfModFnN++; g_pfModFn[k].mod = (int16_t)mi; g_pfModFn[k].fn = fn; memset(g_pfModFn[k].n, 0, sizeof(g_pfModFn[k].n)); }
    PfModFn &e = g_pfModFn[k];
    e.n[cls]++; if (hitch) e.n[PF_HITCH]++; if (day1) e.n[PF_DAY1]++; if (hx >= 0) e.n[hx]++;
}
// R18 집중 표본 표: 무거운 곳마다 (함수 키 → 자기·포함 표본)
struct PfFocEnt { uint32_t key, self, incl; };
static const uint32_t kPfFocTab = 1u << 13;
static PfFocEnt (*g_pfFoc)[kPfFocTab] = nullptr;   // [FOC_N][kPfFocTab] — 측정 켤 때 만듦
static uint64_t g_pfFocSamp[FOC_N], g_pfFocFull[FOC_N];
static PfFocEnt *PfFocAt(int f, uint32_t key) {
    PfFocEnt *t = g_pfFoc[f];
    uint32_t h = (key * 2654435761u) & (kPfFocTab - 1);
    for (uint32_t i = 0; i < 64; i++) {
        PfFocEnt &e = t[(h + i) & (kPfFocTab - 1)];
        if (e.key == key) return &e;
        if (e.key == 0) { e.key = key; return &e; }
    }
    g_pfFocFull[f]++;
    return nullptr;
}
static int HmModAt(uintptr_t v);   // R33: health.inc — 게임·모드(윈도우 폴더 밖) 모듈 코드 안 주소면 모듈 번호, 아니면 -1
static const bool kPfFocSteps = true;   // R33: 가볍게(kPfLight)여도 순 단계 집중 표본은 켬 — 단계를 하는 스레드 하나만, 단계 도는 동안만
static std::atomic<uint64_t> g_pfHoldSeen{0}, g_pfHoldOther{0}, g_pfHoldSelf{0}, g_pfHoldFree{0};
static void PfSampleOne(HANDLE th, int cls, bool hitch, bool day1 = false, uint32_t tid = 0, int focOverride = -1) {
    alignas(16) CONTEXT ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
    if (SuspendThread(th) == (DWORD)-1) return;
    BOOL ok = GetThreadContext(th, &ctx);
    SIZE_T got = 0;
    if (ok) {
        static const SIZE_T tries[] = {4096, 1024, 256, 64};
        for (SIZE_T n : tries) if (ReadProcessMemory(GetCurrentProcess(), (void *)ctx.Rsp, g_pfStk, n, &got) && got) break;
    }
    ResumeThread(th);
    if (!ok) return;
    // ---- 여기부터 스레드는 다시 돎
    g_pfSamp[cls]++;
    if (hitch) g_pfSamp[PF_HITCH]++;
    if (day1) g_pfSamp[PF_DAY1]++;
    const int hx = hitch ? (cls == PF_LOGIC ? PF_HL : cls == PF_RENDER ? PF_HR : PF_HO) : -1;
    if (hx >= 0) g_pfSamp[hx]++;
    uintptr_t rip = ctx.Rip;
    if (rip >= g_pfQvmLo && rip < g_pfQvmHi) PfQvmCaller(ctx, got, cls, hitch, day1);   // S14-R14: '메모리 확인'을 누가 부르나
    PfNtCount(rip, cls, hitch, day1);   // R15
    int mi = PfModOf(rip);
    if (mi >= 0) { g_pfMods[mi].cnt[cls]++; if (hitch) g_pfMods[mi].cnt[PF_HITCH]++; if (day1) g_pfMods[mi].cnt[PF_DAY1]++; if (hx >= 0) g_pfMods[mi].cnt[hx]++; }
    if (mi >= 0 && !(rip >= g_exeBase && rip < g_exeBase + g_exeSize)) PfModFnCount(rip, mi, cls, hitch, day1, hx);   // R17
    uint32_t keys[16]; int nk = 0;
    if (rip >= g_pfTextLo && rip < g_pfTextHi) {
        g_pfSampExe[cls]++;
        uint32_t k = (uint32_t)(rip - g_exeBase);
        if (PfEnt *e = PfSlot(k)) { e->self[cls]++; if (hitch) e->self[PF_HITCH]++; if (day1) e->self[PF_DAY1]++; if (hx >= 0) e->self[hx]++; }
        if (hx >= 0) g_pfSampExe[hx]++;
        keys[nk++] = k;
    }
    size_t nq = got / 8;
    const uint64_t *q = (const uint64_t *)g_pfStk;
    for (size_t i = 0; i < nq && nk < 16; i++) {
        uintptr_t v = (uintptr_t)q[i];
        if (!PfIsRet(v)) continue;
        uint32_t k = (uint32_t)(v - g_exeBase);
        bool dup = false;
        for (int j = 0; j < nk; j++) if (keys[j] == k) { dup = true; break; }
        if (!dup) keys[nk++] = k;
    }
    for (int j = 0; j < nk; j++) {
        if (PfEnt *e = PfSlot(keys[j])) { e->incl[cls]++; if (hitch) e->incl[PF_HITCH]++; if (day1) e->incl[PF_DAY1]++; if (hx >= 0) e->incl[hx]++; }
    }
    // R18 집중 표본: 이 스레드가 지금 표지 붙은 일(전략 화면 들어가기·무거운 순 단계)을 하는 중이거나, 마우스 칸 정보 공급자 안
    if (g_pfFoc && (tid || focOverride >= 0) && (!kPfLight || kPfFocSteps)) {
        int fo = focOverride;
        if (fo < 0) for (int sl = 0; sl < 2; sl++) { int id = g_pfFocId[sl].load(); if (id >= 0 && g_pfFocTid[sl].load() == tid) { fo = id; break; } }
        if (fo == FOC_DAY) { int64_t e0 = g_pfDayEnter.load(std::memory_order_relaxed); if (!e0 || TicksMs(Qpc() - e0) < 30.0) fo = -1; }   // R35: 긴 한 번만
        if (fo < 0 && cls == PF_LOGIC && !kPfLight) for (int j = 0; j < nk; j++) if (keys[j] == 0x18D7DE) { fo = FOC_CURSOR; break; }
        if (fo >= 0 && fo < FOC_N) {
            g_pfFocSamp[fo]++;
            bool inExe = rip >= g_pfTextLo && rip < g_pfTextHi;
            uint32_t sk;
            if (inExe) sk = (uint32_t)(rip - g_exeBase);
            else if (rip >= g_pfSysLo[0] && rip < g_pfSysHi[0]) {   // R33: ntdll 이면 함수 자리까지 (기다림·잠금 종류)
                DWORD64 ib = 0;
                PRUNTIME_FUNCTION rf = RtlLookupFunctionEntry(rip, &ib, nullptr);
                sk = 0x40000000u | ((rf ? rf->BeginAddress : (uint32_t)(rip - g_pfSysLo[0])) & 0x3FFFFFFFu);
            } else sk = 0x80000000u | (uint32_t)(mi & 0xFFFF);   // 그 밖 모듈이면 모듈 번호
            if (PfFocEnt *e = PfFocAt(fo, sk)) e->self++;
            for (int j = 0; j < nk; j++) if (PfFocEnt *e = PfFocAt(fo, keys[j])) e->incl++;
            {   // R33: 스택 위 게임·모드 DLL(윈도우 폴더 밖, 실행 파일 말고) — 맵 확장·계절 등이 그 일 안에 끼어 있는지
                int seen[8], ns = 0;
                for (size_t i = 0; i < nq && ns < 8; i++) {
                    int m = HmModAt((uintptr_t)q[i]);
                    if (m < 0) continue;
                    bool dup = false;
                    for (int k = 0; k < ns; k++) if (seen[k] == m) { dup = true; break; }
                    if (dup) continue;
                    seen[ns++] = m;
                    if (PfFocEnt *e = PfFocAt(fo, 0x80000000u | (uint32_t)(m & 0xFFFF))) e->incl++;
                }
            }
        }
    }
}

// ---- 스레드 목록 (CPU 시간)
struct PfThr { DWORD tid; HANDLE h; uint64_t cpu0, cpuLast, cpuDelta; uintptr_t start; bool ours, alive; int cls; };
static PfThr g_pfThr[256];
static int g_pfThrN;
static uint64_t PfCpu(HANDLE h) {
    FILETIME a, b, k, u;
    if (!GetThreadTimes(h, &a, &b, &k, &u)) return 0;
    return (((uint64_t)k.dwHighDateTime << 32) | k.dwLowDateTime) + (((uint64_t)u.dwHighDateTime << 32) | u.dwLowDateTime);
}
typedef LONG(NTAPI *PFN_NtQIT)(HANDLE, int, PVOID, ULONG, PULONG);
// ---- S14-R34: 이 게임의 스레드 번호 목록 — 시스템 정보 한 번 묻기(NtQuerySystemInformation)로
//  R33 까지는 '스레드 목록 찍기(CreateToolhelp32Snapshot)'를 썼는데, 그건 컴퓨터 전체 스레드를 공유 메모리에 펼쳐
//  한 줄 읽을 때마다 매핑했다 풀어(Thread32Next) 측정 장치가 1초에 약 1만 7천 번 매핑·풀기를 했음 (시험판에만 있던 부담)
typedef LONG(NTAPI *PFN_NtQSI)(ULONG, PVOID, ULONG, PULONG);
struct NtThrBuf { uint8_t *p = nullptr; ULONG cap = 0; };
static int NtThreadIds(NtThrBuf &b, DWORD *out, int maxN) {   // 이 프로세스 스레드 번호 (실패면 -1) — 부르는 쪽마다 자기 버퍼
    static PFN_NtQSI qsi = (PFN_NtQSI)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQuerySystemInformation");
    if (!qsi) return -1;
    for (int tries = 0; tries < 6; tries++) {
        if (!b.p) { b.cap = b.cap ? b.cap : (1u << 20); b.p = (uint8_t *)VirtualAlloc(nullptr, b.cap, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE); if (!b.p) return -1; }
        ULONG need = 0;
        LONG st = qsi(5 /*SystemProcessInformation*/, b.p, b.cap, &need);
        if (st == (LONG)0xC0000004 /*INFO_LENGTH_MISMATCH*/) {
            VirtualFree(b.p, 0, MEM_RELEASE); b.p = nullptr;
            b.cap = std::max<ULONG>(b.cap * 2, (need + 0x40000) & ~0xFFFFu);
            if (b.cap > (64u << 20)) return -1;
            continue;
        }
        if (st < 0) return -1;
        // x64 배치: 프로세스 머리 0x100 바이트 (스레드 수 +0x04, 프로세스 번호 +0x50) 뒤에 스레드 0x50 바이트씩 (프로세스 번호 +0x28, 스레드 번호 +0x30)
        DWORD pid = GetCurrentProcessId();
        for (ULONG off = 0;;) {
            const uint8_t *e = b.p + off;
            if (off + 0x100 > b.cap) return -1;
            if ((DWORD)*(const uintptr_t *)(e + 0x50) == pid) {
                ULONG nt = *(const ULONG *)(e + 0x04);
                int n = 0;
                for (ULONG i = 0; i < nt && n < maxN; i++) {
                    const uint8_t *th = e + 0x100 + (size_t)i * 0x50;
                    if (th + 0x50 > b.p + b.cap) break;
                    if ((DWORD)*(const uintptr_t *)(th + 0x28) != pid) return -1;   // 배치가 다르면 쓰지 않음
                    out[n++] = (DWORD)*(const uintptr_t *)(th + 0x30);
                }
                return n;
            }
            ULONG nx = *(const ULONG *)e;
            if (!nx) return -1;
            off += nx;
        }
    }
    return -1;
}
static int ThreadIdsOfUs(NtThrBuf &b, DWORD *out, int maxN) {   // 위가 안 되면 예전 방식
    int n = NtThreadIds(b, out, maxN);
    if (n >= 0) return n;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) return -1;
    THREADENTRY32 te; te.dwSize = sizeof(te);
    DWORD pid = GetCurrentProcessId();
    n = 0;
    for (BOOL ok = Thread32First(snap, &te); ok && n < maxN; ok = Thread32Next(snap, &te)) if (te.th32OwnerProcessID == pid) out[n++] = te.th32ThreadID;
    CloseHandle(snap);
    return n;
}
static void PfThreadsRefresh() {
    static PFN_NtQIT qit = (PFN_NtQIT)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationThread");
    static NtThrBuf s_buf;
    static DWORD s_ids[2048];
    for (int i = 0; i < g_pfThrN; i++) g_pfThr[i].alive = false;
    int nIds = ThreadIdsOfUs(s_buf, s_ids, 2048);
    if (nIds < 0) return;
    DWORD me = GetCurrentThreadId();
    for (int j = 0; j < nIds; j++) {
        DWORD tid = s_ids[j];
        if (tid == me) continue;
        int f = -1;
        for (int i = 0; i < g_pfThrN; i++) if (g_pfThr[i].tid == tid) { f = i; break; }
        if (f < 0) {
            if (g_pfThrN >= 256) continue;
            HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, tid);
            if (!h) continue;
            PfThr &t = g_pfThr[g_pfThrN];
            memset(&t, 0, sizeof(t));
            t.tid = tid; t.h = h;
            if (qit) qit(h, 9 /*ThreadQuerySetWin32StartAddress*/, &t.start, sizeof(t.start), nullptr);
            t.ours = t.start >= g_pfSelfLo && t.start < g_pfSelfHi;
            t.cpu0 = t.cpuLast = PfCpu(h);
            f = g_pfThrN++;
        }
        g_pfThr[f].alive = true;
    }
    for (int i = 0; i < g_pfThrN; i++) {
        PfThr &t = g_pfThr[i];
        if (!t.alive) { t.cpuDelta = 0; continue; }
        uint64_t c = PfCpu(t.h);
        t.cpuDelta = c > t.cpuLast ? c - t.cpuLast : 0;
        t.cpuLast = c;
    }
}

// ---- ② 프레임 시간
struct PfHist { uint64_t n; double sum, mx; uint64_t b[8]; };   // <8 <16 <25 <33 <50 <100 <250 ≥250 ms
static inline void PfHistAdd(PfHist &h, double ms) {
    h.n++; h.sum += ms; if (ms > h.mx) h.mx = ms;
    static const double e[7] = {8, 16, 25, 33.4, 50, 100, 250};
    int i = 0; while (i < 7 && ms >= e[i]) i++;
    h.b[i]++;
}
static std::string PfHistStr(const PfHist &h) {
    if (!h.n) return "기록 없음";
    return Fmt("%llu번, 평균 %.2fms, 가장 김 %.1fms | 8ms 아래 %llu, 16 %llu, 25 %llu, 33 %llu, 50 %llu, 100 %llu, 250 %llu, 그 위 %llu",
               (unsigned long long)h.n, h.sum / h.n, h.mx, (unsigned long long)h.b[0], (unsigned long long)h.b[1], (unsigned long long)h.b[2],
               (unsigned long long)h.b[3], (unsigned long long)h.b[4], (unsigned long long)h.b[5], (unsigned long long)h.b[6], (unsigned long long)h.b[7]);
}
static PfHist g_pfLoopDur, g_pfLoopGap, g_pfPresGap, g_pfDayMs;
static int64_t g_pfLoopPrev = 0, g_pfPresPrev = 0;
// R40: 번갈아 4가지별 — 느린 프레임이 계산 줄 탓인지 그리기·그래픽카드 탓인지 (R39: 모두 켬의 가장 느린 1% 가 E11 만보다 낮음)
static int64_t g_pfRunQpc = 0;   // 진행 시작 때 (R40: 앞으로 옮김)
static PfHist g_pfLoopDurAB[4];
static std::atomic<float> g_pfLastLoopMs{0.f};
static uint64_t g_pfSlowAB[4][2];          // 날짜 진행 중 25ms 넘은 넘기기 간격: [0] 바로 앞 계산 줄 한 바퀴가 그 간격의 60% 넘음, [1] 아님
static double g_pfPresInAB[4], g_pfOurAB[4]; static uint64_t g_pfPresNAB[4];
struct PfWorst { double ms; double at; char what[200]; };
static PfWorst g_pfWorstLoop[12], g_pfWorstDay[12];
static SRWLOCK g_pfWorstLock = SRWLOCK_INIT;
static std::string PfStates();
static std::string PfDateStr();
static void PfWorstAdd(PfWorst *w, double ms, const std::string &what) {
    AcquireSRWLockExclusive(&g_pfWorstLock);
    int lo = 0;
    for (int i = 1; i < 12; i++) if (w[i].ms < w[lo].ms) lo = i;
    if (ms > w[lo].ms) {
        w[lo].ms = ms; w[lo].at = TicksMs(Qpc() - g_pfStartQpc) / 1000.0;
        snprintf(w[lo].what, sizeof(w[lo].what), "%s", what.c_str());
    }
    ReleaseSRWLockExclusive(&g_pfWorstLock);
}
static double g_pfWorstLoopMin = 0;
static void PfLoopDone(int64_t t0, int64_t t1) {   // 계산 줄에서
    double d = TicksMs(t1 - t0);
    PfHistAdd(g_pfLoopDur, d);
    PfHistAdd(g_pfLoopDurAB[g_pfAB.load(std::memory_order_relaxed) & 3], d);
    g_pfLastLoopMs.store((float)d, std::memory_order_relaxed);
    if (g_pfLoopPrev) PfHistAdd(g_pfLoopGap, TicksMs(t0 - g_pfLoopPrev));
    g_pfLoopPrev = t0;
    if (d > 40 && d > g_pfWorstLoopMin) {
        PfWorstAdd(g_pfWorstLoop, d, PfDateStr() + " · " + PfStates());
        AcquireSRWLockShared(&g_pfWorstLock);
        double mn = 1e9; for (auto &w : g_pfWorstLoop) mn = std::min(mn, w.ms);
        ReleaseSRWLockShared(&g_pfWorstLock);
        g_pfWorstLoopMin = mn;
    }
}

// ---- ③ 그리기 호출 · 올려보내는 데이터
static uint64_t g_pfDraws, g_pfInst, g_pfDisp, g_pfCmdLists, g_pfMaps, g_pfMapBytes;   // 그리기 줄에서만 씀
static uint64_t g_pfDrawFrames, g_pfDrawSum, g_pfDrawMax, g_pfMapSum, g_pfMapBytesSum, g_pfMapBytesMax, g_pfInstSum, g_pfDispSum, g_pfCmdSum;
typedef void(STDMETHODCALLTYPE *PFN_Pf4)(ID3D11DeviceContext *, UINT, UINT, INT);
typedef void(STDMETHODCALLTYPE *PFN_PfDraw)(ID3D11DeviceContext *, UINT, UINT);
typedef void(STDMETHODCALLTYPE *PFN_PfDII)(ID3D11DeviceContext *, UINT, UINT, UINT, INT, UINT);
typedef void(STDMETHODCALLTYPE *PFN_PfDI)(ID3D11DeviceContext *, UINT, UINT, UINT, UINT);
typedef void(STDMETHODCALLTYPE *PFN_PfDisp)(ID3D11DeviceContext *, UINT, UINT, UINT);
typedef void(STDMETHODCALLTYPE *PFN_PfECL)(ID3D11DeviceContext *, ID3D11CommandList *, BOOL);
static PFN_Pf4 o_pfDrawIdx; static PFN_PfDraw o_pfDraw; static PFN_PfDII o_pfDII; static PFN_PfDI o_pfDI; static PFN_PfDisp o_pfDisp; static PFN_PfECL o_pfECL;
static void STDMETHODCALLTYPE Pf_DrawIdx(ID3D11DeviceContext *c, UINT a, UINT b, INT d) { g_pfDraws++; o_pfDrawIdx(c, a, b, d); }
static void STDMETHODCALLTYPE Pf_Draw(ID3D11DeviceContext *c, UINT a, UINT b) { g_pfDraws++; o_pfDraw(c, a, b); }
static void STDMETHODCALLTYPE Pf_DII(ID3D11DeviceContext *c, UINT a, UINT n, UINT s, INT b, UINT si) { g_pfDraws++; g_pfInst += n; o_pfDII(c, a, n, s, b, si); }
static void STDMETHODCALLTYPE Pf_DI(ID3D11DeviceContext *c, UINT a, UINT n, UINT s, UINT si) { g_pfDraws++; g_pfInst += n; o_pfDI(c, a, n, s, si); }
static void STDMETHODCALLTYPE Pf_Disp(ID3D11DeviceContext *c, UINT x, UINT y, UINT z) { g_pfDisp++; o_pfDisp(c, x, y, z); }
static void STDMETHODCALLTYPE Pf_ECL(ID3D11DeviceContext *c, ID3D11CommandList *l, BOOL r) { g_pfCmdLists++; o_pfECL(c, l, r); }
struct PfCtxH { const int *slot; void *fn; void **orig; };
static PfCtxH g_pfCtxH[] = {
    {&C_DrawIndexed, (void *)Pf_DrawIdx, (void **)&o_pfDrawIdx}, {&C_Draw, (void *)Pf_Draw, (void **)&o_pfDraw},
    {&C_DrawIndexedInstanced, (void *)Pf_DII, (void **)&o_pfDII}, {&C_DrawInstanced, (void *)Pf_DI, (void **)&o_pfDI},
    {&C_Dispatch, (void *)Pf_Disp, (void **)&o_pfDisp}, {&C_ExecuteCommandList, (void *)Pf_ECL, (void **)&o_pfECL},
};
static bool g_pfCtxLogged = false;
static void PfCtxHooks() {   // 그리기 줄에서 (넘길 때마다 칸 확인 — d3d11 이 칸을 바꿔 쓰면 다시 걸음)
    if (!g_L.imm || !g_ctxVt) return;
    void **vt = *(void ***)g_L.imm;
    std::string s;
    for (auto &h : g_pfCtxH) {
        void *cur = vt[*h.slot];
        if (cur == h.fn) continue;
        bool d3d = (uintptr_t)cur >= g_d3d11Lo && (uintptr_t)cur < g_d3d11Hi;
        if (!d3d) continue;   // 다른 모듈(다른 모드)이 걸어 둔 칸은 안 건드림 — 세기만 못 할 뿐
        PatchSlot(vt, *h.slot, h.fn, h.orig);
        if (!g_pfCtxLogged) s += Fmt(" %d(%s)", *h.slot, ModOf(*h.orig).c_str());
    }
    if (!g_pfCtxLogged && !s.empty()) { g_pfCtxLogged = true; LOG("14단계 측정: 그리기 호출 세기 걸음:%s", s.c_str()); }
}
static void PfMapCount(ID3D11Resource *r, D3D11_MAP t) {   // Hk_Map 에서 (측정 중에만)
    g_pfMaps++;
    if (!r || (t != D3D11_MAP_WRITE_DISCARD && t != D3D11_MAP_WRITE_NO_OVERWRITE && t != D3D11_MAP_WRITE)) return;
    D3D11_RESOURCE_DIMENSION dim;
    r->GetType(&dim);
    if (dim != D3D11_RESOURCE_DIMENSION_BUFFER) return;
    D3D11_BUFFER_DESC bd;
    ((ID3D11Buffer *)r)->GetDesc(&bd);
    g_pfMapBytes += bd.ByteWidth;
}
// S14-R13: 최소 프레임(넘긴 간격, 하는 일별) · 그래픽카드 일한 시간(리플렉스 보고) · 만들기(셰이더·그림) — 그리기 줄에서 씀
static SRWLOCK g_pfPresLock = SRWLOCK_INIT;
static std::vector<float> g_pfPresMs[3];
static std::vector<float> g_pfPresBk[4][4];    // S14-R14: 날짜 진행 중(보통 날·순 첫날) A/B × 부대 수 구간 (R18: 2×2)
static std::vector<float> g_pfPresAB[4][3];    // A/B × 하는 일
static std::vector<float> g_pfAsyncGaps;       // R18: 순 계산을 화면과 따로 하는 동안 화면 간격
static std::atomic<uint32_t> g_pfJunN[4];       // R17: A/B 로 든 순 수
struct PfGpuAcc { int n = 0; double gpu = 0, sim = 0, queue = 0, pc = 0, gap = 0; };
static PfGpuAcc g_pfGpu[3];
static uint32_t g_pfGpuTick = 0;
static double g_pfGapSum[3] = {0, 0, 0};
static uint32_t g_pfGapN[3] = {0, 0, 0};
struct PfSaAcc { uint64_t n[SA_N]; double ms[SA_N]; uint64_t frames, hitch, hitchSh, hitchTex, hitchAny; double hitchShMs, hitchTexMs, hitchAnyMs, texMB; };
static PfSaAcc g_pfSa;
static void PfFrameSa(const SaFrame &f, float dt) {   // 넘기기 때 (layer.cpp, SaTake 바로 뒤)
    AcquireSRWLockExclusive(&g_pfPresLock);
    for (int k = 0; k < SA_N; k++) { g_pfSa.n[k] += f.n[k]; g_pfSa.ms[k] += f.ms[k]; }
    g_pfSa.texMB += f.texMB;
    g_pfSa.frames++;
    if (dt > 50) {
        g_pfSa.hitch++;
        if (f.n[SA_SH]) { g_pfSa.hitchSh++; g_pfSa.hitchShMs += f.ms[SA_SH]; }
        if (f.n[SA_TEX]) { g_pfSa.hitchTex++; g_pfSa.hitchTexMs += f.ms[SA_TEX]; }
        double any = 0; bool a = false;
        for (int k = 0; k < SA_OTH; k++) if (f.n[k]) { a = true; any += f.ms[k]; }
        if (a) { g_pfSa.hitchAny++; g_pfSa.hitchAnyMs += any; }
    }
    ReleaseSRWLockExclusive(&g_pfPresLock);
}
static void PfPresentDone(double presUs, double ourUs) {   // R40: 그리기 줄 PresentCore 끝 — 진짜 넘기기 안 시간·우리 일 시간 (날짜 진행 중만)
    if (!g_pfMode.load(std::memory_order_relaxed) || !g_pfRunQpc || g_pfPhaseNow.load(std::memory_order_relaxed) > 1) return;
    int ab = g_pfAB.load(std::memory_order_relaxed) & 3;
    g_pfPresInAB[ab] += presUs; g_pfOurAB[ab] += ourUs; g_pfPresNAB[ab]++;
}
static void PfPresentTick() {   // 그리기 줄에서 (PresentCore 첫머리)
    if (!g_pfMode.load(std::memory_order_relaxed)) return;
    g_pfRenderTid.store(GetCurrentThreadId(), std::memory_order_relaxed);
    int64_t t = Qpc();
    int ph = g_pfPhaseNow.load(std::memory_order_relaxed);
    if (g_pfPresPrev) {
        double gap = TicksMs(t - g_pfPresPrev);
        PfHistAdd(g_pfPresGap, gap);
        if (ph <= 1 && gap >= 25.0 && g_pfRunQpc) g_pfSlowAB[g_pfAB.load(std::memory_order_relaxed) & 3][g_pfLastLoopMs.load(std::memory_order_relaxed) >= 0.6f * (float)gap ? 0 : 1]++;
        AcquireSRWLockExclusive(&g_pfPresLock);
        if (g_pfPresMs[ph].size() < 300000) g_pfPresMs[ph].push_back((float)gap);
        {
            int ab = g_pfAB.load(std::memory_order_relaxed) & 3, bk = PfBucket(g_pfArmies.load(std::memory_order_relaxed));
            if (g_engAsyncActive.load(std::memory_order_relaxed) && g_pfAsyncGaps.size() < 300000) g_pfAsyncGaps.push_back((float)gap);   // R18
            if (g_pfPresAB[ab][ph].size() < 300000) g_pfPresAB[ab][ph].push_back((float)gap);
            if (ph <= 1 && g_pfRunQpc && !g_pfBlk2.empty() && g_pfBlk2.back().arm == ab && g_pfBlk2.back().g[ph].size() < 20000) g_pfBlk2.back().g[ph].push_back((float)gap);
            if (ph <= 1 && bk >= 0 && g_pfPresBk[ab][bk].size() < 300000) g_pfPresBk[ab][bk].push_back((float)gap);
        }
        g_pfGapSum[ph] += gap; g_pfGapN[ph]++;
        if (++g_pfGpuTick % 32 == 0) {   // 리플렉스 보고 = 지난 64프레임 (그래픽카드가 실제로 일한 시간 등)
            ReleaseSRWLockExclusive(&g_pfPresLock);
            LatStat l = ReflexLatency();
            AcquireSRWLockExclusive(&g_pfPresLock);
            if (l.n) { PfGpuAcc &a = g_pfGpu[ph]; a.n++; a.gpu += l.gpuMs; a.sim += l.simMs; a.queue += l.queueMs; a.pc += l.pcMs; a.gap += gap; }
        }
        ReleaseSRWLockExclusive(&g_pfPresLock);
    }
    g_pfPresPrev = t;
    if (g_pfDraws || g_pfMaps) {
        g_pfDrawFrames++;
        g_pfDrawSum += g_pfDraws; g_pfDrawMax = std::max(g_pfDrawMax, g_pfDraws);
        g_pfMapSum += g_pfMaps; g_pfMapBytesSum += g_pfMapBytes; g_pfMapBytesMax = std::max(g_pfMapBytesMax, g_pfMapBytes);
        g_pfInstSum += g_pfInst; g_pfDispSum += g_pfDisp; g_pfCmdSum += g_pfCmdLists;
    }
    g_pfDraws = g_pfInst = g_pfDisp = g_pfCmdLists = g_pfMaps = g_pfMapBytes = 0;
    PfCtxHooks();
}

// ---- 게임 상태 읽기 (읽기만, 확인하고)
static std::string PfStates() {
    if (!g_exeOk) return "";
    const uint8_t *mgr = (const uint8_t *)(g_exeBase + kPfStateMgr);
    if (!PfReadable(mgr, 0x28)) return "?";
    uint64_t n = *(const uint64_t *)(mgr + 0x10);
    void *const *arr = *(void *const *const *)(mgr + 0x20);
    if (n == 0) return "(상태 없음)";
    if (n > 24 || !arr || !PfReadable(arr, (size_t)n * 8)) return "?";
    std::string s;
    for (uint64_t i = 0; i < n; i++) {
        const char *nm = (const char *)arr[i] + 0x70;
        if (!arr[i] || !PfReadable(nm, 48)) { s += ">?"; continue; }
        char b[48]; int k = 0;
        for (; k < 47 && nm[k]; k++) { char c = nm[k]; if (!(isalnum((unsigned char)c) || c == '_' || c == '<' || c == '>' || c == ':')) { k = 0; break; } b[k] = c; }
        b[k] = 0;
        if (!s.empty()) s += ">";
        s += k ? b : "?";
    }
    return s;
}
struct PfDate { bool ok; int y, m, d, h; int32_t days; uint16_t seed; };
static uintptr_t g_pfGOk = 0;   // 확인한 날짜 객체 (같으면 다시 확인 안 함)
static PfDate PfReadDate() {
    PfDate r = {};
    if (!g_exeOk) return r;
    const uintptr_t *root = (const uintptr_t *)(g_exeBase + kDataRoot);
    uintptr_t w = *root;
    if (!w) return r;
    if (!PfReadable((void *)(w + kDateOff), 8)) return r;
    uintptr_t g = *(const uintptr_t *)(w + kDateOff);
    if (!g) return r;
    if (g != g_pfGOk) { if (!PfReadable((void *)g, 0x460)) return r; g_pfGOk = g; }
    r.y = *(const uint16_t *)(g + 0x34); r.m = *(const uint8_t *)(g + 0x36); r.d = *(const uint8_t *)(g + 0x37); r.h = *(const uint8_t *)(g + 0x38);
    r.days = *(const int32_t *)(g + 0x450); r.seed = *(const uint16_t *)(g + 0x45C);
    r.ok = r.m >= 1 && r.m <= 12 && r.d >= 1 && r.d <= 31;
    return r;
}
static std::string PfDateStr() {
    PfDate d = PfReadDate();
    return d.ok ? Fmt("%d년 %d월 %d일 %d시 (경과 %d일)", d.y, d.m, d.d, d.h, d.days) : std::string("날짜 없음");
}

// ---- ④ 하루마다 걸린 시간 · 지문 — 게임 코드는 안 고침. 계산 줄 한 바퀴가 시작되기 직전(프레임 사이)에 날짜를 봄 (S14-R5)
//      (R1~R4 는 날짜 넘기기 함수에 직접 걸었음 — 다른 모드와 자리를 다툴 수 있어 뺌)
static std::atomic<int> g_pfPhase{0};   // 0 아님, 1 타이틀 기다림, 2 불러오는 중, 3 진행 중, 4 끝
// ---- S14-R14: AI 행동 수치 (하루 한 번, 읽기만) — 개선을 켰을 때 AI 가 바보가 됐는지 보는 기준
//  대도서관 structs.md 2절·3.7·3.11 + 기드라(11월 5일판): world(DAT_142780f60) +0x7E838 = 부대 포인터 501칸, 유효 = 가상표 칸 3(+0x18)
//  (FUN_140331780 이 부르는 '살아 있나'), 부대 +0x37 행동(4 도시공격 5 관문공격 6 건물공격 7 부대공격). 도시 +0xDD38 포인터 52칸, 도시 +0x30 = 소속 군단 칸.
static const uintptr_t kPfWArmy = 0x7E838, kPfWCity = 0xDD38;
struct PfAiAcc { uint32_t days; uint64_t armySum; uint32_t armyMax; uint32_t born; uint32_t cityChg; uint64_t atkSum; uint64_t lockWait[2]; uint32_t lockDays;
                 uint32_t cityForce, cityCorps, cityRev, cityTurn; };   // R37: 도시 소속 바뀜을 세력 바뀜·군단만 바뀜·이틀 안 되돌아감·순 처리 중 읽음으로 나눔
// R37: AI 기준 5%(12월 4일 YOO) — 순(10일)마다 묶음 값을 모아 켬·끔 차이의 흔들림 범위를 계산
struct PfAiBlk { uint32_t days; uint64_t army, atk; uint32_t born, cf, cc; };
static std::vector<PfAiBlk> g_pfAiBlk[4];
static PfAiBlk g_pfAiCur = {};
static int g_pfAiCurAb = -1;
// R37: 도시 소속 바뀜 하나하나 (드문 일 — 바뀔 때만 적음)
struct PfCityEv { int32_t days; int16_t y; int8_t m, d; uint8_t city, c0, c1, f0, f1, ab, rev, async; int8_t step; char st[48]; };
static PfCityEv g_pfCityEv[600]; static int g_pfCityEvN = 0;
static uint8_t g_pfCityFPrev[52], g_pfCityBefore[52]; static int32_t g_pfCityChgDay[52];
static void *g_pfCorpsOk[52];
static const uintptr_t kPfWCorps = 0xE0D0;   // 대도서관 3.10 + 기드라 FUN_14022D4E0: world+0xE0D0 군단 포인터 52칸, 군단 +0x10 = 세력
static uint32_t g_pfCsPrev[2]; static bool g_pfCsPrevOk[2];
static PfAiAcc g_pfAi[4];
static void *g_pfArmyOk[501], *g_pfCityOk[52];
static uint8_t g_pfArmyPrev[501], g_pfCityPrev[52];
static bool g_pfArmyPrevOk = false, g_pfCityPrevOk = false;
static inline bool PfInExe(const void *p) { return (uintptr_t)p >= g_exeBase && (uintptr_t)p < g_exeBase + g_exeSize; }
static inline bool PfInText(const void *p) { return (uintptr_t)p >= g_pfTextLo && (uintptr_t)p < g_pfTextHi; }
static void PfCountAi(bool count, const PfDate &dt) {   // 계산 줄, 하루 넘어갈 때 (프레임 사이)
    if (!g_exeOk || !g_pfTextLo) return;
    uintptr_t w = *(const uintptr_t *)(g_exeBase + kDataRoot);
    if (!w || !PfReadable((void *)(w + kPfWArmy), 501 * 8) || !PfReadable((void *)(w + kPfWCity), 52 * 8)) return;
    void *const *arr = (void *const *)(w + kPfWArmy);
    uint8_t cur[501];
    int n = 0, born = 0, atk = 0;
    for (int i = 0; i < 501; i++) {
        cur[i] = 0;
        void *a = arr[i];
        if (!a) continue;
        if (g_pfArmyOk[i] != a) { if (!PfReadable(a, 0x40)) continue; g_pfArmyOk[i] = a; }
        void **vt = *(void ***)a;
        if (!PfInExe(vt) || !PfInText(vt[3])) continue;
        if (!((int (*)(void *))vt[3])(a)) continue;
        cur[i] = 1; n++;
        uint8_t act = ((const uint8_t *)a)[0x37];
        if (act >= 4 && act <= 7) atk++;
        if (g_pfArmyPrevOk && !g_pfArmyPrev[i]) born++;
    }
    memcpy(g_pfArmyPrev, cur, sizeof(cur));
    bool hadArmy = g_pfArmyPrevOk;
    g_pfArmyPrevOk = true;
    void *const *ct = (void *const *)(w + kPfWCity);
    void *const *cp = PfReadable((void *)(w + kPfWCorps), 52 * 8) ? (void *const *)(w + kPfWCorps) : nullptr;
    auto forceOf = [&](uint8_t slot) -> uint8_t {   // 군단 칸 → 세력 (모르면 0xFF)
        if (!cp || slot >= 52) return 0xFF;
        void *k = cp[slot];
        if (!k) return 0xFF;
        if (g_pfCorpsOk[slot] != k) { if (!PfReadable(k, 0x20)) return 0xFF; g_pfCorpsOk[slot] = k; }
        return ((const uint8_t *)k)[0x10];
    };
    int chg = 0, cf = 0, cc = 0, crev = 0, cturn = 0;
    const int ab = g_pfAB.load() & 3;
    const int async = g_engAsyncActive.load(std::memory_order_relaxed);
    for (int i = 0; i < 52; i++) {
        void *c = ct[i];
        if (!c) continue;
        if (g_pfCityOk[i] != c) { if (!PfReadable(c, 0x40)) continue; g_pfCityOk[i] = c; }
        uint8_t v = ((const uint8_t *)c)[0x30];
        uint8_t f = forceOf(v);
        if (g_pfCityPrevOk && v != g_pfCityPrev[i]) {
            chg++;
            bool fch = f != g_pfCityFPrev[i];
            bool rev = dt.days - g_pfCityChgDay[i] <= 2 && v == g_pfCityBefore[i];   // 이틀 안에 원래 칸으로 되돌아감 = 중간 상태를 읽었을 가능성
            if (fch) cf++; else cc++;
            if (rev) crev++;
            if (async) cturn++;
            if (count && g_pfCityEvN < (int)(sizeof(g_pfCityEv) / sizeof(g_pfCityEv[0]))) {
                PfCityEv &e = g_pfCityEv[g_pfCityEvN++];
                e.days = dt.days; e.y = (int16_t)dt.y; e.m = (int8_t)dt.m; e.d = (int8_t)dt.d; e.city = (uint8_t)i;
                e.c0 = g_pfCityPrev[i]; e.c1 = v; e.f0 = g_pfCityFPrev[i]; e.f1 = f; e.ab = (uint8_t)ab; e.rev = rev; e.async = (uint8_t)(async != 0);
                e.step = (int8_t)g_engAsyncStep.load(std::memory_order_relaxed);
                std::string s = PfStates(); size_t k = s.rfind('>'); if (k != std::string::npos) s = s.substr(k + 1);
                snprintf(e.st, sizeof(e.st), "%s", s.c_str());
            }
            LOG("14단계 AI: 도시 %d 소속 바뀜 %d년 %d월 %d일 · 군단 %u→%u · 세력 %u→%u%s%s · %s", i, dt.y, dt.m, dt.d, g_pfCityPrev[i], v, g_pfCityFPrev[i], f,
                rev ? " · 이틀 안 되돌아감" : "", async ? " · 순 계산 따로 하는 중" : "", kPfAbName[ab]);
            g_pfCityBefore[i] = g_pfCityPrev[i];
            g_pfCityChgDay[i] = dt.days;
        }
        g_pfCityPrev[i] = v;
        g_pfCityFPrev[i] = f;
    }
    if (!g_pfCityPrevOk) for (int i = 0; i < 52; i++) g_pfCityChgDay[i] = INT32_MIN / 2;
    g_pfCityPrevOk = true;
    g_pfArmies = n;
    uint32_t cw[2] = {0, 0}; bool cok[2] = {false, false};
    for (int i = 0; i < 2; i++) cok[i] = EngContention(i, &cw[i]);
    PfAiAcc &A = g_pfAi[g_pfAB.load() & 3];
    // R39: 처음 세는 날은 기준만 잡음 — R38 에서 찾은 측정 착시: 시작 전 표본(불러오기 전, 부대 0·도시 군단 0)과 비교해
    //  첫날에 이미 있던 부대 약 30개가 '새로 나온 부대'로, 주인 있는 도시 약 24곳이 '소속 바뀜'으로 셈 → 늘 첫 순(모두 켬)에만 붙음.
    //  R34~R37 의 '켬에서 도시 소속 바뀜 2~3배'·출병 몇 % 많음의 대부분이 이것.
    static bool s_aiBased = false;
    if (count && hadArmy && !s_aiBased) {
        s_aiBased = true;
        if (chg || born) LOG("14단계 AI: 첫날 기준 잡음 — 시작 전 표본과 달라 보인 부대 %d · 도시 %d 는 세지 않음", born, chg);
        if (g_pfCityEvN > 0) { int k = 0; for (int i = 0; i < g_pfCityEvN; i++) if (g_pfCityEv[i].days != dt.days) g_pfCityEv[k++] = g_pfCityEv[i]; g_pfCityEvN = k; }
        count = false;
    }
    if (count && hadArmy) {
        A.days++; A.armySum += n; A.armyMax = std::max<uint32_t>(A.armyMax, n); A.born += born; A.cityChg += chg; A.atkSum += atk;
        A.cityForce += cf; A.cityCorps += cc; A.cityRev += crev; A.cityTurn += cturn;
        if (g_pfAiCurAb != ab) {   // 순 묶음 닫기 (번갈아 바뀐 때)
            if (g_pfAiCurAb >= 0 && g_pfAiCur.days) g_pfAiBlk[g_pfAiCurAb].push_back(g_pfAiCur);
            g_pfAiCur = PfAiBlk{}; g_pfAiCurAb = ab;
        }
        g_pfAiCur.days++; g_pfAiCur.army += n; g_pfAiCur.atk += atk; g_pfAiCur.born += born; g_pfAiCur.cf += cf; g_pfAiCur.cc += cc;
        if (cok[0] && cok[1] && g_pfCsPrevOk[0] && g_pfCsPrevOk[1]) { A.lockDays++; for (int i = 0; i < 2; i++) A.lockWait[i] += cw[i] - g_pfCsPrev[i]; }
    }
    for (int i = 0; i < 2; i++) { g_pfCsPrev[i] = cw[i]; g_pfCsPrevOk[i] = cok[i]; }
}
static int32_t g_pfLastDay = INT32_MIN;
static int64_t g_pfDayQpc = 0;
static uint64_t g_pfFinger = 1469598103934665603ull;
static std::atomic<int> g_pfDaysRun{0};
static std::atomic<int64_t> g_pfLastDayQpc{0};
static void PfDayCheck() {   // 계산 줄, 프레임 사이
    PfDate d = PfReadDate();
    if (!d.ok || d.days == g_pfLastDay) return;
    int64_t now = Qpc();
    uint32_t rng = *(const volatile uint32_t *)(g_exeBase + kPfRng);
    bool first = g_pfLastDay == INT32_MIN;
    if (!first && g_pfDayQpc && d.days == g_pfLastDay + 1) {
        double ms = TicksMs(now - g_pfDayQpc);
        PfHistAdd(g_pfDayMs, ms);
        if (ms > 400) PfWorstAdd(g_pfWorstDay, ms, Fmt("%d년 %d월 %d일로 넘어감 · %s", d.y, d.m, d.d, PfStates().c_str()));
    }
    uint64_t v[4] = {(uint64_t)(uint32_t)d.days, (uint64_t)(d.y * 10000 + d.m * 100 + d.d), rng, d.seed};
    for (int i = 0; i < 4; i++) for (int k = 0; k < 8; k++) { g_pfFinger ^= (v[i] >> (k * 8)) & 0xFF; g_pfFinger *= 1099511628211ull; }
    PfCountAi(!first && (g_pfMode.load() == 1 || g_pfPhase.load() == 3), d);
    if (!first && g_pfPhase.load() == 3 && d.d % 10 == 1 && (!kPfAllOn || g_pfAltOnOff)) {   // 순이 바뀔 때마다 A/B 번갈아 — B 일 때만 엔진 개선 켬
        int ab = PfArmFor(d.y, d.m, d.d);   // R43: E10 끔(2) / 켬(3) — 위 PfArmFor 설명
        AcquireSRWLockExclusive(&g_pfPresLock);
        if (g_pfBlk2.size() < 4000) { PfBlk2 b; b.arm = ab; b.yearStart = (d.m == 1 && d.d == 1); g_pfBlk2.push_back(std::move(b)); }
        ReleaseSRWLockExclusive(&g_pfPresLock);
        g_pfAB = ab;
        g_engAB = kPfArmAB[ab];
        EngApplyAll();
        g_pfJunN[ab]++;   // R17
    } else if (!first && g_pfPhase.load() == 3 && d.d % 10 == 1) g_pfJunN[g_pfAB.load() & 3]++;   // R19 모두 켬: 순 수만 셈
    LOG("14단계 지문: 경과 %d일 %d년 %d월 %d일 · 난수 %08X · 씨앗 %04X · 누적 %016llX · 부대 %d · %s", d.days, d.y, d.m, d.d, rng, d.seed, (unsigned long long)g_pfFinger,
        g_pfArmies.load(), kPfAbName[g_pfAB.load() & 3]);
    g_pfLastDay = d.days;
    g_pfDom = d.d;
    g_pfDayQpc = now;
    if (!first) g_pfDaysRun++;
    g_pfLastDayQpc = now;
}

// ---- 자동 시험 (이어하기 → 진행 → 측정 → 끔)
static std::atomic<int> g_pfPresses{0};
static int64_t g_pfTitleIdleQpc = 0, g_pfContQpc = 0;
static int g_pfRunDay0 = 0;
static std::string g_pfEndWhy;
static int g_pfAutosaveOrig = -1;
static uint64_t *g_pfCfgBits = nullptr;
static std::atomic<int> g_pfBlocked{0};
static void PfLogBench(const std::string &s) { LOG("14단계 자동 시험: %s", s.c_str()); }
#include "health.inc"   // S14-R32: 오래 돌릴 때 위험 점검 (CPU·그래픽카드 부하, 늘어나는 것, 메모리를 누가 늘리나, 순 단계 계산·기다림)
static bool g_pfCfgTried = false;
static void PfAutosaveOff() {
    if (g_pfCfgBits || g_pfCfgTried) return;
    g_pfCfgTried = true;
    auto get = (void *(*)())(g_exeBase + kPfCfgGet);
    uint8_t *cfg = (uint8_t *)get();
    if (!cfg || !PfReadable(cfg + 0x7A0, 8)) { PfLogBench("설정 자리를 못 읽음 — 자동 저장 비트는 못 끔(세이브 폴더 쓰기 막기만)"); return; }
    g_pfCfgBits = (uint64_t *)(cfg + 0x7A0);
    g_pfAutosaveOrig = (int)((*g_pfCfgBits >> 7) & 1);
    InterlockedOr64((volatile LONG64 *)g_pfCfgBits, 0x80);
    PfLogBench(Fmt("자동 저장 끔 (원래 %s)", g_pfAutosaveOrig ? "꺼져 있었음" : "켜져 있었음"));
}
static void PfAutosaveRestore() {
    if (!g_pfCfgBits || g_pfAutosaveOrig < 0) return;
    if (!g_pfAutosaveOrig) InterlockedAnd64((volatile LONG64 *)g_pfCfgBits, ~(LONG64)0x80);
    PfLogBench("자동 저장 설정 되돌림");
    g_pfAutosaveOrig = -1;
}
// 상태 쌓임 (상태 관리자 DAT_141b65100: +0x10 개수, +0x20 배열, 상태 이름 +0x70) — 계산 줄, 프레임 사이에서만 읽음
static int PfStack(uint8_t **out, int maxn) {
    const uint8_t *mgr = (const uint8_t *)(g_exeBase + kPfStateMgr);
    uint64_t n = *(const uint64_t *)(mgr + 0x10);
    uint8_t *const *arr = *(uint8_t *const *const *)(mgr + 0x20);
    if (!n || n > 24 || !arr || !PfReadable(arr, (size_t)n * 8)) return 0;
    int k = 0;
    for (uint64_t i = 0; i < n && k < maxn; i++) out[k++] = arr[i];
    return k;
}
static bool PfIsState(const uint8_t *st, const char *name) {
    if (!st || !PfReadable(st + 0x70, 40)) return false;
    return !strncmp((const char *)st + 0x70, name, 39);
}
// S14-R13: 날짜 기계(CProgressState 칸 5 = FUN_14044dee0) 한 번 부를 때 걸린 시간 — 자동 시험 중에만, 날짜 기계가 처음 맨 위일 때 걺
//  기드라: 날짜 기계는 한 번 불릴 때 시간 예산(FUN_1403350c0: 60프레임 설정 11ms, 30프레임 22ms)을 다 쓰거나 칸을 다 돌 때까지 일함
//  → 이게 날짜 진행 중 프레임을 55 근처에 묶는지 확인. 칸에 다른 모드가 걸어 두었으면 안 건드림. 끝날 때 되돌림.
static const uintptr_t kPfProgVt = 0x13D9700, kPfProgUpd = 0x44DEE0;
typedef void (*PFN_PfProg)(void *, void *, void *, void *);
static PFN_PfProg o_pfProg = nullptr;
static bool g_pfProgTried = false;
static std::atomic<uint64_t> g_pfProgN[3], g_pfProgUs[3], g_pfProgBig[3], g_pfProgFrameUs{0};
static std::atomic<uint32_t> g_pfProgMaxUs{0};
static PfHist g_pfProgFrame[2];   // 한 바퀴(프레임) 동안 날짜 기계에 쓴 시간 — 보통 날 / 순 첫날
static void Pf_Prog(void *a, void *b, void *c, void *d) {   // 게임 일꾼 스레드
    int64_t t0 = Qpc();
    int fo = PfFocEnter(FOC_DAY);   // R35: 오래 걸리는 한 번 안에서 무엇을 하나 (30ms 지난 뒤 표본만 셈)
    g_pfDayEnter.store(t0, std::memory_order_relaxed);
    o_pfProg(a, b, c, d);
    g_pfDayEnter.store(0, std::memory_order_relaxed);
    PfFocLeave(fo);
    uint64_t us = (uint64_t)(TicksMs(Qpc() - t0) * 1000.0);
    int ph = g_pfPhaseNow.load(std::memory_order_relaxed);
    g_pfProgN[ph]++; g_pfProgUs[ph] += us;
    if (us >= 10000) g_pfProgBig[ph]++;
    g_pfProgFrameUs += us;
    uint32_t m = g_pfProgMaxUs.load();
    while (us > m && !g_pfProgMaxUs.compare_exchange_weak(m, (uint32_t)std::min<uint64_t>(us, 0xFFFFFFFFu))) {}
}
static void PfHookProg() {   // 계산 줄, 프레임 사이
    if (g_pfProgTried) return;
    g_pfProgTried = true;
    void **vt = (void **)(g_exeBase + kPfProgVt);
    if (!PfReadable(vt + 5, 8)) return;
    void *cur = vt[5];
    if (cur != (void *)(g_exeBase + kPfProgUpd) && cur != (void *)Eng_Date) { LOG("14단계 측정: 날짜 기계 칸에 다른 걸기가 있음(%s) → 날짜 기계 시간은 안 잼", ModOf(cur).c_str()); return; }
    bool ok = PatchSlot(vt, 5, (void *)Pf_Prog, (void **)&o_pfProg);
    if (!ok) o_pfProg = nullptr;
    LOG("14단계 측정: 날짜 기계 한 번 시간 재기 %s", ok ? "걸음" : "실패");
}
static void PfUnhookProg() {
    if (!o_pfProg) return;
    void **vt = (void **)(g_exeBase + kPfProgVt);
    void *x = nullptr;
    if (vt[5] == (void *)Pf_Prog) PatchSlot(vt, 5, (void *)o_pfProg, &x);
}
// ---- S14-R17: 무엇이 멈칫을 만드나 — 게임 상태(차례 화면·순 처리 등)마다 들어갈 때·매 프레임 함수 시간, 순 시작 단계(79개)마다 시간
//  상태 가상표 칸 1·3(들어갈 때)·5(매 프레임 작업)·11(다시 맨 위로)을 처음 볼 때 감쌈 — 칸이 실행 파일 원래 함수일 때만(다른 모드가 건 칸은 안 건드림)
//  순 시작 단계: CTurnState 의 단계 기계 FUN_14042fdc0 가 처리기 표 exe+0x1A64050[0..78] 을 부름 — 표 칸을 감쌈
//  자동 시험에서만 걸고, 시험이 끝나면 게임을 끄므로 되돌리지 않음
typedef int64_t (*PFN_PfVt6)(int64_t, int64_t, int64_t, int64_t, int64_t, int64_t);
// (PfTime·PfTimeAdd·g_pfStepOrig·g_pfStepT 는 R18 부터 engine.inc — 순 계산 따로 하기가 같은 표를 씀)
struct PfVtH { void **vt; int slot; PFN_PfVt6 orig; char name[40]; PfTime t; int foc; };
static const int kPfVtMax = 160;   // R18: 64 → 160 (R17 은 64칸에서 차서 CTurnState 등을 못 잼), 같은 함수는 한 칸을 나눠 씀
static PfVtH g_pfVtH[kPfVtMax];
static std::atomic<int> g_pfVtN{0};
template <int K> static int64_t PfVtThunk(int64_t a, int64_t b, int64_t c, int64_t d, int64_t e, int64_t f) {
    int fo = PfFocEnter(g_pfVtH[K].foc);
    int64_t t0 = Qpc();
    int64_t r = g_pfVtH[K].orig(a, b, c, d, e, f);
    PfTimeAdd(g_pfVtH[K].t, t0);
    PfFocLeave(fo);
    return r;
}
template <size_t... I> static std::array<void *, sizeof...(I)> PfVtThunks(std::index_sequence<I...>) { return {{(void *)&PfVtThunk<(int)I>...}}; }
static const std::array<void *, kPfVtMax> g_pfVtThunk = PfVtThunks(std::make_index_sequence<kPfVtMax>{});
static void *g_pfVtSeen[96];
static int g_pfVtSeenN = 0;
static void PfHookStateVt(uint8_t *st) {   // 계산 줄, 프레임 사이
    if (!st || g_pfMode.load() != 2 || !g_exeOk) return;
    void **vt = *(void ***)st;
    if (!PfInExe(vt)) return;
    for (int i = 0; i < g_pfVtSeenN; i++) if (g_pfVtSeen[i] == vt) return;
    if (g_pfVtSeenN >= 96) return;
    g_pfVtSeen[g_pfVtSeenN++] = vt;
    char nm[40] = {};
    if (PfReadable(st + 0x70, 39)) { memcpy(nm, st + 0x70, 39); for (int i = 0; i < 39; i++) if (nm[i] && !(isalnum((unsigned char)nm[i]) || nm[i] == '_')) { nm[i] = 0; break; } }
    static const int slots[4] = {1, 3, 5, 11};
    std::string got;
    for (int si = 0; si < 4; si++) {
        int sl = slots[si];
        if (vt == (void **)(g_exeBase + kPfProgVt) && sl == 5) continue;   // 날짜 기계는 Pf_Prog 가 따로 잼
        void *cur = vt[sl];
        if (!PfInText(cur)) continue;
        int k = -1, nv = g_pfVtN.load();
        for (int j = 0; j < nv; j++) if ((void *)g_pfVtH[j].orig == cur && g_pfVtH[j].slot == sl) { k = j; break; }   // 같은 함수 → 같은 칸
        if (k >= 0) { void *o = nullptr; if (PatchSlot(vt, sl, g_pfVtThunk[k], &o)) got += Fmt(" %d(같음)", sl); continue; }
        k = nv;
        if (k >= kPfVtMax) break;
        PfVtH &h = g_pfVtH[k];
        h.vt = vt; h.slot = sl; memcpy(h.name, nm, sizeof(nm));
        uintptr_t rva = (uintptr_t)cur - g_exeBase;
        h.foc = (sl == 1 && rva == 0x44BAD0) ? FOC_STRAT : (sl == 1 && rva == 0x44C340) ? FOC_USTRAT : -1;
        if (!PatchSlot(vt, sl, g_pfVtThunk[k], (void **)&h.orig)) continue;   // PatchSlot 이 원래 함수를 먼저 적고 칸을 바꿈
        g_pfVtN = k + 1;
        got += Fmt(" %d", sl);
    }
    LOG("14단계 측정: 상태 %s 함수 시간 재기 걸음 (칸%s)", nm, got.empty() ? " 없음" : got.c_str());
}
// 순 시작 단계 79개 — 처리기 표 exe+0x1A64050 (할 일) 와 조건 표 exe+0x1A642D0 (할지 말지) — 0..78 할 일, 79..157 조건
static const uintptr_t kPfTurnStepTab = 0x1A64050, kPfTurnCondTab = 0x1A642D0;
static std::atomic<uint64_t> g_pfStepAbN[kPfSteps * 2][2], g_pfStepAbUs[kPfSteps * 2][2];   // R31: 켬 순·끔 순 따로
template <int N> static int64_t PfStepThunk(int64_t p) {
    int fo = PfFocEnter(N < kPfSteps ? PfFocOfStep(N) : -1);
    int64_t t0 = Qpc();
    int64_t r = g_pfStepOrig[N](p);
    { int on = (g_pfAB.load(std::memory_order_relaxed) & 3) == 3 ? 1 : 0; g_pfStepAbN[N][on].fetch_add(1, std::memory_order_relaxed);
      g_pfStepAbUs[N][on].fetch_add((uint64_t)(TicksMs(Qpc() - t0) * 1000.0), std::memory_order_relaxed); }
    PfTimeAdd(g_pfStepT[N], t0);
    PfFocLeave(fo);
    return r;
}
template <size_t... I> static std::array<void *, sizeof...(I)> PfStepThunks(std::index_sequence<I...>) { return {{(void *)&PfStepThunk<(int)I>...}}; }
static const std::array<void *, kPfSteps * 2> g_pfStepThunk = PfStepThunks(std::make_index_sequence<kPfSteps * 2>{});
static bool g_pfStepTried = false;
static void PfHookTurnSteps() {   // 계산 줄, 프레임 사이 — 자동 시험에서 한 번
    if (g_pfStepTried || g_pfMode.load() != 2 || !g_exeOk) return;
    if (g_engAsyncOk.load() < 0) return;   // R18: 순 계산 따로 하기가 먼저 걸고 나서 (그쪽 칸은 그쪽이 시간을 잼)
    g_pfStepTried = true;
    int n = 0, skip = 0;
    for (int t = 0; t < 2; t++) {
        void **tab = (void **)(g_exeBase + (t ? kPfTurnCondTab : kPfTurnStepTab));
        if (!PfReadable(tab, kPfSteps * 8)) { LOG("14단계 측정: 순 시작 단계 표 %d 을 못 읽음", t); continue; }
        for (int i = 0; i < kPfSteps; i++) {
            int j = t * kPfSteps + i;
            if (!PfInText(tab[i])) { skip++; continue; }
            bool dup = false;   // 같은 함수가 여러 칸에 있으면 첫 칸만 (감싼 걸 또 감싸지 않게)
            for (int k = 0; k < j; k++) if (g_pfStepOrig[k] == (PFN_PfStep)tab[i]) { dup = true; break; }
            if (dup) { skip++; continue; }
            if (PatchSlot(tab, i, g_pfStepThunk[j], (void **)&g_pfStepOrig[j])) n++;
        }
    }
    LOG("14단계 측정: 순 시작 단계 시간 재기 %d개 걸음 (건너뜀 %d — 다른 곳을 가리키거나 같은 함수)", n, skip);
}
static std::string PfTimeLine(const PfTime &t) {
    uint64_t n = t.n.load();
    return Fmt("%llu번, 합 %.1f초, 한 번 평균 %.2fms, 가장 김 %.0fms, 33ms 넘음 %llu번, 100ms 넘음 %llu번", (unsigned long long)n, t.us.load() / 1e6, n ? t.us.load() / 1000.0 / n : 0.0,
               t.mx.load() / 1000.0, (unsigned long long)t.n33.load(), (unsigned long long)t.n100.load());
}
static std::string PfFpsLine(std::vector<float> v);
static std::string PfReportR18() {
    std::string r = "\r\n[엔진 개선 상태 (R18)]\r\n";
    r += Fmt("  · E2 순 처리 몫 줄이기: 함수 확인 %s, 지금 몫 %s%s\r\n", g_engSliceOk.load() == 1 ? "됨" : g_engSliceOk.load() == 0 ? "끝까지 원작과 다름(안 건드림)" : "아직",
             g_engSliceNow.load() ? Fmt("%dms", g_engSliceNow.load()).c_str() : "원작", g_engSliceSeen.empty() ? "" : (" · 본 바이트 " + g_engSliceSeen).c_str());
    {
        uint64_t n = g_engFitFrames.load();
        r += Fmt("    프레임 맞춤(R29): 순 처리·순 첫날 %llu장 동안 몫 평균 %.1fms (원작 11ms) · 바꿈 %llu번 · 가장 작게(4ms) %.0f%% · 원작만큼(11ms) %.0f%%\r\n",
                 (unsigned long long)n, n ? (double)g_engFitMsSum.load() / n : 0.0, (unsigned long long)g_engFitChanges.load(),
                 n ? 100.0 * g_engFitAtMin.load() / n : 0.0, n ? 100.0 * g_engFitAtMax.load() / n : 0.0);
    }
    const EngAsyncStat &A = g_engAsyncStat;
    r += Fmt("  · E3 순 계산 따로 하기: 걸기 %s%s · 따로 한 단계 %llu번 (그냥 한 단계 %llu번) · 단계 안 게임 비키기로 돌아감 %llu번 · 그동안 상태 관리자 건너뛴 프레임 %llu (화면 쪽 상태 일은 돌림 %llu번)\r\n",
             g_engAsyncOk.load() == 1 ? "됨" : g_engAsyncOk.load() == 0 ? "못 함" : "아직", g_engAsyncOff.load() ? " (지난번 튕겨 꺼짐)" : "", (unsigned long long)A.runs.load(),
             (unsigned long long)A.sync.load(), (unsigned long long)A.inner.load(), (unsigned long long)A.skip.load(), (unsigned long long)A.light.load());
    r += Fmt("    따로 한 단계 평균 %.1fms, 가장 김 %.0fms · 안 한 까닭: 계산 줄이거나 이미 하는 중 %llu, 상태 목록 이상 %llu, 맨 위가 CTurnState 아님 %llu, 작업 칸 없음 %llu, 이미 멈춤 표시 %llu, 짧은 단계라 그냥 함 %llu\r\n",
             A.runs.load() ? A.usSum.load() / 1000.0 / A.runs.load() : 0.0, A.usMax.load() / 1000.0, (unsigned long long)A.refused[0].load(), (unsigned long long)A.refused[1].load(),
             (unsigned long long)A.refused[2].load(), (unsigned long long)A.refused[3].load(), (unsigned long long)A.refused[4].load(), (unsigned long long)A.refused[5].load());
    r += Eng2Report();   // R25
    {
        AcquireSRWLockShared(&g_pfPresLock);
        std::vector<float> g = g_pfAsyncGaps;
        ReleaseSRWLockShared(&g_pfPresLock);
        r += Fmt("    따로 하는 동안 화면: %s\r\n", PfFpsLine(g).c_str());
    }
    // 집중 표본
    if (g_pfFoc) for (int f = 0; f < FOC_N; f++) {
        r += Fmt("\r\n[집중 표본 — %s : 표본 %llu%s]\r\n", kFocName[f], (unsigned long long)g_pfFocSamp[f], g_pfFocFull[f] ? Fmt(", 표가 차서 버림 %llu", (unsigned long long)g_pfFocFull[f]).c_str() : "");
        if (!g_pfFocSamp[f]) continue;
        struct FF { uint32_t fn; uint64_t self, incl; };
        std::vector<FF> v;
        for (uint32_t i = 0; i < kPfFocTab; i++) {
            const PfFocEnt &e = g_pfFoc[f][i];
            if (!e.key) continue;
            uint32_t fn = e.key;
            if (!(e.key & 0xC0000000u)) {
                DWORD64 ib = 0;
                PRUNTIME_FUNCTION rf = RtlLookupFunctionEntry(g_exeBase + e.key, &ib, nullptr);
                if (rf && ib == g_exeBase) fn = rf->BeginAddress;
            }
            bool found = false;
            for (auto &x : v) if (x.fn == fn) { x.self += e.self; x.incl += e.incl; found = true; break; }
            if (!found) v.push_back({fn, e.self, e.incl});
        }
        uint64_t tot = g_pfFocSamp[f];
        auto nm = [](uint32_t fn) -> std::string {
            if (fn & 0x80000000u) { int mi = (int)(fn & 0xFFFF); return mi < g_pfModN ? std::string("[") + g_pfMods[mi].name + "]" : std::string("[모듈 모름]"); }
            if (fn & 0x40000000u) { const char *n = PfNtName(fn & 0x3FFFFFFFu, false); return std::string("[ntdll] ") + (n ? n : Fmt("+%X", fn & 0x3FFFFFFFu).c_str()); }   // R33
            return Fmt("FUN_%09llX", (unsigned long long)(0x140000000ull + fn));
        };
        if (f == FOC_S78 || f == FOC_SLOW || f == FOC_HOLD)
            r += Fmt("  · 순 단계가 도는 동안 게임 공용 목록 잠금: 본 횟수 %llu · 아무도 안 쥠 %llu · 단계 스레드가 쥠 %llu · 다른 스레드가 쥠 %llu\r\n", (unsigned long long)g_pfHoldSeen.load(),
                     (unsigned long long)g_pfHoldFree.load(), (unsigned long long)g_pfHoldSelf.load(), (unsigned long long)g_pfHoldOther.load());
        std::sort(v.begin(), v.end(), [](const FF &a, const FF &b) { return a.incl > b.incl; });
        r += "  포함 시간 순 (이 함수와 그 안에서 부른 것까지):\r\n";
        for (size_t k = 0; k < v.size() && k < 25; k++) if (v[k].incl) r += Fmt("    · %-24s 포함 %5.1f%%  자기 %5.1f%%\r\n", nm(v[k].fn).c_str(), 100.0 * std::min<uint64_t>(v[k].incl, tot) / tot, 100.0 * v[k].self / tot);
        std::sort(v.begin(), v.end(), [](const FF &a, const FF &b) { return a.self > b.self; });
        r += "  자기 시간 순:\r\n";
        for (size_t k = 0; k < v.size() && k < 15; k++) if (v[k].self) r += Fmt("    · %-24s 자기 %5.1f%%\r\n", nm(v[k].fn).c_str(), 100.0 * v[k].self / tot);
    }
    return r;
}
static std::string PfReportR17() {
    std::string r;
    {   // 모드 DLL 함수별
        r += "\r\n[모드 DLL 안 함수별 표본 (시스템 DLL·실행 파일 밖, 표본이 그 함수 안에 있을 때) — 멈칫 동안 많은 순 15개 + 계산 줄 많은 순 10개 (R17)]\r\n";
        std::vector<int> ix; for (int i = 0; i < g_pfModFnN; i++) ix.push_back(i);
        auto line = [&](int i) {
            const PfModFn &e = g_pfModFn[i];
            return Fmt("  · %s +%08X%s  멈칫 동안 %u (계산 줄 %u·그리기 줄 %u·다른 %u)  계산 줄 %u  그리기 줄 %u  다른 %u  순 처리 동안 %u\r\n", e.mod >= 0 ? g_pfMods[e.mod].name : "?",
                       e.fn & ~1u, (e.fn & 1) ? "(어림)" : "", e.n[PF_HITCH], e.n[PF_HL], e.n[PF_HR], e.n[PF_HO], e.n[PF_LOGIC], e.n[PF_RENDER], e.n[PF_OTHER], e.n[PF_DAY1]);
        };
        std::sort(ix.begin(), ix.end(), [](int a, int b) { return g_pfModFn[a].n[PF_HITCH] > g_pfModFn[b].n[PF_HITCH]; });
        int sh = 0; for (int i : ix) { if (sh++ >= 15 || !g_pfModFn[i].n[PF_HITCH]) break; r += line(i); }
        r += "  ― 계산 줄 많은 순\r\n";
        std::sort(ix.begin(), ix.end(), [](int a, int b) { return g_pfModFn[a].n[PF_LOGIC] > g_pfModFn[b].n[PF_LOGIC]; });
        sh = 0; for (int i : ix) { if (sh++ >= 10 || !g_pfModFn[i].n[PF_LOGIC]) break; r += line(i); }
        if (ix.empty()) r += "  · 기록 없음\r\n";
    }
    r += "\r\n[게임 상태 함수 시간 — 칸 1·3 들어갈 때, 칸 5 매 프레임 작업, 칸 11 다시 맨 위로 (R17) — 합 큰 순]\r\n";
    int n = g_pfVtN.load();
    std::vector<int> ix; for (int i = 0; i < n; i++) if (g_pfVtH[i].t.n.load()) ix.push_back(i);
    std::sort(ix.begin(), ix.end(), [](int a, int b) { return g_pfVtH[a].t.us.load() > g_pfVtH[b].t.us.load(); });
    for (int i : ix) {
        const PfVtH &h = g_pfVtH[i];
        r += Fmt("  · %s 칸 %d (FUN_%09llX): %s\r\n", h.name, h.slot, (unsigned long long)(0x140000000ull + ((uintptr_t)h.orig - g_exeBase)), PfTimeLine(h.t).c_str());
    }
    if (ix.empty()) r += "  · 기록 없음\r\n";
    r += "\r\n[순 시작 단계(79개) 시간 — 단계 기계 FUN_14042fdc0 의 할 일·조건 (R17) — 합 큰 순 20개 + 33ms 넘은 단계]\r\n";
    std::vector<int> sx; for (int i = 0; i < kPfSteps * 2; i++) if (g_pfStepT[i].n.load()) sx.push_back(i);
    std::sort(sx.begin(), sx.end(), [](int a, int b) { return g_pfStepT[a].us.load() > g_pfStepT[b].us.load(); });
    int shown = 0;
    for (int i : sx) {
        if (shown >= 20 && !g_pfStepT[i].n33.load()) continue;
        shown++;
        r += Fmt("  · 단계 %d %s (FUN_%09llX): %s\r\n", i % kPfSteps, i >= kPfSteps ? "조건" : "할 일", (unsigned long long)(0x140000000ull + ((uintptr_t)g_pfStepOrig[i] - g_exeBase)), PfTimeLine(g_pfStepT[i]).c_str());
        if (g_pfAltOnOff && (g_pfStepAbN[i][0].load() || g_pfStepAbN[i][1].load())) {   // 화면 줄 단계(감싸기 R17 — 가볍게면 안 걺)
            uint64_t n1 = g_pfStepAbN[i][1].load(), n0 = g_pfStepAbN[i][0].load();
            r += Fmt("      켬 순 %llu번 평균 %.1fms · 끔 순 %llu번 평균 %.1fms\r\n", (unsigned long long)n1, n1 ? g_pfStepAbUs[i][1].load() / 1000.0 / n1 : 0.0,
                     (unsigned long long)n0, n0 ? g_pfStepAbUs[i][0].load() / 1000.0 / n0 : 0.0);
        }
        r += PfStepAbLine(i);   // R32: 따로 하기 단계(EngStepRun) — R31b 에선 이 줄이 안 나왔음 (켬·끔 기록이 감싸기 쪽에만 있었음)
    }
    if (sx.empty()) r += "  · 기록 없음\r\n";
    return r;
}
static void PfPhaseUpdate() {   // 계산 줄, 매 바퀴
    uint8_t *s2[24];
    int n2 = PfStack(s2, 24);
    uint8_t *tp = n2 ? s2[n2 - 1] : nullptr;
    if (!kPfLight && g_pfMode.load() == 2 && g_pfPhase.load() >= 2) { PfHookTurnSteps(); for (int i = 0; i < n2; i++) PfHookStateVt(s2[i]); }   // R17 (R20: 가볍게면 안 걺)
    int p = 2;
    if (tp && PfIsState(tp, "CProgressState")) {
        p = (g_pfDom.load() % 10 == 1) ? 1 : 0;
        if (g_pfMode.load() == 2 && g_exeOk) PfHookProg();
    } else if (tp && PfIsState(tp, "CTurnState")) p = 1;
    g_pfPhaseNow.store(p, std::memory_order_relaxed);
    uint64_t fu = g_pfProgFrameUs.exchange(0);
    if (p <= 1 && o_pfProg) PfHistAdd(g_pfProgFrame[p], fu / 1000.0);
}
#include "turnprof.inc"   // S14-R24: 턴 시간 나눠 보기
static bool PfHookFs();
static bool g_pfFsHooked = false;
static bool PfPairCheck() {   // R23: 비교 시험 — 1번째와 같은 세이브인지 (날짜·씨앗). false = 다름 → 끔
    PfDate d = PfReadDate();
    std::string id = Fmt("%d %d %d %04X", d.y, d.m, d.d, d.seed);
    if (g_pfPair == 3) { PfLogBench("같은 판 번갈아 한 번(R31) — 세이브 표시 " + id); return true; }   // 짝 맞출 1번째가 없음
    if (g_pfPair == 1) {
        PfWriteSmall(PfMine(L"성능시험_짝.txt"), id + "\r\n");
        PfLogBench("비교 시험 1번째(원작) — 세이브 표시 " + id + " 적어 둠");
        return true;
    }
    std::string want = PfReadSmall(PfMine(L"성능시험_짝.txt"));
    if (want.empty() || want != id) {
        PfLogBench("비교 시험 2번째: 1번째와 다른 세이브가 열림 (지금 " + id + " / 1번째 " + (want.empty() ? std::string("모름") : want) + ") → 시험 안 하고 끔");
        g_pfResult = g_pfPairManual ? "fail-othersave" : "again";
        g_pfEndWhy = "1번째와 다른 세이브가 열림 — 시험 안 함";
        g_pfPhase = 4;
        return false;
    }
    PfLogBench("비교 시험 2번째(개선) — 1번째와 같은 세이브 확인 " + id);
    return true;
}
static void PfBeforeLoop() {   // 계산 줄 한 바퀴 직전 (게임 상태 갱신이 안 돌 때) — Hk_Loop 에서
    PfDayCheck();
    if (g_exeOk) PfPhaseUpdate();
    int ph = g_pfPhase.load();
    if (ph < 1 || ph > 3) return;
    uint8_t *stk[24];
    int n = PfStack(stk, 24);
    if (!n) return;
    uint8_t *top = stk[n - 1];
    int64_t now = Qpc();
    if (ph == 3) TpFrame(stk, n, now);   // R24
    if (ph == 3) {   // R25: 자동 시험 중 예/아니오 창이 5초 넘게 떠 있으면 닫음 — 그 창의 답 처리 함수(가상표 14번 = FUN_14089AB90)가 하는 것(상태 꺼내기)과 같음.
        //  R24 에서 204년 5월 2일 예/아니오 창이 90초 넘게 남아 시험이 일찍 끝났음. 시험판에서만, 세이브는 막혀 있음.
        static uint8_t *s_yn = nullptr; static int64_t s_ynAt = 0; static bool s_ynDone = false;
        if (PfIsState(top, "CCmnYesNoState")) {
            if (top != s_yn) { s_yn = top; s_ynAt = now; s_ynDone = false; }
            else if (!s_ynDone && TicksMs(now - s_ynAt) > 5000) {
                s_ynDone = true;
                // R26b: 창을 그냥 꺼내면(R25) 창을 띄운 쪽이 답을 못 받음 — 통합패치 '문전박대(선택)' 창이 답 없이 닫혀 순정 외교창이 떴음(2026-12-03 YOO).
                //  → 사람이 '아니오'를 누른 것과 똑같이 함: 창 패널(상태 +0x470, 가상표 exe+0x14716C0)의 답 함수(가상표 50번 = FUN_1408637B0)에
                //  '아니오' 값 0x7FFFFFFE (버튼 13번 처리 FUN 0x140865DE0 과 같음) → 닫힘 연출 뒤 원래 길로 답이 전해지고 창이 꺼짐.
                uint8_t *panel = PfReadable(top + 0x470, 8) ? *(uint8_t **)(top + 0x470) : nullptr;
                void **pvt = panel && PfReadable(panel, 0x190) ? *(void ***)panel : nullptr;
                if (pvt == (void **)(g_exeBase + 0x14716C0) && PfReadable(pvt + 50, 8)) {
                    PfLogBench("예/아니오 창이 5초 넘게 떠 있어 '아니오'를 누름 (" + PfDateStr() + ") — 시험이 멈추지 않게, 창을 띄운 쪽(통합패치 문전박대 등)이 답을 그대로 받음");
                    ((void (*)(void *, int))pvt[50])(panel, 0x7FFFFFFE);
                } else PfLogBench("예/아니오 창이 5초 넘게 떠 있으나 모양이 달라 안 건드림 (" + PfDateStr() + ")");
            }
        } else s_yn = nullptr;
    }
    if (ph == 1) {
        // S14-R13b: '이어하기'를 저절로 누르지 않음 — 이어하기 칸이 없는 판도 있고(2026-12-02), 사용자가 고른 세이브로 재는 게 확실함.
        // S14-R14: 타이틀이 처음 보이는 그 프레임에 바로 세이브 쓰기 막기·자동 저장 끄기를 걺 (R13b 는 메뉴가 1초 가만히 있어야 걸어서,
        //  그 전에 바로 불러오면 시험이 안 시작했음). 타이틀을 못 보고 이미 게임 안이면(CGameState) 그 자리에서 걸고 바로 진행.
        bool title = PfIsState(top, "CTitleState"), inGame = false;
        for (int i = 0; i < n && !inGame; i++) inGame = PfIsState(stk[i], "CGameState");
        if (!title && !inGame) return;
        PfAutosaveOff();
        if (!g_pfFsHooked) {
            g_pfFsHooked = PfHookFs();
            if (!g_pfFsHooked) { g_pfEndWhy = "세이브 폴더 쓰기 막기를 못 걸어서 자동 진행을 안 함 (세이브 보호 우선)"; g_pfPhase = 4; return; }
        }
        TpInstall();   // R24: 턴 시간 재기 (이 함수들이 안 도는 타이틀에서 한 번)
        PfLogBench(title ? "타이틀 — 세이브 보호를 바로 걸고, 사용자가 세이브를 불러오길 기다림" : "이미 게임 안 — 세이브 보호를 걸고 바로 진행");
        g_pfContQpc = now;
        g_pfPhase = 2;
        if (title) return;
        ph = 2;
    }
    // R23: 비교 시험 2번째 — 타이틀 메뉴가 입력을 기다린 채 1.5초 가만히 있으면 '이어하기'(메뉴 1000번과 같은 함수, R13 에서 쓰던 것)를 한 번 누름.
    //  못 열면(15초 뒤에도 타이틀) 사용자가 직접 열길 기다림. 열린 세이브가 1번째와 같은지는 아래 시작할 때 확인.
    // R31b: 같은 판 번갈아 한 번(pair 3)은 '이어하기'를 저절로 누르지 않음 — 이어하기는 '마지막 세이브'를 열어서, 2026-12-04 시험에서
    //  늘 쓰는 세이브(41번, 202년 6월) 대신 207년 9월 세이브를 열다 '불러올 수 없음'으로 멈춤. 사용자가 고른 세이브로 잼(R13b 교훈 그대로).
    if (ph == 2 && g_pfPair == 2 && !g_pfPairManual && PfIsState(top, "CTitleState")) {
        if (!g_pfContTried) {
            int st = PfReadable(top + 0x470, 4) ? *(int *)(top + 0x470) : -1;
            if (st != 0x13) { g_pfTitleIdle2 = 0; return; }   // 0x13 = 메뉴가 떠서 입력을 기다림
            if (!g_pfTitleIdle2) { g_pfTitleIdle2 = now; return; }
            if (TicksMs(now - g_pfTitleIdle2) < 1500) return;
            g_pfContTried = true; g_pfContAt = now;
            PfLogBench("비교 시험 2번째 — 타이틀에서 '이어하기'를 저절로 누름 (1번째와 같은 세이브인지는 열린 뒤 확인)");
            ((void (*)(void *))(g_exeBase + kPfContinue))(top);
            return;
        }
        if (g_pfContAt && TicksMs(now - g_pfContAt) > 15000) { PfLogBench("'이어하기'로 세이브가 안 열림 → 사용자가 직접 열길 기다림"); g_pfContAt = 0; }
        return;
    }
    // 2·3: 플레이어 차례(CUserStrategyState 가 맨 위)면 진행 버튼과 같은 표시(CGameState +0x47C = 1, FUN_14044ed30 이 봄)
    if (!PfIsState(top, "CUserStrategyState") || !PfReadable(top + 0x470, 4)) return;
    int st = *(int *)(top + 0x470);
    if (st == 0 || (st >= 3 && st <= 6)) return;   // 시작·진행으로 넘어가는 중
    uint8_t *gs = nullptr;
    for (int i = 0; i < n; i++) if (PfIsState(stk[i], "CGameState")) { gs = stk[i]; break; }
    if (!gs || !PfReadable(gs + 0x47C, 4) || *(volatile int *)(gs + 0x47C) != 0) return;
    if (ph == 2 && g_pfPair && !PfPairCheck()) return;   // R23: 진행을 누르기 전에 같은 세이브인지 확인 (다르면 단계 4 → 끔)
    *(volatile int *)(gs + 0x47C) = 1;
    int k = ++g_pfPresses;
    if (ph == 2) {
        PfDate d = PfReadDate();
        g_pfRunQpc = now; g_pfRunDay0 = d.days;
        g_pfLastDayQpc = now;
        PfLogBench("세이브 불러옴 → 진행 시작 (" + PfDateStr() + ")");
        if (g_pfAltOnOff) {   // R43: 시작 순도 날짜로 정함 (켬/끔 고르게)
            PfDate d0 = PfReadDate();
            if (d0.ok) {
                int ab = PfArmFor(d0.y, d0.m, d0.d);
                g_pfAB = ab; g_engAB = kPfArmAB[ab]; EngApplyAll();
                AcquireSRWLockExclusive(&g_pfPresLock);
                PfBlk2 b; b.arm = ab; b.yearStart = (d0.m == 1 && d0.d <= 10); g_pfBlk2.push_back(std::move(b));
                ReleaseSRWLockExclusive(&g_pfPresLock);
            }
        }
        g_pfPhase = 3;
        DeleteFileW((g_gameDir + L"SAN14_DLSS\\성능시험.txt").c_str());   // 시험 표시는 실제로 시작한 뒤에 지움 (스팀이 게임을 한 번 껐다 켜도 안 놓치게)
    } else if (k <= 30 || k % 50 == 0) {
        PfLogBench(Fmt("진행 다시 누름 %d번째 (%s)", k, PfDateStr().c_str()));
    }
}
// 세이브 폴더 쓰기 막기 (자동 시험 중에만) — '\KoeiTecmo\SAN14\' 가 들어간 경로에 쓰기·지우기·옮기기를 못 하게
static IHook g_hPfCF, g_hPfCF2, g_hPfMove, g_hPfMoveEx, g_hPfDel, g_hPfRep, g_hPfCopy;
typedef HANDLE(WINAPI *PFN_CFW)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
typedef HANDLE(WINAPI *PFN_PfCF2)(LPCWSTR, DWORD, DWORD, DWORD, void *);
typedef BOOL(WINAPI *PFN_MoveP)(LPCWSTR, LPCWSTR, LPPROGRESS_ROUTINE, LPVOID, DWORD);
typedef BOOL(WINAPI *PFN_MoveEx)(LPCWSTR, LPCWSTR, DWORD);
typedef BOOL(WINAPI *PFN_Del)(LPCWSTR);
typedef BOOL(WINAPI *PFN_Rep)(LPCWSTR, LPCWSTR, LPCWSTR, DWORD, LPVOID, LPVOID);
typedef BOOL(WINAPI *PFN_CopyEx)(LPCWSTR, LPCWSTR, LPPROGRESS_ROUTINE, LPVOID, LPBOOL, DWORD);
static PFN_CFW o_pfCF; static PFN_PfCF2 o_pfCF2; static PFN_MoveP o_pfMove; static PFN_MoveEx o_pfMoveEx; static PFN_Del o_pfDel; static PFN_Rep o_pfRep; static PFN_CopyEx o_pfCopy;
// 막을 대상: '\KoeiTecmo\SAN14\' 안의 이미 있는 세이브 파일 덮어쓰기·지우기·옮기기 (S14-R6)
//  · 게임이 켜질 때·도는 동안 쓰는 프로필(prdata)·기록(.txt/.log/.ini)은 허용 — R4 에서 시작 때 _BK0_prdataN.s14 쓰기를 막았더니 게임이 바로 꺼짐
//  · 없는 파일 새로 만들기는 허용(있는 세이브는 안 바뀜)
static bool PfSaveDir(LPCWSTR p) {
    if (!p) return false;
    static const wchar_t key[] = L"\\koeitecmo\\san14\\";
    size_t kl = wcslen(key);
    for (const wchar_t *s2 = p; *s2; ++s2) {
        size_t i = 0;
        while (i < kl && s2[i] && towlower(s2[i]) == key[i]) i++;
        if (i == kl) return true;
    }
    return false;
}
static bool PfAllowedName(LPCWSTR p) {
    const wchar_t *n = p; for (const wchar_t *q = p; *q; ++q) if (*q == L'\\' || *q == L'/') n = q + 1;
    std::wstring w(n); for (auto &c : w) c = towlower(c);
    if (w.find(L"prdata") != std::wstring::npos) return true;
    size_t L = w.size();
    auto ends = [&](const wchar_t *e) { size_t k = wcslen(e); return L >= k && w.compare(L - k, k, e) == 0; };
    return ends(L".txt") || ends(L".log") || ends(L".ini");
}
static std::atomic<int> g_pfSeenW{0};
static bool PfSavePath(LPCWSTR p) {   // true = 막음
    if (!PfSaveDir(p)) return false;
    bool allow = PfAllowedName(p);
    if (!allow) { DWORD at = GetFileAttributesW(p); allow = at == INVALID_FILE_ATTRIBUTES; }   // 없는 파일 = 새로 만듦 → 허용
    if (allow && ++g_pfSeenW <= 40) LOG("14단계 자동 시험: 세이브 폴더 쓰기 허용(프로필·기록·새 파일) — %s", W2U(p).c_str());
    return !allow;
}
static bool PfSaveDel(LPCWSTR p) { return PfSaveDir(p) && !PfAllowedName(p); }   // 지우기·옮기기: 프로필·기록 말고는 막음
static void PfBlocked(const char *what, LPCWSTR p) {
    int n = ++g_pfBlocked;
    if (n <= 20) LOG("14단계 자동 시험: 세이브 폴더 %s 막음 — %s", what, W2U(p ? p : L"").c_str());
    SetLastError(ERROR_ACCESS_DENIED);
}
static const DWORD kPfWriteAcc = GENERIC_WRITE | GENERIC_ALL | FILE_WRITE_DATA | FILE_APPEND_DATA | DELETE | WRITE_DAC | WRITE_OWNER | FILE_WRITE_ATTRIBUTES | FILE_WRITE_EA;
static HANDLE WINAPI Pf_CF(LPCWSTR n, DWORD acc, DWORD sh, LPSECURITY_ATTRIBUTES sa, DWORD disp, DWORD fl, HANDLE tpl) {
    if (g_pfPhase.load() >= 1 && g_pfPhase.load() <= 3 && ((acc & kPfWriteAcc) || disp == CREATE_ALWAYS || disp == TRUNCATE_EXISTING || (fl & FILE_FLAG_DELETE_ON_CLOSE)) && PfSavePath(n)) {
        PfBlocked("쓰기", n); return INVALID_HANDLE_VALUE;
    }
    return o_pfCF(n, acc, sh, sa, disp, fl, tpl);
}
static HANDLE WINAPI Pf_CF2(LPCWSTR n, DWORD acc, DWORD sh, DWORD disp, void *ex) {
    if (g_pfPhase.load() >= 1 && g_pfPhase.load() <= 3 && ((acc & kPfWriteAcc) || disp == CREATE_ALWAYS || disp == TRUNCATE_EXISTING) && PfSavePath(n)) {
        PfBlocked("쓰기(2)", n); return INVALID_HANDLE_VALUE;
    }
    return o_pfCF2(n, acc, sh, disp, ex);
}
static BOOL WINAPI Pf_Move(LPCWSTR a, LPCWSTR b, LPPROGRESS_ROUTINE r, LPVOID c, DWORD f) {
    if (g_pfPhase.load() >= 1 && g_pfPhase.load() <= 3 && (PfSaveDel(a) || PfSaveDel(b))) { PfBlocked("옮기기", PfSaveDel(b) ? b : a); return FALSE; }
    return o_pfMove(a, b, r, c, f);
}
static BOOL WINAPI Pf_MoveEx(LPCWSTR a, LPCWSTR b, DWORD f) {
    if (g_pfPhase.load() >= 1 && g_pfPhase.load() <= 3 && (PfSaveDel(a) || PfSaveDel(b))) { PfBlocked("옮기기", PfSaveDel(b) ? b : a); return FALSE; }
    return o_pfMoveEx(a, b, f);
}
static BOOL WINAPI Pf_Del(LPCWSTR a) {
    if (g_pfPhase.load() >= 1 && g_pfPhase.load() <= 3 && PfSaveDel(a)) { PfBlocked("지우기", a); return FALSE; }
    return o_pfDel(a);
}
static BOOL WINAPI Pf_Rep(LPCWSTR a, LPCWSTR b, LPCWSTR c, DWORD f, LPVOID x, LPVOID y) {
    if (g_pfPhase.load() >= 1 && g_pfPhase.load() <= 3 && (PfSaveDel(a) || PfSaveDel(b))) { PfBlocked("바꿔 넣기", a); return FALSE; }
    return o_pfRep(a, b, c, f, x, y);
}
static BOOL WINAPI Pf_Copy(LPCWSTR a, LPCWSTR b, LPPROGRESS_ROUTINE r, LPVOID c, LPBOOL x, DWORD f) {
    if (g_pfPhase.load() >= 1 && g_pfPhase.load() <= 3 && PfSavePath(b)) { PfBlocked("복사해 넣기", b); return FALSE; }
    return o_pfCopy(a, b, r, c, x, f);
}
static bool PfHookFs() {
    HMODULE kb = GetModuleHandleW(L"kernelbase.dll");
    if (!kb) return false;
    struct E { IHook *h; const char *n; void *fn; void **o; bool must; };
    E es[] = {
        {&g_hPfCF, "CreateFileW", (void *)Pf_CF, (void **)&o_pfCF, true},
        {&g_hPfCF2, "CreateFile2", (void *)Pf_CF2, (void **)&o_pfCF2, false},
        {&g_hPfMove, "MoveFileWithProgressW", (void *)Pf_Move, (void **)&o_pfMove, true},
        {&g_hPfMoveEx, "MoveFileExW", (void *)Pf_MoveEx, (void **)&o_pfMoveEx, false},
        {&g_hPfDel, "DeleteFileW", (void *)Pf_Del, (void **)&o_pfDel, true},
        {&g_hPfRep, "ReplaceFileW", (void *)Pf_Rep, (void **)&o_pfRep, false},
        {&g_hPfCopy, "CopyFileExW", (void *)Pf_Copy, (void **)&o_pfCopy, false},
    };
    std::string s; bool ok = true;
    for (auto &e : es) {
        void *f = (void *)GetProcAddress(kb, e.n);
        bool a = false;
        if (f) { e.h->name = e.n; a = InstallInline(*e.h, f, e.fn); if (a) *e.o = e.h->tramp; }
        s += Fmt(" %s=%d", e.n, a);
        if (!a && e.must) ok = false;
    }
    PfLogBench("세이브 폴더 쓰기 막기 걸기:" + s);
    return ok;
}
// ---- 보고서
static std::string PfFpsLine(std::vector<float> v) {   // 넘긴 간격들 → 평균·가장 느린 1%·0.1%
    if (v.size() < 20) return Fmt("표본 부족 (%d장)", (int)v.size());
    double sum = 0; for (float x : v) sum += x;
    std::sort(v.begin(), v.end());
    auto pct = [&](double q) { return (double)v[std::min(v.size() - 1, (size_t)(v.size() * q))]; };
    size_t slow = 0; for (float x : v) if (x > 33.4f) slow++;
    return Fmt("%d장, 평균 %.1f, 가장 느린 1%% %.1f, 0.1%% %.1f, 33ms 넘은 장 %.2f%%, 가장 긴 간격 %.0fms", (int)v.size(), 1000.0 * v.size() / sum, 1000.0 / pct(0.99),
               1000.0 / pct(0.999), 100.0 * slow / v.size(), (double)v.back());
}
// R43: E10 켬/끔 판정 — 시험 전에 YOO 와 정한 기준 (2026-12-05): 안정성과 프레임 원활함을 다 고려.
//  1) 안전선: E10 켬에서 그래픽카드 95% 넘은 초가 10초 넘거나, AI 가 5% 넘게 다르면 → 끔
//  2) 원활함: 보통 날·순 처리 가장 느린 1% 나 33ms 넘은 장이 켬에서 확실히(흔들림 밖) 나쁘면 → 끔
//  3) 그렇지 않을 때 켬이 확실히 빠르면(순 하나 걸린 시간·평균 프레임) → 켬, 확실한 이득이 없으면 → 끔 (그래픽카드 덜 씀)
//  흔들림: 순 묶음을 다시 뽑아(400번) 95% 범위. 해 첫 순은 켬/끔에 3:2 로 갈려 양쪽 다 뺌.
struct PfVStat { double low0 = 0, low1 = 0, avg0 = 0, slow = 0, junSec = 0; };
static PfVStat PfVCalc(const std::vector<const PfBlk2 *> &bl) {
    PfVStat s;
    std::vector<float> g0, g1; double sum0 = 0, sumAll = 0; size_t slow = 0, n = 0;
    for (auto *b : bl) {
        g0.insert(g0.end(), b->g[0].begin(), b->g[0].end()); g1.insert(g1.end(), b->g[1].begin(), b->g[1].end());
        for (float x : b->g[0]) { sum0 += x; sumAll += x; if (x > 33.4f) slow++; n++; }
        for (float x : b->g[1]) { sumAll += x; if (x > 33.4f) slow++; n++; }
    }
    auto low = [](std::vector<float> &v) -> double {
        if (v.size() < 20) return 0;
        size_t k = std::min(v.size() - 1, (size_t)(v.size() * 0.99));
        std::nth_element(v.begin(), v.begin() + k, v.end());
        return 1000.0 / v[k];
    };
    s.low0 = low(g0); s.low1 = low(g1);
    s.avg0 = sum0 > 0 ? 1000.0 * g0.size() / sum0 : 0;
    s.slow = n ? 100.0 * slow / n : 0;
    s.junSec = bl.empty() ? 0 : sumAll / 1000.0 / bl.size();
    return s;
}
static std::string PfE10Verdict() {
    if (!g_pfAltOnOff) return "";
    std::vector<PfBlk2> all;
    AcquireSRWLockShared(&g_pfPresLock);
    all = g_pfBlk2;
    ReleaseSRWLockShared(&g_pfPresLock);
    std::vector<const PfBlk2 *> B[2];   // [0] 끔(2) [1] 켬(3)
    int yearSkip = 0;
    for (auto &b : all) {
        if (b.g[0].size() + b.g[1].size() < 30) continue;   // 거의 안 돈 묶음
        if (b.yearStart) { yearSkip++; continue; }
        if (b.arm == 2) B[0].push_back(&b); else if (b.arm == 3) B[1].push_back(&b);
    }
    std::string r = Fmt("\r\n[E10 판정 — 시험 전에 정한 기준대로 (순 묶음 끔 %zu개 · 켬 %zu개, 해 첫 순 %d개는 양쪽 다 뺌)]\r\n", B[0].size(), B[1].size(), yearSkip);
    if (B[0].size() < 8 || B[1].size() < 8) return r + "  · 묶음이 모자라 판정 못 함\r\n";
    PfVStat S[2] = {PfVCalc(B[0]), PfVCalc(B[1])};
    // 다시 뽑기
    const int K = 400;
    std::vector<double> d[5];
    uint64_t rs = 0x9E3779B97F4A7C15ull;
    auto rnd = [&]() { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return rs; };
    for (int k = 0; k < K; k++) {
        PfVStat R[2];
        for (int a = 0; a < 2; a++) {
            std::vector<const PfBlk2 *> pick(B[a].size());
            for (auto &x : pick) x = B[a][rnd() % B[a].size()];
            R[a] = PfVCalc(pick);
        }
        d[0].push_back(R[1].low0 - R[0].low0); d[1].push_back(R[1].low1 - R[0].low1); d[2].push_back(R[1].slow - R[0].slow);
        d[3].push_back(R[1].junSec - R[0].junSec); d[4].push_back(R[1].avg0 - R[0].avg0);
    }
    auto ci = [&](int i, double &lo, double &hi) { std::vector<double> v = d[i]; std::sort(v.begin(), v.end()); lo = v[(size_t)(K * 0.025)]; hi = v[(size_t)(K * 0.975)]; };
    double lo[5], hi[5]; for (int i = 0; i < 5; i++) ci(i, lo[i], hi[i]);
    auto word = [&](int i, bool higherBetter) -> const char * {
        if (lo[i] > 0) return higherBetter ? "켬이 확실히 좋음" : "켬이 확실히 나쁨";
        if (hi[i] < 0) return higherBetter ? "켬이 확실히 나쁨" : "켬이 확실히 좋음";
        return "흔들림 안 — 비슷";
    };
    r += Fmt("  · 보통 날 가장 느린 1%%: 끔 %.1f · 켬 %.1f · 차이 %+.1f (95%% 범위 %+.1f ~ %+.1f) → %s\r\n", S[0].low0, S[1].low0, S[1].low0 - S[0].low0, lo[0], hi[0], word(0, true));
    r += Fmt("  · 순 처리 가장 느린 1%%: 끔 %.1f · 켬 %.1f · 차이 %+.1f (%+.1f ~ %+.1f) → %s\r\n", S[0].low1, S[1].low1, S[1].low1 - S[0].low1, lo[1], hi[1], word(1, true));
    r += Fmt("  · 33ms 넘은 장: 끔 %.2f%% · 켬 %.2f%% · 차이 %+.2f (%+.2f ~ %+.2f) → %s\r\n", S[0].slow, S[1].slow, S[1].slow - S[0].slow, lo[2], hi[2], word(2, false));
    r += Fmt("  · 순 하나(10일) 걸린 시간: 끔 %.2f초 · 켬 %.2f초 · 차이 %+.2f (%+.2f ~ %+.2f) → %s\r\n", S[0].junSec, S[1].junSec, S[1].junSec - S[0].junSec, lo[3], hi[3], word(3, false));
    r += Fmt("  · 보통 날 평균 프레임: 끔 %.1f · 켬 %.1f · 차이 %+.1f (%+.1f ~ %+.1f) → %s\r\n", S[0].avg0, S[1].avg0, S[1].avg0 - S[0].avg0, lo[4], hi[4], word(4, true));
    uint32_t gHi[2] = {0, 0};
    for (int o = 0; o < 2; o++) for (int ph = 0; ph < 3; ph++) gHi[o] += g_hcAcc[o][ph].gpuHi;
    r += Fmt("  · 그래픽카드 95%% 넘은 초: 끔 %u초 · 켬 %u초\r\n", gHi[0], gHi[1]);
    // 판정
    std::string why; bool on = false;
    if (gHi[1] > 10) why = Fmt("안전선 — 켬에서 그래픽카드 95%% 넘은 초가 %u초", gHi[1]);
    else if (hi[0] < 0 || hi[1] < 0 || lo[2] > 0) why = "원활함 — 켬에서 가장 느린 프레임이나 끊긴 장이 확실히 나빠짐";
    else if (hi[3] < 0 || lo[4] > 0) { on = true; why = "끊김은 나빠지지 않고 켬이 확실히 빠름"; }
    else why = "끊김·속도 모두 확실한 차이 없음 → 그래픽카드를 덜 쓰는 끔";
    r += Fmt("  → 판정: E10 %s — %s (AI 5%% 는 아래 AI 칸에서 '5%% 넘게 다름'이 있으면 끔으로 바꿈)\r\n", on ? "켬" : "끔", why.c_str());
    return r;
}
static std::string PfReportR14() {   // S14-R14 측정 보강
    std::string r;
    r += PfE10Verdict();   // R43
    AcquireSRWLockShared(&g_pfPresLock);
    std::vector<float> bk[kPfAbN][4], abp[kPfAbN][3];
    for (int a = 0; a < kPfAbN; a++) { for (int b = 0; b < 4; b++) bk[a][b] = g_pfPresBk[a][b]; for (int b = 0; b < 3; b++) abp[a][b] = g_pfPresAB[a][b]; }
    std::vector<PfMemPt> mem = g_pfMem;
    ReleaseSRWLockShared(&g_pfPresLock);
    r += Fmt("\r\n[부대 수 구간별 프레임 — 날짜 진행 중(보통 날 + 순 첫날), 지금 부대 %d]\r\n", g_pfArmies.load());
    for (int b = 0; b < 4; b++) {
        std::vector<float> all;
        for (int a = 0; a < kPfAbN; a++) all.insert(all.end(), bk[a][b].begin(), bk[a][b].end());
        r += Fmt("  · %s: %s\r\n", kPfBkName[b], PfFpsLine(all).c_str());
    }
    r += "\r\n[번갈아 켜기 — 순마다 E10 끔 ↔ 켬 (해마다 한 칸 뒤집음, R43)]\r\n";
    for (int a = 0; a < kPfAbN; a++) {
        r += Fmt("  %s\r\n", kPfAbName[a]);
        for (int p2 = 0; p2 < 2; p2++) r += Fmt("    · %s: %s\r\n", kPfPhaseName[p2], PfFpsLine(abp[a][p2]).c_str());
        {   // R17: 개선이 게임 진행을 늦추나 — 순 처리 한 번·하루에 걸린 시간
            double s0 = 0, s1 = 0; for (float x : abp[a][0]) s0 += x; for (float x : abp[a][1]) s1 += x;
            uint32_t nj = g_pfJunN[a].load(), nd = g_pfAi[a].days;
            r += Fmt("    · 걸린 시간: 순 처리 한 번 평균 %.2f초 (순 %u번), 날짜 진행 하루 평균 %.3f초 (%u일)\r\n", nj ? s1 / 1000.0 / nj : 0.0, nj, nd ? (s0 + s1) / 1000.0 / nd : 0.0, nd);
        }
        for (int b = 0; b < 4; b++) if (bk[a][b].size() >= 20) r += Fmt("    · %s: %s\r\n", kPfBkName[b], PfFpsLine(bk[a][b]).c_str());
        const PfAiAcc &A = g_pfAi[a];
        if (A.days)
            r += Fmt("    · AI 행동(하루 평균, %u일): 부대 %.1f (가장 많음 %u), 새로 나온 부대 %.2f, 도시 소속 바뀜 %.3f, 공격 중인 부대 %.1f\r\n", A.days, (double)A.armySum / A.days, A.armyMax,
                     (double)A.born / A.days, (double)A.cityChg / A.days, (double)A.atkSum / A.days);
        else r += "    · AI 행동: 기록 없음\r\n";
        if (A.lockDays) r += Fmt("    · 공용 잠금에서 잠든 횟수(하루 평균, %u일): 메모리 할당기 %.0f, 목록 풀 %.0f\r\n", A.lockDays, (double)A.lockWait[0] / A.lockDays, (double)A.lockWait[1] / A.lockDays);
        else r += "    · 공용 잠금 잠든 횟수: 기록 없음 (잠금 디버그 정보 없음)\r\n";
    }
    {   // R37: AI 기준 5% (12월 4일 YOO) — 순 묶음으로 흔들림 범위를 같이 계산
        std::vector<PfAiBlk> bl[4];
        for (int a = 0; a < 4; a++) bl[a] = g_pfAiBlk[a];
        if (g_pfAiCurAb >= 0 && g_pfAiCur.days) bl[g_pfAiCurAb].push_back(g_pfAiCur);
        const int OFF = 2, ON = 3;   // R43: E10 끔 / E10 켬
        r += Fmt("\r\n[AI 행동 E10 끔·켬 비교 — 기준 5%% (12월 4일), 순 묶음 끔 %zu개 · 켬 %zu개로 흔들림 범위(95%%) 계산]\r\n", bl[OFF].size(), bl[ON].size());
        auto est = [&](const std::vector<PfAiBlk> &v, int which, double &m, double &se, double &sum, uint32_t &days) {
            auto y = [&](const PfAiBlk &b) -> double { return which == 0 ? (double)b.army : which == 1 ? (double)b.born : which == 2 ? (double)b.atk : which == 3 ? (double)b.cf : (double)b.cc; };
            sum = 0; days = 0; for (auto &b : v) { sum += y(b); days += b.days; }
            m = days ? sum / days : 0; se = 0;
            size_t k = v.size();
            if (k >= 2 && days) {
                double xb = (double)days / k, s = 0;
                for (auto &b : v) { double e = y(b) - m * b.days; s += e * e; }
                se = sqrt(s / (k * (k - 1.0))) / xb;
            }
        };
        static const char *const nm[5] = {"부대 수", "새로 나온 부대(출병)", "공격 중인 부대", "도시 세력 바뀜(점령 등)", "도시 군단만 바뀜(같은 세력)"};
        for (int w = 0; w < 5; w++) {
            double m0, s0, t0, m1, s1, t1; uint32_t d0, d1;
            est(bl[OFF], w, m0, s0, t0, d0); est(bl[ON], w, m1, s1, t1, d1);
            if (!d0 || !d1) { r += Fmt("  · %s: 기록 부족\r\n", nm[w]); continue; }
            std::string j;
            if (m0 <= 0) j = Fmt("끔 0 · 켬 %.0f번 — 비율로 못 봄", t1);
            else {
                double dd = (m1 / m0 - 1) * 100, rg = 1.96 * sqrt((m1 > 0 ? (s1 / m1) * (s1 / m1) : 0) + (s0 / m0) * (s0 / m0)) * 100;
                const char *v = fabs(dd) + rg <= 5 ? "5% 안 확인" : fabs(dd) - rg > 5 ? "5% 넘게 다름 (흔들림 밖)" : "흔들림이 커서 이 판만으론 못 가림 — 여러 판 합쳐 봄";
                j = Fmt("차이 %+.1f%% (흔들림 ±%.1f%%) → %s", dd, rg, v);
            }
            r += Fmt("  · %s: 끔 %.3f/일 (합 %.0f, %u일) · 켬 %.3f/일 (합 %.0f, %u일) · %s\r\n", nm[w], m0, t0, d0, m1, t1, d1, j.c_str());
        }
        for (int a = 0; a < 4; a++) {
            const PfAiAcc &A = g_pfAi[a];
            if (!A.days) continue;
            r += Fmt("  · 도시 소속 바뀜 나눔 — %s: 모두 %u (세력 바뀜 %u · 군단만 %u) · 이틀 안 되돌아감 %u · 순 계산 따로 하는 중에 읽음 %u\r\n", kPfAbName[a], A.cityChg, A.cityForce, A.cityCorps, A.cityRev, A.cityTurn);
        }
        int shown = std::min(g_pfCityEvN, 150);
        r += Fmt("  · 바뀐 것 하나하나 (%d개 중 %d개):\r\n", g_pfCityEvN, shown);
        for (int i = 0; i < shown; i++) {
            const PfCityEv &e = g_pfCityEv[i];
            r += Fmt("    %d년 %d월 %d일 도시 %u 군단 %u→%u 세력 %u→%u · %s%s%s · %s\r\n", e.y, e.m, e.d, e.city, e.c0, e.c1, e.f0, e.f1, kPfAbName[e.ab & 3],
                     e.rev ? " · 이틀 안 되돌아감" : "", e.async ? Fmt(" · 순 계산 따로 하는 중(단계 %d)", e.step).c_str() : "", e.st);
        }
    }
    r += "\r\n[메모리 — 1분마다 (작업 집합 / 커밋 / 그래픽카드 메모리 / 그래픽카드가 쓰는 시스템 메모리)]\r\n";
    if (mem.empty()) r += "  · 기록 없음\r\n";
    for (auto &m : mem) r += Fmt("  · %5.0f초  %6.0fMB / %6.0fMB / 그래픽 %5.0fMB / 그래픽용 시스템 %5.0fMB  부대 %d  진행 %d일  %s\r\n", m.sec, m.wsMB, m.privMB, m.vLocMB, m.vSysMB, m.armies, m.days, kPfAbName[m.ab & 3]);
    if (mem.size() >= 3) {   // 처음 한 점(불러오기 전)은 빼고 셈
        const PfMemPt &a = mem[1], &b = mem.back();
        double mins = (b.sec - a.sec) / 60.0;
        if (mins > 0.5) r += Fmt("  · 늘어난 정도(불러온 뒤부터): 작업 집합 %+.1fMB/분, 커밋 %+.1fMB/분, 그래픽 %+.1fMB/분, 그래픽용 시스템 %+.1fMB/분\r\n", (b.wsMB - a.wsMB) / mins,
                             (b.privMB - a.privMB) / mins, (b.vLocMB - a.vLocMB) / mins, (b.vSysMB - a.vSysMB) / mins);
    }
    static const char *cn2[PF_K] = {"게임 계산 줄", "그리기 줄", "다른 스레드", "멈칫 동안(모든 스레드)", "순 첫날·순 처리 동안", "멈칫 동안 계산 줄", "멈칫 동안 그리기 줄", "멈칫 동안 다른 스레드"};
    r += "\r\n['메모리 확인'(NtQueryVirtualMemory)을 누가 부르나 — 표본이 그 안에 있을 때, 시스템 DLL 밖 첫 함수]\r\n";
    {
        r += Fmt("  · 그 안 표본: 계산 줄 %llu (%.2f%%), 그리기 줄 %llu, 다른 스레드 %llu, 멈칫 동안 %llu (%.2f%%), 되감기 실패 %llu\r\n", (unsigned long long)g_pfQvmSamp[PF_LOGIC],
                 g_pfSamp[PF_LOGIC] ? 100.0 * g_pfQvmSamp[PF_LOGIC] / g_pfSamp[PF_LOGIC] : 0.0, (unsigned long long)g_pfQvmSamp[PF_RENDER], (unsigned long long)g_pfQvmSamp[PF_OTHER],
                 (unsigned long long)g_pfQvmSamp[PF_HITCH], g_pfSamp[PF_HITCH] ? 100.0 * g_pfQvmSamp[PF_HITCH] / g_pfSamp[PF_HITCH] : 0.0, (unsigned long long)g_pfQvmLost);
        std::vector<int> ix;
        for (int i = 0; i < g_pfQvmN; i++) ix.push_back(i);
        auto all = [](const PfQvm &q) { return (uint64_t)q.n[PF_LOGIC] + q.n[PF_RENDER] + q.n[PF_OTHER]; };
        std::sort(ix.begin(), ix.end(), [&](int a, int b) { return all(g_pfQvm[a]) > all(g_pfQvm[b]); });
        for (size_t k = 0; k < ix.size() && k < 20; k++) {
            const PfQvm &q = g_pfQvm[ix[k]];
            const char *mn = q.mod >= 0 && q.mod < g_pfModN ? g_pfMods[q.mod].name : "?";
            bool exe = q.mod >= 0 && q.mod < g_pfModN && g_pfMods[q.mod].lo == g_exeBase;
            if (q.raw) r += Fmt("  · %s  표본 %llu (계산 줄 %u, 그리기 줄 %u, 다른 %u, 멈칫 동안 %u) — 아래 '이름 없는 코드 풀이'에 자세히\r\n", HsAddr(q.raw).c_str(),
                                (unsigned long long)all(q), q.n[PF_LOGIC], q.n[PF_RENDER], q.n[PF_OTHER], q.n[PF_HITCH]);
            else r += Fmt("  · %s %s%08X  표본 %llu (계산 줄 %u, 그리기 줄 %u, 다른 %u, 멈칫 동안 %u)\r\n", mn, exe ? "FUN_1" : "+", exe ? (unsigned)(0x40000000u + q.fn) : q.fn,
                     (unsigned long long)all(q), q.n[PF_LOGIC], q.n[PF_RENDER], q.n[PF_OTHER], q.n[PF_HITCH]);
        }
    }
    r += "\r\n[ntdll 안에서 어디 — 기다림(Wait·Delay)·잠금(CriticalSection·AlertByThreadId)·힙(Heap) 구분, 이름 없는 건 ntdll 안 숨은 함수]\r\n";
    {
        static const int cs3[4] = {PF_LOGIC, PF_HITCH, PF_DAY1, PF_RENDER};
        static const char *cn3[4] = {"게임 계산 줄", "멈칫 동안(모든 스레드)", "순 처리 동안", "그리기 줄"};
        for (int q = 0; q < 4; q++) {
            int c = cs3[q];
            if (!g_pfSamp[c]) continue;
            std::vector<int> ix;
            for (int i = 0; i < g_pfNtN; i++) if (g_pfNt[i].n[c]) ix.push_back(i);
            std::sort(ix.begin(), ix.end(), [c](int a, int b) { return g_pfNt[a].n[c] > g_pfNt[b].n[c]; });
            r += Fmt("  %s (ntdll 표본 %llu / 전체 %llu):", cn3[q], (unsigned long long)g_pfNtSamp[c], (unsigned long long)g_pfSamp[c]);
            for (size_t k = 0; k < ix.size() && k < 10; k++) {
                const PfNt &e = g_pfNt[ix[k]];
                uint32_t rva = e.fn & 0x7FFFFFFF;
                const char *nm = PfNtName(rva, !(e.fn & 0x80000000u));
                r += Fmt(" %s%s %.1f%%", nm ? nm : "ntdll+", nm ? "" : Fmt("%X", rva).c_str(), 100.0 * e.n[c] / g_pfSamp[c]);
            }
            r += "\r\n";
        }
    }
    r += "\r\n[모드별 비용 — 모든 스레드 합 (계산 줄 + 그리기 줄 + 다른 스레드 표본)]\r\n";
    {
        uint64_t tot = g_pfSamp[PF_LOGIC] + g_pfSamp[PF_RENDER] + g_pfSamp[PF_OTHER];
        std::vector<std::pair<uint64_t, int>> v;
        for (int i = 0; i < g_pfModN; i++) {
            uint64_t c = (uint64_t)g_pfMods[i].cnt[PF_LOGIC] + g_pfMods[i].cnt[PF_RENDER] + g_pfMods[i].cnt[PF_OTHER];
            if (c) v.push_back({c, i});
        }
        std::sort(v.begin(), v.end(), [](auto &a, auto &b) { return a.first > b.first; });
        for (size_t k = 0; k < v.size() && k < 16; k++) {
            const PfMod &m = g_pfMods[v[k].second];
            r += Fmt("  · %-28s 전체 %5.1f%%  계산 줄 %5.1f%%  멈칫 동안 %5.1f%%  순 처리 동안 %5.1f%%\r\n", m.name, tot ? 100.0 * v[k].first / tot : 0.0,
                     g_pfSamp[PF_LOGIC] ? 100.0 * m.cnt[PF_LOGIC] / g_pfSamp[PF_LOGIC] : 0.0, g_pfSamp[PF_HITCH] ? 100.0 * m.cnt[PF_HITCH] / g_pfSamp[PF_HITCH] : 0.0,
                     g_pfSamp[PF_DAY1] ? 100.0 * m.cnt[PF_DAY1] / g_pfSamp[PF_DAY1] : 0.0);
        }
        (void)cn2;
    }
    return r;
}
static std::string PfReport(const char *why) {
    std::string r;
    double sec = TicksMs(Qpc() - g_pfStartQpc) / 1000.0;
    r += Fmt("[14단계 엔진 성능 측정] %s · 측정 %.0f초 · 모드 %s · 게임 판 %s\r\n", why, sec, LAYER_VERSION, g_exeOk ? "11월 5일판" : "다른 판(자동 시험 안 함)");
    if (g_pfMode.load() == 2) {
        double run = g_pfRunQpc ? TicksMs(Qpc() - g_pfRunQpc) / 1000.0 : 0;
        r += Fmt("· 자동 시험: 단계 %d, 진행 %.0f초 동안 %d일 (하루 평균 %.2f초), 진행 누름 %d번, 세이브 폴더 쓰기 막음 %d번%s%s\r\n", g_pfPhase.load(), run,
                 g_pfDaysRun.load(), g_pfDaysRun.load() ? run / g_pfDaysRun.load() : 0.0, g_pfPresses.load(), g_pfBlocked.load(),
                 g_pfEndWhy.empty() ? "" : " · 끝난 이유: ", g_pfEndWhy.c_str());
        r += Fmt("· 시험 구성: %s%s\r\n", g_pfBenchOrig ? "원작 기준 (개선 모두 끔 — 같은 모드 구성에서 원작 부대 수를 다시 잼)" : (g_pfAltOnOff ? "개선 — 순마다 E10 끔 ↔ 켬 번갈아, 나머지 모두 켬 (같은 판 안 비교)" : "개선 모두 켬"),
                 g_pfPair == 1 ? " · 비교 시험 1번째" : g_pfPair == 2 ? " · 비교 시험 2번째 (1번째와 같은 세이브)" : g_pfPair == 3 ? " · 같은 판 번갈아 한 번 (R31)" : "");
    }
    r += "· 지금 " + PfDateStr() + " · 상태 " + PfStates() + Fmt(" · 최종 지문 %016llX\r\n", (unsigned long long)g_pfFinger);
    r += "\r\n[게임 날짜 하루 넘어가는 데 걸린 실제 시간]\r\n  " + PfHistStr(g_pfDayMs) + "\r\n";
    {
        AcquireSRWLockShared(&g_pfWorstLock);
        std::vector<PfWorst> w(g_pfWorstDay, g_pfWorstDay + 12);
        ReleaseSRWLockShared(&g_pfWorstLock);
        std::sort(w.begin(), w.end(), [](const PfWorst &a, const PfWorst &b) { return a.ms > b.ms; });
        for (auto &x : w) if (x.ms > 0) r += Fmt("  · %.0fms (%.0f초) %s\r\n", x.ms, x.at, x.what);
    }
    {   // S14-R13
        AcquireSRWLockShared(&g_pfPresLock);
        std::vector<float> pv[3];
        for (int i = 0; i < 3; i++) pv[i] = g_pfPresMs[i];
        PfGpuAcc ga[3];
        for (int i = 0; i < 3; i++) ga[i] = g_pfGpu[i];
        PfSaAcc sa = g_pfSa;
        ReleaseSRWLockShared(&g_pfPresLock);
        r += "\r\n[최소 프레임 — 진짜 프레임 넘긴 간격, 하는 일별 (프레임 생성으로 끼운 장은 안 셈)]\r\n";
        for (int i = 0; i < 3; i++) {
            std::vector<float> &v = pv[i];
            if (v.size() < 20) { r += Fmt("  · %s: 표본 부족 (%d장)\r\n", kPfPhaseName[i], (int)v.size()); continue; }
            double sum = 0; for (float x : v) sum += x;
            std::sort(v.begin(), v.end());
            auto pct = [&](double q) { return (double)v[std::min(v.size() - 1, (size_t)(v.size() * q))]; };
            r += Fmt("  · %s: %d장, 평균 %.1f, 가장 느린 1%% %.1f, 가장 느린 0.1%% %.1f, 가장 긴 간격 %.0fms (가운데 간격 %.1fms)\r\n", kPfPhaseName[i], (int)v.size(),
                     1000.0 * v.size() / sum, 1000.0 / pct(0.99), 1000.0 / pct(0.999), (double)v.back(), pct(0.5));
        }
        r += PfReportR14();
        r += PfReportR17();
        r += PfReportR18();
        r += PfLongReport();   // R32
        r += HcReport();       // R32
        r += TpReport();   // R24
        r += "\r\n[날짜 기계(날짜 처리 함수) — 한 번 부를 때 걸린 시간]\r\n";
        if (!o_pfProg) r += "  · 안 잼 (칸에 다른 걸기가 있었거나 날짜 진행 전에 끝남)\r\n";
        else {
            for (int i = 0; i < 2; i++) {
                uint64_t n = g_pfProgN[i].load(), us = g_pfProgUs[i].load(), big = g_pfProgBig[i].load();
                r += Fmt("  · %s: %llu번, 한 번 평균 %.2fms, 10ms 넘긴 번 %llu (%.0f%%)\r\n    한 프레임 동안 날짜 기계에 쓴 시간: %s\r\n", kPfPhaseName[i], (unsigned long long)n,
                         n ? us / 1000.0 / n : 0.0, (unsigned long long)big, n ? 100.0 * big / n : 0.0, PfHistStr(g_pfProgFrame[i]).c_str());
            }
            r += Fmt("  · 가장 오래 걸린 한 번 %.1fms\r\n", g_pfProgMaxUs.load() / 1000.0);
        }
        r += "\r\n[그래픽카드 — 리플렉스 보고 (64프레임 평균, 32프레임마다)]\r\n";
        for (int i = 0; i < 3; i++) {
            const PfGpuAcc &a = ga[i];
            if (!a.n) { r += Fmt("  · %s: 보고 없음\r\n", kPfPhaseName[i]); continue; }
            double gap = g_pfGapN[i] ? g_pfGapSum[i] / g_pfGapN[i] : 0;
            r += Fmt("  · %s: 그래픽카드가 일한 시간 %.2fms / 진짜 프레임 간격 %.2fms → 일한 비율 %.0f%%, 게임 흉내(계산) %.2fms, 넘긴 뒤 그래픽카드 기다림 %.2fms, PC 지연 %.1fms (%d번)\r\n",
                     kPfPhaseName[i], a.gpu / a.n, gap, gap > 0 ? 100.0 * (a.gpu / a.n) / gap : 0.0, a.sim / a.n, a.queue / a.n, a.pc / a.n, a.n);
        }
        r += "\r\n[만들기 — 그리기 줄이 직접 막은 시간 (셰이더·그림·버퍼·고쳐 쓰기)]\r\n";
        static const char *sn[SA_N] = {"셰이더", "그림", "버퍼", "입력 배치", "고쳐 쓰기", "Map", "다른 스레드에서 만든 것"};
        r += Fmt("  · %llu프레임:", (unsigned long long)sa.frames);
        for (int k = 0; k < SA_N; k++) r += Fmt(" %s %llu번 %.0fms%s", sn[k], (unsigned long long)sa.n[k], sa.ms[k], k + 1 < SA_N ? "," : "");
        r += Fmt(", 올린 그림 %.0fMB\r\n", sa.texMB);
        r += Fmt("  · 끊긴 프레임(50ms 넘음) %llu장 중 셰이더 만든 장 %llu (%.0fms), 그림 만든 장 %llu (%.0fms), 뭐든 만든 장 %llu (%.0fms)\r\n", (unsigned long long)sa.hitch,
                 (unsigned long long)sa.hitchSh, sa.hitchShMs, (unsigned long long)sa.hitchTex, sa.hitchTexMs, (unsigned long long)sa.hitchAny, sa.hitchAnyMs);
    }
    r += "\r\n[게임 계산 줄 — 한 바퀴 함수]\r\n  한 바퀴 시간: " + PfHistStr(g_pfLoopDur) + "\r\n  한 바퀴 간격: " + PfHistStr(g_pfLoopGap) + "\r\n";
    r += "\r\n[번갈아 4가지별 — 느린 프레임은 어디 탓인가 (R40, 날짜 진행 중)]\r\n";
    for (int a = 0; a < 4; a++) {
        if (!g_pfLoopDurAB[a].n) continue;
        uint64_t sl = g_pfSlowAB[a][0] + g_pfSlowAB[a][1];
        r += Fmt("  · %s\r\n    계산 줄 한 바퀴: %s\r\n    진짜 넘기기 안 평균 %.2fms · 우리 일 %.2fms (%llu장) · 25ms 넘은 간격 %llu개 중 계산 줄이 길었던 것 %llu · 그리기·그래픽카드 쪽 %llu\r\n",
                 kPfAbName[a], PfHistStr(g_pfLoopDurAB[a]).c_str(), g_pfPresNAB[a] ? g_pfPresInAB[a] / 1000.0 / g_pfPresNAB[a] : 0.0,
                 g_pfPresNAB[a] ? g_pfOurAB[a] / 1000.0 / g_pfPresNAB[a] : 0.0, (unsigned long long)g_pfPresNAB[a], (unsigned long long)sl,
                 (unsigned long long)g_pfSlowAB[a][0], (unsigned long long)g_pfSlowAB[a][1]);
    }
    {
        AcquireSRWLockShared(&g_pfWorstLock);
        std::vector<PfWorst> w(g_pfWorstLoop, g_pfWorstLoop + 12);
        ReleaseSRWLockShared(&g_pfWorstLock);
        std::sort(w.begin(), w.end(), [](const PfWorst &a, const PfWorst &b) { return a.ms > b.ms; });
        for (auto &x : w) if (x.ms > 0) r += Fmt("  · 멈칫 %.0fms (%.0f초) %s\r\n", x.ms, x.at, x.what);
    }
    r += "\r\n[그리기 줄 — 넘기기]\r\n  넘기기 간격: " + PfHistStr(g_pfPresGap) + "\r\n";
    if (g_pfDrawFrames)
        r += Fmt("  프레임마다 그리기 호출 평균 %.0f번 (가장 많음 %llu), 인스턴스 %.0f, 계산(Dispatch) %.1f, 명령 목록 실행 %.1f, Map %.0f번, CPU→그래픽카드 버퍼 %.2fMB (가장 많음 %.2fMB) — 즉시 문맥 기준\r\n",
                 (double)g_pfDrawSum / g_pfDrawFrames, (unsigned long long)g_pfDrawMax, (double)g_pfInstSum / g_pfDrawFrames, (double)g_pfDispSum / g_pfDrawFrames,
                 (double)g_pfCmdSum / g_pfDrawFrames, (double)g_pfMapSum / g_pfDrawFrames, (double)g_pfMapBytesSum / g_pfDrawFrames / 1048576.0, g_pfMapBytesMax / 1048576.0);
    // 스레드
    r += "\r\n[스레드별 CPU 사용 (측정 시작부터, 한 코어 = 100%)]\r\n";
    {
        std::vector<int> idx;
        for (int i = 0; i < g_pfThrN; i++) idx.push_back(i);
        auto used = [](const PfThr &t) { return t.cpuLast > t.cpu0 ? t.cpuLast - t.cpu0 : 0; };
        std::sort(idx.begin(), idx.end(), [&](int a, int b) { return used(g_pfThr[a]) > used(g_pfThr[b]); });
        int shown = 0;
        for (int i : idx) {
            const PfThr &t = g_pfThr[i];
            double pct = sec > 0 ? used(t) / 1e7 / sec * 100.0 : 0;
            if (pct < 0.5 || shown >= 24) continue;
            shown++;
            const char *lab = t.tid == g_pfLogicTid.load() ? "게임 계산 줄" : t.tid == g_pfRenderTid.load() ? "그리기 줄" : t.ours ? "우리 모드" : "";
            r += Fmt("  · %5.1f%%  스레드 %lu %s 시작 %s%s\r\n", pct, t.tid, lab, ModOf((void *)t.start).c_str(), t.alive ? "" : " (끝남)");
        }
    }
    // 모듈
    static const char *cn[PF_K] = {"게임 계산 줄", "그리기 줄", "다른 스레드", "멈칫(계산 줄 한 바퀴 40ms 넘은 동안, R14부터 모든 스레드)", "순 첫날·순 처리 동안(계산 줄 + 다른 스레드)",
                                   "멈칫 동안 계산 줄만 (R17)", "멈칫 동안 그리기 줄만 (R17)", "멈칫 동안 다른 스레드만 — 게임 작업 스레드가 하던 일 (R17)"};
    r += "\r\n[어느 모듈에서 시간을 썼나 — 표본 비율]\r\n";
    for (int c = 0; c < PF_K; c++) {
        if (!g_pfSamp[c]) continue;
        std::vector<std::pair<uint32_t, int>> v;
        for (int i = 0; i < g_pfModN; i++) if (g_pfMods[i].cnt[c]) v.push_back({g_pfMods[i].cnt[c], i});
        std::sort(v.begin(), v.end(), [](auto &a, auto &b) { return a.first > b.first; });
        r += Fmt("  %s (표본 %llu):", cn[c], (unsigned long long)g_pfSamp[c]);
        for (size_t k = 0; k < v.size() && k < 8; k++) r += Fmt(" %s %.1f%%", g_pfMods[v[k].second].name, 100.0 * v[k].first / g_pfSamp[c]);
        r += "\r\n";
    }
    // 함수 (실행 파일) — 함수 시작으로 묶음
    struct F { uint32_t fn; uint64_t self[PF_K], incl[PF_K]; };
    std::vector<F> fs;
    {
        std::vector<std::pair<uint32_t, uint32_t>> map;   // 키 → 함수 시작
        map.reserve(g_pfTabUsed);
        for (uint32_t i = 0; i < kPfTab; i++) {
            const PfEnt &e = g_pfTab[i];
            if (!e.key) continue;
            DWORD64 ib = 0;
            PRUNTIME_FUNCTION rf = RtlLookupFunctionEntry(g_exeBase + e.key, &ib, nullptr);
            uint32_t fn = rf && ib == g_exeBase ? rf->BeginAddress : e.key;
            map.push_back({fn, i});
        }
        std::sort(map.begin(), map.end());
        for (size_t i = 0; i < map.size();) {
            F f = {}; f.fn = map[i].first;
            size_t j = i;
            // 자기(self): 실행 위치가 이 함수 안. 포함(incl): 이 함수 안 돌아갈 자리들의 합 (재귀 함수만 조금 많게 셈 → 표본 수로 자름)
            for (; j < map.size() && map[j].first == f.fn; j++) {
                const PfEnt &e = g_pfTab[map[j].second];
                for (int c = 0; c < PF_K; c++) { f.self[c] += e.self[c]; f.incl[c] += e.incl[c]; }
            }
            for (int c = 0; c < PF_K; c++) f.incl[c] = std::min<uint64_t>(f.incl[c], g_pfSamp[c]);
            fs.push_back(f);
            i = j;
        }
    }
    for (int c = 0; c < PF_K; c++) {
        if (!g_pfSamp[c]) continue;
        std::vector<const F *> v;
        for (auto &f : fs) if (f.self[c] || f.incl[c]) v.push_back(&f);
        std::sort(v.begin(), v.end(), [c](const F *a, const F *b) { return a->self[c] > b->self[c]; });
        r += Fmt("\r\n[%s — 실행 파일 함수, 자기 시간 순 (실행 파일 안 표본 %llu / 전체 %llu)]\r\n", cn[c], (unsigned long long)g_pfSampExe[c], (unsigned long long)g_pfSamp[c]);
        for (size_t k = 0; k < v.size() && k < 30; k++)
            r += Fmt("  · FUN_%09llX  자기 %5.2f%%  포함 %5.2f%%\r\n", (unsigned long long)(0x140000000ull + v[k]->fn), 100.0 * v[k]->self[c] / g_pfSamp[c], 100.0 * v[k]->incl[c] / g_pfSamp[c]);
        std::sort(v.begin(), v.end(), [c](const F *a, const F *b) { return a->incl[c] > b->incl[c]; });
        r += Fmt("  [%s — 포함 시간 순 (이 함수와 그 안에서 부른 것까지)]\r\n", cn[c]);
        for (size_t k = 0; k < v.size() && k < 30; k++)
            r += Fmt("  · FUN_%09llX  포함 %5.2f%%  자기 %5.2f%%\r\n", (unsigned long long)(0x140000000ull + v[k]->fn), 100.0 * v[k]->incl[c] / g_pfSamp[c], 100.0 * v[k]->self[c] / g_pfSamp[c]);
    }
    if (g_pfTabFull) r += Fmt("\r\n(표가 가득 차서 버린 표본 %u)\r\n", g_pfTabFull);
    return r;
}
static SRWLOCK g_pfRepLock = SRWLOCK_INIT;
static void PfWriteReport(const char *why) {
    AcquireSRWLockExclusive(&g_pfRepLock);
    std::string r = PfReport(why);
    WriteStr(L"성능측정.txt", r);
    ReleaseSRWLockExclusive(&g_pfRepLock);
}

// ---- S14-R14: 메모리 1분마다 (작업 집합·커밋 — 오래 돌릴 때 늘어나는지, 부대 수와 같이)
static void PfMemPoint() {   // 표본 스레드
    PROCESS_MEMORY_COUNTERS_EX pm = {};
    pm.cb = sizeof(pm);
    if (!GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS *)&pm, sizeof(pm))) return;
    PfMemPt m = {(float)(TicksMs(Qpc() - g_pfStartQpc) / 1000.0), (float)(pm.WorkingSetSize / 1048576.0), (float)(pm.PrivateUsage / 1048576.0),
                 g_pfArmies.load(), g_pfDaysRun.load(), g_pfAB.load(), -1, -1};
    if (g_L.adp) {   // R16: 그래픽카드 메모리(이 프로세스 전체 — 게임 DX11 + 우리 DX12) — 늘어나는 게 그래픽 자원인지 가림
        IDXGIAdapter3 *a3 = nullptr;
        if (SUCCEEDED(g_L.adp->QueryInterface(__uuidof(IDXGIAdapter3), (void **)&a3)) && a3) {
            DXGI_QUERY_VIDEO_MEMORY_INFO vi = {};
            if (SUCCEEDED(a3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &vi))) m.vLocMB = (float)(vi.CurrentUsage / 1048576.0);
            if (SUCCEEDED(a3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &vi))) m.vSysMB = (float)(vi.CurrentUsage / 1048576.0);
            a3->Release();
        }
    }
    AcquireSRWLockExclusive(&g_pfPresLock);
    if (g_pfMem.size() < 2000) g_pfMem.push_back(m);
    ReleaseSRWLockExclusive(&g_pfPresLock);
}
// ---- 표본 스레드 (2ms마다 계산 줄·그리기 줄, 4ms마다 CPU 많이 쓰는 다른 스레드 4개)
static DWORD WINAPI PfSampler(void *) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    HANDLE tmr = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /*HIGH_RESOLUTION*/, TIMER_ALL_ACCESS);
    if (!tmr) tmr = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);
    PfModsRefresh();
    PfThreadsRefresh();
    PfMemPoint();
    int64_t lastRefresh = Qpc(), lastReport = Qpc();
    uint64_t tick = 0;
    int others[4] = {-1, -1, -1, -1};
    LOG("14단계 측정 시작 (표본 2ms, 다른 스레드 4ms)");
    for (;;) {
        if (tmr) { LARGE_INTEGER due; due.QuadPart = -20000; SetWaitableTimerEx(tmr, &due, 0, nullptr, nullptr, nullptr, 0); WaitForSingleObject(tmr, 50); }
        else Sleep(2);
        tick++;
        int64_t now = Qpc();
        if (TicksMs(now - lastRefresh) > 500) {
            lastRefresh = now;
            PfThreadsRefresh();
            PfModsRefresh();
            // 다른 스레드 4개: 지난 0.5초 CPU 많이 쓴 순 (계산 줄·그리기 줄·우리 스레드 빼고)
            uint32_t lt = g_pfLogicTid.load(), pt = g_pfRenderTid.load();
            for (int k = 0; k < 4; k++) others[k] = -1;
            for (int i = 0; i < g_pfThrN; i++) {
                const PfThr &t = g_pfThr[i];
                if (!t.alive || t.ours || t.tid == lt || t.tid == pt || t.cpuDelta < 50000 /*5ms*/) continue;
                for (int k = 0; k < 4; k++) {
                    if (others[k] < 0 || g_pfThr[others[k]].cpuDelta < t.cpuDelta) {
                        for (int m = 3; m > k; m--) others[m] = others[m - 1];
                        others[k] = i;
                        break;
                    }
                }
            }
        }
        uint32_t lt = g_pfLogicTid.load(), pt = g_pfRenderTid.load();
        int64_t lt0 = g_pfLoopT0.load();
        bool hitch = lt0 && TicksMs(now - lt0) > 40;
        bool d1 = g_pfPhaseNow.load(std::memory_order_relaxed) == 1;
        for (int i = 0; i < g_pfThrN; i++) {
            PfThr &t = g_pfThr[i];
            if (!t.alive || t.ours) continue;
            if (t.tid == lt) PfSampleOne(t.h, PF_LOGIC, hitch, d1, t.tid);
            else if (t.tid == pt) PfSampleOne(t.h, PF_RENDER, hitch, false, t.tid);   // R14: 멈칫 표본은 모든 스레드 (모드별 비용표 — 멈칫 동안)
        }
        uint32_t ft = ((!kPfLight || kPfFocSteps) && g_pfFocId[1].load() >= 0) ? g_pfFocTid[1].load() : 0;   // R18: 무거운 순 단계를 하는 작업 스레드 (R33: 가볍게여도)
        if (ft && g_pfFocId[1].load() == FOC_DAY) { int64_t e0 = g_pfDayEnter.load(std::memory_order_relaxed); if (!e0 || TicksMs(now - e0) < 30.0) ft = 0; }   // R35: 날짜 기계는 30ms 넘은 한 번만 따로 표본
        bool ftDone = false;
        if (tick % 2 == 0)
            for (int k = 0; k < 4; k++) if (others[k] >= 0 && g_pfThr[others[k]].alive) { PfSampleOne(g_pfThr[others[k]].h, PF_OTHER, hitch, d1, g_pfThr[others[k]].tid); if (g_pfThr[others[k]].tid == ft) ftDone = true; }
        if (ft && !ftDone && ft != lt && ft != pt)
            for (int i = 0; i < g_pfThrN; i++) if (g_pfThr[i].tid == ft && g_pfThr[i].alive && !g_pfThr[i].ours) { PfSampleOne(g_pfThr[i].h, PF_OTHER, hitch, d1, ft); break; }
        uint32_t fs = ft;   // R33: 순 단계를 하는 스레드 (작업 스레드 칸, 없으면 계산 줄 칸이 순 단계일 때)
        if (!fs) { int f0 = g_pfFocId[0].load(); if (f0 == FOC_S48 || f0 == FOC_S78 || f0 == FOC_S36 || f0 == FOC_S39 || f0 == FOC_SLOW) fs = g_pfFocTid[0].load(); }
        if (fs && g_exeOk) {   // R33: 순 단계가 도는 동안 게임 공용 목록 잠금(exe+0x27D4108)을 누가 쥐었나 — 다른 스레드면 그 스레드도 한 장
            const uint32_t ft = fs;
            const CRITICAL_SECTION *cs = (const CRITICAL_SECTION *)(g_exeBase + 0x27D4108);
            uint32_t own = (uint32_t)(uintptr_t)cs->OwningThread;
            g_pfHoldSeen++;
            if (!own) g_pfHoldFree++;
            else if (own == ft) g_pfHoldSelf++;
            else {
                g_pfHoldOther++;
                for (int i = 0; i < g_pfThrN; i++) if (g_pfThr[i].tid == own && g_pfThr[i].alive && !g_pfThr[i].ours) { PfSampleOne(g_pfThr[i].h, PF_OTHER, hitch, d1, own, FOC_HOLD); break; }
            }
        }
        if (TicksMs(now - lastReport) > 60000) { lastReport = now; PfMemPoint(); PfWriteReport("중간 보고"); }
    }
    return 0;
}
static void PfFinish(const std::string &why) {
    if (g_pfFinishing.exchange(true)) return;
    g_pfPhase = 4;
    if (g_pfEndWhy.empty()) g_pfEndWhy = why;
    PfAutosaveRestore();
    PfUnhookProg();
    DeleteFileW((g_gameDir + L"SAN14_DLSS\\성능시험.txt").c_str());
    PfLogBench("끝 — " + g_pfEndWhy);
    PfWriteReport("자동 시험 끝");
    LOG("14단계: 보고서 → 성능측정.txt, 게임을 끔");
    bool full = g_pfEndWhy.rfind("정한 시간", 0) == 0 || g_pfEndWhy.rfind("일찍 끝냄", 0) == 0;   // R39: 일찍 끝내도 보고서는 비교시험 폴더로
    if (g_pfResult.empty()) g_pfResult = full ? "ok" : (g_pfRunQpc ? "fail-stopped" : "fail-start");
    if (g_pfPair && full) {   // R23: 비교 시험 보고서를 따로 보관 (평소_최근 은 다음 실행 때 덮임)
        std::wstring dir = g_gameDir + L"SAN14_기록\\DLSS_기록\\비교시험\\";
        CreateDirectoryW(dir.c_str(), nullptr);
        const wchar_t *pre = g_pfPair == 1 ? L"1_원작_" : g_pfPair == 3 ? L"번갈아_" : L"2_개선_";
        if (g_pfPair == 3) for (const wchar_t *old : {L"1_원작_성능측정.txt", L"1_원작_기록.log", L"2_개선_성능측정.txt", L"2_개선_기록.log"}) DeleteFileW((dir + old).c_str());   // R31: 예전 두 번 시험 파일이 섞이지 않게
        LOG("14단계 비교 시험: 보고서를 비교시험 폴더에 %s… 로 복사", W2U(pre).c_str());
        if (g_logFile != INVALID_HANDLE_VALUE) FlushFileBuffers(g_logFile);
        PfCopyShared(g_runDir + L"성능측정.txt", dir + pre + L"성능측정.txt");
        PfCopyShared(g_runDir + L"기록.log", dir + pre + L"기록.log");
        if (g_pfPair == 1) DeleteFileW((dir + L"2_개선_성능측정.txt").c_str()), DeleteFileW((dir + L"2_개선_기록.log").c_str());   // 이전 비교 시험 2번째가 섞이지 않게
    }
    PfWriteSmall(PfMine(L"성능시험_결과.txt"), g_pfResult + "\r\n");
    if (g_logFile != INVALID_HANDLE_VALUE) FlushFileBuffers(g_logFile);
    TerminateProcess(GetCurrentProcess(), 0);
}
static DWORD WINAPI PfBench(void *) {
    // R18: 10분 (YOO: 20분은 너무 김 — 순 약 85번, 조건마다 약 20번), 날수 제한 없음
    // R34: 번갈아 한 번(alt)만 20분 — 메모리가 어디서 멈추는지 보려고 (YOO 2026-12-04 계획 승인). 비교 시험(pair)은 그대로 10분
    // R36: 다시 10분 (메모리 주인은 R34·R35 로 찾음 — YOO: 20분은 김)
    const double kRunSec = 1200, kStallSec = 90, kStartSec = 900;   // R41: 마지막 확인은 20분 (계획서 "모든 개선 20분 시험")
    g_pfRunLen = kRunSec;
    const int kRunDays = 1000000;
    for (;;) {
        Sleep(200);
        double since = TicksMs(Qpc() - g_pfStartQpc) / 1000.0;
        int ph = g_pfPhase.load();
        if (ph == 4) { PfFinish(g_pfEndWhy.empty() ? "끝" : g_pfEndWhy); continue; }
        if (ph < 3 && since > kStartSec) { PfFinish(Fmt("자동 진행을 %.0f초 안에 시작하지 못함 (단계 %d, 상태 %s)", kStartSec, ph, PfStates().c_str())); continue; }
        if (ph == 3) {
            double run = TicksMs(Qpc() - g_pfRunQpc) / 1000.0;
            double still = TicksMs(Qpc() - g_pfLastDayQpc.load()) / 1000.0;
            // R39: 새 기능이 실제로 안 걸리면 10분을 다 채우지 않고 일찍 끝냄 (YOO 2026-12-05 — 헛시험으로 시간 버리지 않게).
            //  E11 이 켜지는 순(기존 + E11 · 모두 켬)을 4번 지났는데 그림자로 한 번도 못 잠갔으면, 남은 시간은 R38 과 같은 결과라 의미 없음.
            // R42: 지도 겹침 잠그기가 실제로 왔는데(E11 켠 순에 300번 넘게) E11 이 한 번도 못 돈 경우만. R41 은 그 잠그기 자체가 안 와서(할 일 없음)
            //  31초 만에 잘못 끝냄 → 할 일이 없는 것과 실패를 가름.
            if (g_pfAltOnOff && g_engOvOk.load() == 1 && g_engOvSeenOn.load() >= 300 && g_engOvFast.load() + g_engOvInit.load() == 0)
                PfFinish(Fmt("일찍 끝냄 — 지도 겹침 잠그기가 E11 켠 순에 %llu번 왔는데 E11 이 한 번도 작동하지 않음 (%.0f초 진행)", (unsigned long long)g_engOvSeenOn.load(), run));
            else if (run >= kRunSec) PfFinish(Fmt("정한 시간 %.0f초를 채움", kRunSec));
            else if (g_pfDaysRun.load() >= kRunDays) PfFinish(Fmt("정한 날수 %d일을 채움", kRunDays));
            else if (still > kStallSec) PfFinish(Fmt("날짜가 %.0f초 동안 안 넘어감 — 멈춘 곳: %s (%s)", kStallSec, PfStates().c_str(), PfDateStr().c_str()));
        }
    }
    return 0;
}
// 실행 파일 코드는 처음엔 암호화돼 있고(스팀 DRM), 게임이 시작하면서 풀림. 우리 DLL 은 그 전에 올라오므로
// 실행 파일 코드에 거는 일(날짜 넘기기)과 자동 시험 준비는 풀린 걸 확인한 뒤에 함 (v S14-R2)
static const uint8_t kPfDatePro[7] = {0x48, 0x8B, 0x05, 0x39, 0x24, 0x44, 0x02};   // FUN_14033eb20 첫 명령 (풀린 뒤)
static const uint8_t kPfDateCall[5] = {0xE8, 0x4B, 0x03, 0xEF, 0xFF};               // 0x14044E7D0: 날짜 상태기계 안 call FUN_14033eb20 (다른 모드가 걸 일 없는 자리)
static DWORD WINAPI PfCtl(void *) {
    bool open = false;
    int64_t t0 = Qpc();
    if (g_exeOk) {
        while (TicksMs(Qpc() - t0) < 120000) {
            const uint8_t *p = (const uint8_t *)(g_exeBase + kPfDateAdv), *c = (const uint8_t *)(g_exeBase + 0x44E7D0);
            if (PfReadable(p, 8) && PfReadable(c, 8) && (!memcmp(p, kPfDatePro, 7) || !memcmp(c, kPfDateCall, 5))) { open = true; break; }
            Sleep(50);
        }
        LOG("14단계: 실행 파일 코드 %s (%.1f초)", open ? "풀림 확인" : "2분 안에 안 풀림", TicksMs(Qpc() - t0) / 1000.0);
    } else {
        Sleep(10000);
    }
    if (g_pfMode.load() == 2) {
        // 게임 코드·가상표는 하나도 안 고침 (다른 모드와 자리 다툼 없음). 진행 누르기·날짜 보기는 우리 한 바퀴 감싸기(이미 쓰던 자리)에서.
        if (!open) {
            PfLogBench("준비 실패 (실행 파일 코드가 안 풀림) — 자동 진행은 안 함, 측정만");
            g_pfMode = 1;
        } else {
            g_pfPhase = 1;
            PfLogBench("준비됨 — 타이틀 메뉴를 기다림 (게임 코드·가상표는 안 고침, 세이브 막기는 이어하기 바로 전에 걺)");
            HANDLE th = CreateThread(nullptr, 0, PfBench, nullptr, 0, nullptr); if (th) CloseHandle(th);
        }
    }
    HANDLE th = CreateThread(nullptr, 0, PfSampler, nullptr, 0, nullptr); if (th) CloseHandle(th);
    if (open) HcStart();   // R32: 오래 돌릴 때 위험 점검 (자동 시험일 때만)
    return 0;
}
static void PfInit() {   // DllMain 에서 (로그 열린 뒤) — 여기선 표시 읽기·메모리 준비·스레드 하나만
    bool bench = GetFileAttributesW((g_gameDir + L"SAN14_DLSS\\성능시험.txt").c_str()) != INVALID_FILE_ATTRIBUTES;
    bool meas = GetFileAttributesW((g_gameDir + L"SAN14_DLSS\\성능측정.txt").c_str()) != INVALID_FILE_ATTRIBUTES;
    if (!bench && !meas) return;
    // 자동 시험 표시는 한 번 쓰면 지움 — 시험 도구가 중간에 끊겨도 다음 실행은 평소대로
    // S14-R13b: 읽자마자 지우지 않음 — 스팀이 게임을 한 번 껐다 다시 켜면 첫 실행이 표시를 써 버려 시험이 안 켜졌음(2026-12-02).
    //  대신 15분 넘게 묵은 표시는 시험 도구가 끊긴 흔적으로 보고 지우고 평소대로. 실제로 시작하면(진행 시작)·끝나면 지움.
    if (bench) {
        WIN32_FILE_ATTRIBUTE_DATA fa = {};
        std::wstring fp = g_gameDir + L"SAN14_DLSS\\성능시험.txt";
        if (GetFileAttributesExW(fp.c_str(), GetFileExInfoStandard, &fa)) {
            FILETIME nowFt; GetSystemTimeAsFileTime(&nowFt);
            ULARGE_INTEGER a, b; a.LowPart = fa.ftLastWriteTime.dwLowDateTime; a.HighPart = fa.ftLastWriteTime.dwHighDateTime;
            b.LowPart = nowFt.dwLowDateTime; b.HighPart = nowFt.dwHighDateTime;
            if (b.QuadPart > a.QuadPart && (b.QuadPart - a.QuadPart) / 10000000ull > 900) { DeleteFileW(fp.c_str()); bench = false; }
        }
        if (!bench && !meas) return;
        if (bench) {   // R22: 내용에 orig 가 있으면 원작 기준 시험
            HANDLE h = CreateFileW(fp.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
            if (h != INVALID_HANDLE_VALUE) {
                char buf[64] = {}; DWORD rd = 0;
                if (ReadFile(h, buf, sizeof(buf) - 1, &rd, nullptr)) {
                    if (strstr(buf, "orig")) g_pfBenchOrig = true;
                    if (strstr(buf, "pair1")) g_pfPair = 1;   // R23 비교 시험
                    else if (strstr(buf, "pair2")) g_pfPair = 2;
                    else if (strstr(buf, " alt")) g_pfPair = 3;   // R31: 같은 판 번갈아 한 번 (10분)
                    if (strstr(buf, "manual")) g_pfPairManual = true;
                }
                CloseHandle(h);
            }
        }
    }
    g_pfTab = (PfEnt *)VirtualAlloc(nullptr, sizeof(PfEnt) * kPfTab, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    g_pfFoc = (PfFocEnt(*)[kPfFocTab])VirtualAlloc(nullptr, sizeof(PfFocEnt) * kPfFocTab * FOC_N, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);   // R18
    if (!g_pfTab) { LOG("14단계 측정: 표 메모리 없음 → 안 함"); return; }
    MODULEINFO mi = {};
    GetModuleInformation(GetCurrentProcess(), g_self, &mi, sizeof(mi));
    g_pfSelfLo = (uintptr_t)mi.lpBaseOfDll; g_pfSelfHi = g_pfSelfLo + mi.SizeOfImage;
    auto nt = (IMAGE_NT_HEADERS64 *)(g_exeBase + ((IMAGE_DOS_HEADER *)g_exe)->e_lfanew);
    auto sec = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++)
        if (!memcmp(sec[i].Name, ".text", 5)) { g_pfTextLo = g_exeBase + sec[i].VirtualAddress; g_pfTextHi = g_pfTextLo + sec[i].Misc.VirtualSize; }
    if (!g_pfTextLo) { g_pfTextLo = g_exeBase + 0x1000; g_pfTextHi = g_exeBase + g_exeSize; }
    {   // S14-R14: '메모리 확인' 자리 · 시스템 모듈 범위 (호출자 되감기에서 건너뜀)
        HMODULE nt = GetModuleHandleW(L"ntdll.dll");
        if (void *q = nt ? (void *)GetProcAddress(nt, "NtQueryVirtualMemory") : nullptr) { g_pfQvmLo = (uintptr_t)q; g_pfQvmHi = g_pfQvmLo + 0x20; }
        const wchar_t *sys[3] = {L"ntdll.dll", L"kernelbase.dll", L"kernel32.dll"};
        for (int i = 0; i < 3; i++) {
            MODULEINFO m2 = {};
            HMODULE h = GetModuleHandleW(sys[i]);
            if (h && GetModuleInformation(GetCurrentProcess(), h, &m2, sizeof(m2))) { g_pfSysLo[i] = (uintptr_t)m2.lpBaseOfDll; g_pfSysHi[i] = g_pfSysLo[i] + m2.SizeOfImage; }
        }
        PfNtInit();
    }
    g_pfStartQpc = Qpc();
    g_pfMode = bench && g_exeOk ? 2 : 1;
    if (g_pfMode.load() == 2) g_engStepRecFn = PfStepRec;   // R32: 순 단계 몸통 CPU
    if (g_pfMode.load() == 2) { int ab = (kPfAllOn && !g_pfBenchOrig) ? 3 : 0; g_engAB = kPfArmAB[ab]; g_pfAB = ab; g_pfAltOnOff = g_pfPair == 2 || g_pfPair == 3; g_engSliceBench = 3; g_engAsyncBench = 1; }   // R18: 2×2 — E2 강하게(5ms), E3 켬   // 자동 시험은 A(원작)부터 — 순마다 번갈아. R17: B 순에 '순 처리 부드럽게' 강하게(5ms)
    LOG("14단계: %s — 실행 파일 코드가 풀리길 기다렸다가 준비", bench ? (g_exeOk ? "자동 시험" : "자동 시험은 11월 5일판에서만 → 측정만") : "측정만");
    if (g_pfMode.load() == 2) LOG("14단계 자동 시험 구성: %s%s", g_pfBenchOrig ? "원작 기준 (개선 모두 끔)" : (g_pfAltOnOff ? "개선 — 순마다 E10 끔 ↔ 켬 번갈아 (나머지 모두 켬)" : "개선 모두 켬"),
                                  g_pfPair == 1 ? " · 비교 시험 1번째" : g_pfPair == 2 ? (g_pfPairManual ? " · 비교 시험 2번째 (세이브는 사용자가 직접 엶)" : " · 비교 시험 2번째 (이어하기 저절로)") : g_pfPair == 3 ? " · 같은 판 번갈아 한 번 (세이브는 사용자가 직접 엶)" : "");
    HANDLE th = CreateThread(nullptr, 0, PfCtl, nullptr, 0, nullptr); if (th) CloseHandle(th);
}
