// 리눅스에서 설치기 하는 일 시험 + 화면 그림 뽑기
#include "canvas_cairo.h"
#include "test_plat.h"
#include <cairo.h>
#include <cstdio>

using namespace fg;
static int g_ok = 0, g_bad = 0;
#define CHECK(c, msg) do { if (c) { g_ok++; printf("  OK  %s\n", msg); } else { g_bad++; printf("  ✗✗  %s  (%s:%d)\n", msg, __FILE__, __LINE__); } } while (0)

static std::string Root = "/tmp/fgtest";
static void Sh(const std::string &c) { if (system(c.c_str())) {} }
static std::string Blob(const std::string &tag, const std::string &name, size_t n) { std::string s; s.reserve(n); unsigned x = 2166136261u; for (char c : tag + name) x = (x ^ (unsigned char)c) * 16777619u; for (size_t i = 0; i < n; i++) { x = x * 1103515245u + 12345u; s += (char)(x >> 16); } return s; }

struct Host0 : Host {
    std::string copied, opened, picked; std::string replaced;
    void run(std::function<void()> j) override { j(); }
    void copy(const std::string &s) override { copied = s; }
    void open(const std::string &p) override { opened = p; }
    std::string pickFolder() override { return picked; }
    void replaceSelf(const std::string &d) override { replaced = d; }
    void redraw() override {}
};

// 가짜 저장소 만들기: 판마다 파일, 공용 파일은 지문 폴더에 한 번만
struct RepoFile { std::string path; std::string data; };
static void PutRelease(TestPlat &P, const std::string &repo, const std::string &tag, const std::string &date, std::vector<RepoFile> files, Index &idx, const std::string &title, std::vector<std::string> notes) {
    Manifest m; m.tag = tag; m.date = date;
    for (auto &f : files) {
        FileEnt e; e.path = f.path; e.size = f.data.size(); e.sha = ShaOf(f.data); e.url = "updates/files/" + e.sha.substr(0, 16) + "/" + f.path.substr(f.path.find_last_of('/') + 1);
        uint32_t er; P.mkdirs(DirOf(Join(repo, e.url))); P.writeAll(Join(repo, e.url), f.data, er); m.files.push_back(e);
    }
    uint32_t er; P.mkdirs(Join(repo, "updates/" + tag)); P.writeAll(Join(repo, "updates/" + tag + "/manifest.json"), ManifestJson(m), er);
    Release r; r.tag = tag; r.date = date; r.title = title; r.notes = notes; r.game = "11월 5일 업데이트판"; r.manifest = "updates/" + tag + "/manifest.json"; idx.rels.insert(idx.rels.begin(), r);
}
static void WriteIndex(TestPlat &P, const std::string &repo, const Index &idx) {
    std::string o = "{\n \"installer\": " + std::to_string(idx.installer) + ",\n \"installer_url\": " + JEsc(idx.instUrl) + ",\n \"installer_sha256\": " + JEsc(idx.instSha) + ",\n \"installer_size\": " + std::to_string(idx.instSize) + ",\n \"releases\": [\n";
    for (size_t i = 0; i < idx.rels.size(); i++) { auto &r = idx.rels[i];
        o += "  {\"tag\": " + JEsc(r.tag) + ", \"date\": " + JEsc(r.date) + ", \"title\": " + JEsc(r.title) + ", \"game\": " + JEsc(r.game) + ", \"manifest\": " + JEsc(r.manifest) + ", \"notes\": [";
        for (size_t k = 0; k < r.notes.size(); k++) o += (k ? ", " : "") + JEsc(r.notes[k]); o += "]}" + std::string(i + 1 < idx.rels.size() ? ",\n" : "\n"); }
    o += " ]\n}\n"; uint32_t e; P.writeAll(Join(repo, "updates/index.json"), o, e);
}
static std::vector<RepoFile> Payload(const std::string &tag, bool newDll) {
    return {{"xinput1_3.dll", "MZ..SAN14DLSS-PROXY-R4.." + Blob("p", "x", 13000)},
            {"SAN14_DLSS/SAN14_DLSS.dll", Blob(newDll ? tag : "v1.0", "body", 660000)},
            {"SAN14_DLSS/sl.interposer.dll", Blob("sl", "interposer", 650000)},
            {"SAN14_DLSS/nvngx_dlss.dll", Blob("nv", "dlss", 2400000)},
            {"SAN14_DLSS/nvngx_dlssg.dll", Blob("nv", "dlssg", 750000)},
            {"SAN14_DLSS/amd_fidelityfx_framegeneration_dx12.dll", Blob("amd", "fg", 1500000)}};
}
static void Fresh(TestPlat &P) {
    Sh("rm -rf " + Root + " && mkdir -p " + Root + "/game/SAN14_기록 " + Root + "/repo " + Root + "/setup");
    P.gameDir = Root + "/game"; P.repoDir = Root + "/repo"; P.exe = Root + "/setup/프레임생성모드_설치기.exe";
    uint32_t e; P.writeAll(Root + "/game/SAN14CE_KO.exe", "game", e);
    P.si.gpu = "NVIDIA GeForce RTX 4080 SUPER"; P.si.vendor = 0x10DE; P.si.rtxGen = 40; P.si.driver = "610.88"; P.si.display = "4K 160Hz"; P.si.hdr = 1; P.si.hags = 1;
    P.running.clear(); P.netMode = 0; P.fakeFree = 0; P.readonlyPrefix.clear(); P.lockedFile.clear(); P.httpLog.clear(); P.repoName = "san14ce-framegen-mod";
    Index idx; idx.installer = 1;
    PutRelease(P, P.repoDir, "v1.0", "2026-11-29", Payload("v1.0", false), idx, "첫 정식판", {"프레임 생성 2배~6배·자동 배수", "DLSS 업스케일·DLAA·화질 고르기", "HDR · 화면 프레임 제한"});
    PutRelease(P, P.repoDir, "v1.1", "2026-12-03", Payload("v1.1", true), idx, "글자 번짐 줄임", {"만든 프레임에서 지도 이름표가 덜 번지게 고쳤습니다", "설정 창 설명을 다듬었습니다"});
    WriteIndex(P, P.repoDir, idx);
}
static int Count(const std::vector<std::string> &v, const std::string &k) { int n = 0; for (auto &s : v) if (s.find(k) != std::string::npos) n++; return n; }
static bool FileIs(TestPlat &P, const std::string &p, const std::string &d) { std::string x; uint32_t e; return P.readAll(p, x, e) && x == d; }

static void Tests() {
    TestPlat P; ErrInfo er;
    printf("== 1. 처음 설치 (깃허브)\n");
    Fresh(P); { App A(P); A.Start(); CHECK(A.game == Root + "/game", "게임 폴더 찾음"); CHECK(A.inst.kind == 0, "깔린 판 없음");
        CHECK(A.FetchIndex() && A.Latest() && A.Latest()->tag == "v1.1", "판 목록: 최신 v1.1");
        Manifest m; CHECK(A.FetchManifest(A.idx.rels[1], m, er) && m.tag == "v1.0", "v1.0 파일 목록 받음");
        CHECK(A.Install(m, er, "설치"), "v1.0 설치");
        CHECK(A.inst.kind == 1 && A.inst.tag == "v1.0", "설치 정보 = v1.0");
        CHECK(FileIs(P, Root + "/game/SAN14_DLSS/SAN14_DLSS.dll", Payload("v1.0", false)[1].data), "본체 파일 맞음");
        CHECK(P.exists(Root + "/game/xinput1_3.dll") && A.IsOurProxy(Root + "/game/xinput1_3.dll"), "xinput1_3.dll 들어감(우리 것)");
        CHECK(!P.exists(Root + "/game/SAN14_DLSS/SAN14_DLSS.dll.새것") && !P.exists(Root + "/game/SAN14_DLSS/SAN14_DLSS.dll.예전"), "임시 파일 안 남음");
        A.LoadLogTail(); CHECK(Count(A.logTail, "설치 끝 → v1.0") == 1, "설치 기록 남음"); }
    printf("== 2. 업데이트 v1.0 → v1.1 (바뀐 파일만 받음) + 설정 그대로\n");
    { uint32_t e; P.writeAll(Root + "/game/SAN14_DLSS/설정.txt", "fg=1\r\ndlss_model=2\r\n", e);
        App A(P); A.Start(); A.FetchIndex(); CHECK(A.UpdateAvail(), "업데이트 있음 표시");
        Manifest m; A.FetchManifest(A.idx.rels[0], m, er); P.httpLog.clear();
        CHECK(A.Install(m, er, "업데이트"), "업데이트 성공");
        CHECK(Count(P.httpLog, "updates/files/") == 1, "받은 파일 1개(본체만)");
        CHECK(A.inst.tag == "v1.1" && !A.UpdateAvail(), "깔린 판 v1.1, 최신판");
        CHECK(FileIs(P, Root + "/game/SAN14_DLSS/설정.txt", "fg=1\r\ndlss_model=2\r\n"), "설정.txt 그대로"); }
    printf("== 3. 버전 되돌리기 v1.1 → v1.0\n");
    { App A(P); A.Start(); A.FetchIndex(); Manifest m; A.FetchManifest(A.idx.rels[1], m, er); CHECK(A.Install(m, er, "버전 되돌리기") && A.inst.tag == "v1.0", "v1.0 으로 되돌림");
        CHECK(FileIs(P, Root + "/game/SAN14_DLSS/SAN14_DLSS.dll", Payload("v1.0", false)[1].data), "본체가 v1.0 내용"); }
    printf("== 4. 파일 검사 → 고치기\n");
    { uint32_t e; P.writeAll(Root + "/game/SAN14_DLSS/sl.interposer.dll", "broken", e);
        App A(P); A.Start(); std::vector<std::string> bad; CHECK(A.Verify(bad) == 1 && bad[0] == "SAN14_DLSS/sl.interposer.dll", "깨진 파일 1개 찾음");
        A.FetchIndex(); Manifest m; A.FetchManifest(A.idx.rels[1], m, er); P.httpLog.clear(); CHECK(A.Install(m, er, "파일 고치기"), "고치기 성공");
        CHECK(Count(P.httpLog, "updates/files/") == 1 && A.Verify(bad) == 0, "그 파일만 받아 고침, 다시 검사 0개"); }
    printf("== 5. 오류: 게임 켜짐 / 인터넷 끊김 / 받다 끊김 / 깨진 파일 / 디스크 / 권한 / 잠긴 파일\n");
    { App A(P); A.Start(); A.FetchIndex(); Manifest m; A.FetchManifest(A.idx.rels[0], m, er);
        P.running = "SAN14CE_KO.exe"; CHECK(!A.Install(m, er, "업데이트") && er.code == "E-GAME", "게임 켜짐 → E-GAME"); P.running.clear();
        P.netMode = 2; er = ErrInfo(); CHECK(!A.Install(m, er, "업데이트") && er.code.rfind("E-DL", 0) == 0, ("받다 끊김 → " + er.code).c_str());
        bool hasUrl = false, hasGot = false; for (auto &d : er.d) { if (d.first == "주소") hasUrl = true; if (d.first == "받은 양") hasGot = true; } CHECK(hasUrl && hasGot, "오류 내용에 주소·받은 양");
        CHECK(A.inst.tag == "v1.0" && FileIs(P, Root + "/game/SAN14_DLSS/SAN14_DLSS.dll", Payload("v1.0", false)[1].data), "실패해도 v1.0 그대로");
        P.netMode = 3; er = ErrInfo(); CHECK(!A.Install(m, er, "업데이트") && er.code == "E-SHA", "깨진 파일 → E-SHA (지문 비교)");
        P.netMode = 0; P.fakeFree = 1024 * 1024; er = ErrInfo(); CHECK(!A.Install(m, er, "업데이트") && er.code == "E-DISK", "디스크 모자람 → E-DISK"); P.fakeFree = 0;
        P.readonlyPrefix = Root + "/game/SAN14_DLSS/SAN14_DLSS.dll"; er = ErrInfo(); CHECK(!A.Install(m, er, "업데이트") && er.code == "E-PERM", "권한 없음 → E-PERM"); P.readonlyPrefix.clear();
        bool hasErr5 = false; for (auto &d : er.d) if (d.first == "윈도우 오류" && d.second.rfind("5 —", 0) == 0) hasErr5 = true; CHECK(hasErr5, "오류 내용에 윈도우 오류 5 + 뜻");
        P.lockedFile = Root + "/game/SAN14_DLSS/SAN14_DLSS.dll"; er = ErrInfo(); CHECK(!A.Install(m, er, "업데이트") && er.code == "E-LOCK", "잠긴 파일 → E-LOCK"); P.lockedFile.clear();
        CHECK(FileIs(P, Root + "/game/SAN14_DLSS/SAN14_DLSS.dll", Payload("v1.0", false)[1].data) && !P.exists(Root + "/game/SAN14_DLSS/SAN14_DLSS.dll.새것"), "잠김 뒤에도 v1.0 그대로·임시 파일 정리");
        std::string t = er.text(); CHECK(t.find("[프레임 생성 모드 설치기 오류 E-LOCK]") == 0 && t.find("그래픽카드: NVIDIA GeForce RTX 4080 SUPER") != std::string::npos, "복사 글자: 오류 번호·PC 정보 들어감"); }
    printf("== 6. 인터넷 없이 설치기 옆 '파일' 폴더로 설치 + 판 목록 오류\n");
    Fresh(P); { auto pl = Payload("v1.1", true); Manifest m; m.tag = "v1.1"; m.date = "2026-12-03";
        for (auto &f : pl) { FileEnt e; e.path = f.path; e.size = f.data.size(); e.sha = ShaOf(f.data); m.files.push_back(e); uint32_t er2; P.mkdirs(DirOf(Root + "/setup/파일/" + f.path)); P.writeAll(Root + "/setup/파일/" + f.path, f.data, er2); }
        uint32_t er2; P.writeAll(Root + "/setup/파일/manifest.json", ManifestJson(m), er2);
        P.netMode = 1; App A(P); A.Start(); CHECK(A.hasLocal && A.local.tag == "v1.1", "설치기 옆 파일 v1.1 알아봄");
        CHECK(!A.FetchIndex() && A.net == 2 && A.netErr.code == "E-NET-0", "인터넷 끊김 → E-NET-0");
        bool hasConn = false; for (auto &d : A.netErr.d) if (d.first == "연결 오류" && d.second.find("12029") != std::string::npos) hasConn = true; CHECK(hasConn, "오류 내용에 연결 오류 12029");
        { std::string big; uint32_t e3; std::string bp = Root + "/setup/파일/SAN14_DLSS/nvngx_dlss.dll"; P.readAll(bp, big, e3); P.removeFile(bp, e3);
          for (size_t i = 0, k = 0; i < big.size(); i += 1000000, k++) P.writeAll(bp + Fmt(".%03d", (int)k), big.substr(i, 1000000), e3); }   // 큰 파일을 조각으로
        P.httpLog.clear(); CHECK(A.Install(A.local, er, "설치") && A.inst.tag == "v1.1", "인터넷 없이 설치 (큰 파일은 조각 이어 붙임)");
        CHECK(P.httpLog.empty(), "인터넷 안 씀"); }
    printf("== 7. 정보 없는 판(시험판) 알아보기 · 제거 · 남의 xinput 은 안 지움\n");
    Fresh(P); { uint32_t e; P.mkdirs(Root + "/game/SAN14_DLSS"); P.writeAll(Root + "/game/SAN14_DLSS/SAN14_DLSS.dll", "test build", e); P.writeAll(Root + "/game/xinput1_3.dll", "MZ SAN14DLSS-PROXY-R4", e); P.writeAll(Root + "/game/SAN14_DLSS/설정.txt", "fg=1", e);
        App A(P); A.Start(); CHECK(A.inst.kind == 2, "시험판 → 정보 없는 판");
        CHECK(A.Remove(er), "제거 성공"); CHECK(!P.exists(Root + "/game/xinput1_3.dll") && !P.exists(Root + "/game/SAN14_DLSS/SAN14_DLSS.dll"), "우리 파일 지움");
        CHECK(P.exists(Root + "/game/SAN14_DLSS/설정.txt"), "설정.txt 남김");
        P.writeAll(Root + "/game/xinput1_3.dll", "MZ someone else", e); A.Refresh(); bool warn = false; for (auto &m : A.mods) if (m.state == 2) warn = true; CHECK(warn, "남의 xinput1_3.dll → 자리 겹침 경고");
        P.writeAll(Root + "/game/SAN14_DLSS/SAN14_DLSS.dll", "x", e); A.Refresh(); CHECK(A.Remove(er) && P.exists(Root + "/game/xinput1_3.dll"), "제거해도 남의 xinput 은 남김"); }
    printf("== 8. 저장소 이름 바뀌기 전 주소로도 찾음\n");
    Fresh(P); { Sh("true"); P.repoName = "san14ce-dlss-mod"; App A(P); A.Start(); CHECK(A.FetchIndex() && A.repoIdx == 1, "두 번째 이름(san14ce-dlss-mod)에서 판 목록 읽음"); }
    printf("== 9. 함께 쓰는 모드 · 게임 적용 확인 읽기\n");
    Fresh(P); { uint32_t e; for (auto f : {"dxgi.dll", "SAN14_ModPack.dll", "SeasonSync.dll", "d3d11.dll", "d3d11_chain.dll", "SAN14_Condition.dll", "dinput8.dll", "AI모드_설치관리자.exe", "version.dll", "SAN14CE_MapExpand.ini"}) P.writeAll(Root + "/game/" + f, "x", e);
        P.writeAll(Root + "/game/_SAN14_SeasonMap_installed.txt", "계절 맵 v26k57 설치\n", e);
        P.mkdirs(Root + "/game/SAN14_기록/DLSS_기록/평소_최근");
        P.writeAll(Root + "/game/SAN14_기록/DLSS_기록/평소_최근/기록.log", "[ 10.1] 리플렉스 켬, 프레임 상한 157.0 fps → 0\n[ 17.0] DLSS 설정: 단계 DLAA, 출력 2560x1440, 모델 자동(엔비디아 권장) → 0\n[ 17.1] 프레임 생성 켬 2배 → 0\n[ 20.0] 9단계 설정: HDR 켬(윈도우 HDR 일 때)\n[ 44.3] 구간 프레임 (16.8초, 화면 2560x1440): 실제 75.3 fps → 화면에 150.7 fps, 프레임 생성 켜진 프레임 100%\n", e);
        App A(P); A.Start(); int on = 0; for (auto &m : A.mods) on += m.state == 1; CHECK(on == 5, "모드 5개 알아봄(맵 확장 포함, AI 모드는 안 셈)");
        bool sv = false; for (auto &m : A.mods) if (m.name == "계절 맵" && m.ver == "v26k57") sv = true; CHECK(sv, "계절 맵 판 v26k57 읽음");
        CHECK(A.applied.have && A.applied.ok == 1, "게임 적용 확인: 정상");
        CHECK(A.applied.summary.find("프레임 생성 2배") != std::string::npos && A.applied.summary.find("DLAA") != std::string::npos && A.applied.summary.find("HDR") != std::string::npos && A.applied.summary.find("리플렉스") != std::string::npos, ("켜진 기능 요약: " + A.applied.summary).c_str());
        CHECK(A.applied.fps == "진짜 75 → 화면 151 fps", ("프레임: " + A.applied.fps).c_str()); }
    printf("== 10. 판 번호 비교·JSON\n");
    CHECK(VerCmp("v1.0", "v1.1") < 0 && VerCmp("v1.10", "v1.9") > 0 && VerCmp("v1.0a", "v1.0") > 0 && VerCmp("v1.0a", "v1.1") < 0 && VerCmp("v2.0", "v2.0") == 0, "판 번호 비교");
    { J j; CHECK(ParseJson("{\"a\":\"\\uD55C\\uAE00\",\"b\":[1,2,{\"c\":true}]}", j) && j.str("a") == "한글" && j["b"].a.size() == 3, "JSON 한글·배열"); }
    CHECK(!SafeRel("../x.dll") && !SafeRel("C:/x") && !SafeRel("/abs") && SafeRel("SAN14_DLSS/a.dll"), "게임 폴더 밖 경로 막음");
    CHECK(ShaOf("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "SHA-256 맞음");
}

// ---------------------------------------------------------------- 화면 그림
static void Shot(UI &ui, const std::string &name, float K = 1.5f) {
    cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, (int)(1240 * K), (int)(940 * K));
    cairo_t *cr = cairo_create(s);
    { CairoCanvas c(cr, K, "res/hero.png", "res/title.png"); ui.Draw(c); }
    cairo_surface_write_to_png(s, ("shots/" + name + ".png").c_str()); cairo_destroy(cr); cairo_surface_destroy(s);
    printf("  그림 %s\n", name.c_str());
}
static void Shots() {
    Sh("mkdir -p shots");
    TestPlat P; Host0 H;
    // a) 처음 (깔린 것 없음, 깃허브 됨) + 다른 모드들
    Fresh(P); { uint32_t e; for (auto f : {"dxgi.dll", "SAN14_ModPack.dll", "SeasonSync.dll", "d3d11.dll", "d3d11_chain.dll", "SAN14_Condition.dll", "dinput8.dll", "AI모드_설치관리자.exe", "version.dll", "SAN14CE_MapExpand.ini"}) P.writeAll(Root + "/game/" + f, "x", e);
        P.writeAll(Root + "/game/_SAN14_SeasonMap_installed.txt", "계절 맵 v26k57 설치\n", e); }
    { App A(P); A.Start(); A.FetchIndex(); UI ui(A, H); Shot(ui, "01_처음_설치전"); }
    // b) v1.0 깔림 → v1.1 나옴, 게임 적용 확인 있음
    { App A(P); A.Start(); A.FetchIndex(); Manifest m; ErrInfo er; A.FetchManifest(A.idx.rels[1], m, er); A.Install(m, er, "설치");
        uint32_t e; P.mkdirs(Root + "/game/SAN14_기록/DLSS_기록/평소_최근");
        P.writeAll(Root + "/game/SAN14_기록/DLSS_기록/평소_최근/기록.log", "[ 10.1] 리플렉스 켬, 프레임 상한 157.0 fps → 0\n[ 17.0] DLSS 설정: 단계 DLAA, 출력 2560x1440 → 0\n[ 17.1] 프레임 생성 켬 2배 → 0\n[ 20.0] 9단계 설정: HDR 켬(윈도우 HDR 일 때)\n[ 44.3] 구간 프레임 (16.8초, 화면 2560x1440): 실제 75.3 fps → 화면에 150.7 fps\n", e);
        A.Refresh(); UI ui(A, H); Shot(ui, "02_업데이트있음");
        ui.tab = 1; Shot(ui, "03_탭_바뀐내용"); ui.tab = 2; Shot(ui, "04_탭_함께쓰기"); ui.tab = 3; A.LoadLogTail(); Shot(ui, "05_탭_기록"); ui.tab = 0;
        ui.ov = UI::OV_ROLL; ui.rollSel = 1; Shot(ui, "06_되돌리기창");
        ui.ov = UI::OV_PROG; A.prog.stage = 1; A.prog.line = "받는 중: SAN14_DLSS/nvngx_dlss.dll"; A.prog.pct = 46; A.prog.done = 46ull << 20; A.prog.total = 100ull << 20; Shot(ui, "07_진행창");
        P.netMode = 2; Manifest m2; A.FetchManifest(A.idx.rels[0], m2, er); P.netMode = 2; ErrInfo er2; A.Install(m2, er2, "업데이트"); P.netMode = 0;
        ui.ShowErr(er2); Shot(ui, "08_오류창_받기끊김");
        P.lockedFile = Root + "/game/SAN14_DLSS/SAN14_DLSS.dll"; ErrInfo er3; A.Install(m2, er3, "업데이트"); P.lockedFile.clear(); ui.ShowErr(er3); Shot(ui, "09_오류창_잠긴파일");
        ui.ShowDone("업데이트를 마쳤습니다", {"v1.1 을(를) 넣었습니다. 게임을 켜면 바로 적용됩니다.", "설정(그래픽 탭)은 그대로입니다.", "게임 안 환경설정 → 그래픽 탭에서 기능을 바꿀 수 있습니다."}); Shot(ui, "10_끝창");
        ui.ov = UI::OV_NONE; ui.Ask("제거", "프레임 생성 모드 파일을 지웁니다. 그래픽 탭 설정(설정.txt)과 기록은 남겨 둡니다. 게임은 모드 없이 원래대로 돌아갑니다.", "제거", [] {}); Shot(ui, "11_확인창_제거");
        ui.ov = UI::OV_NONE;
        A.Install(m2, er, "업데이트"); A.Refresh(); Shot(ui, "12_최신판");
        P.running = "SAN14CE_KO.exe"; A.Refresh(); Shot(ui, "13_게임켜짐"); P.running.clear(); }
    // c) 인터넷 끊김 + 라데온 PC + 새 설치기 알림
    { P.netMode = 1; P.si = SysInfo(); P.si.gpu = "AMD Radeon RX 7900 XTX"; P.si.vendor = 0x1002; P.si.driver = "32.0.21025.1"; P.si.display = "1440p 165Hz"; P.si.hdr = 1; P.si.hags = 1;
        App A(P); A.Start(); A.FetchIndex(); UI ui(A, H); Shot(ui, "14_인터넷끊김_라데온"); ui.ShowErr(A.netErr); Shot(ui, "15_오류창_판목록"); P.netMode = 0; }
    { Index idx; uint32_t e; std::string t; P.readAll(P.repoDir + "/updates/index.json", t, e); std::string why; ParseIndex(t, idx, why); idx.installer = 2; idx.instUrl = "updates/installer/FrameGenSetup.exe"; WriteIndex(P, P.repoDir, idx);
        P.si.gpu = "NVIDIA GeForce RTX 5080"; P.si.vendor = 0x10DE; P.si.rtxGen = 50; P.si.driver = "610.88"; P.si.display = "4K 240Hz"; P.si.hdr = 0; P.si.hags = 0;
        App A(P); A.Start(); A.FetchIndex(); UI ui(A, H); Shot(ui, "16_RTX50_새설치기_HDR꺼짐_예약꺼짐"); }
    // d) 게임 폴더 못 찾음
    { P.gameDir = ""; App A(P); A.Start(); A.FetchIndex(); UI ui(A, H); Shot(ui, "17_게임폴더없음"); }
}

int RealPkg();
int RepoPkg(const char *repo);
int main(int argc, char **argv) {
    std::string mode = argc > 1 ? argv[1] : "all";
    if (mode == "real") return RealPkg();
    if (mode == "repo" && argc > 2) return RepoPkg(argv[2]);
    if (mode == "test" || mode == "all") { Tests(); printf("\n결과: 통과 %d, 실패 %d\n", g_ok, g_bad); }
    if (mode == "shots" || mode == "all") Shots();
    return g_bad ? 1 : 0;
}
// 진짜 묶음으로 설치·검사·제거 (리눅스 임시 폴더)
int RealPkg() {
    TestPlat P; Sh("rm -rf /tmp/fgreal && mkdir -p /tmp/fgreal/game/SAN14_기록");
    uint32_t e; P.writeAll("/tmp/fgreal/game/SAN14CE_KO.exe", "game", e);
    P.gameDir = "/tmp/fgreal/game"; P.exe = "/home/claude/fgsetup/rel/FrameGenSetup.exe"; P.netMode = 1;
    App A(P); A.Start(); ErrInfo er;
    printf("묶음 판 %s, 파일 %d개\n", A.local.tag.c_str(), (int)A.local.files.size());
    bool ok = A.hasLocal && A.Install(A.local, er, "설치"); printf("설치 %s %s\n", ok ? "성공" : "실패", er.code.c_str());
    std::vector<std::string> bad; int n = A.Verify(bad); printf("검사: 다른 파일 %d개\n", n);
    ok = ok && n == 0 && A.Remove(er); printf("제거 %s\n", ok ? "성공" : "실패");
    int left = 0; for (auto &f : A.local.files) left += P.exists(Join(P.gameDir, f.path)); printf("남은 우리 파일 %d개\n", left);
    return ok && left == 0 ? 0 : 1;
}

// 올릴 저장소 그대로 시험: 설치기 옆 '파일' 없이 깃허브(저장소 폴더)에서만 받아 설치 → 검사 → 업데이트 없음 확인 → 제거
int RepoPkg(const char *repo) {
    TestPlat P; Sh("rm -rf /tmp/fgrepo && mkdir -p /tmp/fgrepo/game/SAN14_기록 /tmp/fgrepo/setup");
    uint32_t e; P.writeAll("/tmp/fgrepo/game/SAN14CE_KO.exe", "game", e);
    P.gameDir = "/tmp/fgrepo/game"; P.repoDir = repo; P.exe = "/tmp/fgrepo/setup/프레임생성모드_설치기.exe";
    App A(P); A.Start(); ErrInfo er;
    bool ok = !A.hasLocal && A.FetchIndex(); printf("판 목록 %s · 최신 %s · 설치기 v%d (주소 %s)\n", ok ? "읽음" : "실패", A.Latest() ? A.Latest()->tag.c_str() : "-", A.idx.installer, A.base.c_str());
    Manifest m; ok = ok && A.FetchManifest(*A.Latest(), m, er); printf("파일 목록 %s %d개 %s\n", ok ? "읽음" : "실패", (int)m.files.size(), er.code.c_str());
    ok = ok && A.Install(m, er, "설치"); printf("설치 %s %s %s\n", ok ? "성공" : "실패", er.code.c_str(), er.title.c_str());
    A.Refresh(); printf("깔린 판 %s (kind %d) · 업데이트 있음 %d · 설치기 새 판 %d\n", A.inst.tag.c_str(), A.inst.kind, (int)A.UpdateAvail(), (int)(A.idx.installer > kInstallerVer));
    std::vector<std::string> bad; int n = A.Verify(bad); printf("검사: 다른 파일 %d개\n", n);
    ok = ok && n == 0 && A.inst.kind == 1 && !A.UpdateAvail() && A.Remove(er); printf("제거 %s\n", ok ? "성공" : "실패");
    int left = 0; for (auto &f : m.files) left += P.exists(Join(P.gameDir, f.path)); printf("남은 우리 파일 %d개\n", left);
    return ok && left == 0 ? 0 : 1;
}
