// ======================================================================================
// v1.1.2 시험판 전용 — 목록·명령 창 자동 시험 (정식판에는 안 들어감: SAN14_WINTEST 일 때만 붙임)
//
//  제보(12.11): '등용창·무장 일람 같이 창이 뜨는 게 원본보다 끊기는 느낌'.
//  고친 것: 목록·명령 창이 맨 위에 있는 동안 프레임 생성 끔 (engine2.inc kFgWinNames).
//  이 시험: 세이브를 불러오면 저절로, 지도(CUserStrategyState)에서 HUD 명령 값을 넣어 창을 열고(사람이 버튼을 누른 것과 같은 자리,
//   FUN_14044ed30 가 HUD 객체 +0x90 을 읽어 FUN_140451550 으로 엶) 2.5초 뒤 오른쪽 클릭으로 닫음.
//   같은 창들을 '예전 방식(목록 창에서도 2배 유지)'과 '새 방식(끔)'으로 번갈아 열어, 창이 뜨는 동안의 진짜 프레임·화면 프레임·
//   가장 긴 틈·켬/끔 걸린 시간을 기록에 남김. 창마다 그림 한 장(새 방식 첫 번만). 끝나면 게임을 끔.
//  세이브는 건드리지 않음(창을 열고 취소만 함, 시간도 안 흐름).
// ======================================================================================
static std::atomic<bool> g_wtArmed{false};
static SRWLOCK g_wtLock = SRWLOCK_INIT;
struct WtEv { double t; char top[40]; };
static std::vector<WtEv> g_wtEv;                 // 맨 위 상태가 바뀐 때 (계산 줄이 적음)
static char g_wtTop[40];                          // 지금 맨 위 (계산 줄만 씀)
static std::atomic<int> g_wtReq{-1};              // HUD 값 넣기 요청 (시험 스레드 → 계산 줄)
static std::atomic<int> g_wtReqDone{0};           // 1 넣음, 2 못 넣음
static std::atomic<int> g_wtUserOk{0};            // 맨 위가 지도(CUserStrategyState)이고 명령을 받을 수 있는 단계
static std::atomic<int64_t> g_wtLoops{0};

static void WtTopName(const uint8_t *st, char out[40]) {
    out[0] = 0;
    if (!st) return;
    const char *nm = (const char *)(st + 0x70);
    int i = 0;
    for (; i < 39; i++) { char c = nm[i]; if (c < 0x20 || c > 0x7E) break; out[i] = c; }
    out[i] = 0;
}
static void WtLoopTick() {   // Hk_Loop: 게임 한 바퀴 직후 (상태 쌓음을 바꾸는 바로 그 스레드)
    if (!g_wtArmed.load(std::memory_order_relaxed) || !g_exeOk) return;
    g_wtLoops.fetch_add(1, std::memory_order_relaxed);
    const uint8_t *mgr = (const uint8_t *)(g_exeBase + kEngMgr);
    uint64_t n = *(const uint64_t *)(mgr + 0x10);
    uint8_t *const *arr = *(uint8_t *const *const *)(mgr + 0x20);
    uint8_t *top = (n && n <= 24 && arr) ? arr[n - 1] : nullptr;
    char nm[40];
    WtTopName(top, nm);
    if (strcmp(nm, g_wtTop) != 0) {
        memcpy(g_wtTop, nm, 40);
        WtEv e; e.t = TicksMs(Qpc() - g_t0); memcpy(e.top, nm, 40);
        AcquireSRWLockExclusive(&g_wtLock);
        if (g_wtEv.size() < 20000) g_wtEv.push_back(e);
        ReleaseSRWLockExclusive(&g_wtLock);
    }
    bool userOk = false;
    if (top && !strcmp(nm, "CUserStrategyState") && Readable(top + 0x470, 0x10)) {
        int st = *(volatile int *)(top + 0x470);
        userOk = !(st == 0 || (st >= 3 && st <= 6));   // 시작·진행으로 넘어가는 단계가 아님 (FUN_14044ed30 와 같은 갈래)
    }
    g_wtUserOk.store(userOk ? 1 : 0, std::memory_order_relaxed);
    int req = g_wtReq.exchange(-1);
    if (req >= 0) {
        int done = 2;
        if (userOk) {
            uint8_t *hud = *(uint8_t *volatile *)(top + 0x478);
            if (hud && Readable(hud + 0x90, 4) && *(volatile int *)(hud + 0x90) == -1) { *(volatile int *)(hud + 0x90) = req; done = 1; }
        }
        g_wtReqDone.store(done);
    }
}

struct WtStat { int n = 0; double real = 0, shown = 0, maxDt = 0, fgShare = 0; };
static WtStat WtRange(double a, double b) {   // [a,b) ms 사이 넘기기
    WtStat s;
    if (b <= a) return s;
    double shown = 0; int fgN = 0;
    AcquireSRWLockShared(&g_frLock);
    size_t N = g_frames.size();
    size_t i = N;
    while (i > 0 && g_frames[i - 1].t >= a) i--;
    for (; i < N && g_frames[i].t < b; i++) {
        const FrameRec &r = g_frames[i];
        s.n++;
        shown += r.fg ? std::max<int>(1, r.pres) : 1;
        fgN += r.fg ? 1 : 0;
        if (r.dt > s.maxDt) s.maxDt = r.dt;
    }
    ReleaseSRWLockShared(&g_frLock);
    double sec = (b - a) / 1000.0;
    s.real = s.n / sec; s.shown = shown / sec; s.fgShare = s.n ? 100.0 * fgN / s.n : 0;
    return s;
}
static double WtFgChange(double from, double to, int want, int *toggles) {   // from 뒤 처음으로 fg == want 가 된 넘기기 시각 (없으면 -1), 그 사이 바뀐 횟수
    double at = -1; int tg = 0; int prev = -1;
    AcquireSRWLockShared(&g_frLock);
    size_t N = g_frames.size(), i = N;
    while (i > 0 && g_frames[i - 1].t >= from) i--;
    for (; i < N && g_frames[i].t < to; i++) {
        int f = g_frames[i].fg ? 1 : 0;
        if (prev >= 0 && f != prev) tg++;
        prev = f;
        if (at < 0 && f == want) at = g_frames[i].t;
    }
    ReleaseSRWLockShared(&g_frLock);
    if (toggles) *toggles = tg;
    return at;
}
static int WtLastFg(double before) {
    int f = -1;
    AcquireSRWLockShared(&g_frLock);
    size_t N = g_frames.size(), i = N;
    while (i > 0 && g_frames[i - 1].t >= before) i--;
    if (i > 0) f = g_frames[i - 1].fg ? 1 : 0;
    ReleaseSRWLockShared(&g_frLock);
    return f;
}
static double WtEvAfter(double t, bool userTop, std::string *name) {   // t 뒤 처음으로 맨 위가 지도(userTop) / 지도 아님(!userTop) 이 된 시각
    double at = -1;
    AcquireSRWLockShared(&g_wtLock);
    for (const WtEv &e : g_wtEv) {
        if (e.t < t) continue;
        bool u = !strcmp(e.top, "CUserStrategyState");
        if (u == userTop) { at = e.t; if (name) *name = e.top; break; }
    }
    ReleaseSRWLockShared(&g_wtLock);
    return at;
}
static std::string WtTopsBetween(double a, double b) {   // 그 사이 맨 위에 올라온 상태 이름들 (차례대로, 겹침 없이)
    std::string r;
    std::vector<std::string> seen;
    AcquireSRWLockShared(&g_wtLock);
    for (const WtEv &e : g_wtEv) {
        if (e.t < a || e.t >= b) continue;
        std::string s = e.top[0] ? e.top : "(없음)";
        if (std::find(seen.begin(), seen.end(), s) != seen.end()) continue;
        seen.push_back(s);
        if (!r.empty()) r += " → ";
        r += s;
    }
    ReleaseSRWLockShared(&g_wtLock);
    return r;
}
static double WtNow() { return TicksMs(Qpc() - g_t0); }
static bool WtWaitUser(double stableMs, double maxMs) {   // 지도가 맨 위로 stableMs 동안 이어질 때까지
    double t0 = WtNow(), okFrom = -1;
    while (WtNow() - t0 < maxMs) {
        if (g_wtUserOk.load()) { if (okFrom < 0) okFrom = WtNow(); if (WtNow() - okFrom >= stableMs) return true; }
        else okFrom = -1;
        Sleep(20);
    }
    return false;
}
static HWND WtHwnd() { Proxy *p = g_px; return p && IsWindow(p->hwnd) ? p->hwnd : nullptr; }
static bool WtForeground() {
    HWND hw = WtHwnd(), f = GetForegroundWindow();
    return hw && f && (f == hw || GetAncestor(f, GA_ROOT) == GetAncestor(hw, GA_ROOT));
}
static bool WtRightClick() {   // 게임 창 가운데에서 오른쪽 클릭 (삼국지14: 오른쪽 클릭 = 취소·뒤로)
    HWND hw = WtHwnd();
    if (!hw || !WtForeground()) return false;
    RECT cr = {}; GetClientRect(hw, &cr);
    MouseTo(hw, (cr.right - cr.left) / 2, (cr.bottom - cr.top) / 2);
    Sleep(60);
    INPUT in[2] = {};
    in[0].type = INPUT_MOUSE; in[0].mi.dwFlags = MOUSEEVENTF_RIGHTDOWN;
    in[1].type = INPUT_MOUSE; in[1].mi.dwFlags = MOUSEEVENTF_RIGHTUP;
    SendInput(1, &in[0], sizeof(INPUT)); Sleep(60); SendInput(1, &in[1], sizeof(INPUT));
    return true;
}
static bool WtEsc() {
    if (!WtForeground()) return false;
    INPUT in[2] = {};
    in[0].type = INPUT_KEYBOARD; in[0].ki.wVk = VK_ESCAPE; in[0].ki.wScan = (WORD)MapVirtualKeyW(VK_ESCAPE, MAPVK_VK_TO_VSC);
    in[1] = in[0]; in[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(1, &in[0], sizeof(INPUT)); Sleep(60); SendInput(1, &in[1], sizeof(INPUT));
    return true;
}
static void WtShot(const std::wstring &name) {   // 지금 화면 반 크기 그림
    Proxy *p = g_px; if (!p || !p->outW || !p->outH) return;
    std::vector<uint8_t> px; std::string why;
    if (!SdrShot(0, 0, p->outW, p->outH, nullptr, px, why)) { LOG("창 시험: 그림 실패 (%s)", why.c_str()); return; }
    UINT w = p->outW / 2, h = p->outH / 2;
    std::vector<uint8_t> half((size_t)w * h * 3);
    for (UINT y = 0; y < h; y++)
        for (UINT x = 0; x < w; x++)
            for (int c = 0; c < 3; c++) {
                const uint8_t *a = &px[((size_t)(2 * y) * p->outW + 2 * x) * 3 + c], *b = a + (size_t)p->outW * 3;
                half[((size_t)y * w + x) * 3 + c] = (uint8_t)((a[0] + a[3] + b[0] + b[3] + 2) / 4);
            }
    if (!SavePng(name, half.data(), w, h)) LOG("창 시험: 그림 저장 실패");
}
static const char *WtCmdKo(int v) {
    switch (v) {
    case 0x14: return "등용"; case 0x01: return "무장"; case 0x16: return "포상"; case 0x0D: return "관직"; case 0x27: return "외교(친선)";
    case 0x13: return "탐색"; default: return "?";
    }
}
struct WtRes { int cmd = 0; std::string tops; double open = -1, off = -1, on = -1; WtStat map, anim, stay, close; int tg = 0; int fg0 = -1; bool ok = false; };
static std::vector<WtRes> g_wtRes[2];
static bool g_wtAbort = false;
static void WtOne(int phase, int cmd, std::vector<std::string> &shot) {
    WtRes r; r.cmd = cmd;
    const char *ph = phase ? "새" : "예전";
    if (!WtWaitUser(1500, 15000)) { LOG("창 시험 [%s] %s: 지도가 15초 안에 안 돌아와 건너뜀", ph, WtCmdKo(cmd)); g_wtAbort = true; return; }
    double t0 = WtNow();
    r.map = WtRange(t0 - 1000, t0);
    r.fg0 = WtLastFg(t0);
    g_wtReqDone = 0;
    g_wtReq = cmd;
    for (int i = 0; i < 100 && !g_wtReqDone.load(); i++) Sleep(10);
    if (g_wtReqDone.load() != 1) { LOG("창 시험 [%s] %s: 명령 값을 못 넣음 (%d)", ph, WtCmdKo(cmd), g_wtReqDone.load()); return; }
    double tOpen = -1;
    for (int i = 0; i < 150 && tOpen < 0; i++) { Sleep(20); tOpen = WtEvAfter(t0, false, nullptr); }
    if (tOpen < 0) { LOG("창 시험 [%s] %s: 3초 안에 창이 안 열림 (이 세력은 이 명령을 못 쓸 수 있음)", ph, WtCmdKo(cmd)); return; }
    r.open = tOpen - t0;
    Sleep(1200);
    std::string tops = WtTopsBetween(t0, WtNow());
    if (phase == 1) {
        std::string key = tops.substr(0, tops.find(' '));
        if (std::find(shot.begin(), shot.end(), key) == shot.end()) {
            shot.push_back(key);
            WtShot(U2W(Fmt("창시험_%02d_%s.png", (int)shot.size(), WtCmdKo(cmd))));
        }
    }
    Sleep(1300);
    double tClose = WtNow();
    bool back = false;
    for (int k = 0; k < 4 && !back; k++) {
        bool sent = k < 3 ? WtRightClick() : WtEsc();
        if (!sent) { LOG("창 시험: 게임 창이 앞에 없어 닫기를 못 보냄 — 게임 창을 눌러 주면 이어서 함"); for (int i = 0; i < 300 && !WtForeground(); i++) Sleep(100); k--; if (!WtForeground()) break; continue; }
        for (int i = 0; i < 75 && !back; i++) { Sleep(20); back = g_wtUserOk.load() != 0; }
        if (!back) LOG("창 시험 [%s] %s: %s 뒤 1.5초 안에 지도로 안 돌아옴 (맨 위 %s)", ph, WtCmdKo(cmd), k < 3 ? "오른쪽 클릭" : "ESC", g_wtTop);
    }
    r.tops = WtTopsBetween(t0, WtNow());
    if (!back) { LOG("창 시험 [%s] %s: 창을 못 닫아 시험을 멈춤 (%s)", ph, WtCmdKo(cmd), r.tops.c_str()); g_wtAbort = true; return; }
    double tBack = WtEvAfter(tClose, true, nullptr);
    Sleep(1800);
    r.anim = WtRange(tOpen, tOpen + 700);
    r.stay = WtRange(tOpen + 700, tClose);
    r.close = WtRange(tBack - 200, tBack + 600);
    double off = WtFgChange(tOpen - 100, tClose, 0, &r.tg);
    r.off = (r.fg0 == 1 && off >= 0) ? off - tOpen : -1;
    double on = WtFgChange(tBack, tBack + 1800, 1, nullptr);
    r.on = on >= 0 ? on - tBack : -1;
    r.ok = true;
    LOG("창 시험 [%s] %s (%s): 열림 %.0fms · 그전 지도 진짜 %.0f/화면 %.0f fps(생성 %.0f%%) · 뜨는 0.7초 진짜 %.0f/화면 %.0f fps, 가장 긴 틈 %.1fms, 생성 %.0f%% · "
        "떠 있는 동안 진짜 %.0f/화면 %.0f fps, 가장 긴 틈 %.1fms, 생성 %.0f%%, 켬/끔 %d번 · 끄기까지 %s · 닫힐 때 가장 긴 틈 %.1fms · 지도 돌아와 다시 켜기까지 %s",
        ph, WtCmdKo(cmd), r.tops.c_str(), r.open, r.map.real, r.map.shown, r.map.fgShare, r.anim.real, r.anim.shown, r.anim.maxDt, r.anim.fgShare,
        r.stay.real, r.stay.shown, r.stay.maxDt, r.stay.fgShare, r.tg, r.off >= 0 ? Fmt("%.0fms", r.off).c_str() : "안 끔", r.close.maxDt,
        r.on >= 0 ? Fmt("%.0fms", r.on).c_str() : "안 켜짐(1.8초 안)");
    g_wtRes[phase].push_back(r);
}
static DWORD WINAPI WtThread(void *) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    LOG("창 시험: 준비 — 세이브를 불러와 지도가 뜨면 저절로 시작 (30분까지 기다림)");
    double t0 = WtNow();
    {   // 지도가 4초 이어지면 시작 (12.11 첫 판: 기다림 상한 1초 < 이어져야 할 4초라 영영 시작 안 했음 → 한 번에 30분까지)
        double okFrom = -1, lastNote = 0; int notes = 0;
        for (;;) {
            double now = WtNow();
            if (g_wtUserOk.load()) { if (okFrom < 0) okFrom = now; if (now - okFrom >= 4000) break; }
            else okFrom = -1;
            if (now - lastNote >= 10000 && notes < 200) {   // 10초마다 왜 아직인지 (맨 위 상태)
                lastNote = now; notes++;
                LOG("창 시험: 지도 기다리는 중 — 맨 위 %s, 지도 %s, 게임 한 바퀴 %lld번", g_wtTop[0] ? g_wtTop : "(없음)", g_wtUserOk.load() ? "맞음" : "아님",
                    (long long)g_wtLoops.load());
            }
            if (now - t0 > 30 * 60 * 1000.0) { LOG("창 시험: 30분 동안 지도가 안 떠서 안 함"); return 0; }
            Sleep(20);
        }
    }
    for (int i = 0; i < 50 && g_fgWant.load() >= 1 && g_fg.modeSet != 1; i++) Sleep(100);
    DeleteFileW((g_gameDir + L"SAN14_DLSS\\창시험.txt").c_str());
    POINT cur0 = {}; GetCursorPos(&cur0);
    Proxy *p = g_px;
    LOG("창 시험: 시작 — 프레임 생성 %s (%s), 바라는 배수 %d, 지금 %s, 화면 %ux%u", g_fgBackend == 2 ? "FSR" : "DLSS", LAYER_VERSION, g_fgWant.load(),
        g_fg.modeSet == 1 ? "켜짐" : "꺼짐", p ? p->outW : 0, p ? p->outH : 0);
    const int cmds[] = {0x14, 0x01, 0x16, 0x0D, 0x27};
    std::vector<std::string> shot;
    for (int round = 0; round < 2 && !g_wtAbort; round++)
        for (int phase = 0; phase < 2 && !g_wtAbort; phase++) {   // 예전 → 새 를 두 번 (순서 탓이 섞이지 않게)
            g_fgWinOn = phase == 1;
            LOG("창 시험: %d회째 %s 방식 (목록·명령 창에서 프레임 생성 %s)", round + 1, phase ? "새" : "예전", phase ? "끔" : "유지");
            Sleep(1500);
            for (int c : cmds) { if (g_wtAbort) break; WtOne(phase, c, shot); }
        }
    g_fgWinOn = true;
    // 정리: 방식별 평균
    for (int phase = 0; phase < 2; phase++) {
        auto &v = g_wtRes[phase];
        int n = 0; double ar = 0, as = 0, am = 0, sr = 0, ss = 0, sm = 0, cm = 0, offs = 0, ons = 0; int offN = 0, onN = 0, tg = 0;
        for (auto &r : v) {
            if (!r.ok) continue;
            n++; ar += r.anim.real; as += r.anim.shown; am = std::max(am, r.anim.maxDt); sr += r.stay.real; ss += r.stay.shown; sm = std::max(sm, r.stay.maxDt);
            cm = std::max(cm, r.close.maxDt); tg += r.tg;
            if (r.off >= 0) { offs += r.off; offN++; }
            if (r.on >= 0) { ons += r.on; onN++; }
        }
        if (!n) { LOG("창 시험 정리 [%s]: 잰 창 없음", phase ? "새" : "예전"); continue; }
        LOG("창 시험 정리 [%s] 창 %d번: 뜨는 0.7초 진짜 %.0f/화면 %.0f fps(가장 긴 틈 %.1fms) · 떠 있는 동안 진짜 %.0f/화면 %.0f fps(가장 긴 틈 %.1fms) · "
            "켬/끔 %d번 · 끄기까지 평균 %s · 닫힐 때 가장 긴 틈 %.1fms · 다시 켜기까지 평균 %s",
            phase ? "새" : "예전", n, ar / n, as / n, am, sr / n, ss / n, sm, tg, offN ? Fmt("%.0fms", offs / offN).c_str() : "-", cm,
            onN ? Fmt("%.0fms", ons / onN).c_str() : "-");
    }
    LOG("창 시험: 끝%s — 게임을 끔", g_wtAbort ? " (도중에 멈춤)" : "");
    SetCursorPos(cur0.x, cur0.y);
    if (g_logFile != INVALID_HANDLE_VALUE) FlushFileBuffers(g_logFile);
    Sleep(300);
    TerminateProcess(GetCurrentProcess(), 0);
    return 0;
}
static void WtInit() {
    if (GetFileAttributesW((g_gameDir + L"SAN14_DLSS\\창시험.txt").c_str()) == INVALID_FILE_ATTRIBUTES) return;
    g_wtArmed = true;
    HANDLE th = CreateThread(nullptr, 0, WtThread, nullptr, 0, nullptr);
    if (th) CloseHandle(th);
    LOG("창 시험 표시 있음 — 창 자동 시험을 준비함 (v1.1.2 시험판)");
}
