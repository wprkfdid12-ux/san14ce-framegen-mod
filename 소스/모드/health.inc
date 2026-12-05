// ---------------------------------------------------------------- S14-R32: 오래 돌릴 때 위험 점검 (성능 시험에서만 켬 — 평소엔 아무것도 안 함)
// YOO(2026-12-04): 위험이란 "오래 돌리면 튕긴다던지, CPU·그래픽카드에 과부하를 엄청 준다던지" — 일감 주는 건 좋지만 과부하는 안 됨
//  ① 1초마다 CPU(컴퓨터 전체·이 게임)·그래픽카드(엔진별 사용률 — 컴퓨터 전체·이 게임) — 켬 순·끔 순, 하는 일별로 따로
//  ② 1분마다 커밋·핸들·스레드·GDI·USER 개수 — 계속 늘면 오래 돌릴 때 튕길 위험
//  ③ 커밋(메모리)을 누가 늘리나 — ntdll 메모리 잡기(NtAllocateVirtualMemory)·풀기(NtFreeVirtualMemory)를 걸어 부른 쪽 모듈별로 셈.
//     부른 쪽은 우리 스택을 위로 훑어 '모듈 코드 범위 안 값'으로 정함 (대략값 — 걸린 함수 안에서는 할당·잠금·기록을 하지 않음)
//     A = 메모리 함수 층(ntdll·kernelbase·kernel32·ucrtbase·msvcrt·vcruntime·msvcp) 밖 첫 모듈, B = 윈도우 폴더 밖 첫 모듈(게임·모드)
//     거는 순간엔 다른 스레드를 모두 잠깐 세우고, 고칠 첫머리 8바이트를 지나는 중인 스레드가 없을 때만 고침 (아니면 잠깐 뒤 다시)
//  ④ 순 단계 몸통의 CPU 시간 — 벽시계와 견줘 '계산'인지 '기다림'(알림 창·따로 하기 넘겨받기)인지 가름 (engine.inc EngStepRun → PfStepRec)
#include <map>
#include <unordered_map>
#include <new>
#include <pdh.h>
#include <pdhmsg.h>   // 형만 씀 — 함수는 pdh.dll 을 시험 때만 불러서 씀

static std::atomic<double> g_hcTscPerMs{0.0};   // QueryThreadCycleTime 값 → ms (시험 시작 때 한 번 잼)
static SRWLOCK g_hcLock = SRWLOCK_INIT;

// ---- ③ 메모리 잡기·풀기 (R32) + R33: Ex 잡기·공유 메모리 매핑·그래픽 자원(그림·버퍼) 누가 만들고 안 지우나·메모리 지도 비교
typedef LONG(NTAPI *PFN_HmAvm)(HANDLE, PVOID *, ULONG_PTR, PSIZE_T, ULONG, ULONG);
typedef LONG(NTAPI *PFN_HmFvm)(HANDLE, PVOID *, PSIZE_T, ULONG);
typedef LONG(NTAPI *PFN_HmAvmEx)(HANDLE, PVOID *, PSIZE_T, ULONG, ULONG, PVOID, ULONG);
typedef LONG(NTAPI *PFN_HmMap)(HANDLE, HANDLE, PVOID *, ULONG_PTR, SIZE_T, PLARGE_INTEGER, PSIZE_T, DWORD, ULONG, ULONG);
typedef LONG(NTAPI *PFN_HmMapEx)(HANDLE, HANDLE, PVOID *, PLARGE_INTEGER, PSIZE_T, ULONG, ULONG, PVOID, ULONG);
typedef LONG(NTAPI *PFN_HmUnmap)(HANDLE, PVOID);
typedef LONG(NTAPI *PFN_HmUnmapEx)(HANDLE, PVOID, ULONG);
static PFN_HmAvm o_hmAvm = nullptr;
static PFN_HmFvm o_hmFvm = nullptr;
static PFN_HmAvmEx o_hmAvmEx = nullptr;
static PFN_HmMap o_hmMap = nullptr;
static PFN_HmMapEx o_hmMapEx = nullptr;
static PFN_HmUnmap o_hmUnmap = nullptr;
static PFN_HmUnmapEx o_hmUnmapEx = nullptr;
static IHook g_hmHk[7];
static const int kHmN = kPfModMax + 1;   // 0..255 = g_pfMods 칸, 256 = 못 찾음(모듈 밖·스택 끝) — R34: 129 → 257
static const int kHmNF = kHmN - 1;
enum { HK_PRIV = 0, HK_MAP, HK_TEX, HK_BUF, HK_N };   // 개인 메모리(커밋) · 공유 메모리 매핑 · 그래픽 그림 · 그래픽 버퍼
struct HmCell { int64_t cb, db; uint32_t cn, dn; };   // 잡은(만든) 바이트·푼(지운) 바이트·횟수
typedef HmCell HmTab[kHmN][kHmN];
static HmTab *g_hmCell = nullptr;    // [HK_N] — [A][B]
static HmTab *g_hmBase = nullptr;    // 진행 시작 때 찍어 둔 값
static volatile LONG64 g_hmTot[HK_N][2], g_hmBaseTot[HK_N][2];   // [종류][0 잡음 1 풀어 줌]
static volatile LONG64 g_hmExBytes = 0, g_hmBaseExBytes = 0;     // 그중 NtAllocateVirtualMemoryEx 로 잡은 것
static volatile LONG g_hmScanMiss = 0, g_hmFreeWalkCut = 0, g_hrNoTrack = 0;
static std::atomic<int> g_hmState{0};   // 0 아직, 1 걺, -1 못 걺
static std::string g_hmHow;
static bool g_hmBaseTaken = false;
static double g_hmBasePrivMB = 0, g_hmBaseSec = 0;
struct HmRange { uintptr_t lo, hi; int16_t idx; uint8_t cls; };   // cls 1 메모리 함수 층, 2 윈도우 폴더, 3 그 밖(게임·모드·우리)
static HmRange g_hmR[2][kPfModMax];
static int g_hmRN[2] = {0, 0};
static uintptr_t g_hmRLo[2] = {0, 0}, g_hmRHi[2] = {0, 0};
static std::atomic<int> g_hmRCur{0};
static int g_hmModsSeen = 0;
static uintptr_t g_hmTx[kPfModMax][2];
static uint8_t g_hmCls[kPfModMax];
static int g_hmExeIdx = -1;

static void HmRangesRefresh() {   // 건강 스레드 — 새로 올라온 모듈의 코드 범위 (모듈을 잠깐 붙잡고 읽음)
    int n = g_pfModN;
    if (n > kPfModMax) n = kPfModMax;
    if (n <= g_hmModsSeen) return;
    for (int i = g_hmModsSeen; i < n; i++) {
        PfMod &m = g_pfMods[i];
        g_hmTx[i][0] = g_hmTx[i][1] = 0;
        if (m.lo == g_exeBase) g_hmExeIdx = i;
        HMODULE h = nullptr;
        if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCWSTR)m.lo, &h) && h && (uintptr_t)h == m.lo) {
            auto dos = (const IMAGE_DOS_HEADER *)m.lo;
            auto nt = (const IMAGE_NT_HEADERS64 *)(m.lo + dos->e_lfanew);
            auto sec = IMAGE_FIRST_SECTION(nt);
            uintptr_t lo = ~(uintptr_t)0, hi = 0;
            for (int k = 0; k < nt->FileHeader.NumberOfSections; k++) {
                if (!(sec[k].Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
                uintptr_t s = m.lo + sec[k].VirtualAddress, e = s + std::max<uint32_t>(sec[k].Misc.VirtualSize, sec[k].SizeOfRawData);
                if (s < lo) lo = s;
                if (e > hi) hi = e;
            }
            FreeLibrary(h);
            if (hi > lo && lo >= m.lo && hi <= m.hi) { g_hmTx[i][0] = lo; g_hmTx[i][1] = hi; }
        } else if (h) FreeLibrary(h);
        const char *nm = m.name;
        bool api = !_stricmp(nm, "ntdll.dll") || !_stricmp(nm, "kernelbase.dll") || !_stricmp(nm, "kernel32.dll") || !_stricmp(nm, "ucrtbase.dll") ||
                   !_stricmp(nm, "msvcrt.dll") || !_strnicmp(nm, "vcruntime", 9) || !_strnicmp(nm, "msvcp", 5);
        g_hmCls[i] = api ? 1 : m.sys ? 2 : 3;
    }
    g_hmModsSeen = n;
    int nx = 1 - g_hmRCur.load();
    int k = 0;
    for (int i = 0; i < n; i++) if (g_hmTx[i][1]) g_hmR[nx][k++] = {g_hmTx[i][0], g_hmTx[i][1], (int16_t)i, g_hmCls[i]};
    std::sort(g_hmR[nx], g_hmR[nx] + k, [](const HmRange &a, const HmRange &b) { return a.lo < b.lo; });
    uintptr_t lo = k ? g_hmR[nx][0].lo : 0, hi = 0;
    for (int i = 0; i < k; i++) hi = std::max(hi, g_hmR[nx][i].hi);
    g_hmRN[nx] = k; g_hmRLo[nx] = lo; g_hmRHi[nx] = hi;
    g_hmRCur.store(nx, std::memory_order_release);
}
static inline const HmRange *HmFind(uintptr_t v) {
    int cur = g_hmRCur.load(std::memory_order_acquire);
    const HmRange *r = g_hmR[cur];
    int n = g_hmRN[cur];
    if (!n || v < g_hmRLo[cur] || v >= g_hmRHi[cur]) return nullptr;
    int lo = 0, hi = n - 1;
    while (lo <= hi) {
        int mid = (lo + hi) >> 1;
        if (v < r[mid].lo) hi = mid - 1;
        else if (v >= r[mid].hi) lo = mid + 1;
        else return &r[mid];
    }
    return nullptr;
}
static int HmModAt(uintptr_t v) {   // 표본기(perf.inc) — 게임·모드 모듈(실행 파일 말고) 코드 안이면 모듈 번호
    const HmRange *f = HmFind(v);
    return f && f->cls == 3 && f->idx != g_hmExeIdx ? f->idx : -1;
}
static inline bool HmStackOk(const uintptr_t *sp, uintptr_t &top) {
    const NT_TIB *tib = (const NT_TIB *)NtCurrentTeb();
    top = (uintptr_t)tib->StackBase;
    uintptr_t bot = (uintptr_t)tib->StackLimit;
    return (uintptr_t)sp >= bot && (uintptr_t)sp < top;
}
// 걸린 함수 안에서 — 할당·잠금·기록 없음. 우리 스택(호출한 쪽 프레임들)만 읽음
//  A = 메모리 함수 층 밖 첫 모듈, B = 윈도우 폴더 밖 첫 모듈
static __attribute__((noinline)) void HmWho(const uintptr_t *sp, int &a, int &b) {
    a = b = kHmNF;
    uintptr_t top;
    if (!HmStackOk(sp, top)) { InterlockedIncrement(&g_hmScanMiss); return; }   // 스택을 바꿔 쓰는 코드 — 안 훑음
    for (int k = 0; k < 768 && (uintptr_t)(sp + k) + 8 <= top; k++) {
        const HmRange *f = HmFind(sp[k]);
        if (!f) continue;
        if (a == kHmNF && f->cls != 1) a = f->idx;
        if (f->cls == 3) { b = f->idx; break; }
    }
}
// 그래픽 자원용 — 윈도우 폴더 밖 모듈 처음 둘 (A = 바로 만든 곳, B = 그걸 부른 곳)
static __attribute__((noinline)) void HmWho2(const uintptr_t *sp, int &a, int &b) {
    a = b = kHmNF;
    uintptr_t top;
    if (!HmStackOk(sp, top)) { InterlockedIncrement(&g_hmScanMiss); return; }
    for (int k = 0; k < 768 && (uintptr_t)(sp + k) + 8 <= top; k++) {
        const HmRange *f = HmFind(sp[k]);
        if (!f || f->cls != 3) continue;
        if (a == kHmNF) a = f->idx;
        else if (f->idx != a) { b = f->idx; break; }
    }
}
static inline void HmAdd(int k, int a, int b, int64_t n, bool fr) {
    HmCell &c = g_hmCell[k][a][b];
    if (fr) { InterlockedAdd64((volatile LONG64 *)&c.db, n); InterlockedIncrement((volatile LONG *)&c.dn); InterlockedAdd64(&g_hmTot[k][1], n); }
    else { InterlockedAdd64((volatile LONG64 *)&c.cb, n); InterlockedIncrement((volatile LONG *)&c.cn); InterlockedAdd64(&g_hmTot[k][0], n); }
}
// 잡을 때 본 덩어리 주인 (예약과 함께 잡은 것만 — 덩어리 시작 주소 = 돌려받은 주소)
struct HmOwn { volatile uintptr_t base; volatile int16_t a, b; };
static const uint32_t kHmOwnN = 1u << 16;
static HmOwn *g_hmOwn = nullptr;
static void HmOwnPut(uintptr_t base, int a, int b) {
    if (!g_hmOwn || !base) return;
    uint32_t h = (uint32_t)((base >> 16) * 2654435761u) & (kHmOwnN - 1);
    for (uint32_t i = 0; i < 32; i++) {
        HmOwn &e = g_hmOwn[(h + i) & (kHmOwnN - 1)];
        uintptr_t cur = e.base;
        if (cur == base || (!cur && InterlockedCompareExchangePointer((PVOID volatile *)&e.base, (PVOID)base, nullptr) == nullptr)) { e.a = (int16_t)a; e.b = (int16_t)b; return; }
    }
}
static bool HmOwnGet(uintptr_t base, int &a, int &b) {
    if (!g_hmOwn) return false;
    uint32_t h = (uint32_t)((base >> 16) * 2654435761u) & (kHmOwnN - 1);
    for (uint32_t i = 0; i < 32; i++) {
        const HmOwn &e = g_hmOwn[(h + i) & (kHmOwnN - 1)];
        if (e.base == base) { a = e.a; b = e.b; return true; }
        if (!e.base) return false;
    }
    return false;
}
// ---- 실행 권한으로 잡은 메모리 (이름 없는 코드가 어디서 생겼나) — 걸기 뒤에 잡은 것만 보임
struct HmExec { uintptr_t base; uint64_t size; int16_t a, b; float sec; uint32_t prot; };
static HmExec g_hmExec[512];
static volatile LONG g_hmExecN = 0;
static inline void HmExecNote(uintptr_t base, uint64_t size, ULONG prot, int a, int b) {
    if (!(prot & 0xF0)) return;
    LONG i = InterlockedIncrement(&g_hmExecN) - 1;
    if (i >= 512) return;
    HmExec &e = g_hmExec[i];
    e.base = base; e.size = size; e.a = (int16_t)a; e.b = (int16_t)b; e.prot = prot;
    e.sec = g_pfRunQpc ? (float)(TicksMs(Qpc() - g_pfRunQpc) / 1000.0) : -1.0f;
}
static LONG NTAPI Hm_Avm(HANDLE ph, PVOID *base, ULONG_PTR zb, PSIZE_T size, ULONG type, ULONG prot) {
    LONG st = o_hmAvm(ph, base, zb, size, type, prot);
    if (st >= 0 && (type & MEM_COMMIT) && ph == (HANDLE)(LONG_PTR)-1 && size && g_hmCell) {
        int64_t n = (int64_t)*size;
        if (n > 0) {
            int a, b;
            HmWho((const uintptr_t *)__builtin_frame_address(0) + 1, a, b);
            HmAdd(HK_PRIV, a, b, n, false);
            if ((type & MEM_RESERVE) && base) HmOwnPut((uintptr_t)*base, a, b);
            if (base) HmExecNote((uintptr_t)*base, (uint64_t)n, prot, a, b);
        }
    } else if (st >= 0 && (type & MEM_RESERVE) && !(type & MEM_COMMIT) && ph == (HANDLE)(LONG_PTR)-1 && base && g_hmCell) {   // 예약만 — 나중에 잡아 넓힐 덩어리의 주인
        int a, b;
        HmWho((const uintptr_t *)__builtin_frame_address(0) + 1, a, b);
        HmOwnPut((uintptr_t)*base, a, b);
    }
    return st;
}
static LONG NTAPI Hm_AvmEx(HANDLE ph, PVOID *base, PSIZE_T size, ULONG type, ULONG prot, PVOID ext, ULONG extN) {
    LONG st = o_hmAvmEx(ph, base, size, type, prot, ext, extN);
    if (st >= 0 && ph == (HANDLE)(LONG_PTR)-1 && g_hmCell && (type & (MEM_COMMIT | MEM_RESERVE))) {
        int a, b;
        HmWho((const uintptr_t *)__builtin_frame_address(0) + 1, a, b);
        if ((type & MEM_COMMIT) && size && (int64_t)*size > 0) {
            HmAdd(HK_PRIV, a, b, (int64_t)*size, false); InterlockedAdd64(&g_hmExBytes, (int64_t)*size);
            if (base) HmExecNote((uintptr_t)*base, (uint64_t)*size, prot, a, b);
        }
        if ((type & MEM_RESERVE) && base) HmOwnPut((uintptr_t)*base, a, b);
    }
    return st;
}
static int64_t HmCommittedIn(uintptr_t base, size_t len, bool whole) {   // 풀기 전에 — 실제로 잡혀 있던 바이트
    MEMORY_BASIC_INFORMATION mb;
    if (!VirtualQuery((void *)base, &mb, sizeof(mb)) || mb.State == MEM_FREE) return 0;
    uintptr_t ab = (uintptr_t)mb.AllocationBase;
    uintptr_t p = whole ? ab : (base & ~(uintptr_t)0xFFF);
    uintptr_t end = whole || !len ? ~(uintptr_t)0 : ((base + len + 0xFFF) & ~(uintptr_t)0xFFF);
    int64_t n = 0;
    int it = 0;
    for (; it < 512 && p < end; it++) {
        if (!VirtualQuery((void *)p, &mb, sizeof(mb)) || (uintptr_t)mb.AllocationBase != ab) break;
        uintptr_t rs = (uintptr_t)mb.BaseAddress, re = rs + mb.RegionSize;
        if (mb.State == MEM_COMMIT) { uintptr_t s = std::max(rs, p), e = std::min(re, end); if (e > s) n += (int64_t)(e - s); }
        if (re <= p) break;
        p = re;
    }
    if (it >= 512) InterlockedIncrement(&g_hmFreeWalkCut);
    return n;
}
static LONG NTAPI Hm_Fvm(HANDLE ph, PVOID *base, PSIZE_T size, ULONG type) {
    int64_t n = 0;
    if (g_hmCell && ph == (HANDLE)(LONG_PTR)-1 && base && *base && (type & (MEM_RELEASE | MEM_DECOMMIT))) {
        size_t len = size ? *size : 0;
        // R33: 크기를 준 '잡기 풀기'(힙이 흔히 씀)는 그 크기 그대로 — 예전엔 여기서도 메모리 확인(VirtualQuery)을 불러 측정 장치가 무거웠음
        if (!(type & MEM_RELEASE) && len) n = (int64_t)(((uintptr_t)*base + len + 0xFFF) / 0x1000 - (uintptr_t)*base / 0x1000) * 0x1000;
        else n = HmCommittedIn((uintptr_t)*base, len, (type & MEM_RELEASE) != 0);
    }
    LONG st = o_hmFvm(ph, base, size, type);
    if (st >= 0 && n > 0) {
        int a, b;
        HmWho((const uintptr_t *)__builtin_frame_address(0) + 1, a, b);
        HmAdd(HK_PRIV, a, b, n, true);
    }
    return st;
}
static int64_t HmViewSize(uintptr_t base) {   // 매핑 풀기 전에 — 그 보기(view) 크기
    MEMORY_BASIC_INFORMATION mb;
    if (!VirtualQuery((void *)base, &mb, sizeof(mb)) || mb.State == MEM_FREE || mb.Type != MEM_MAPPED) return 0;
    uintptr_t ab = (uintptr_t)mb.AllocationBase, p = ab;
    int64_t n = 0;
    for (int it = 0; it < 64; it++) {
        if (!VirtualQuery((void *)p, &mb, sizeof(mb)) || (uintptr_t)mb.AllocationBase != ab || mb.State == MEM_FREE) break;
        n += (int64_t)mb.RegionSize;
        p = (uintptr_t)mb.BaseAddress + mb.RegionSize;
    }
    return n;
}
static LONG NTAPI Hm_Map(HANDLE sec, HANDLE ph, PVOID *base, ULONG_PTR zb, SIZE_T cs, PLARGE_INTEGER off, PSIZE_T vs, DWORD inh, ULONG at, ULONG prot) {
    LONG st = o_hmMap(sec, ph, base, zb, cs, off, vs, inh, at, prot);
    if (st >= 0 && ph == (HANDLE)(LONG_PTR)-1 && vs && (int64_t)*vs > 0 && g_hmCell) {
        int a, b;
        HmWho((const uintptr_t *)__builtin_frame_address(0) + 1, a, b);
        HmAdd(HK_MAP, a, b, (int64_t)*vs, false);
    }
    return st;
}
static LONG NTAPI Hm_MapEx(HANDLE sec, HANDLE ph, PVOID *base, PLARGE_INTEGER off, PSIZE_T vs, ULONG at, ULONG prot, PVOID ext, ULONG extN) {
    LONG st = o_hmMapEx(sec, ph, base, off, vs, at, prot, ext, extN);
    if (st >= 0 && ph == (HANDLE)(LONG_PTR)-1 && vs && (int64_t)*vs > 0 && g_hmCell) {
        int a, b;
        HmWho((const uintptr_t *)__builtin_frame_address(0) + 1, a, b);
        HmAdd(HK_MAP, a, b, (int64_t)*vs, false);
    }
    return st;
}
static LONG NTAPI Hm_Unmap(HANDLE ph, PVOID base) {
    int64_t n = (g_hmCell && ph == (HANDLE)(LONG_PTR)-1 && base) ? HmViewSize((uintptr_t)base) : 0;
    LONG st = o_hmUnmap(ph, base);
    if (st >= 0 && n > 0) { int a, b; HmWho((const uintptr_t *)__builtin_frame_address(0) + 1, a, b); HmAdd(HK_MAP, a, b, n, true); }
    return st;
}
static LONG NTAPI Hm_UnmapEx(HANDLE ph, PVOID base, ULONG fl) {
    int64_t n = (g_hmCell && ph == (HANDLE)(LONG_PTR)-1 && base) ? HmViewSize((uintptr_t)base) : 0;
    LONG st = o_hmUnmapEx(ph, base, fl);
    if (st >= 0 && n > 0) { int a, b; HmWho((const uintptr_t *)__builtin_frame_address(0) + 1, a, b); HmAdd(HK_MAP, a, b, n, true); }
    return st;
}
// ---- 그래픽 자원(그림·버퍼): 만들 때 누가 만들었는지 적고, 자원이 지워질 때 알려 주는 꼬리표를 붙여 둠(D3D11·D3D12 자원 개인 자료)
// R34: R33 은 '게임·모드 DLL(윈도우 폴더 밖)' 이름만 남겨, 드라이버·윈도우·오버레이·파일 없는 코드가 만든 건 모두 '못 찾음'이 됐음.
//  이제는 만들 때마다 ① 부른 길 전부(윈도우 DLL 포함, 함수표로 정확히 되감음 — 이름 없는 코드를 만나면 그 주소를 적고 멈춤)
//  ② 그 스레드를 시작한 자리 ③ 스택에 보인 모듈 전부 ④ 그림·버퍼 모양 ⑤ 언제 만들었나(분마다)를 '만든 길'별로 모음.
//  DX12 자원(우리·스트림라인·드라이버)과 우리 DX11 그림도 같은 표에 넣음 (stutter.inc).
static const GUID kHrGuid = {0x5a1c3e77, 0x9b2d, 0x4e61, {0x8f, 0x33, 0x14, 0x7d, 0x52, 0x0e, 0xa9, 0x61}};
enum { HS_D11TEX = 0, HS_D11BUF, HS_D12RES, HS_D12HEAP, HS_D12PLACED, HS_K };
static const char *kHsKind[HS_K] = {"DX11 그림", "DX11 버퍼", "DX12 자원", "DX12 메모리 묶음", "DX12 묶음 안 자원"};
static const int kHsF = 12, kHsMods = 12, kHsSigN = 2048, kHsMin = 40;
struct HsDsc { uint32_t w, h, fmt, mips, arr, bind, misc, use, n; };
struct HsSig {
    uint64_t key;
    uint8_t kind, nf, nm, unnamedAt;   // unnamedAt = 이름 없는 코드에서 되감기가 멈춘 칸 (255 = 없음)
    uint8_t role;                      // 1 게임 계산 줄 · 2 그리기 줄 · 0 다른 스레드
    uintptr_t pc[kHsF];
    int16_t mods[kHsMods];
    uintptr_t thStart;
    volatile LONG64 cb, db;
    volatile LONG cn, dn;
    int64_t bcb, bdb;
    LONG bcn, bdn;
    float t0, t1;
    uint16_t perMin[kHsMin];
    HsDsc dsc[4];
    uint32_t dscOther;
};
static HsSig *g_hs = nullptr;
static int g_hsN = 0;
static volatile LONG g_hsFull = 0, g_hsWalkStop = 0;
static SRWLOCK g_hsLock = SRWLOCK_INIT;
static volatile LONG64 g_hsTot[HS_K][2], g_hsBaseTot[HS_K][2];
static volatile LONG g_hsCnt[HS_K][2], g_hsBaseCnt[HS_K][2];
static bool g_hsBaseTaken = false;
static PFN_NtQIT g_hsQit = nullptr;
struct HrTrack final : public IUnknown {
    volatile LONG rc = 1;
    int k = -1, a = kHmNF, b = kHmNF, sig = -1, hk = -1;
    int64_t n = 0;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **pp) override {
        if (!pp) return E_POINTER;
        if (IsEqualIID(id, __uuidof(IUnknown))) { *pp = static_cast<IUnknown *>(this); AddRef(); return S_OK; }
        *pp = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return (ULONG)InterlockedIncrement(&rc); }
    ULONG STDMETHODCALLTYPE Release() override {
        LONG r = InterlockedDecrement(&rc);
        if (!r) {
            if (g_hmCell && hk >= 0 && n > 0) HmAdd(hk, a, b, n, true);
            if (k >= 0 && k < HS_K) { InterlockedAdd64(&g_hsTot[k][1], n); InterlockedIncrement(&g_hsCnt[k][1]); }
            if (g_hs && sig >= 0) { InterlockedAdd64(&g_hs[sig].db, n); InterlockedIncrement(&g_hs[sig].dn); }
            delete this;
        }
        return (ULONG)r;
    }
};
// 부른 길: 우리 걸기 함수(sp = 그 프레임 주소)보다 위 프레임부터. 함수표가 있는 코드만 되감고, 없는(이름 없는) 코드를 만나면 그 주소를 적고 멈춤
static __attribute__((noinline)) int HsWalk(const uintptr_t *sp, uintptr_t *pcs, int maxF, uint8_t &unnamedAt) {
    unnamedAt = 255;
    const NT_TIB *tib = (const NT_TIB *)NtCurrentTeb();
    uintptr_t lo = (uintptr_t)tib->StackLimit, hi = (uintptr_t)tib->StackBase;
    alignas(16) CONTEXT c;
    RtlCaptureContext(&c);
    int n = 0;
    for (int it = 0; it < 64 && n < maxF; it++) {
        uintptr_t pc = c.Rip;
        if (!pc || c.Rsp < lo || c.Rsp >= hi) break;
        DWORD64 ib = 0;
        PRUNTIME_FUNCTION rf = RtlLookupFunctionEntry(pc, &ib, nullptr);
        if (c.Rsp > (uintptr_t)sp) {
            pcs[n++] = pc;
            if (!rf) { unnamedAt = (uint8_t)(n - 1); break; }
        } else if (!rf) break;   // 우리 걸기 함수 안인데 함수표가 없으면(있을 수 없음) 그만
        PVOID hd = nullptr; DWORD64 est = 0;
        RtlVirtualUnwind(UNW_FLAG_NHANDLER, ib, pc, rf, &c, &hd, &est, nullptr);
    }
    return n;
}
static int HsStackMods(const uintptr_t *sp, int16_t *mods, int maxM) {   // 스택에 보인 모듈 전부 (나온 차례, 겹치지 않게) — 되감기가 멈춰도 그 위를 짐작
    uintptr_t top;
    if (!HmStackOk(sp, top)) return 0;
    int n = 0;
    for (int k = 0; k < 1536 && (uintptr_t)(sp + k) + 8 <= top && n < maxM; k++) {
        const HmRange *f = HmFind(sp[k]);
        if (!f || f->cls == 1) continue;
        bool dup = false;
        for (int i = 0; i < n; i++) if (mods[i] == f->idx) { dup = true; break; }
        if (!dup) mods[n++] = f->idx;
    }
    return n;
}
static void HrOnCreate(int kind, uint64_t bytes, IUnknown *res, const void *desc, const uintptr_t *sp) {   // stutter.inc 의 만들기 감싸기가 부름 (시험 때만)
    if (!res || kind < 0 || kind >= HS_K) return;
    int a = kHmNF, b = kHmNF, hk = -1;
    if (g_hmCell && (kind == HS_D11TEX || kind == HS_D11BUF) && bytes) { HmWho2(sp, a, b); hk = kind == HS_D11TEX ? HK_TEX : HK_BUF; HmAdd(hk, a, b, (int64_t)bytes, false); }
    InterlockedAdd64(&g_hsTot[kind][0], (int64_t)bytes);
    InterlockedIncrement(&g_hsCnt[kind][0]);
    int sig = -1;
    if (g_hs && !g_hsWalkStop) {
        uintptr_t pcs[kHsF]; uint8_t un = 255;
        int nf = HsWalk(sp, pcs, kHsF, un);
        uintptr_t st = 0;
        if (g_hsQit) g_hsQit(GetCurrentThread(), 9 /*ThreadQuerySetWin32StartAddress*/, &st, sizeof(st), nullptr);
        uint64_t key = 1469598103934665603ull ^ (uint64_t)kind;
        auto mix = [&](uint64_t v) { key ^= v; key *= 1099511628211ull; };
        for (int i = 0; i < nf && i < 8; i++) mix(pcs[i]);
        mix(st);
        if (!key) key = 1;
        DWORD tid = GetCurrentThreadId();
        uint8_t role = tid == g_pfLogicTid.load(std::memory_order_relaxed) ? 1 : tid == g_pfRenderTid.load(std::memory_order_relaxed) ? 2 : 0;
        HsDsc d = {};
        if (desc) {
            if (kind == HS_D11TEX) { auto x = (const D3D11_TEXTURE2D_DESC *)desc; d = {x->Width, x->Height, (uint32_t)x->Format, x->MipLevels, x->ArraySize, x->BindFlags, x->MiscFlags, (uint32_t)x->Usage | (x->CPUAccessFlags >> 8), 0}; }
            else if (kind == HS_D11BUF) { auto x = (const D3D11_BUFFER_DESC *)desc; d = {x->ByteWidth, 0, 0, 0, 0, x->BindFlags, x->MiscFlags, (uint32_t)x->Usage | (x->CPUAccessFlags >> 8), 0}; }
            else if (kind == HS_D12HEAP) { auto x = (const D3D12_HEAP_DESC *)desc; d = {(uint32_t)(x->SizeInBytes >> 10), 0, 0, 0, 0, 0, (uint32_t)x->Flags, (uint32_t)x->Properties.Type, 0}; }
            else { auto x = (const SaD12Info *)desc; d = {(uint32_t)std::min<UINT64>(x->d.Width, 0xFFFFFFFFull), x->d.Height, (uint32_t)x->d.Format, x->d.MipLevels, x->d.DepthOrArraySize, (uint32_t)x->d.Flags, (uint32_t)x->d.Dimension, (uint32_t)x->heap, 0}; }
        }
        float now = g_pfRunQpc ? (float)(TicksMs(Qpc() - g_pfRunQpc) / 1000.0) : -1.0f;
        AcquireSRWLockExclusive(&g_hsLock);
        uint32_t h = (uint32_t)(key ^ (key >> 29)) & (kHsSigN - 1);
        for (int i = 0; i < 64; i++) {
            HsSig &s = g_hs[(h + i) & (kHsSigN - 1)];
            if (s.key == key) { sig = (int)((h + i) & (kHsSigN - 1)); break; }
            if (!s.key) {
                if (g_hsN >= kHsSigN * 3 / 4) break;
                memset(&s, 0, sizeof(s));
                s.key = key; s.kind = (uint8_t)kind; s.nf = (uint8_t)nf; s.unnamedAt = un; s.role = role; s.thStart = st;
                memcpy(s.pc, pcs, sizeof(uintptr_t) * nf);
                s.nm = (uint8_t)HsStackMods(sp, s.mods, kHsMods);   // 새 길일 때만 (스택 훑기는 무거워서)
                s.t0 = now;
                g_hsN++;
                sig = (int)((h + i) & (kHsSigN - 1));
                break;
            }
        }
        if (sig >= 0) {
            HsSig &s = g_hs[sig];
            s.t1 = now;
            if (now >= 0) { int m = (int)(now / 60.0f); if (m < kHsMin && s.perMin[m] < 65535) s.perMin[m]++; }
            int di = -1;
            for (int i = 0; i < 4; i++) {
                HsDsc &x = s.dsc[i];
                if (x.n && x.w == d.w && x.h == d.h && x.fmt == d.fmt && x.mips == d.mips && x.arr == d.arr && x.bind == d.bind && x.misc == d.misc && x.use == d.use) { di = i; break; }
                if (!x.n) { x = d; di = i; break; }
            }
            if (di >= 0) s.dsc[di].n++; else s.dscOther++;
        } else InterlockedIncrement(&g_hsFull);
        ReleaseSRWLockExclusive(&g_hsLock);
        if (sig >= 0) { InterlockedAdd64(&g_hs[sig].cb, (int64_t)bytes); InterlockedIncrement(&g_hs[sig].cn); }
    }
    HrTrack *t = new (std::nothrow) HrTrack();
    if (!t) { InterlockedIncrement(&g_hrNoTrack); return; }
    t->k = kind; t->hk = hk; t->a = a; t->b = b; t->n = (int64_t)bytes; t->sig = sig;
    HRESULT hr = E_FAIL;
    if (kind == HS_D11TEX || kind == HS_D11BUF) hr = ((ID3D11DeviceChild *)res)->SetPrivateDataInterface(kHrGuid, t);
    else {
        ID3D12Object *o = nullptr;
        if (SUCCEEDED(res->QueryInterface(__uuidof(ID3D12Object), (void **)&o)) && o) { hr = o->SetPrivateDataInterface(kHrGuid, t); o->Release(); }
    }
    if (FAILED(hr)) { t->n = 0; t->k = -1; t->sig = -1; t->hk = -1; InterlockedIncrement(&g_hrNoTrack); }
    t->Release();   // 우리 몫은 내려놓음 — 이제 자원이 쥐고 있다가 지워질 때 놓음
}
static void HsBaseline() {   // 진행 시작 때 — 그 뒤 늘어난 것만 봄
    for (int k = 0; k < HS_K; k++) { g_hsBaseTot[k][0] = g_hsTot[k][0]; g_hsBaseTot[k][1] = g_hsTot[k][1]; g_hsBaseCnt[k][0] = g_hsCnt[k][0]; g_hsBaseCnt[k][1] = g_hsCnt[k][1]; }
    if (g_hs) {
        AcquireSRWLockExclusive(&g_hsLock);
        for (int i = 0; i < kHsSigN; i++) { HsSig &s = g_hs[i]; if (!s.key) continue; s.bcb = s.cb; s.bdb = s.db; s.bcn = s.cn; s.bdn = s.dn; }
        ReleaseSRWLockExclusive(&g_hsLock);
    }
    g_hsBaseTaken = true;
}
static double HsNetMB(int k0, int k1) {   // 진행 시작 뒤 남은 것 (MB)
    if (!g_hsBaseTaken) return 0;
    double s = 0;
    for (int k = k0; k <= k1; k++) s += ((g_hsTot[k][0] - g_hsBaseTot[k][0]) - (g_hsTot[k][1] - g_hsBaseTot[k][1])) / 1048576.0;
    return s;
}
// ---- S14-R35: 그래픽 메모리 열기(Map)를 누가·어느 스레드에서 — R34: 넘기는 줄이 한 프레임에 Map 723번·약 4.7ms 막힘, 다른 스레드도 1초에 약 6만 번
//  모든 Map: 스레드별 횟수·시간·1ms/5ms 넘은 수·여는 방식 (원자 더하기만). 스레드마다 256번에 1번: 부른 길(HsWalk)·자원 모양을 '길'별로 모음
static const int kHmMapThrN = 256, kHmMapSigN = 1024, kHmMapEvery = 256;
struct HmMapThr { volatile LONG tid; volatile LONG cnt; volatile LONG64 n, us, o1, o5, ty[6]; uintptr_t start; };
static HmMapThr g_hmMapThr[kHmMapThrN];
struct HmMapSig { uint64_t key; uintptr_t pc[10]; uint8_t nf, un, role, deferred; uint32_t tid; uint64_t n, ty[6], buf, tex, bytes, dyn, stg; double ms; };
static HmMapSig *g_hmMapSig = nullptr;
static int g_hmMapSigN = 0;
static volatile LONG g_hmMapSigFull = 0;
static SRWLOCK g_hmMapLock = SRWLOCK_INIT;
static volatile LONG64 g_hmMapRend[4][3];   // R36: 넘기는 줄 Map — [번갈아 4가지][횟수·us·5ms 넘음] (E10 효과 확인) · R38: 4가지
static volatile LONG64 g_hmMapOther[4][3];  // R38: 넘기는 줄 밖(게임 계산 줄·일꾼)의 기다릴 수 있는 Map(읽기·쓰기·읽고쓰기) — E11 효과 확인
static void HmMapProbe(ID3D11DeviceContext *c, ID3D11Resource *r, int ty, int64_t t0, int64_t t1, const uintptr_t *sp) {
    LONG tid = (LONG)GetCurrentThreadId();
    if (g_pfRunQpc) {
        int ab = g_pfAB.load(std::memory_order_relaxed) & 3;
        int64_t u = (int64_t)(TicksMs(t1 - t0) * 1000.0);
        if ((uint32_t)tid == g_pfRenderTid.load(std::memory_order_relaxed)) {
            InterlockedIncrement64(&g_hmMapRend[ab][0]); InterlockedAdd64(&g_hmMapRend[ab][1], u); if (u >= 5000) InterlockedIncrement64(&g_hmMapRend[ab][2]);
        } else if (ty >= 1 && ty <= 3) {
            InterlockedIncrement64(&g_hmMapOther[ab][0]); InterlockedAdd64(&g_hmMapOther[ab][1], u); if (u >= 5000) InterlockedIncrement64(&g_hmMapOther[ab][2]);
        }
    }
    uint32_t h = ((uint32_t)tid * 2654435761u) >> 24;
    HmMapThr *e = nullptr;
    for (int i = 0; i < 32; i++) {
        HmMapThr &x = g_hmMapThr[(h + i) & (kHmMapThrN - 1)];
        LONG cur = x.tid;
        if (cur == tid) { e = &x; break; }
        if (!cur && InterlockedCompareExchange(&x.tid, tid, 0) == 0) { e = &x; if (g_hsQit) { uintptr_t st = 0; g_hsQit(GetCurrentThread(), 9, &st, sizeof(st), nullptr); x.start = st; } break; }
    }
    if (!e) return;
    int64_t us = (int64_t)(TicksMs(t1 - t0) * 1000.0);
    InterlockedIncrement64(&e->n);
    InterlockedAdd64(&e->us, us);
    if (us >= 1000) InterlockedIncrement64(&e->o1);
    if (us >= 5000) InterlockedIncrement64(&e->o5);
    if (ty >= 1 && ty <= 5) InterlockedIncrement64(&e->ty[ty]);
    if (!g_hmMapSig || (InterlockedIncrement(&e->cnt) % kHmMapEvery) != 1) return;
    uintptr_t pcs[10]; uint8_t un = 255;
    int nf = HsWalk(sp, pcs, 10, un);
    uint64_t key = 1469598103934665603ull;
    for (int i = 0; i < nf && i < 8; i++) { key ^= pcs[i]; key *= 1099511628211ull; }
    key ^= (uint64_t)(uint32_t)tid; key *= 1099511628211ull;
    if (!key) key = 1;
    bool isBuf = false, dyn = false, stg = false;
    uint64_t bytes = 0;
    if (r) {
        D3D11_RESOURCE_DIMENSION dim = D3D11_RESOURCE_DIMENSION_UNKNOWN;
        r->GetType(&dim);
        if (dim == D3D11_RESOURCE_DIMENSION_BUFFER) { D3D11_BUFFER_DESC bd; ((ID3D11Buffer *)r)->GetDesc(&bd); isBuf = true; bytes = bd.ByteWidth; dyn = bd.Usage == D3D11_USAGE_DYNAMIC; stg = bd.Usage == D3D11_USAGE_STAGING; }
        else if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D) { D3D11_TEXTURE2D_DESC td; ((ID3D11Texture2D *)r)->GetDesc(&td); dyn = td.Usage == D3D11_USAGE_DYNAMIC; stg = td.Usage == D3D11_USAGE_STAGING; bytes = (uint64_t)td.Width * td.Height * 4; }
    }
    bool deferred = c && c->GetType() == D3D11_DEVICE_CONTEXT_DEFERRED;
    uint8_t role = (uint32_t)tid == g_pfLogicTid.load(std::memory_order_relaxed) ? 1 : (uint32_t)tid == g_pfRenderTid.load(std::memory_order_relaxed) ? 2 : 0;
    AcquireSRWLockExclusive(&g_hmMapLock);
    uint32_t hh = (uint32_t)(key ^ (key >> 31)) & (kHmMapSigN - 1);
    HmMapSig *s = nullptr;
    for (int i = 0; i < 64; i++) {
        HmMapSig &x = g_hmMapSig[(hh + i) & (kHmMapSigN - 1)];
        if (x.key == key) { s = &x; break; }
        if (!x.key) {
            if (g_hmMapSigN >= kHmMapSigN * 3 / 4) break;
            memset(&x, 0, sizeof(x));
            x.key = key; x.nf = (uint8_t)nf; x.un = un; x.role = role; x.tid = (uint32_t)tid; x.deferred = deferred ? 1 : 0;
            memcpy(x.pc, pcs, sizeof(uintptr_t) * nf);
            g_hmMapSigN++;
            s = &x;
            break;
        }
    }
    if (s) {
        s->n++; s->ms += us / 1000.0; if (ty >= 1 && ty <= 5) s->ty[ty]++;
        if (isBuf) s->buf++; else s->tex++;
        s->bytes += bytes; if (dyn) s->dyn++; if (stg) s->stg++;
    } else InterlockedIncrement(&g_hmMapSigFull);
    ReleaseSRWLockExclusive(&g_hmMapLock);
}
// ---- S14-R35: 부대 수 구간별 스레드 CPU — 부대가 늘 때 무엇이 무거워지나 (넘기는 줄·게임 계산 줄·게임 일꾼·그래픽 드라이버·모드)
enum { HT_PRES = 0, HT_LOGIC, HT_WORK, HT_DRV, HT_MOD, HT_N };
static const char *kHtName[HT_N] = {"넘기는 줄(화면 넘기기)", "게임 계산 줄", "게임 일꾼 스레드들", "그래픽 드라이버·윈도우 스레드들", "모드 스레드들"};
static double g_htCpu[4][HT_N], g_htSec[4], g_htMap[4][2];   // [부대 구간][역할] CPU 초 · 구간에 머문 초 · Map 횟수·ms
static uint64_t g_htPrev[256];
static int64_t g_htMapPrevN = 0, g_htMapPrevUs = 0;
static void HtTick(double wallSec) {   // 건강 스레드, 1초마다 (진행 중)
    int bk = PfBucket(g_pfArmies.load(std::memory_order_relaxed));
    uint32_t lt = g_pfLogicTid.load(), pt = g_pfRenderTid.load();
    int n = std::min(g_pfThrN, 256);
    double add[HT_N] = {};
    for (int i = 0; i < n; i++) {
        const PfThr &th = g_pfThr[i];
        uint64_t c = th.cpuLast, p = g_htPrev[i];
        g_htPrev[i] = c;
        if (!p || c < p || th.ours) continue;
        double s = (c - p) / 1e7;
        int role;
        if (th.tid == pt) role = HT_PRES;
        else if (th.tid == lt) role = HT_LOGIC;
        else {
            int mi = th.start ? PfModOf(th.start) : -1;
            if (mi >= 0 && g_pfMods[mi].lo == g_exeBase) role = HT_WORK;
            else if (mi >= 0 && g_pfMods[mi].sys) role = HT_DRV;
            else role = HT_MOD;
        }
        add[role] += s;
    }
    int64_t mn = 0, mu = 0;
    for (int i = 0; i < kHmMapThrN; i++) if (g_hmMapThr[i].tid) { mn += g_hmMapThr[i].n; mu += g_hmMapThr[i].us; }
    int64_t dn = mn - g_htMapPrevN, du = mu - g_htMapPrevUs;
    g_htMapPrevN = mn; g_htMapPrevUs = mu;
    if (bk < 0) return;
    AcquireSRWLockExclusive(&g_hcLock);
    for (int r = 0; r < HT_N; r++) g_htCpu[bk][r] += add[r];
    g_htSec[bk] += wallSec;
    g_htMap[bk][0] += (double)dn; g_htMap[bk][1] += du / 1000.0;
    ReleaseSRWLockExclusive(&g_hcLock);
}
// ---- 메모리 지도 (개인 메모리 덩어리별 커밋) — 진행 시작 때와 그 뒤 몇 번 찍어 비교
struct HmReg { uintptr_t base; uint64_t priv; };
static std::vector<HmReg> g_hmWalk[3];   // R34: 시작·중간·끝 무렵
static double g_hmWalkSec[3] = {-1, -1, -1}, g_hmWalkMs[3] = {0, 0, 0};
static uint64_t g_hmWalkMapped[3], g_hmWalkImage[3], g_hmWalkPriv[3];
static double g_pfRunLen = 600;   // 자동 시험 길이(초) — perf.inc 가 정함
static void HmWalk(int slot, double sec) {
    std::vector<HmReg> out;
    out.reserve(8192);
    uint64_t mapped = 0, image = 0, priv = 0;
    int64_t q0 = Qpc();
    uintptr_t p = 0x10000, curBase = 0;
    uint64_t curPriv = 0;
    MEMORY_BASIC_INFORMATION mb;
    for (int it = 0; it < 400000 && p < 0x7FFFFFFF0000ull && VirtualQuery((void *)p, &mb, sizeof(mb)); it++) {
        uintptr_t rb = (uintptr_t)mb.BaseAddress, rs = mb.RegionSize;
        if (mb.State == MEM_COMMIT) {
            if (mb.Type == MEM_PRIVATE) {
                uintptr_t ab = (uintptr_t)mb.AllocationBase;
                if (ab != curBase) { if (curPriv) out.push_back({curBase, curPriv}); curBase = ab; curPriv = 0; }
                curPriv += rs;
                priv += rs;
            } else if (mb.Type == MEM_MAPPED) mapped += rs;
            else if (mb.Type == MEM_IMAGE) image += rs;
        }
        if (rb + rs <= p) break;
        p = rb + rs;
    }
    if (curPriv) out.push_back({curBase, curPriv});
    AcquireSRWLockExclusive(&g_hcLock);
    g_hmWalk[slot].swap(out);
    g_hmWalkSec[slot] = sec; g_hmWalkMs[slot] = TicksMs(Qpc() - q0);
    g_hmWalkMapped[slot] = mapped; g_hmWalkImage[slot] = image; g_hmWalkPriv[slot] = priv;
    ReleaseSRWLockExclusive(&g_hcLock);
}
struct HmPatch { uint8_t *t; uint8_t b[5]; };
static bool HmPrep(IHook &h, uint8_t *t, void *fn, HmPatch &p) {   // InstallInline 과 같은 준비 — 첫머리 고치기만 따로 (스레드를 세운 뒤)
    h.target = t;
    if (!t || !Readable(t, 32)) { h.how = "읽을 수 없는 자리"; return false; }
    if (((uintptr_t)t & 7) > 3) { h.how = "첫머리가 8바이트 칸 끝에 걸침"; return false; }
    uint8_t *mem = AllocNearAddr((uintptr_t)t);
    if (!mem) { h.how = "가까운 메모리 없음"; return false; }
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
    int64_t rel = (int64_t)(intptr_t)mem - ((int64_t)(intptr_t)t + 5);
    if (rel != (int32_t)rel) { h.how = "중계 거리 초과"; return false; }
    p.t = t; p.b[0] = 0xE9; *(int32_t *)(p.b + 1) = (int32_t)rel;
    h.tramp = tr;
    return true;
}
static HANDLE g_hmTh[1024];
static bool g_hmSus[1024];
static bool HmPatchSafe(HmPatch *ps, int np, std::string &why) {   // 다른 스레드를 모두 세우고, 고칠 자리를 지나는 스레드가 없을 때만 고침
    DWORD pid = GetCurrentProcessId(), me = GetCurrentThreadId();
    int tries = 0;
    for (; tries < 60; tries++) {
        int nh = 0;
        static NtThrBuf s_buf;
        static DWORD s_ids[1024];
        int ni = ThreadIdsOfUs(s_buf, s_ids, 1024);
        if (ni < 0) { why = "스레드 목록 못 얻음"; return false; }
        (void)pid;
        for (int j = 0; j < ni && nh < 1024; j++) {
            if (s_ids[j] == me) continue;
            HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE, s_ids[j]);
            if (h) g_hmTh[nh++] = h;
        }
        // ---- 여기부터 다시 풀 때까지: 할당·잠금·기록 없음
        bool busy = false;
        for (int i = 0; i < nh; i++) g_hmSus[i] = SuspendThread(g_hmTh[i]) != (DWORD)-1;
        for (int i = 0; i < nh && !busy; i++) {
            if (!g_hmSus[i]) continue;
            alignas(16) CONTEXT c;
            memset(&c, 0, sizeof(c));
            c.ContextFlags = CONTEXT_CONTROL;
            if (!GetThreadContext(g_hmTh[i], &c)) { busy = true; break; }
            for (int k = 0; k < np; k++) if (c.Rip > (DWORD64)(uintptr_t)ps[k].t && c.Rip < (DWORD64)(uintptr_t)ps[k].t + 8) busy = true;
        }
        bool done = false;
        if (!busy) {
            done = true;
            for (int k = 0; k < np; k++) {
                uint8_t *t = ps[k].t;
                DWORD old;
                if (!VirtualProtect(t, 16, PAGE_EXECUTE_READWRITE, &old)) { done = false; continue; }
                uintptr_t al = (uintptr_t)t & ~(uintptr_t)7;
                uint64_t q = *(volatile uint64_t *)al;
                memcpy((uint8_t *)&q + ((uintptr_t)t - al), ps[k].b, 5);
                InterlockedExchange64((volatile LONG64 *)al, (LONG64)q);
                VirtualProtect(t, 16, old, &old);
                FlushInstructionCache(GetCurrentProcess(), t, 16);
            }
        }
        for (int i = 0; i < nh; i++) { if (g_hmSus[i]) ResumeThread(g_hmTh[i]); CloseHandle(g_hmTh[i]); }
        // ---- 다시 풂
        if (!busy) {
            if (!done) why = "보호 바꾸기 실패";
            return done;
        }
        Sleep(3);
    }
    why = "고칠 자리를 지나는 스레드가 계속 있음";
    return false;
}
static void HmInstall() {   // 건강 스레드에서 한 번
    if (g_hmState.load() != 0) return;
    g_hmCell = (HmTab *)VirtualAlloc(nullptr, sizeof(HmTab) * HK_N, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    g_hmBase = (HmTab *)VirtualAlloc(nullptr, sizeof(HmTab) * HK_N, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    g_hmOwn = (HmOwn *)VirtualAlloc(nullptr, sizeof(HmOwn) * kHmOwnN, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    static const char *kNm[7] = {"NtAllocateVirtualMemory", "NtFreeVirtualMemory", "NtAllocateVirtualMemoryEx", "NtMapViewOfSection", "NtMapViewOfSectionEx",
                                 "NtUnmapViewOfSection", "NtUnmapViewOfSectionEx"};
    static const char *kKo[7] = {"잡기", "풀기", "Ex 잡기", "매핑", "Ex 매핑", "매핑 풀기", "Ex 매핑 풀기"};
    void *fn[7] = {(void *)Hm_Avm, (void *)Hm_Fvm, (void *)Hm_AvmEx, (void *)Hm_Map, (void *)Hm_MapEx, (void *)Hm_Unmap, (void *)Hm_UnmapEx};
    if (!g_hmCell || !g_hmBase || !g_hmOwn || !nt) { g_hmState = -1; g_hmHow = "준비 실패 (표 메모리)"; LOG("14단계 점검: 메모리 걸기 %s", g_hmHow.c_str()); return; }
    HmPatch ps[7];
    int idx[7], np = 0;
    std::string skipped;
    for (int i = 0; i < 7; i++) {
        g_hmHk[i].name = kKo[i];
        uint8_t *t = (uint8_t *)GetProcAddress(nt, kNm[i]);
        if (!t) { skipped += std::string(" ") + kKo[i] + "(없음)"; continue; }
        if (!HmPrep(g_hmHk[i], t, fn[i], ps[np])) {
            if (i < 2) { g_hmState = -1; g_hmHow = std::string("준비 실패 — ") + kKo[i] + " " + g_hmHk[i].how; LOG("14단계 점검: 메모리 걸기 %s", g_hmHow.c_str()); return; }
            skipped += std::string(" ") + kKo[i] + "(" + g_hmHk[i].how + ")";
            continue;
        }
        idx[np++] = i;
    }
    for (int k = 0; k < np; k++) {
        void *tr = g_hmHk[idx[k]].tramp;
        switch (idx[k]) {
        case 0: o_hmAvm = (PFN_HmAvm)tr; break;
        case 1: o_hmFvm = (PFN_HmFvm)tr; break;
        case 2: o_hmAvmEx = (PFN_HmAvmEx)tr; break;
        case 3: o_hmMap = (PFN_HmMap)tr; break;
        case 4: o_hmMapEx = (PFN_HmMapEx)tr; break;
        case 5: o_hmUnmap = (PFN_HmUnmap)tr; break;
        case 6: o_hmUnmapEx = (PFN_HmUnmapEx)tr; break;
        }
    }
    std::string why;
    if (!HmPatchSafe(ps, np, why)) { g_hmState = -1; g_hmHow = "못 걺 — " + why; LOG("14단계 점검: 메모리 걸기 %s", g_hmHow.c_str()); return; }
    g_hmState = 1;
    g_hmHow = Fmt("걺 %d곳", np);
    for (int k = 0; k < np; k++) { g_hmHk[idx[k]].on = true; g_hmHow += std::string(" · ") + kKo[idx[k]] + " " + g_hmHk[idx[k]].how; }
    if (!skipped.empty()) g_hmHow += " · 안 건 것:" + skipped;
    LOG("14단계 점검: 메모리 %s", g_hmHow.c_str());
}

// ---- ① CPU·그래픽카드 사용률 (1초마다)
typedef LONG(WINAPI *PFN_PdhOpenQ)(LPCWSTR, DWORD_PTR, PDH_HQUERY *);
typedef LONG(WINAPI *PFN_PdhAddEn)(PDH_HQUERY, LPCWSTR, DWORD_PTR, PDH_HCOUNTER *);
typedef LONG(WINAPI *PFN_PdhColl)(PDH_HQUERY);
typedef LONG(WINAPI *PFN_PdhArr)(PDH_HCOUNTER, DWORD, LPDWORD, LPDWORD, PPDH_FMT_COUNTERVALUE_ITEM_W);
static PFN_PdhColl g_hcPdhColl = nullptr;
static PFN_PdhArr g_hcPdhArr = nullptr;
static PDH_HQUERY g_hcQ = nullptr;
static PDH_HCOUNTER g_hcCtr = nullptr;
static std::string g_hcGpuHow = "아직";
static void HcGpuInit() {
    HMODULE p = LoadLibraryW(L"pdh.dll");
    if (!p) { g_hcGpuHow = "pdh.dll 못 엶"; return; }
    auto op = (PFN_PdhOpenQ)GetProcAddress(p, "PdhOpenQueryW");
    auto ad = (PFN_PdhAddEn)GetProcAddress(p, "PdhAddEnglishCounterW");
    g_hcPdhColl = (PFN_PdhColl)GetProcAddress(p, "PdhCollectQueryData");
    g_hcPdhArr = (PFN_PdhArr)GetProcAddress(p, "PdhGetFormattedCounterArrayW");
    if (!op || !ad || !g_hcPdhColl || !g_hcPdhArr) { g_hcGpuHow = "pdh 함수 없음"; return; }
    LONG e = op(nullptr, 0, &g_hcQ);
    if (e) { g_hcGpuHow = Fmt("쿼리 못 엶 (%08lX)", (unsigned long)e); g_hcQ = nullptr; return; }
    e = ad(g_hcQ, L"\\GPU Engine(*)\\Utilization Percentage", 0, &g_hcCtr);
    if (e) { g_hcGpuHow = Fmt("그래픽카드 엔진 카운터 없음 (%08lX)", (unsigned long)e); g_hcCtr = nullptr; return; }
    g_hcPdhColl(g_hcQ);
    g_hcGpuHow = "읽음 (윈도우 성능 카운터 'GPU Engine')";
}
static std::vector<uint8_t> g_hcBuf;
static bool HcGpuRead(double &all, double &d3, double &our3d, std::string &topEng) {   // all = 엔진 종류별 합 가운데 가장 큰 값 (작업 관리자와 같은 셈)
    if (!g_hcQ || !g_hcCtr) return false;
    if (g_hcPdhColl(g_hcQ)) return false;
    DWORD sz = 0, cnt = 0;
    LONG e = g_hcPdhArr(g_hcCtr, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &sz, &cnt, nullptr);
    if (e != (LONG)PDH_MORE_DATA || !sz) return false;
    if (g_hcBuf.size() < sz) g_hcBuf.resize(sz + 4096);
    auto it = (PPDH_FMT_COUNTERVALUE_ITEM_W)g_hcBuf.data();
    e = g_hcPdhArr(g_hcCtr, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &sz, &cnt, it);
    if (e) return false;
    static const wchar_t *kEng[8] = {L"3D", L"Copy", L"Compute", L"VideoDecode", L"VideoEncode", L"VideoProcessing", L"Security", L"Graphics_1"};
    double sum[9] = {};
    DWORD me = GetCurrentProcessId();
    our3d = 0;
    for (DWORD i = 0; i < cnt; i++) {
        if (it[i].FmtValue.CStatus != PDH_CSTATUS_VALID_DATA && it[i].FmtValue.CStatus != PDH_CSTATUS_NEW_DATA) continue;
        const wchar_t *nm = it[i].szName;
        if (!nm) continue;
        double v = it[i].FmtValue.doubleValue;
        const wchar_t *et = wcsstr(nm, L"engtype_");
        int ei = 8;
        if (et) { et += 8; for (int k = 0; k < 8; k++) if (!_wcsicmp(et, kEng[k])) { ei = k; break; } }
        sum[ei] += v;
        if (ei == 0 && !wcsncmp(nm, L"pid_", 4) && wcstoul(nm + 4, nullptr, 10) == me) our3d += v;
    }
    int best = 0;
    for (int k = 1; k < 9; k++) if (sum[k] > sum[best]) best = k;
    all = std::min(100.0, sum[best]);
    d3 = std::min(100.0, sum[0]);
    our3d = std::min(100.0, our3d);
    topEng = best < 8 ? W2U(kEng[best]) : "그 밖";
    return true;
}
struct HcAcc { uint32_t n = 0, gn = 0, sysHi = 0, gpuHi = 0; double sys = 0, sysMx = 0, cores = 0, coresMx = 0, gpu = 0, gpuMx = 0, our = 0, ourMx = 0; };
static HcAcc g_hcAcc[2][3];   // [켬][하는 일 0 날짜 진행 1 순 처리 2 그 밖]
static uint32_t g_hcGpuTop[9];
struct HcPt { float sec, privMB, hookNetMB, gfxNetMB, mapNetMB, cpuAvg, gpuAvg, vramMB, sysvMB, d11MB, d12MB; int handles, threads, gdi, user; };
static IDXGIAdapter3 *g_hcA3 = nullptr;   // R34: 이 게임이 쓰는 그래픽 메모리 (그래픽카드 메모리·공유 시스템 메모리)
static std::vector<HcPt> g_hcPts;
static double g_hcMinSys = 0, g_hcMinGpu = 0;
static uint32_t g_hcMinN = 0, g_hcMinGn = 0;
static int HcThreadCount() {   // R34: 시스템 정보 한 번 묻기 (예전 스레드 목록 찍기의 매핑·풀기 부담 없앰)
    static NtThrBuf s_buf;
    static DWORD s_ids[4096];
    return ThreadIdsOfUs(s_buf, s_ids, 4096);
}
static double HcPrivMB() {
    PROCESS_MEMORY_COUNTERS_EX pm = {};
    pm.cb = sizeof(pm);
    return GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS *)&pm, sizeof(pm)) ? pm.PrivateUsage / 1048576.0 : 0.0;
}
static void HcPoint(double sec) {
    HcPt p;
    p.sec = (float)sec;
    p.privMB = (float)HcPrivMB();
    auto net = [](int k) { return g_hmBaseTaken ? (float)(((g_hmTot[k][0] - g_hmBaseTot[k][0]) - (g_hmTot[k][1] - g_hmBaseTot[k][1])) / 1048576.0) : 0.0f; };
    p.hookNetMB = net(HK_PRIV);
    p.gfxNetMB = net(HK_TEX) + net(HK_BUF);
    p.mapNetMB = net(HK_MAP);
    p.vramMB = p.sysvMB = -1;
    if (!g_hcA3 && g_L.adp && FAILED(g_L.adp->QueryInterface(__uuidof(IDXGIAdapter3), (void **)&g_hcA3))) g_hcA3 = nullptr;   // R35: 장치가 늦게 생겨도
    if (g_hcA3) {
        DXGI_QUERY_VIDEO_MEMORY_INFO li = {}, nl = {};
        if (SUCCEEDED(g_hcA3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &li))) p.vramMB = (float)(li.CurrentUsage / 1048576.0);
        if (SUCCEEDED(g_hcA3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &nl))) p.sysvMB = (float)(nl.CurrentUsage / 1048576.0);
    }
    p.d11MB = (float)HsNetMB(HS_D11TEX, HS_D11BUF);
    p.d12MB = (float)HsNetMB(HS_D12RES, HS_D12HEAP);
    DWORD hc = 0; GetProcessHandleCount(GetCurrentProcess(), &hc);
    p.handles = (int)hc;
    p.threads = HcThreadCount();
    p.gdi = (int)GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    p.user = (int)GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
    p.cpuAvg = g_hcMinN ? (float)(g_hcMinSys / g_hcMinN) : -1.0f;
    p.gpuAvg = g_hcMinGn ? (float)(g_hcMinGpu / g_hcMinGn) : -1.0f;
    g_hcMinSys = g_hcMinGpu = 0; g_hcMinN = g_hcMinGn = 0;
    AcquireSRWLockExclusive(&g_hcLock);
    if (g_hcPts.size() < 400) g_hcPts.push_back(p);
    ReleaseSRWLockExclusive(&g_hcLock);
}
static inline uint64_t HcFt(const FILETIME &f) { return ((uint64_t)f.dwHighDateTime << 32) | f.dwLowDateTime; }
static DWORD WINAPI HcThread(void *) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    {   // 시간 기준 (QueryThreadCycleTime 은 TSC 단위)
        int64_t q0 = Qpc(); uint64_t t0 = __rdtsc();
        Sleep(300);
        double ms = TicksMs(Qpc() - q0);
        if (ms > 100) g_hcTscPerMs = (double)(__rdtsc() - t0) / ms;
    }
    for (int i = 0; i < 100 && g_pfModN < 8; i++) Sleep(100);   // 표본 스레드가 모듈 목록을 채울 때까지
    HmRangesRefresh();
    HmInstall();
    HcGpuInit();
    if (g_L.adp && FAILED(g_L.adp->QueryInterface(__uuidof(IDXGIAdapter3), (void **)&g_hcA3))) g_hcA3 = nullptr;
    LOG("14단계 점검: 시간 기준 %.0f 회/ms · 그래픽카드 사용률 %s", g_hcTscPerMs.load(), g_hcGpuHow.c_str());
    int ncpu = (int)GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    if (ncpu <= 0) ncpu = 1;
    FILETIME a, b, c, d;
    GetSystemTimes(&a, &b, &c);
    uint64_t sIdle = HcFt(a), sKer = HcFt(b), sUsr = HcFt(c);
    GetProcessTimes(GetCurrentProcess(), &a, &b, &c, &d);
    uint64_t pK = HcFt(c), pU = HcFt(d);
    int64_t qLast = Qpc(), lastMin = 0;
    int tick = 0;
    for (;;) {
        Sleep(1000);
        tick++;
        if (tick % 5 == 0) HmRangesRefresh();
        int64_t q = Qpc();
        double wallMs = TicksMs(q - qLast);
        qLast = q;
        GetSystemTimes(&a, &b, &c);
        uint64_t i2 = HcFt(a), k2 = HcFt(b), u2 = HcFt(c);
        uint64_t dI = i2 - sIdle, dT = (k2 - sKer) + (u2 - sUsr);
        sIdle = i2; sKer = k2; sUsr = u2;
        double sys = dT ? 100.0 * (1.0 - (double)dI / dT) : 0.0;
        GetProcessTimes(GetCurrentProcess(), &a, &b, &c, &d);
        uint64_t k3 = HcFt(c), u3 = HcFt(d);
        double cores = wallMs > 1 ? ((k3 - pK) + (u3 - pU)) / 10000.0 / wallMs : 0.0;
        pK = k3; pU = u3;
        double gAll = -1, g3 = -1, gOur = -1;
        std::string top;
        bool gok = HcGpuRead(gAll, g3, gOur, top);
        if (!g_pfRunQpc) continue;   // 진행 시작 전(타이틀·불러오기)은 안 셈
        if (!g_hsBaseTaken) HsBaseline();   // R34: 그래픽 자원 만든 길 표 기준
        if (!g_hmBaseTaken && g_hmCell) {   // 진행 시작 때 찍어 둠 — 그 뒤 늘어난 것만 봄
            memcpy(g_hmBase, g_hmCell, sizeof(HmTab) * HK_N);
            for (int k = 0; k < HK_N; k++) { g_hmBaseTot[k][0] = g_hmTot[k][0]; g_hmBaseTot[k][1] = g_hmTot[k][1]; }
            g_hmBaseExBytes = g_hmExBytes;
            g_hmBasePrivMB = HcPrivMB();
            g_hmBaseSec = TicksMs(Qpc() - g_pfRunQpc) / 1000.0;
            g_hmBaseTaken = true;
            HmWalk(0, g_hmBaseSec);   // 메모리 지도 첫 장
        }
        {   // R33: 메모리 지도 — R34: 시험 중간과 끝나기 30초 전에 다시 찍어 처음과 비교 (한 번에 짧게 — 건강 스레드는 낮은 우선순위)
            static int s_walks = 0;
            double rs = TicksMs(q - g_pfRunQpc) / 1000.0;
            if (s_walks == 0 && rs >= g_pfRunLen / 2) { s_walks++; HmWalk(1, rs); }
            else if (s_walks == 1 && rs >= g_pfRunLen - 30.0) { s_walks++; HmWalk(2, rs); }
        }
        int on = (g_pfAB.load(std::memory_order_relaxed) & 3) == 3 ? 1 : 0;   // R43: 켬 = E10 켬
        int ph = g_pfPhaseNow.load(std::memory_order_relaxed);
        if (ph < 0 || ph > 2) ph = 2;
        AcquireSRWLockExclusive(&g_hcLock);
        HcAcc &A = g_hcAcc[on][ph];
        A.n++; A.sys += sys; A.sysMx = std::max(A.sysMx, sys); A.cores += cores; A.coresMx = std::max(A.coresMx, cores);
        if (sys >= 95.0) A.sysHi++;
        if (gok) {
            A.gn++; A.gpu += gAll; A.gpuMx = std::max(A.gpuMx, gAll); A.our += gOur; A.ourMx = std::max(A.ourMx, gOur);
            if (gAll >= 95.0) A.gpuHi++;
            static const char *kE[9] = {"3D", "Copy", "Compute", "VideoDecode", "VideoEncode", "VideoProcessing", "Security", "Graphics_1", "그 밖"};
            for (int k = 0; k < 9; k++) if (top == kE[k]) { g_hcGpuTop[k]++; break; }
        }
        ReleaseSRWLockExclusive(&g_hcLock);
        HtTick(wallMs / 1000.0);   // R35
        g_hcMinSys += sys; g_hcMinN++;
        if (gok) { g_hcMinGpu += gAll; g_hcMinGn++; }
        double run = TicksMs(q - g_pfRunQpc) / 1000.0;
        if (!lastMin || run - lastMin >= 60.0 || g_hcPts.empty()) { lastMin = (int64_t)run; if (!lastMin) lastMin = 1; HcPoint(run); }
    }
    return 0;
}
static void HcStart() {   // PfCtl — 자동 시험일 때만
    if (g_pfMode.load() != 2) return;
    g_hsQit = (PFN_NtQIT)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationThread");
    g_hs = (HsSig *)VirtualAlloc(nullptr, sizeof(HsSig) * kHsSigN, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    g_hmMapSig = (HmMapSig *)VirtualAlloc(nullptr, sizeof(HmMapSig) * kHmMapSigN, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    g_saMapFn = HmMapProbe;   // R35: Map 을 누가·어느 스레드에서
    g_saResFn = HrOnCreate;   // R33: 그래픽 그림·버퍼를 누가 만들고 안 지우나 (stutter.inc 의 만들기 감싸기 — 시험 때만 걸림) · R34: 만든 길 표·DX12 자원 포함
    HANDLE th = CreateThread(nullptr, 0, HcThread, nullptr, 0, nullptr);
    if (th) CloseHandle(th);
}

// ---- ④ 순 단계 몸통 CPU — engine.inc EngStepRun 이 부름 (성능 시험일 때만)
static std::atomic<uint64_t> g_pfSbN[kPfSteps][2], g_pfSbUs[kPfSteps][2], g_pfSbWallUs[kPfSteps][2], g_pfSbCyc[kPfSteps][2], g_pfSbAsync[kPfSteps][2];
static std::atomic<uint32_t> g_pfSbMxUs[kPfSteps][2];
struct PfLong { int16_t step, on, as, y; int8_t m, d; float sec, wallMs, bodyMs; uint64_t cyc; };
static PfLong g_pfLongs[128];
static std::atomic<int> g_pfLongN{0};
static void PfStepRec(int i, int64_t wallQ, int64_t bodyQ, uint64_t cyc, bool as) {
    if (i < 0 || i >= kPfSteps) return;
    int on = (g_pfAB.load(std::memory_order_relaxed) & 3) == 3 ? 1 : 0;   // R43
    double wallMs = TicksMs(wallQ), bodyMs = TicksMs(bodyQ);
    g_pfSbN[i][on].fetch_add(1, std::memory_order_relaxed);
    g_pfSbUs[i][on].fetch_add((uint64_t)(bodyMs * 1000.0), std::memory_order_relaxed);
    g_pfSbWallUs[i][on].fetch_add((uint64_t)(wallMs * 1000.0), std::memory_order_relaxed);
    g_pfSbCyc[i][on].fetch_add(cyc, std::memory_order_relaxed);
    if (as) g_pfSbAsync[i][on].fetch_add(1, std::memory_order_relaxed);
    uint32_t us = (uint32_t)std::min(bodyMs * 1000.0, 4.0e9), m = g_pfSbMxUs[i][on].load();
    while (us > m && !g_pfSbMxUs[i][on].compare_exchange_weak(m, us)) {}
    if (wallMs >= 300.0 && g_pfRunQpc) {
        int k = g_pfLongN.fetch_add(1);
        if (k < 128) {
            PfLong &L = g_pfLongs[k];
            L.step = (int16_t)i; L.on = (int16_t)on; L.as = as ? 1 : 0; L.y = 0; L.m = 0; L.d = 0;
            L.sec = (float)(TicksMs(Qpc() - g_pfRunQpc) / 1000.0); L.wallMs = (float)wallMs; L.bodyMs = (float)bodyMs; L.cyc = cyc;
            uintptr_t w = *(volatile uintptr_t *)(g_exeBase + 0x2780F60);
            if (w && PfReadable((void *)(w + 0x871E8), 8)) {
                uintptr_t g = *(volatile uintptr_t *)(w + 0x871E8);
                if (g && PfReadable((void *)(g + 0x34), 4)) { L.y = (int16_t)*(volatile uint16_t *)(g + 0x34); L.m = (int8_t)*(volatile uint8_t *)(g + 0x36); L.d = (int8_t)*(volatile uint8_t *)(g + 0x37); }
            }
        }
    }
}
static inline double HcCycMs(uint64_t cyc) { double t = g_hcTscPerMs.load(); return t > 0 ? cyc / t : -1.0; }
static std::string PfStepAbLine(int i) {   // 순 단계 줄 아래 — 켬 순·끔 순: 넘겨받기 포함 전체 / 몸통 / 그중 CPU
    if (i < 0 || i >= kPfSteps) return "";
    uint64_t n1 = g_pfSbN[i][1].load(), n0 = g_pfSbN[i][0].load();
    if (!n0 && !n1) return "";
    auto part = [&](int on, uint64_t n) {
        if (!n) return std::string("기록 없음");
        double cpu = HcCycMs(g_pfSbCyc[i][on].load());
        return Fmt("%llu번 (따로 %llu) 한 번 평균 전체 %.1fms · 몸통 %.1fms · 그중 CPU %s · 몸통 가장 김 %.0fms", (unsigned long long)n, (unsigned long long)g_pfSbAsync[i][on].load(),
                   g_pfSbWallUs[i][on].load() / 1000.0 / n, g_pfSbUs[i][on].load() / 1000.0 / n, cpu >= 0 ? Fmt("%.1fms", cpu / n).c_str() : "?", g_pfSbMxUs[i][on].load() / 1000.0);
    };
    return "      켬 순 " + part(1, n1) + "\r\n      끔 순 " + part(0, n0) + "\r\n";
}
static std::string PfLongReport() {
    std::string r = "\r\n[오래 걸린 순 단계 — 300ms 넘은 것 (진행 시작 뒤): 전체(따로 하기 넘겨받기 포함) / 몸통 / 그중 CPU → 계산인지 기다림인지]\r\n";
    int n = std::min(g_pfLongN.load(), 128);
    if (!n) return r + "  · 없음\r\n";
    std::vector<int> ix;
    for (int i = 0; i < n; i++) ix.push_back(i);
    std::sort(ix.begin(), ix.end(), [](int a, int b) { return g_pfLongs[a].wallMs > g_pfLongs[b].wallMs; });
    for (size_t k = 0; k < ix.size() && k < 40; k++) {
        const PfLong &L = g_pfLongs[ix[k]];
        double cpu = HcCycMs(L.cyc);
        const char *v = cpu < 0 ? "?" : (L.bodyMs > 0 && cpu < L.bodyMs * 0.3) ? "대부분 기다림 (알림 창·대화 등)" : (L.bodyMs > 0 && cpu > L.bodyMs * 0.7) ? "대부분 계산" : "계산·기다림 섞임";
        r += Fmt("  · %.0f초 %d년 %d월 %d일 단계 %d (FUN_%09llX) %s·%s: 전체 %.0fms / 몸통 %.0fms / CPU %s → %s%s\r\n", L.sec, L.y, L.m, L.d, L.step,
                 (unsigned long long)(0x140000000ull + ((uintptr_t)g_pfStepOrig[L.step] - g_exeBase)), L.on ? "켬 순" : "끔 순", L.as ? "따로" : "화면 줄에서", L.wallMs, L.bodyMs,
                 cpu >= 0 ? Fmt("%.0fms", cpu).c_str() : "?", v, (L.wallMs > L.bodyMs * 1.5 && L.wallMs - L.bodyMs > 100) ? " · 몸통 밖(넘겨받기) 기다림 큼" : "");
    }
    if (g_pfLongN.load() > 128) r += Fmt("  · (그 밖 %d번은 표가 차서 못 적음)\r\n", g_pfLongN.load() - 128);
    return r;
}

// ---- R34 보고서: 그래픽 자원 만든 길 · 이름 없는 코드 풀이 · 스레드 시작 자리
static bool HsIsRuntime(int mi) {   // 그래픽 API 층 (만든 '주인'이 아니라 지나가는 길) — 윈도우 폴더의 것만
    if (mi < 0 || mi >= g_pfModN || !g_pfMods[mi].sys) return false;
    const char *n = g_pfMods[mi].name;
    return !_stricmp(n, "d3d11.dll") || !_stricmp(n, "d3d12.dll") || !_stricmp(n, "d3d12core.dll") || !_stricmp(n, "dxgi.dll") || !_stricmp(n, "d3d11on12.dll") ||
           !_stricmp(n, "ntdll.dll") || !_stricmp(n, "kernelbase.dll") || !_stricmp(n, "kernel32.dll");
}
static std::string HsAddr(uintptr_t a) {   // 모듈+자리, 목록 밖 모듈도 윈도우에 물어 이름을 댐, 아니면 '이름 없음 주소'
    int mi = PfModOf(a);
    if (mi >= 0) return Fmt("%s+0x%llX", g_pfMods[mi].name, (unsigned long long)(a - g_pfMods[mi].lo));
    HMODULE h = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)a, &h) && h) {
        wchar_t p[MAX_PATH] = {};
        GetModuleFileNameW(h, p, MAX_PATH);
        const wchar_t *b = wcsrchr(p, L'\\');
        return Fmt("%s+0x%llX(목록 밖 모듈)", W2U(b ? b + 1 : p).c_str(), (unsigned long long)(a - (uintptr_t)h));
    }
    return Fmt("이름 없음 %012llX", (unsigned long long)a);
}
static std::string HsModOnly(uintptr_t a) {
    int mi = PfModOf(a);
    if (mi >= 0) return g_pfMods[mi].name;
    std::string s = HsAddr(a);
    size_t k = s.find('+');
    if (s.rfind("이름 없음", 0) == 0) {
        MEMORY_BASIC_INFORMATION mb;
        if (VirtualQuery((void *)a, &mb, sizeof(mb))) return Fmt("이름 없는 코드(덩어리 %012llX)", (unsigned long long)(uintptr_t)mb.AllocationBase);
        return s;
    }
    return k == std::string::npos ? s : s.substr(0, k);
}
static std::string HsDescribeBlock(uintptr_t ab, const std::vector<std::pair<uintptr_t, std::string>> &pts) {   // 이름 없는 코드가 사는 덩어리 하나
    std::string r;
    MEMORY_BASIC_INFORMATION mb;
    if (!VirtualQuery((void *)ab, &mb, sizeof(mb)) || mb.State == MEM_FREE) return Fmt("  · 덩어리 %012llX: 지금은 풀려 없음\r\n", (unsigned long long)ab);
    uint64_t total = 0, exec = 0;
    uintptr_t p = ab;
    for (int i = 0; i < 512; i++) {
        MEMORY_BASIC_INFORMATION m2;
        if (!VirtualQuery((void *)p, &m2, sizeof(m2)) || (uintptr_t)m2.AllocationBase != ab) break;
        total += m2.RegionSize;
        if (m2.State == MEM_COMMIT && (m2.Protect & 0xF0)) exec += m2.RegionSize;
        p = (uintptr_t)m2.BaseAddress + m2.RegionSize;
    }
    const char *ty = mb.Type == MEM_PRIVATE ? "개인 메모리" : mb.Type == MEM_MAPPED ? "매핑" : mb.Type == MEM_IMAGE ? "이미지(DLL 꼴 — 모듈 목록엔 없음)" : "?";
    r += Fmt("  · 덩어리 %012llX: %s, 크기 %.1fKB (그중 실행 가능 %.1fKB), 처음 보호 0x%lX\r\n", (unsigned long long)ab, ty, total / 1024.0, exec / 1024.0, (unsigned long)mb.AllocationProtect);
    wchar_t fn[MAX_PATH] = {};
    if (K32GetMappedFileNameW(GetCurrentProcess(), (void *)ab, fn, MAX_PATH)) r += "    파일: " + W2U(fn) + "\r\n";
    if (Readable((void *)ab, 0x400) && *(const uint16_t *)ab == 0x5A4D) {
        int32_t lf = *(const int32_t *)(ab + 0x3C);
        if (lf > 0 && lf < 0x380 && *(const uint32_t *)(ab + lf) == 0x4550) {
            auto nt = (const IMAGE_NT_HEADERS64 *)(ab + lf);
            std::string ex;
            const IMAGE_DATA_DIRECTORY &dd = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
            if (dd.VirtualAddress && dd.Size && Readable((void *)(ab + dd.VirtualAddress), sizeof(IMAGE_EXPORT_DIRECTORY))) {
                auto ed = (const IMAGE_EXPORT_DIRECTORY *)(ab + dd.VirtualAddress);
                if (ed->Name && Readable((void *)(ab + ed->Name), 64)) { char nm[65] = {}; memcpy(nm, (const void *)(ab + ed->Name), 64); ex = nm; }
            }
            r += Fmt("    맨 앞이 DLL 모양(MZ·PE) → 모듈 목록에 안 올리고 올린 DLL: 내보내기 이름 '%s', 만든 시각표 0x%08lX, 크기 0x%lX, 구역 %u개 (디스크 DLL 과 견줄 값)\r\n", ex.empty() ? "없음" : ex.c_str(),
                     (unsigned long)nt->FileHeader.TimeDateStamp, (unsigned long)nt->OptionalHeader.SizeOfImage, (unsigned)nt->FileHeader.NumberOfSections);
        }
    }
    int a = kHmNF, b = kHmNF;
    auto mn = [](int i) -> std::string { return i >= 0 && i < kHmNF && i < g_pfModN ? std::string(g_pfMods[i].name) : std::string("(모름)"); };
    if (HmOwnGet(ab, a, b)) r += "    잡은 쪽 (걸기 뒤에 잡음): " + mn(a) + " ← " + mn(b) + "\r\n";
    LONG ne = std::min<LONG>((LONG)g_hmExecN, 512);
    for (LONG i = 0; i < ne; i++) if (g_hmExec[i].base == ab) r += Fmt("    실행 권한으로 잡음 (%.0f초, %.1fKB, 보호 0x%X): %s ← %s\r\n", g_hmExec[i].sec, g_hmExec[i].size / 1024.0, g_hmExec[i].prot, mn(g_hmExec[i].a).c_str(), mn(g_hmExec[i].b).c_str());
    for (auto &pt : pts) {
        uintptr_t x = pt.first;
        r += Fmt("    · %012llX (덩어리 +0x%llX) — %s\r\n", (unsigned long long)x, (unsigned long long)(x - ab), pt.second.c_str());
        if (Readable((void *)(x - 16), 48)) {
            const uint8_t *q = (const uint8_t *)(x - 16);
            std::string hx;
            for (int i = 0; i < 48; i++) hx += Fmt(i == 16 ? "|%02X" : " %02X", q[i]);
            r += "      바이트(앞 16 | 뒤 32):" + hx + "\r\n";
            if (q[11] == 0xE8) { uintptr_t tg = x + *(const int32_t *)(q + 12); r += "      바로 앞 명령: call " + HsAddr(tg) + "\r\n"; }
            else if (q[10] == 0xFF && q[11] == 0x15) { uintptr_t slot = x + *(const int32_t *)(q + 12); if (Readable((void *)slot, 8)) r += "      바로 앞 명령: call [" + HsAddr(*(const uintptr_t *)slot) + "]\r\n"; }
            // 뒤 32바이트 안의 jmp [rip+0] / mov rax,imm64 — 걸기 조각이면 어디로 가는지
            for (int i = 16; i + 14 <= 48; i++) {
                if (q[i] == 0xFF && q[i + 1] == 0x25 && *(const int32_t *)(q + i + 2) == 0 && i + 14 <= 48) { r += "      그 뒤 jmp → " + HsAddr(*(const uintptr_t *)(q + i + 6)) + "\r\n"; break; }
                if (q[i] == 0x48 && q[i + 1] == 0xB8 && i + 10 <= 48) { uintptr_t v = *(const uintptr_t *)(q + i + 2); if (PfModOf(v) >= 0) { r += "      그 뒤 mov rax → " + HsAddr(v) + "\r\n"; break; } }
            }
        }
        uintptr_t pg = x & ~(uintptr_t)0xFFF;
        if (Readable((void *)pg, 4096)) {
            std::map<int, int> refs;
            for (int i = 0; i + 8 <= 4096; i += 8) { int m = PfModOf(*(const uintptr_t *)(pg + i)); if (m >= 0) refs[m]++; }
            std::vector<std::pair<int, int>> v;
            for (auto &kv : refs) v.push_back({kv.second, kv.first});
            std::sort(v.rbegin(), v.rend());
            std::string s;
            for (size_t i = 0; i < v.size() && i < 4; i++) s += Fmt(" %s %d개", g_pfMods[v[i].second].name, v[i].first);
            if (!s.empty()) r += "      그 쪽(4KB) 안에 적힌 모듈 주소:" + s + "\r\n";
        }
    }
    return r;
}
static std::string HsDscStr(int kind, const HsDsc &d) {
    if (kind == HS_D11TEX) return Fmt("%ux%u 형식%u 밉%u 배열%u 묶기0x%X 기타0x%X 쓰임%u", d.w, d.h, d.fmt, d.mips, d.arr, d.bind, d.misc, d.use);
    if (kind == HS_D11BUF) return Fmt("%.1fKB 묶기0x%X 기타0x%X 쓰임%u", d.w / 1024.0, d.bind, d.misc, d.use);
    if (kind == HS_D12HEAP) return Fmt("%.1fMB 힙종류%u 깃발0x%X", d.w / 1024.0, d.use, d.misc);
    return d.misc == 1 ? Fmt("버퍼 %.1fKB 힙종류%u 깃발0x%X", d.w / 1024.0, d.use, d.bind) : Fmt("%ux%u 형식%u 밉%u 깊이·배열%u 깃발0x%X 차원%u 힙종류%u", d.w, d.h, d.fmt, d.mips, d.arr, d.bind, d.misc, d.use);
}
static std::string HsReport() {
    std::string r = Fmt("\r\n[그래픽 자원을 누가 만드나 (R34) — 만든 길 전부(윈도우 DLL 포함)·스레드 시작 자리·모양 · DX12 걸기: %s]\r\n", g_saD12How.c_str());
    r += Fmt("  · 모듈 목록 %d개 (한도 %d)%s\r\n", g_pfModN, kPfModMax, g_pfModCapHit.load() ? " — 한도를 넘은 모듈이 있음: 그 코드는 이름을 윈도우에 따로 물어 댐" : "");
    if (!g_hs) return r + "  · 표를 못 만듦\r\n";
    if (!g_hsBaseTaken) return r + "  · 진행이 시작되지 않아 기준을 못 찍음\r\n";
    for (int k = 0; k < HS_K; k++) {
        double mk = (g_hsTot[k][0] - g_hsBaseTot[k][0]) / 1048576.0, dl = (g_hsTot[k][1] - g_hsBaseTot[k][1]) / 1048576.0;
        long cn = g_hsCnt[k][0] - g_hsBaseCnt[k][0], dn = g_hsCnt[k][1] - g_hsBaseCnt[k][1];
        r += Fmt("  · %s: 만듦 %ld번 %.0fMB · 지움 %ld번 %.0fMB · 남은 것 %+.0fMB\r\n", kHsKind[k], cn, mk, dn, dl, mk - dl);
    }
    if (g_hsFull) r += Fmt("  · 표가 차서 못 적은 만들기 %ld번\r\n", (long)g_hsFull);
    if (g_hrNoTrack) r += Fmt("  · 지워질 때 알림을 못 붙인 것 %ld개\r\n", (long)g_hrNoTrack);
    // 만든 길별 (진행 시작 뒤)
    struct Row { int i; int64_t net, cb, db; long cn, dn; };
    std::vector<Row> rows;
    AcquireSRWLockShared(&g_hsLock);
    for (int i = 0; i < kHsSigN; i++) {
        const HsSig &s = g_hs[i];
        if (!s.key) continue;
        int64_t cb = s.cb - s.bcb, db = s.db - s.bdb;
        long cn = s.cn - s.bcn, dn = s.dn - s.bdn;
        if (!cn && !dn) continue;
        rows.push_back({i, cb - db, cb, db, cn, dn});
    }
    ReleaseSRWLockShared(&g_hsLock);
    // 주인별 합 — 주인 = 부른 길에서 그래픽 API 층(윈도우 d3d11·d3d12·dxgi) 다음 첫 모듈 (이름 없는 코드면 그 덩어리)
    auto ownerOf = [&](const HsSig &s) -> std::string {
        std::string o, o2;
        for (int f = 0; f < s.nf; f++) {
            int mi = PfModOf(s.pc[f]);
            if (mi >= 0 && HsIsRuntime(mi)) continue;
            std::string m = HsModOnly(s.pc[f]);
            if (o.empty()) o = m;
            else if (m != o) { o2 = m; break; }
        }
        if (o.empty()) o = s.nf ? "(그래픽 API 층 안에서 끝남)" : "(부른 길 없음)";
        return o2.empty() ? o : o + " ← " + o2;
    };
    std::map<std::string, Row> own;
    for (auto &x : rows) { Row &o = own[ownerOf(g_hs[x.i])]; o.net += x.net; o.cb += x.cb; o.db += x.db; o.cn += x.cn; o.dn += x.dn; }
    std::vector<std::pair<std::string, Row>> ov(own.begin(), own.end());
    std::sort(ov.begin(), ov.end(), [](const std::pair<std::string, Row> &a, const std::pair<std::string, Row> &b) { return a.second.net > b.second.net; });
    r += "  주인별 (만든 쪽 ← 그걸 부른 쪽) — 남은 것 큰 순:\r\n";
    for (size_t i = 0; i < ov.size() && i < 20; i++)
        r += Fmt("  · %s: 남은 것 %+.1fMB (만듦 %ld번 %.1fMB · 지움 %ld번 %.1fMB)\r\n", ov[i].first.c_str(), ov[i].second.net / 1048576.0, ov[i].second.cn, ov[i].second.cb / 1048576.0, ov[i].second.dn,
                 ov[i].second.db / 1048576.0);
    std::sort(rows.begin(), rows.end(), [](const Row &a, const Row &b) { return a.net > b.net; });
    r += "  만든 길별 — 남은 것 큰 순 25개:\r\n";
    std::map<uintptr_t, std::vector<std::pair<uintptr_t, std::string>>> unnamed;   // 덩어리 → (주소, 어디서 봤나)
    auto noteUnnamed = [&](uintptr_t a, const std::string &where) {
        if (!a || PfModOf(a) >= 0) return;
        if (HsAddr(a).rfind("이름 없음", 0) != 0) return;
        MEMORY_BASIC_INFORMATION mb;
        uintptr_t ab = VirtualQuery((void *)a, &mb, sizeof(mb)) ? (uintptr_t)mb.AllocationBase : a;
        auto &v = unnamed[ab];
        for (auto &e : v) if (e.first == a) return;
        if (v.size() < 8) v.push_back({a, where});
    };
    static const char *kRole[3] = {"다른 스레드", "게임 계산 줄", "그리기 줄"};
    for (size_t k = 0; k < rows.size() && k < 25; k++) {
        const Row &x = rows[k];
        const HsSig &s = g_hs[x.i];
        r += Fmt("  · [%s] 남은 것 %+.1fMB · 만듦 %ld번 %.1fMB · 지움 %ld번 %.1fMB · 처음 %.0f초 · 마지막 %.0f초 · %s (시작 %s)\r\n", kHsKind[s.kind], x.net / 1048576.0, x.cn, x.cb / 1048576.0, x.dn,
                 x.db / 1048576.0, s.t0, s.t1, kRole[s.role < 3 ? s.role : 0], s.thStart ? HsAddr(s.thStart).c_str() : "?");
        std::string path;
        for (int f = 0; f < s.nf; f++) path += (f ? " ← " : "") + HsAddr(s.pc[f]);
        if (s.unnamedAt != 255) path += " (여기서 되감기 멈춤 — 함수표 없는 코드)";
        r += "      부른 길: " + (path.empty() ? std::string("(없음)") : path) + "\r\n";
        std::string ms;
        for (int i = 0; i < s.nm; i++) ms += (i ? ", " : "") + std::string(s.mods[i] >= 0 && s.mods[i] < g_pfModN ? g_pfMods[s.mods[i]].name : "?");
        if (!ms.empty()) r += "      스택에 보인 모듈: " + ms + "\r\n";
        std::string ds;
        for (int i = 0; i < 4; i++) if (s.dsc[i].n) ds += (i ? " / " : "") + HsDscStr(s.kind, s.dsc[i]) + Fmt(" ×%u", s.dsc[i].n);
        if (s.dscOther) ds += Fmt(" / 그 밖 모양 %u번", s.dscOther);
        if (!ds.empty()) r += "      모양: " + ds + "\r\n";
        int lastM = 0;
        for (int m = 0; m < kHsMin; m++) if (s.perMin[m]) lastM = m;
        std::string pm;
        for (int m = 0; m <= lastM; m++) pm += Fmt(" %u", s.perMin[m]);
        r += "      분마다 만든 수:" + pm + "\r\n";
        if (s.unnamedAt != 255) noteUnnamed(s.pc[s.unnamedAt], Fmt("그래픽 자원 만든 길 (%s %+.0fMB)", kHsKind[s.kind], x.net / 1048576.0));
        noteUnnamed(s.thStart, "그래픽 자원 만든 스레드의 시작 자리");
    }
    {   // R35: 만든 수 많은 길 (지운 것 포함 — 만들었다 지우기를 되풀이하는 쪽)
        std::vector<Row> rc = rows;
        std::sort(rc.begin(), rc.end(), [](const Row &a, const Row &b) { return a.cn > b.cn; });
        r += "  만든 수 많은 길 (만들었다 지우기 되풀이 — 지운 것 포함) 8개:\r\n";
        for (size_t k = 0; k < rc.size() && k < 8; k++) {
            const HsSig &s = g_hs[rc[k].i];
            std::string path;
            for (int f = 0; f < s.nf; f++) path += (f ? " ← " : "") + HsAddr(s.pc[f]);
            std::string ds;
            for (int i = 0; i < 4; i++) if (s.dsc[i].n) ds += (i ? " / " : "") + HsDscStr(s.kind, s.dsc[i]) + Fmt(" ×%u", s.dsc[i].n);
            r += Fmt("  · [%s] 만듦 %ld번 %.0fMB · 지움 %ld번 · 1초에 %.0f번 · %s (시작 %s)\r\n      부른 길: %s\r\n      모양: %s\r\n", kHsKind[s.kind], rc[k].cn, rc[k].cb / 1048576.0, rc[k].dn,
                     g_pfRunLen > 0 ? rc[k].cn / g_pfRunLen : 0.0, kRole[s.role < 3 ? s.role : 0], s.thStart ? HsAddr(s.thStart).c_str() : "?", path.c_str(), ds.c_str());
        }
    }
    // 메모리 확인을 많이 부른 이름 없는 코드 (perf.inc 표본) · 스레드 시작 자리
    for (int i = 0; i < g_pfQvmN; i++) if (g_pfQvm[i].raw) noteUnnamed(g_pfQvm[i].raw, Fmt("메모리 확인(VirtualQuery)을 부른 자리 — 표본 %u", g_pfQvm[i].n[PF_LOGIC] + g_pfQvm[i].n[PF_RENDER] + g_pfQvm[i].n[PF_OTHER]));
    {
        struct TG { int n = 0; double cpu = 0; int alive = 0; };
        std::map<std::string, TG> tg;
        for (int i = 0; i < g_pfThrN; i++) {
            const PfThr &th = g_pfThr[i];
            std::string m = th.start ? HsModOnly(th.start) : std::string("?");
            TG &g = tg[m];
            g.n++; g.cpu += (th.cpuLast - th.cpu0) / 1e7; if (th.alive) g.alive++;
            if (th.start) noteUnnamed(th.start, Fmt("스레드 %lu 의 시작 자리 (CPU %.1f초)", (unsigned long)th.tid, (th.cpuLast - th.cpu0) / 1e7));
        }
        std::vector<std::pair<std::string, TG>> v(tg.begin(), tg.end());
        std::sort(v.begin(), v.end(), [](const std::pair<std::string, TG> &a, const std::pair<std::string, TG> &b) { return a.second.cpu > b.second.cpu; });
        r += "\r\n[스레드를 시작한 모듈 (측정 시작 뒤 본 스레드 — CPU 많이 쓴 순)]\r\n";
        for (auto &e : v) r += Fmt("  · %s: 스레드 %d개 (지금 %d개) · CPU %.1f초\r\n", e.first.c_str(), e.second.n, e.second.alive, e.second.cpu);
    }
    {   // R35: Map 을 누가·어느 스레드에서
        static const char *kMt[6] = {"", "읽기", "쓰기", "읽고쓰기", "버리고 쓰기", "덮어쓰지 않고 쓰기"};
        r += Fmt("\r\n[그래픽 메모리 열기(Map)를 누가·어느 스레드에서 (R35) — 측정 %.0f초]\r\n", g_pfRunLen);
        struct TR { int i; int64_t n, us; };
        std::vector<TR> tv;
        int64_t allN = 0, allUs = 0;
        for (int i = 0; i < kHmMapThrN; i++) if (g_hmMapThr[i].tid && g_hmMapThr[i].n) { tv.push_back({i, g_hmMapThr[i].n, g_hmMapThr[i].us}); allN += g_hmMapThr[i].n; allUs += g_hmMapThr[i].us; }
        std::sort(tv.begin(), tv.end(), [](const TR &a, const TR &b) { return a.us > b.us; });
        r += Fmt("  · 모두 %lld번, 합 %.1f초 (게임을 켠 뒤부터)\r\n", (long long)allN, allUs / 1e6);
        for (int a = 0; a < 4; a++) {   // R38: 번갈아 4가지별 — 넘기는 줄(E10) · 그 밖 스레드의 기다릴 수 있는 Map(E11: 게임 계산 줄의 지도 겹침 잠그기)
            if (!g_hmMapRend[a][0] && !g_hmMapOther[a][0]) continue;
            r += Fmt("  · %s — 넘기는 줄: %lld번 · 합 %.1f초 · 5ms 넘음 %lld번 | 그 밖 스레드 읽기·쓰기 Map: %lld번 · 합 %.1f초 · 한 번 %.2fms · 5ms 넘음 %lld번\r\n", kPfAbName[a],
                     (long long)g_hmMapRend[a][0], g_hmMapRend[a][1] / 1e6, (long long)g_hmMapRend[a][2],
                     (long long)g_hmMapOther[a][0], g_hmMapOther[a][1] / 1e6, g_hmMapOther[a][0] ? g_hmMapOther[a][1] / 1000.0 / g_hmMapOther[a][0] : 0.0, (long long)g_hmMapOther[a][2]);
        }
        uint32_t lt = g_pfLogicTid.load(), pt = g_pfRenderTid.load();
        for (size_t k = 0; k < tv.size() && k < 12; k++) {
            const HmMapThr &e = g_hmMapThr[tv[k].i];
            std::string ty;
            for (int j = 1; j <= 5; j++) if (e.ty[j]) ty += Fmt(" %s %lld", kMt[j], (long long)e.ty[j]);
            r += Fmt("  · 스레드 %ld%s (시작 %s): %lld번 · 합 %.1f초 · 한 번 %.3fms · 1ms 넘음 %lld · 5ms 넘음 %lld ·%s\r\n", (long)e.tid,
                     (uint32_t)e.tid == pt ? " 넘기는 줄" : (uint32_t)e.tid == lt ? " 게임 계산 줄" : "", e.start ? HsAddr(e.start).c_str() : "?", (long long)e.n, e.us / 1e6,
                     e.n ? e.us / 1000.0 / e.n : 0.0, (long long)e.o1, (long long)e.o5, ty.c_str());
        }
        if (g_hmMapSig) {
            std::vector<int> ix;
            AcquireSRWLockShared(&g_hmMapLock);
            for (int i = 0; i < kHmMapSigN; i++) if (g_hmMapSig[i].key) ix.push_back(i);
            ReleaseSRWLockShared(&g_hmMapLock);
            std::sort(ix.begin(), ix.end(), [](int a, int b) { return g_hmMapSig[a].ms > g_hmMapSig[b].ms; });
            r += Fmt("  부른 길별 (스레드마다 %d번에 1번 본 것 — 시간 큰 순 15개, 횟수·시간은 본 것만):\r\n", kHmMapEvery);
            for (size_t k = 0; k < ix.size() && k < 15; k++) {
                const HmMapSig &s = g_hmMapSig[ix[k]];
                std::string path, ty;
                for (int f = 0; f < s.nf; f++) path += (f ? " ← " : "") + HsAddr(s.pc[f]);
                for (int j = 1; j <= 5; j++) if (s.ty[j]) ty += Fmt(" %s %llu", kMt[j], (unsigned long long)s.ty[j]);
                r += Fmt("  · 본 것 %llu번 · %.1fms (한 번 %.3fms) · 스레드 %lu%s%s · 버퍼 %llu 그림 %llu · 한 번 평균 %.1fKB · 동적 %llu 스테이징 %llu ·%s\r\n      부른 길: %s\r\n",
                         (unsigned long long)s.n, s.ms, s.n ? s.ms / s.n : 0.0, (unsigned long)s.tid, s.role == 2 ? " 넘기는 줄" : s.role == 1 ? " 게임 계산 줄" : "", s.deferred ? " (지연 문맥)" : "",
                         (unsigned long long)s.buf, (unsigned long long)s.tex, s.n ? s.bytes / 1024.0 / s.n : 0.0, (unsigned long long)s.dyn, (unsigned long long)s.stg, ty.c_str(), path.c_str());
                if (s.un != 255) noteUnnamed(s.pc[s.un], "Map 부른 길");
            }
            if (g_hmMapSigFull) r += Fmt("  · 표가 차서 못 적은 것 %ld번\r\n", (long)g_hmMapSigFull);
        }
        r += "\r\n[부대 수 구간별 스레드 CPU (R35) — 부대가 늘 때 무엇이 무거워지나, 한 코어 = 100%]\r\n";
        static const char *kBk[4] = {"부대 0~49", "부대 50~99", "부대 100~149", "부대 150 이상"};
        AcquireSRWLockShared(&g_hcLock);
        for (int b = 0; b < 4; b++) {
            if (g_htSec[b] < 5) continue;
            std::string s;
            for (int k = 0; k < HT_N; k++) s += Fmt(" · %s %.0f%%", kHtName[k], 100.0 * g_htCpu[b][k] / g_htSec[b]);
            r += Fmt("  · %s (%.0f초):%s · Map 1초에 %.0f번·%.0fms\r\n", kBk[b], g_htSec[b], s.c_str(), g_htMap[b][0] / g_htSec[b], g_htMap[b][1] / g_htSec[b]);
        }
        ReleaseSRWLockShared(&g_hcLock);
    }
    r += "\r\n[이름 없는 코드 풀이 (R34) — DLL 파일 이름이 없는 코드가 어디 사나: 덩어리 모양·파일·DLL 머리·바이트·그 안에 적힌 모듈 주소]\r\n";
    if (unnamed.empty()) r += "  · 없음 — 모든 자리가 DLL 이름으로 풀림\r\n";
    for (auto &kv : unnamed) r += HsDescribeBlock(kv.first, kv.second);
    LONG ne = std::min<LONG>((LONG)g_hmExecN, 512);
    if (ne) {
        auto mn = [](int i) -> std::string { return i >= 0 && i < kHmNF && i < g_pfModN ? std::string(g_pfMods[i].name) : std::string("(모름)"); };
        r += Fmt("  실행 권한으로 새로 잡은 메모리 (걸기 뒤, %ld번 — 앞 20개):\r\n", (long)g_hmExecN);
        for (LONG i = 0; i < ne && i < 20; i++)
            r += Fmt("  · %.0f초 %012llX %.1fKB 보호 0x%X: %s ← %s\r\n", g_hmExec[i].sec, (unsigned long long)g_hmExec[i].base, g_hmExec[i].size / 1024.0, g_hmExec[i].prot, mn(g_hmExec[i].a).c_str(),
                     mn(g_hmExec[i].b).c_str());
    }
    return r;
}
// ---- 보고서
static std::string HcReport() {
    std::string r = "\r\n[오래 돌릴 때 위험 점검 (R32) — CPU·그래픽카드 부하 · 계속 늘어나는 것 · 메모리를 누가 늘리나]\r\n";
    HcAcc acc[2][3];
    std::vector<HcPt> pts;
    uint32_t top[9];
    AcquireSRWLockShared(&g_hcLock);
    for (int o = 0; o < 2; o++) for (int p = 0; p < 3; p++) acc[o][p] = g_hcAcc[o][p];
    pts = g_hcPts;
    memcpy(top, g_hcGpuTop, sizeof(top));
    ReleaseSRWLockShared(&g_hcLock);
    r += Fmt("  CPU·그래픽카드 사용률 (1초마다, 진행 시작 뒤) — 평균 / 가장 높은 1초 / 95%% 넘은 초 · 그래픽카드 %s\r\n", g_hcGpuHow.c_str());
    static const char *kPh[3] = {"날짜 진행", "순 처리", "그 밖(차례 화면 등)"};
    for (int o = 1; o >= 0; o--) {
        for (int p = 0; p < 3; p++) {
            const HcAcc &A = acc[o][p];
            if (!A.n) continue;
            r += Fmt("  · %s — %s (%u초): CPU 컴퓨터 전체 %.0f%% / %.0f%% / %u초 · 이 게임 %.1f코어 (가장 많음 %.1f)", o ? "E10 켬 순" : "E10 끔 순", kPh[p], A.n, A.sys / A.n, A.sysMx, A.sysHi,
                     A.cores / A.n, A.coresMx);
            if (A.gn) r += Fmt(" · 그래픽카드 전체 %.0f%% / %.0f%% / %u초 · 그중 이 게임 3D %.0f%% (가장 많음 %.0f%%)", A.gpu / A.gn, A.gpuMx, A.gpuHi, A.our / A.gn, A.ourMx);
            else r += " · 그래픽카드 기록 없음";
            r += "\r\n";
        }
    }
    {
        static const char *kE[9] = {"3D", "복사", "계산", "영상 풀기", "영상 묶기", "영상 처리", "보안", "그래픽 1", "그 밖"};
        std::string t;
        for (int k = 0; k < 9; k++) if (top[k]) t += Fmt(" %s %u초", kE[k], top[k]);
        if (!t.empty()) r += "  · 그래픽카드에서 가장 바빴던 엔진:" + t + "\r\n";
    }
    r += Fmt("  · 참고: 이 CPU 에는 측정 장치(2ms 표본 스레드)가 쓰는 몫이 켬·끔 똑같이 들어 있음 · 논리 프로세서 %d개\r\n", (int)GetActiveProcessorCount(ALL_PROCESSOR_GROUPS));
    r += "  1분마다 (진행 시작 뒤): 커밋 / 걸어서 본 개인 메모리 순증 / DX11 그림·버퍼 순증 / DX12 자원·묶음 순증 / 그래픽카드 메모리 사용 / 공유 시스템 메모리 사용 / 매핑 순증 / 핸들 / 스레드 / GDI / USER / 그 1분 CPU·그래픽카드 평균\r\n";
    for (auto &p : pts)
        r += Fmt("  · %5.0f초  커밋 %6.0fMB / 개인 %+5.0fMB / DX11 %+6.0fMB / DX12 %+6.0fMB / 그래픽카드 메모리 %6.0fMB / 공유 %5.0fMB / 매핑 %+5.0fMB / 핸들 %6d / 스레드 %4d / GDI %5d / USER %5d / CPU %3.0f%% / 그래픽 %3.0f%%\r\n",
                 p.sec, p.privMB, p.hookNetMB, p.d11MB, p.d12MB, p.vramMB, p.sysvMB, p.mapNetMB, p.handles, p.threads, p.gdi, p.user, p.cpuAvg, p.gpuAvg);
    if (pts.size() >= 4) {   // R34: 늘어나는 속도가 줄어드는지 (앞 절반 vs 뒤 절반)
        size_t m = pts.size() / 2;
        const HcPt &a = pts[1], &b = pts[m], &c = pts.back();
        double m1 = (b.sec - a.sec) / 60.0, m2 = (c.sec - b.sec) / 60.0;
        if (m1 > 0.5 && m2 > 0.5)
            r += Fmt("  · 늘어나는 속도 (앞 %.0f분 → 뒤 %.0f분, 분마다): 커밋 %+.0f → %+.0fMB · DX11 %+.0f → %+.0fMB · DX12 %+.0f → %+.0fMB · 그래픽카드 메모리 %+.0f → %+.0fMB · 공유 %+.0f → %+.0fMB\r\n",
                     m1, m2, (b.privMB - a.privMB) / m1, (c.privMB - b.privMB) / m2, (b.d11MB - a.d11MB) / m1, (c.d11MB - b.d11MB) / m2, (b.d12MB - a.d12MB) / m1, (c.d12MB - b.d12MB) / m2,
                     (b.vramMB - a.vramMB) / m1, (c.vramMB - b.vramMB) / m2, (b.sysvMB - a.sysvMB) / m1, (c.sysvMB - b.sysvMB) / m2);
    }
    if (pts.size() >= 3) {
        const HcPt &a = pts[1], &b = pts.back();
        double mins = (b.sec - a.sec) / 60.0;
        if (mins > 0.5) {
            double dPriv = (b.privMB - a.privMB) / mins, dH = (b.handles - a.handles) / mins, dT = (b.threads - a.threads) / mins, dG = (b.gdi - a.gdi) / mins, dU = (b.user - a.user) / mins;
            r += Fmt("  · 늘어난 정도(1분 뒤부터, %.1f분): 커밋 %+.1fMB/분 · 핸들 %+.1f/분 · 스레드 %+.2f/분 · GDI %+.1f/분 · USER %+.1f/분\r\n", mins, dPriv, dH, dT, dG, dU);
            std::string warn;
            if (dH > 50) warn += Fmt(" 핸들이 분마다 %.0f개씩 늘어남(새는 것 의심)", dH);
            if (dT > 1) warn += Fmt(" 스레드가 분마다 %.1f개씩 늘어남", dT);
            if (dG > 20 || dU > 20) warn += " GDI·USER 개체가 늘어남(1만 개 넘으면 튕김)";
            if (b.gdi > 8000 || b.user > 8000) warn += " GDI·USER 개체가 8000개 넘음(윈도우 한도 1만)";
            if (dPriv > 50) warn += Fmt(" 커밋이 분마다 %.0fMB씩 늘어남 — 한 시간이면 %.1fGB", dPriv, dPriv * 60 / 1024.0);
            r += warn.empty() ? "  · 판단: 핸들·스레드·GDI·커밋 모두 뚜렷이 늘지 않음\r\n" : "  · 판단(주의):" + warn + "\r\n";
        }
    }
    r += Fmt("\r\n[메모리(커밋)를 누가 늘리나 — ntdll 메모리 함수 걸기: %s]\r\n", g_hmState.load() == 1 ? g_hmHow.c_str() : g_hmState.load() < 0 ? g_hmHow.c_str() : "아직 안 걺");
    if (g_hmState.load() == 1 && g_hmBaseTaken) {
        double nowPriv = HcPrivMB();
        auto mb = [](int k, int i) { return (g_hmTot[k][i] - g_hmBaseTot[k][i]) / 1048576.0; };
        r += Fmt("  · 진행 시작 뒤 커밋 늘어남 %+.0fMB\r\n", nowPriv - g_hmBasePrivMB);
        r += Fmt("  · 개인 메모리(잡기 + Ex 잡기 − 풀기): 순증 %+.0fMB (잡음 %.0fMB, 그중 Ex %.0fMB · 풀어 줌 %.0fMB)\r\n", mb(HK_PRIV, 0) - mb(HK_PRIV, 1), mb(HK_PRIV, 0),
                 (g_hmExBytes - g_hmBaseExBytes) / 1048576.0, mb(HK_PRIV, 1));
        r += Fmt("  · 공유 메모리 매핑(커밋에는 거의 안 들어감, 참고): 순증 %+.0fMB (매핑 %.0fMB · 풀기 %.0fMB)\r\n", mb(HK_MAP, 0) - mb(HK_MAP, 1), mb(HK_MAP, 0), mb(HK_MAP, 1));
        r += Fmt("  · 그래픽 그림: 만든 것 %.0fMB · 지운 것 %.0fMB · 남은 것(순증) %+.0fMB / 그래픽 버퍼: 만든 것 %.0fMB · 지운 것 %.0fMB · 남은 것 %+.0fMB%s\r\n", mb(HK_TEX, 0), mb(HK_TEX, 1),
                 mb(HK_TEX, 0) - mb(HK_TEX, 1), mb(HK_BUF, 0), mb(HK_BUF, 1), mb(HK_BUF, 0) - mb(HK_BUF, 1), g_hrNoTrack ? Fmt(" (지워질 때 알림 못 붙인 것 %ld개)", (long)g_hrNoTrack).c_str() : "");
        if (g_hmScanMiss || g_hmFreeWalkCut) r += Fmt("  · 부른 쪽 못 찾음(스택을 바꿔 쓰는 코드) %ld번, 풀기 크기 세다 끊음 %ld번\r\n", (long)g_hmScanMiss, (long)g_hmFreeWalkCut);
        struct Row { int a, b; int64_t net, cb, db; uint32_t cn, dn; };
        auto mn = [](int i) -> std::string { return i >= 0 && i < kHmNF && i < g_pfModN ? std::string(g_pfMods[i].name) : std::string("(못 찾음)"); };
        auto table = [&](int k, const char *title, const char *made, const char *gone, int topN) {
            std::vector<Row> rows;
            for (int a = 0; a < kHmN; a++)
                for (int b = 0; b < kHmN; b++) {
                    const HmCell &x = g_hmCell[k][a][b], &y = g_hmBase[k][a][b];
                    int64_t cb = x.cb - y.cb, db = x.db - y.db;
                    if (!cb && !db) continue;
                    rows.push_back({a, b, cb - db, cb, db, x.cn - y.cn, x.dn - y.dn});
                }
            std::sort(rows.begin(), rows.end(), [](const Row &x, const Row &y) { return x.net > y.net; });
            r += std::string("  ") + title + "\r\n";
            int shown = 0;
            for (size_t i = 0; i < rows.size() && shown < topN; i++) {
                const Row &x = rows[i];
                if (x.net <= 0) break;
                shown++;
                r += Fmt("  · %s ← %s: 순증 %+.1fMB (%s %u번 %.1fMB · %s %u번 %.1fMB)\r\n", mn(x.a).c_str(), x.b == x.a ? "같은 모듈" : mn(x.b).c_str(), x.net / 1048576.0, made, x.cn, x.cb / 1048576.0,
                         gone, x.dn, x.db / 1048576.0);
            }
            if (!shown) r += "  · 순증 없음\r\n";
        };
        table(HK_PRIV, "개인 메모리 순증 큰 순 (바로 부른 모듈 ← 그걸 부른 게임·모드 모듈):", "잡음", "풀어 줌", 20);
        table(HK_TEX, "그래픽 그림 — 남은 것 큰 순 (바로 만든 모듈 ← 그걸 부른 모듈, 둘 다 윈도우 폴더 밖):", "만듦", "지움", 12);
        table(HK_BUF, "그래픽 버퍼 — 남은 것 큰 순:", "만듦", "지움", 8);
        table(HK_MAP, "공유 메모리 매핑 — 순증 큰 순 (참고):", "매핑", "풀기", 6);
        // 메모리 지도 비교 (R34: 시작·중간·끝 무렵 세 장)
        std::vector<HmReg> w[3];
        double ws[3], wms[3];
        uint64_t wmp[3], wim[3], wpv[3];
        AcquireSRWLockShared(&g_hcLock);
        for (int i = 0; i < 3; i++) { w[i] = g_hmWalk[i]; ws[i] = g_hmWalkSec[i]; wms[i] = g_hmWalkMs[i]; wmp[i] = g_hmWalkMapped[i]; wim[i] = g_hmWalkImage[i]; wpv[i] = g_hmWalkPriv[i]; }
        ReleaseSRWLockShared(&g_hcLock);
        int last = ws[2] >= 0 ? 2 : ws[1] >= 0 ? 1 : 0;
        if (ws[0] >= 0 && last > 0) {
            r += "  메모리 지도 (개인 커밋 · 매핑 · 실행 파일·DLL):";
            for (int i = 0; i <= last; i++) r += Fmt(" %s%.0f초 %.0f / %.0f / %.0fMB (찍는 데 %.0fms)", i ? "→ " : "", ws[i], wpv[i] / 1048576.0, wmp[i] / 1048576.0, wim[i] / 1048576.0, wms[i]);
            r += "\r\n";
            auto cmp = [&](int i0, int i1, bool list) {
                std::unordered_map<uintptr_t, uint64_t> m0;
                m0.reserve(w[i0].size() * 2);
                for (auto &x : w[i0]) m0[x.base] = x.priv;
                struct G { uintptr_t base; uint64_t now; int64_t d; bool fresh; };
                std::vector<G> g;
                int64_t freshSum = 0, grownSum = 0, goneSum = 0;
                std::unordered_map<uintptr_t, char> seen1;
                for (auto &x : w[i1]) {
                    seen1[x.base] = 1;
                    auto it = m0.find(x.base);
                    int64_t d = (int64_t)x.priv - (it == m0.end() ? 0 : (int64_t)it->second);
                    if (it == m0.end()) freshSum += d; else grownSum += d;
                    if (d > 0) g.push_back({x.base, x.priv, d, it == m0.end()});
                }
                for (auto &x : w[i0]) if (!seen1.count(x.base)) goneSum += (int64_t)x.priv;
                r += Fmt("  · %.0f초 → %.0f초: 새로 생긴 덩어리 %+.0fMB · 있던 덩어리가 커진 몫 %+.0fMB · 없어진 덩어리 -%.0fMB\r\n", ws[i0], ws[i1], freshSum / 1048576.0, grownSum / 1048576.0,
                         goneSum / 1048576.0);
                if (!list) return;
                std::sort(g.begin(), g.end(), [](const G &a, const G &b) { return a.d > b.d; });
                HANDLE heaps[64];
                DWORD nh = GetProcessHeaps(64, heaps);
                std::map<uint64_t, std::pair<int, int64_t>> bySize;   // 새 덩어리 크기별 (드라이버가 잡는 덩어리는 크기가 일정한 편)
                for (auto &x : g) if (x.fresh) { auto &q = bySize[(x.now + 0xFFFFF) >> 20]; q.first++; q.second += x.d; }
                std::vector<std::pair<int64_t, std::string>> sz;
                for (auto &kv : bySize) sz.push_back({kv.second.second, Fmt("%lluMB×%d", (unsigned long long)kv.first, kv.second.first)});
                std::sort(sz.begin(), sz.end(), [](const std::pair<int64_t, std::string> &a, const std::pair<int64_t, std::string> &b) { return a.first > b.first; });
                std::string szs;
                for (size_t i = 0; i < sz.size() && i < 8; i++) szs += " " + sz[i].second;
                if (!szs.empty()) r += "    새 덩어리 크기별:" + szs + "\r\n";
                r += "    많이 늘어난 덩어리 (주인 = 예약·잡을 때 본 모듈):\r\n";
                for (size_t i = 0; i < g.size() && i < 15; i++) {
                    int a = kHmNF, b = kHmNF;
                    bool own = HmOwnGet(g[i].base, a, b);
                    bool heap = false;
                    for (DWORD h = 0; h < nh; h++) if ((uintptr_t)heaps[h] == g[i].base) heap = true;
                    r += Fmt("    · %012llX: 지금 %.1fMB, %+.1fMB%s%s — 주인 %s\r\n", (unsigned long long)g[i].base, g[i].now / 1048576.0, g[i].d / 1048576.0, g[i].fresh ? " (새로 생김)" : "",
                             heap ? " (프로세스 힙)" : "", own ? (mn(a) + " ← " + (b == a ? std::string("같은 모듈") : mn(b))).c_str() : "모름(걸기 전 예약 또는 사용자 영역 걸기로 안 보이는 길)");
                }
            };
            if (last == 2) { cmp(0, 1, false); cmp(1, 2, false); }
            cmp(0, last, true);
        } else r += "  · 메모리 지도: 아직 두 장이 안 됨 (시험 절반을 넘게 진행해야 비교)\r\n";
    } else if (g_hmState.load() == 1) r += "  · 진행이 시작되지 않아 기준을 못 찍음\r\n";
    r += HsReport();
    return r;
}
