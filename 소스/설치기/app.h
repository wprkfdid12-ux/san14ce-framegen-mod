// 프레임 생성 모드 설치기 — 하는 일 (설치·업데이트·되돌리기·검사·제거) + 화면에 보일 상태
// 운영체제에 따라 다른 일은 Plat 로 넘김 (윈도우 = plat_win.cpp, 리눅스 시험 = test_plat.h)
#pragma once
#include "core.h"
#include <cstdarg>
#include <mutex>
#include <atomic>

namespace fg {

static const int kInstallerVer = 1;                       // 설치기 판 (깃허브 index.json "installer" 와 비교)
static const char *kOwner = "wprkfdid12-ux";
static const char *kRepos[] = {"san14ce-framegen-mod", "san14ce-dlss-mod"};   // 앞이 기본, 뒤는 이름 바꾸기 전 주소
static const char *kModDir = "SAN14_DLSS";
static const char *kInfoFile = "SAN14_DLSS/설치정보.json";
static const char *kLogFile = "SAN14_기록/프레임생성모드_설치.log";

struct SysInfo {
    std::string gpu, driver, win, display;   // display 예: "4K 160Hz"
    uint32_t vendor = 0;                      // 0x10DE 엔비디아, 0x1002 AMD, 0x8086 인텔
    int rtxGen = 0;                           // 20·30·40·50 (엔비디아 RTX 일 때)
    int hdr = -1, hags = -1;                  // -1 모름
    std::string gpuWhy;                       // 못 읽었을 때 이유
};
struct HttpRes { int status = 0; uint32_t err = 0; std::string where; uint64_t got = 0; };
struct Plat {
    virtual ~Plat() {}
    virtual bool exists(const std::string &p) = 0;
    virtual bool readAll(const std::string &p, std::string &out, uint32_t &err) = 0;
    virtual bool writeAll(const std::string &p, const std::string &d, uint32_t &err) = 0;
    virtual bool moveReplace(const std::string &from, const std::string &to, uint32_t &err) = 0;
    virtual bool removeFile(const std::string &p, uint32_t &err) = 0;
    virtual void mkdirs(const std::string &p) = 0;
    virtual std::vector<std::string> list(const std::string &dir) = 0;      // 이름만 (폴더는 끝에 '/')
    virtual int64_t mtime(const std::string &p) = 0;                         // 초, 없으면 0
    virtual uint64_t freeSpace(const std::string &dir) = 0;
    virtual std::string errText(uint32_t e) = 0;
    // url 을 받음: 진행(받은, 전체) 알림, cancel 이 켜지면 멈춤
    virtual bool http(const std::string &url, std::string &out, HttpRes &r, std::function<void(uint64_t, uint64_t)> prog, std::atomic<bool> *cancel) = 0;
    virtual bool gameRunning(std::string &which) = 0;
    virtual SysInfo sysInfo() = 0;
    virtual std::string findGame() = 0;
    virtual std::string now() = 0;                                           // "2026-11-29 19:40:12"
    virtual std::string exePath() = 0;
    virtual std::string winVer() = 0;
};
inline std::string Join(const std::string &a, const std::string &b) { if (a.empty()) return b; char c = a.back(); return (c == '/' || c == '\\') ? a + b : a + "/" + b; }
inline std::string DirOf(const std::string &p) { size_t k = p.find_last_of("/\\"); return k == std::string::npos ? "" : p.substr(0, k); }

// ---------------------------------------------------------------- 오류 (YOO: 오류 창 글자만 보고 바로 고칠 수 있게)
struct ErrInfo {
    std::string code, title, howto;
    std::vector<std::pair<std::string, std::string>> d;    // 자세한 내용 (이름, 값)
    void add(const std::string &k, const std::string &v) { d.emplace_back(k, v); }
    bool empty() const { return code.empty(); }
    std::string text() const {
        std::string o = "[프레임 생성 모드 설치기 오류 " + code + "] " + title + "\r\n";
        for (auto &p : d) o += "· " + p.first + ": " + p.second + "\r\n";
        return o;
    }
};

// ---------------------------------------------------------------- 함께 쓰는 모드 · 게임 적용 확인
struct ModHit { std::string name, ver, file; int state = 0; };   // 0 없음, 1 깔림, 2 자리 겹침(경고)
struct Applied { bool have = false; std::string when, summary, fps, crash; int ok = 0; };   // ok: 1 정상, 2 확인 필요

struct Progress {
    std::mutex m;
    int stage = 0;            // 0 준비 1 받기 2 확인 3 넣기 4 끝
    std::string line, file;
    uint64_t done = 0, total = 0;
    int pct = 0;
    void set(int st, const std::string &l) { std::lock_guard<std::mutex> g(m); stage = st; line = l; }
};

// 게임 폴더에 깔린 우리 모드
struct Installed { int kind = 0; std::string tag; Manifest man; };   // kind 0 없음, 1 설치기로 깔림(정보 있음), 2 파일은 있는데 정보 없음(시험판·직접 복사)

class App {
public:
    Plat &P;
    std::string game, exeDir, base;   // base = 깃허브 raw 주소 (끝에 /)
    int repoIdx = 0;
    // 상태
    Installed inst;
    bool hasLocal = false; Manifest local;        // 설치기 옆 '파일' 폴더 판
    int net = 0;                                  // 0 확인 중, 1 됨, 2 실패
    Index idx; ErrInfo netErr;
    SysInfo sys;
    std::vector<ModHit> mods;
    Applied applied;
    std::string gameOn;                           // 켜져 있는 게임 exe 이름 (없으면 빈칸)
    std::vector<std::string> logTail;
    Progress prog;
    std::atomic<bool> cancel{false};
    std::recursive_mutex stateMu;   // 화면이 읽는 칸(깔린 판·판 목록·모드·적용 확인)을 바꿀 때 잠금

    explicit App(Plat &p) : P(p) {}

    // ------------------------------------------------ 기록
    void Log(const std::string &s) {
        if (game.empty()) return;
        std::string p = Join(game, kLogFile), old; uint32_t e;
        P.mkdirs(DirOf(p)); P.readAll(p, old, e);
        if (old.size() > 400000) old = old.substr(old.size() - 200000);
        old += P.now() + "  설치기 v" + std::to_string(kInstallerVer) + "  " + s + "\r\n";
        P.writeAll(p, old, e);
    }
    void LoadLogTail() {
        logTail.clear(); if (game.empty()) return;
        std::string t; uint32_t e; if (!P.readAll(Join(game, kLogFile), t, e)) return;
        size_t s = 0; std::vector<std::string> all;
        while (s < t.size()) { size_t n = t.find('\n', s); if (n == std::string::npos) n = t.size(); std::string l = t.substr(s, n - s); if (!l.empty() && l.back() == '\r') l.pop_back(); if (!l.empty()) all.push_back(l); s = n + 1; }
        size_t from = all.size() > 60 ? all.size() - 60 : 0; for (size_t i = from; i < all.size(); i++) logTail.push_back(all[i]);
    }

    // ------------------------------------------------ 오류 만들기 (공통 칸을 늘 같이 넣음)
    ErrInfo Err(const std::string &code, const std::string &title, const std::string &howto) {
        ErrInfo e; e.code = code; e.title = title; e.howto = howto;
        e.add("설치기", "v" + std::to_string(kInstallerVer) + " (" + P.exePath() + ")");
        e.add("윈도우", P.winVer());
        e.add("그래픽카드", sys.gpu.empty() ? "모름 " + sys.gpuWhy : sys.gpu + " · 드라이버 " + sys.driver);
        e.add("게임 폴더", game.empty() ? "(못 찾음)" : game);
        e.add("깔린 판", inst.kind == 0 ? "없음" : inst.kind == 1 ? inst.tag : "정보 없는 판(시험판·직접 복사)");
        e.add("때", P.now());
        return e;
    }
    void ErrFile(ErrInfo &e, const std::string &path, uint32_t w) {
        e.add("파일", path);
        e.add("윈도우 오류", std::to_string(w) + " — " + P.errText(w));
        if (!game.empty()) e.add("남은 디스크", HumanSize(P.freeSpace(game)));
        std::string g; e.add("게임 켜짐", P.gameRunning(g) ? "예 (" + g + ")" : "아니오");
    }
    void LogErr(const ErrInfo &e) { std::string t = e.text(); for (auto &c : t) if (c == '\r') c = ' '; Log("오류\n" + t); }

    // ------------------------------------------------ 처음 상태 읽기
    bool GameOk(const std::string &g) {
        static const char *ex[] = {"SAN14CE_KO.exe", "SAN14CE.exe", "SAN14_KO.exe", "SAN14.exe", "SAN14PK_KO.exe", "SAN14PK.exe"};
        for (auto x : ex) if (P.exists(Join(g, x))) return true; return false;
    }
    void ReadInstalled() {
        inst = Installed(); if (game.empty()) return;
        std::string t; uint32_t e;
        if (P.readAll(Join(game, kInfoFile), t, e)) { std::string why; if (ParseManifest(t, inst.man, why)) { inst.kind = 1; inst.tag = inst.man.tag; return; } }
        if (P.exists(Join(game, "SAN14_DLSS/SAN14_DLSS.dll")) || IsOurProxy(Join(game, "xinput1_3.dll"))) inst.kind = 2;
    }
    bool IsOurProxy(const std::string &p) {
        std::string d; uint32_t e; if (!P.readAll(p, d, e)) return false;
        return d.find("SAN14DLSS-PROXY") != std::string::npos;
    }
    void ReadLocal() {
        hasLocal = false; std::string t; uint32_t e, why0 = 0; (void)why0;
        if (!P.readAll(Join(Join(exeDir, "파일"), "manifest.json"), t, e)) return;
        std::string why; if (ParseManifest(t, local, why)) hasLocal = true;
    }
    // 설치기 옆 '파일' 폴더에서 읽기. 큰 파일은 조각(이름.000, .001 …)으로 둘 수도 있음 → 이어 붙임
    bool ReadLocalFile(const std::string &rel, std::string &out) {
        std::string p = Join(Join(exeDir, "파일"), rel); uint32_t e;
        if (P.readAll(p, out, e)) return true;
        out.clear();
        for (int i = 0; i < 100; i++) { std::string part; if (!P.readAll(p + Fmt(".%03d", i), part, e)) return i > 0; out += part; }
        return true;
    }
    void DetectMods() {
        mods.clear(); if (game.empty()) return;
        auto has = [&](const char *f) { return P.exists(Join(game, f)); };
        auto add = [&](const char *n, const char *file, bool on, const std::string &ver) { ModHit h; h.name = n; h.file = file; h.state = on ? 1 : 0; h.ver = ver; mods.push_back(h); };
        std::string t; uint32_t e;
        add("통합패치", "dxgi.dll", has("dxgi.dll") && (has("SAN14Mods") || has("SAN14_ModPack.dll")), "");
        std::string sv; if (P.readAll(Join(game, "_SAN14_SeasonMap_installed.txt"), t, e)) { size_t k = t.find("v26"); if (k != std::string::npos) { size_t n = k; while (n < t.size() && (isalnum((unsigned char)t[n]))) n++; sv = t.substr(k, n - k); } }
        add("계절 맵", "d3d11.dll", has("SeasonSync.dll") || has("_SAN14_SeasonMap_installed.txt"), sv);
        add("2D 모드", "d3d11_chain.dll", has("d3d11_chain.dll") || has("San14_2D"), "");
        add("기색 모드", "SAN14_Condition.dll", has("SAN14_Condition.dll"), "");
        add("AI 모드", "dinput8.dll", has("dinput8.dll") && (has("AI_TacticsMod") || has("AI모드_설치관리자.exe")), "");
        if (has("version.dll") && has("SAN14CE_MapExpand.ini")) add("맵 확장", "version.dll", true, "");   // 공개 전 모드 — 깔려 있을 때만 보임
        // 우리 자리(xinput1_3.dll)를 다른 모드가 쓰고 있으면 경고
        if (has("xinput1_3.dll") && !IsOurProxy(Join(game, "xinput1_3.dll"))) { ModHit h; h.name = "다른 xinput1_3.dll"; h.file = "xinput1_3.dll"; h.state = 2; h.ver = "자리 겹침"; mods.push_back(h); }
    }
    void ReadApplied() {
        applied = Applied(); if (game.empty()) return;
        std::string lp = Join(game, "SAN14_기록/DLSS_기록/평소_최근/기록.log"), t; uint32_t e;
        if (!P.readAll(lp, t, e)) return;
        applied.have = true;
        int64_t mt = P.mtime(lp); applied.when = mt ? TimeStr(mt) : "";
        auto last = [&](const char *key) -> std::string { size_t k = t.rfind(key); if (k == std::string::npos) return ""; size_t n = t.find('\n', k); return t.substr(k, (n == std::string::npos ? t.size() : n) - k); };
        std::vector<std::string> on;
        std::string fgl = last("프레임 생성 켬");
        if (!fgl.empty()) { std::string m = fgl.find("자동 배수") != std::string::npos ? "자동 배수" : ""; size_t b = fgl.find("배"); if (m.empty() && b != std::string::npos && b >= 1) { size_t s = b; while (s > 0 && isdigit((unsigned char)fgl[s - 1])) s--; m = fgl.substr(s, b - s) + "배"; } on.push_back("프레임 생성 " + m); }
        if (t.find("FSR 프레임 생성") != std::string::npos && fgl.empty()) on.push_back("FSR 프레임 생성");
        if (t.find("리플렉스 켬") != std::string::npos) on.push_back("리플렉스");
        std::string dl = last("DLSS 설정: 단계 ");
        if (!dl.empty()) { std::string s = dl.substr(strlen("DLSS 설정: 단계 ")); size_t c = s.find(','); s = s.substr(0, c); if (s != "끔") on.push_back(s == "DLAA" ? "DLAA" : "DLSS " + s); }
        if (t.find("HDR 켬") != std::string::npos || t.find("HDR: 켬") != std::string::npos) on.push_back("HDR");
        std::string fl = last("구간 프레임");
        if (!fl.empty()) { double a = 0, b = 0; size_t k = fl.find("실제 "), k2 = fl.find("화면에 ");
            if (k != std::string::npos && k2 != std::string::npos) { a = atof(fl.c_str() + k + strlen("실제 ")); b = atof(fl.c_str() + k2 + strlen("화면에 ")); applied.fps = Fmt("진짜 %.0f → 화면 %.0f fps", a, b); } }
        for (size_t i = 0; i < on.size(); i++) applied.summary += (i ? " · " : "") + on[i];
        if (applied.summary.empty()) applied.summary = "켜진 기능 없음";
        // 튕김: 기록보다 나중에 생긴 튕김 기록
        int64_t newest = 0; std::string nf;
        for (auto &n : P.list(Join(game, "SAN14_기록"))) if (n.rfind("튕김_", 0) == 0) { int64_t m = P.mtime(Join(Join(game, "SAN14_기록"), n)); if (m > newest) { newest = m; nf = n; } }
        int64_t start = mt - 6 * 3600;   // 대략 이번 실행 동안
        if (newest && newest >= start) { applied.crash = nf; applied.ok = 2; } else applied.ok = 1;
    }
    std::string TimeStr(int64_t t) {   // 초(유닉스) → "11월 29일 18:58"
        time_t tt = (time_t)t; struct tm lt;
#ifdef _WIN32
        localtime_s(&lt, &tt);
#else
        localtime_r(&tt, &lt);
#endif
        return Fmt("%d월 %d일 %02d:%02d", lt.tm_mon + 1, lt.tm_mday, lt.tm_hour, lt.tm_min);
    }
    void Refresh() {   // 네트워크 빼고 다시 읽기
        std::lock_guard<std::recursive_mutex> lk(stateMu);
        ReadInstalled(); ReadLocal(); DetectMods(); ReadApplied(); LoadLogTail();
        std::string g; gameOn = P.gameRunning(g) ? g : "";
    }
    void Start() {
        exeDir = DirOf(P.exePath());
        sys = P.sysInfo();
        if (game.empty()) { std::string g = P.findGame(); if (!g.empty() && GameOk(g)) game = g; }
        Refresh();
        if (!game.empty()) Log("설치기 열림 · 깔린 판 " + (inst.kind == 1 ? inst.tag : inst.kind == 2 ? std::string("정보 없음") : std::string("없음")) + " · 그래픽카드 " + sys.gpu + " " + sys.driver);
    }

    // ------------------------------------------------ 깃허브 판 목록
    bool FetchIndex() {
        net = 0; netErr = ErrInfo();
        HttpRes last; std::string body, why;
        for (int r = 0; r < 2; r++) {
            std::string b = std::string("https://raw.githubusercontent.com/") + kOwner + "/" + kRepos[r] + "/main/";
            HttpRes hr; body.clear();
            if (P.http(b + "updates/index.json", body, hr, nullptr, nullptr) && hr.status == 200) {
                Index x; if (ParseIndex(body, x, why)) { std::lock_guard<std::recursive_mutex> lk(stateMu); idx = x; base = b; repoIdx = r; net = 1; Log("판 목록 읽음 " + std::string(kRepos[r]) + " · 최신 " + idx.rels[0].tag + " · 설치기 " + std::to_string(idx.installer)); return true; }
                last = hr; break;
            }
            last = hr;
            if (hr.status != 404) break;   // 404 이면 다음 저장소 이름으로
        }
        std::lock_guard<std::recursive_mutex> lk(stateMu);
        net = 2;
        netErr = Err("E-NET-" + std::to_string(last.status ? last.status : 0), "깃허브 판 목록을 읽지 못했습니다",
                     "인터넷 연결을 확인하고 [다시 확인]을 눌러 주세요. 설치기 옆 '파일' 폴더가 있으면 인터넷 없이도 설치됩니다.");
        netErr.add("주소", std::string("https://raw.githubusercontent.com/") + kOwner + "/" + kRepos[0] + "/main/updates/index.json");
        netErr.add("HTTP 상태", last.status ? std::to_string(last.status) : "응답 없음");
        if (last.err) netErr.add("연결 오류", std::to_string(last.err) + " — " + P.errText(last.err) + (last.where.empty() ? "" : " (" + last.where + ")"));
        if (!why.empty()) netErr.add("내용", why);
        LogErr(netErr);
        return false;
    }
    const Release *Latest() const { return idx.rels.empty() ? nullptr : &idx.rels[0]; }
    bool UpdateAvail() const { auto l = Latest(); return l && inst.kind == 1 && VerCmp(l->tag, inst.tag) > 0; }
    bool FetchManifest(const Release &r, Manifest &m, ErrInfo &er) {
        std::string body, why; HttpRes hr;
        if (!P.http(base + r.manifest, body, hr, nullptr, &cancel) || hr.status != 200) {
            er = Err("E-MAN-" + std::to_string(hr.status), r.tag + " 판의 파일 목록을 받지 못했습니다", "인터넷 연결을 확인하고 다시 눌러 주세요.");
            er.add("주소", base + r.manifest); er.add("HTTP 상태", hr.status ? std::to_string(hr.status) : "응답 없음");
            if (hr.err) er.add("연결 오류", std::to_string(hr.err) + " — " + P.errText(hr.err)); return false; }
        if (!ParseManifest(body, m, why)) { er = Err("E-MAN-JSON", r.tag + " 판의 파일 목록이 깨져 있습니다", "잠시 뒤 다시 해 보고, 그래도 같으면 이 내용을 알려 주세요."); er.add("주소", base + r.manifest); er.add("내용", why); return false; }
        return true;
    }

    // ------------------------------------------------ 설치 (판 m 을 게임 폴더에 맞춤). 받을 곳: 설치기 옆 '파일' 폴더 → 없거나 다르면 깃허브
    bool Install(const Manifest &m, ErrInfo &er, const char *why) {
        cancel = false;
        std::string g;
        if (P.gameRunning(g)) { er = Err("E-GAME", "게임이 켜져 있습니다", "게임을 완전히 끈 뒤 다시 눌러 주세요. 아무것도 바꾸지 않았습니다."); er.add("켜진 프로그램", g); return false; }
        Log(std::string(why) + " 시작 → " + m.tag);
        // 1) 무엇을 바꿀지
        struct Need { const FileEnt *f; std::string data; bool fromLocal = false; };
        std::vector<Need> need; uint64_t dlTotal = 0, wrTotal = 0;
        prog.set(1, "깔린 파일 확인 중");
        for (auto &f : m.files) {
            std::string cur; uint32_t e;
            if (P.readAll(Join(game, f.path), cur, e) && cur.size() == f.size && ShaOf(cur) == f.sha) continue;
            Need n; n.f = &f; need.push_back(n); wrTotal += f.size;
        }
        // 2) 디스크 자리
        uint64_t fs = P.freeSpace(game);
        if (fs && fs < wrTotal * 2 + 50ull * 1024 * 1024) {
            er = Err("E-DISK", "디스크 자리가 모자랍니다", "게임이 있는 드라이브에서 " + HumanSize(wrTotal * 2 + 50ull * 1048576) + " 이상 비운 뒤 다시 눌러 주세요.");
            er.add("필요", HumanSize(wrTotal * 2 + 50ull * 1048576)); er.add("남은 자리", HumanSize(fs)); LogErr(er); return false; }
        // 3) 받기 (설치기 옆 파일 먼저)
        for (auto &n : need) {
            if (hasLocal) {
                std::string d;
                if (ReadLocalFile(n.f->path, d) && d.size() == n.f->size && ShaOf(d) == n.f->sha) { n.data.swap(d); n.fromLocal = true; continue; }
            }
            dlTotal += n.f->size;
        }
        uint64_t dlDone = 0;
        for (auto &n : need) {
            if (n.fromLocal) continue;
            if (n.f->url.empty() || base.empty()) {
                er = Err("E-SRC", "넣을 파일을 구할 곳이 없습니다", "인터넷에 연결한 뒤 [다시 확인]을 누르거나, 설치기 옆에 '파일' 폴더를 같이 두고 다시 눌러 주세요.");
                er.add("필요한 파일", n.f->path); er.add("판 목록", net == 1 ? "읽음" : "못 읽음"); er.add("설치기 옆 '파일' 폴더", hasLocal ? "있음(이 파일은 다름)" : "없음"); LogErr(er); return false; }
            prog.set(1, "받는 중: " + n.f->path);
            { std::lock_guard<std::mutex> lk(prog.m); prog.file = n.f->path; prog.total = dlTotal; }
            HttpRes hr; std::string d;
            uint64_t before = dlDone;
            bool ok = P.http(base + n.f->url, d, hr, [&](uint64_t got, uint64_t) { std::lock_guard<std::mutex> lk(prog.m); prog.done = before + got; prog.pct = dlTotal ? (int)(prog.done * 100 / dlTotal) : 0; }, &cancel);
            if (cancel) { er = Err("E-CANCEL", "받기를 멈췄습니다", "아무것도 바꾸지 않았습니다. 다시 하려면 버튼을 다시 눌러 주세요."); Log("받기 취소"); return false; }
            if (!ok || hr.status != 200) {
                er = Err("E-DL-" + std::to_string(hr.status), "파일을 받지 못했습니다", "인터넷 연결을 확인하고 다시 눌러 주세요. 지금 깔린 판은 그대로입니다.");
                er.add("받던 파일", n.f->path + " (" + HumanSize(n.f->size) + ")"); er.add("주소", base + n.f->url); er.add("HTTP 상태", hr.status ? std::to_string(hr.status) : "응답 없음");
                er.add("받은 양", HumanSize(hr.got) + " / " + HumanSize(n.f->size));
                if (hr.err) er.add("연결 오류", std::to_string(hr.err) + " — " + P.errText(hr.err) + (hr.where.empty() ? "" : " (" + hr.where + ")"));
                LogErr(er); return false; }
            prog.set(2, "확인 중: " + n.f->path);
            std::string sh = ShaOf(d);
            if (d.size() != n.f->size || sh != n.f->sha) {
                er = Err("E-SHA", "받은 파일이 깨져 있습니다", "받는 중에 내용이 바뀌었습니다. 다시 눌러 주세요. 지금 깔린 판은 그대로입니다.");
                er.add("파일", n.f->path); er.add("주소", base + n.f->url); er.add("크기 (받은 / 맞는)", std::to_string(d.size()) + " / " + std::to_string(n.f->size));
                er.add("지문 (받은)", sh); er.add("지문 (맞는)", n.f->sha); LogErr(er); return false; }
            n.data.swap(d); dlDone += n.f->size;
        }
        // 4) 넣기: 먼저 모두 '.새것' 으로 쓰고 → 하나씩 바꿔 끼움 (실패하면 되돌림)
        prog.set(3, "넣는 중");
        P.mkdirs(Join(game, kModDir));
        for (auto &n : need) {
            std::string dst = Join(game, n.f->path), tmp = dst + ".새것"; uint32_t e = 0;
            P.mkdirs(DirOf(dst));
            if (!P.writeAll(tmp, n.data, e)) {
                for (auto &k : need) { uint32_t e2; P.removeFile(Join(game, k.f->path) + ".새것", e2); }
                er = Err(e == 5 ? "E-PERM" : "E-WRITE", e == 5 ? "게임 폴더에 쓸 권한이 없습니다" : "파일을 쓰지 못했습니다",
                         e == 5 ? "설치기를 마우스 오른쪽 → '관리자 권한으로 실행'으로 다시 열어 주세요. 지금 깔린 판은 그대로입니다." : "게임이 완전히 꺼졌는지, 백신이 막지 않는지 확인하고 다시 눌러 주세요. 지금 깔린 판은 그대로입니다.");
                ErrFile(er, tmp, e); LogErr(er); return false; }
        }
        std::vector<std::string> swapped;   // 바꿔 낀 것 (되돌릴 때)
        for (auto &n : need) {
            std::string dst = Join(game, n.f->path), tmp = dst + ".새것", bak = dst + ".예전"; uint32_t e = 0, e2;
            bool had = P.exists(dst);
            if (had) { P.removeFile(bak, e2); if (!P.moveReplace(dst, bak, e)) goto fail_swap; }
            if (!P.moveReplace(tmp, dst, e)) { if (had) P.moveReplace(bak, dst, e2); goto fail_swap; }
            swapped.push_back(n.f->path); continue;
        fail_swap:
            for (auto &s : swapped) { std::string d2 = Join(game, s); uint32_t e3; if (P.exists(d2 + ".예전")) P.moveReplace(d2 + ".예전", d2, e3); else P.removeFile(d2, e3); }
            for (auto &k : need) { uint32_t e3; P.removeFile(Join(game, k.f->path) + ".새것", e3); }
            er = Err(e == 5 || e == 32 ? "E-LOCK" : "E-SWAP", "파일을 바꿔 끼우지 못했습니다",
                     e == 32 ? "다른 프로그램이 이 파일을 쓰고 있습니다. 게임·백신·압축 프로그램을 끄고 다시 눌러 주세요. 원래 판으로 되돌려 두었습니다." : "게임이 완전히 꺼졌는지 확인하고 다시 눌러 주세요. 원래 판으로 되돌려 두었습니다.");
            ErrFile(er, dst, e); er.add("바꾼 뒤 되돌린 파일", std::to_string(swapped.size()) + "개"); LogErr(er); return false;
        }
        for (auto &s : swapped) { uint32_t e; P.removeFile(Join(game, s) + ".예전", e); }
        // 5) 전 판에만 있던 파일 지우기 (설정 파일은 목록에 없으니 그대로)
        if (inst.kind == 1) for (auto &f : inst.man.files) { bool keep = false; for (auto &n : m.files) if (n.path == f.path) keep = true; if (!keep) { uint32_t e; P.removeFile(Join(game, f.path), e); } }
        for (auto &r : m.remove) { uint32_t e; P.removeFile(Join(game, r), e); }
        // 6) 설치 정보
        Manifest info = m; info.date = P.now(); for (auto &f : info.files) f.url.clear();
        uint32_t e; P.writeAll(Join(game, kInfoFile), ManifestJson(info), e);
        prog.set(4, "끝");
        Log(std::string(why) + " 끝 → " + m.tag + Fmt(" (바꾼 파일 %d개, 받은 양 %s)", (int)need.size(), HumanSize(dlTotal).c_str()));
        Refresh();
        return true;
    }
    // 파일 검사: 깔린 판 목록과 지문 비교 → 다르면 그 판으로 다시 맞춤
    int Verify(std::vector<std::string> &bad) {
        bad.clear();
        for (auto &f : inst.man.files) { std::string d; uint32_t e; if (!P.readAll(Join(game, f.path), d, e) || d.size() != f.size || ShaOf(d) != f.sha) bad.push_back(f.path); }
        Log(Fmt("파일 검사: %d개 중 다른 것 %d개", (int)inst.man.files.size(), (int)bad.size()));
        return (int)bad.size();
    }
    bool Remove(ErrInfo &er) {
        std::string g;
        if (P.gameRunning(g)) { er = Err("E-GAME", "게임이 켜져 있습니다", "게임을 완전히 끈 뒤 다시 눌러 주세요. 아무것도 지우지 않았습니다."); er.add("켜진 프로그램", g); return false; }
        std::vector<std::string> files;
        if (inst.kind == 1) for (auto &f : inst.man.files) files.push_back(f.path);
        else { static const char *k[] = {"SAN14_DLSS/SAN14_DLSS.dll", "SAN14_DLSS/sl.interposer.dll", "SAN14_DLSS/sl.common.dll", "SAN14_DLSS/sl.dlss.dll", "SAN14_DLSS/sl.dlss_g.dll", "SAN14_DLSS/sl.reflex.dll",
                   "SAN14_DLSS/sl.pcl.dll", "SAN14_DLSS/nvngx_dlss.dll", "SAN14_DLSS/nvngx_dlssg.dll", "SAN14_DLSS/amd_fidelityfx_loader_dx12.dll", "SAN14_DLSS/amd_fidelityfx_framegeneration_dx12.dll"};
            for (auto x : k) files.push_back(x); }
        if (IsOurProxy(Join(game, "xinput1_3.dll")) && std::find(files.begin(), files.end(), "xinput1_3.dll") == files.end()) files.push_back("xinput1_3.dll");
        int n = 0;
        for (auto &f : files) {
            std::string p = Join(game, f); if (!P.exists(p)) continue;
            if (f == "xinput1_3.dll" && !IsOurProxy(p)) continue;   // 남의 xinput 은 안 지움
            uint32_t e = 0;
            if (!P.removeFile(p, e)) { er = Err(e == 5 ? "E-PERM" : "E-DEL", "파일을 지우지 못했습니다", e == 5 ? "설치기를 '관리자 권한으로 실행'으로 다시 열어 주세요." : "게임이 완전히 꺼졌는지 확인하고 다시 눌러 주세요.");
                ErrFile(er, p, e); er.add("지운 파일", std::to_string(n) + "개"); LogErr(er); return false; }
            n++;
        }
        uint32_t e; P.removeFile(Join(game, kInfoFile), e);
        Log(Fmt("제거 끝 (지운 파일 %d개, 설정·기록은 남김)", n));
        Refresh();
        return true;
    }
};
}  // namespace fg
