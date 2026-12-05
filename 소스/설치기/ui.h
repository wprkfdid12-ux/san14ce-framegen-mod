// 프레임 생성 모드 설치기 — 화면 (그리기·누르기). 그리는 도구는 Canvas (윈도우 = GDI+, 리눅스 시안 = Cairo)
#pragma once
#include "app.h"
#include <cmath>

namespace fg {

struct Col { uint8_t r = 0, g = 0, b = 0, a = 255; };
inline Col C(uint32_t rgb, uint8_t a = 255) { return Col{(uint8_t)(rgb >> 16), (uint8_t)(rgb >> 8), (uint8_t)rgb, a}; }
struct Rc { float x = 0, y = 0, w = 0, h = 0; bool in(float px, float py) const { return px >= x && py >= y && px < x + w && py < y + h; } };
struct Fnt { float px = 14; bool bold = false; int face = 0; };   // face 0 고딕, 1 바탕, 2 고정폭
inline Fnt F(float px, bool bold = false, int face = 0) { Fnt f; f.px = px; f.bold = bold; f.face = face; return f; }
struct Canvas {
    virtual ~Canvas() {}
    virtual void fill(Rc r, Col c) = 0;
    virtual void round(Rc r, float rad, Col fill, Col stroke, float sw) = 0;      // a=0 이면 그 칠 안 함
    virtual void grad(Rc r, Col a, Col b, bool vertical, float rad) = 0;
    virtual void glow(float cx, float cy, float rx, float ry, Col c) = 0;          // 가운데 c → 가장자리 투명
    virtual void line(float x1, float y1, float x2, float y2, Col c, float w) = 0;
    virtual void dot(float cx, float cy, float r, Col c) = 0;
    virtual void image(int id, Rc dst, float alpha) = 0;                           // id 0 = 머리 그림(가득 채움), 1 = 제목 글자 그림
    virtual void text(const std::string &s, Fnt f, Col c, float x, float y) = 0;   // y = 글줄 위
    virtual float tw(const std::string &s, Fnt f) = 0;
    virtual float th(Fnt f) = 0;
    virtual void clip(Rc r) = 0;
    virtual void unclip() = 0;
    virtual void rot(float cx, float cy, float deg) = 0;
    virtual void unrot() = 0;
};
// 바깥(윈도우 창·리눅스 시안)이 해 줄 일
struct Host {
    virtual ~Host() {}
    virtual void run(std::function<void()> job) = 0;        // 뒤에서 (리눅스 시안은 바로)
    virtual void copy(const std::string &s) = 0;
    virtual void open(const std::string &pathOrUrl) = 0;
    virtual std::string pickFolder() = 0;
    virtual void replaceSelf(const std::string &exeData) = 0;
    virtual void redraw() = 0;
};

// 색 (2D 모드 설치기와 같은 집안)
static const uint32_t BG = 0x141110, CARD = 0x1d1916, LINE = 0x4a3d2c, INK = 0xefe6d2, DIM = 0xa99f8c, GOLD = 0xe8c07a, RED = 0xc8432f,
                      BOX = 0x151210, BOXL = 0x33291f, GREEN = 0x8fd08a, ORANGE = 0xffb15a, LAB = 0x9c8f77, CREAM = 0xf3e7cc;

class UI {
public:
    App &A; Host &H;
    int tab = 0, hover = -1, press = -1;
    float scroll[4] = {0, 0, 0, 0}, scrollMax[4] = {0, 0, 0, 0};
    enum Ov { OV_NONE, OV_PROG, OV_ERR, OV_DONE, OV_ROLL, OV_ASK } ov = OV_NONE;
    ErrInfo err; std::string doneTitle; std::vector<std::string> doneLines;
    std::string askTitle, askText, askYes; std::function<void()> askGo;
    int rollSel = -1; bool copied = false;
    std::string status = "준비";
    std::mutex mu;   // 뒤 일이 바꾸는 칸 (ov·err·status·done) 지킴
    struct Hot { Rc r; int id; bool en; };
    std::vector<Hot> hots;
    enum { H_MAIN = 1, H_ROLL, H_VERIFY, H_REINST, H_REMOVE, H_FOLDER, H_TAB0, H_TAB1, H_TAB2, H_TAB3, H_NEWINST, H_GITHUB,
           H_OV_CLOSE = 50, H_OV_COPY, H_OV_LOGDIR, H_OV_CANCEL, H_OV_YES, H_OV_GO, H_ROW0 = 100 };

    UI(App &a, Host &h) : A(a), H(h) {}

    // ------------------------------------------------ 글 맞추기 (겹침 없게: 넘치면 … 로 줄임, 줄바꿈은 띄어쓰기에서)
    std::string Fit(Canvas &c, const std::string &s, Fnt f, float w) {
        if (TW(c, s, f) <= w) return s;
        std::string t = s;
        while (!t.empty()) { size_t k = t.size(); do { k--; } while (k > 0 && ((unsigned char)t[k] & 0xC0) == 0x80); t.resize(k); if (TW(c, t + "…", f) <= w) return t + "…"; }   // 글자 하나(UTF-8 묶음)씩 뺌
        return "";
    }
    std::vector<std::string> Wrap(Canvas &c, const std::string &s, Fnt f, float w) {
        std::vector<std::string> out; size_t p = 0;
        while (p <= s.size()) {
            size_t e = s.find('\n', p); if (e == std::string::npos) e = s.size();
            std::string ln = s.substr(p, e - p);
            while (!ln.empty() && c.tw(ln, f) > w) {
                size_t cut = std::string::npos;
                for (size_t k = ln.size(); k-- > 1;) if (ln[k] == ' ' && c.tw(ln.substr(0, k), f) <= w) { cut = k; break; }
                if (cut == std::string::npos) {   // 띄어쓰기 없는 긴 글(주소 등)은 글자 단위로 나눔 — 자르지 않음
                    size_t k = 0, best = 0;
                    while (k < ln.size()) { size_t n = k + 1; while (n < ln.size() && ((unsigned char)ln[n] & 0xC0) == 0x80) n++; if (TW(c, ln.substr(0, n), f) > w) break; best = n; k = n; }
                    if (best == 0) best = std::min<size_t>(ln.size(), 1);
                    out.push_back(ln.substr(0, best)); ln = ln.substr(best); continue;
                }
                out.push_back(ln.substr(0, cut)); ln = ln.substr(cut + 1);
            }
            out.push_back(ln);
            if (e == s.size()) break; p = e + 1;
        }
        return out;
    }
    // ✔·✖·⟳ 는 글꼴에 없는 PC 가 있어 선으로 그림 (글자 폭 = 0.95em)
    static bool Pre(const std::string &s, const char *g) { return s.compare(0, strlen(g), g) == 0; }
    float IconW(Fnt f) { return f.px * 0.95f; }
    void Icon(Canvas &c, int kind, float x, float y, Fnt f, Col col) {
        float h = c.th(f), s = f.px * 0.62f, cx = x + IconW(f) / 2, cy = y + h / 2, w = std::max(1.6f, f.px * 0.13f);
        if (kind == 0) { c.line(cx - s * 0.5f, cy, cx - s * 0.12f, cy + s * 0.4f, col, w); c.line(cx - s * 0.12f, cy + s * 0.4f, cx + s * 0.55f, cy - s * 0.45f, col, w); }
        else if (kind == 1) { c.line(cx - s * 0.42f, cy - s * 0.42f, cx + s * 0.42f, cy + s * 0.42f, col, w); c.line(cx + s * 0.42f, cy - s * 0.42f, cx - s * 0.42f, cy + s * 0.42f, col, w); }
        else { float r = s * 0.62f; for (int i = 0; i < 24; i++) { float a0 = 0.6f + i * 0.21f, a1 = a0 + 0.21f; c.line(cx + r * cosf(a0), cy + r * sinf(a0), cx + r * cosf(a1), cy + r * sinf(a1), col, w); }
               float ax = cx + r * cosf(0.6f), ay = cy + r * sinf(0.6f); c.line(ax, ay, ax + s * 0.32f, ay - s * 0.05f, col, w); c.line(ax, ay, ax + s * 0.02f, ay - s * 0.34f, col, w); }
    }
    float TT(Canvas &c, const std::string &s0, Fnt f, Col col, float x, float y) {   // 앞 아이콘 처리 + 그림, 폭 돌려줌
        std::string s = s0; float x0 = x; int k = -1;
        if (Pre(s, "✔")) k = 0; else if (Pre(s, "✖")) k = 1; else if (Pre(s, "⟳")) k = 2;
        if (k >= 0) { Icon(c, k, x, y, f, col); s = s.substr(3); x += IconW(f); }
        c.text(s, f, col, x, y); return x - x0 + c.tw(s, f);
    }
    float TW(Canvas &c, const std::string &s, Fnt f) { if (Pre(s, "✔") || Pre(s, "✖") || Pre(s, "⟳")) return IconW(f) + c.tw(s.substr(3), f); return c.tw(s, f); }
    void T(Canvas &c, const std::string &s, Fnt f, uint32_t col, float x, float y, float maxw = 0, uint8_t a = 255) { TT(c, maxw > 0 ? Fit(c, s, f, maxw) : s, f, C(col, a), x, y); }
    void TR(Canvas &c, const std::string &s, Fnt f, uint32_t col, float right, float y) { TT(c, s, f, C(col), right - TW(c, s, f), y); }
    void TC(Canvas &c, const std::string &s, Fnt f, uint32_t col, Rc r) { float w = TW(c, s, f), h = c.th(f); TT(c, s, f, C(col), r.x + (r.w - w) / 2, r.y + (r.h - h) / 2); }
    void Hotspot(Rc r, int id, bool en = true) { hots.push_back(Hot{r, id, en}); }

    // ------------------------------------------------ 큰 버튼 상태
    struct Main { std::string t, s; bool en = true; int kind = 0; };   // kind 0 보통 1 흐림
    Main MainState() {
        Main m;
        if (A.game.empty()) { m.t = "게임 폴더 고르기"; m.s = "Steam 폴더에서 게임을 자동으로 못 찾았습니다 — 눌러서 고르기"; return m; }
        auto l = A.Latest();
        if (A.inst.kind == 0) {
            m.t = "설치";
            if (A.hasLocal && (A.net != 1 || !l || VerCmp(A.local.tag, l->tag) >= 0)) m.s = A.local.tag + " 넣기 · 설치기 옆 파일로 (인터넷 없이)";
            else if (A.net == 1 && l) m.s = l->tag + " 받아서 넣기 · 약 " + HumanSize(100ull * 1048576) + " (처음 한 번)";
            else if (A.net == 0) { m.s = "깃허브 판 목록 확인 중…"; m.en = false; }
            else { m.s = "깃허브 판 목록을 못 읽었습니다 — 인터넷 확인 뒤 누르면 다시 확인"; }
        } else if (A.inst.kind == 2) { m.t = "정식판으로 맞추기"; m.s = "정보 없는 판(시험판·직접 복사)이 깔려 있습니다 · 설정은 그대로"; }
        else if (A.UpdateAvail()) { m.t = "업데이트 → " + l->tag; m.s = "깃허브에서 새 판을 받아 바로 넣습니다 · 그래픽 탭 설정은 그대로 둡니다"; }
        else if (A.net == 2) { m.t = "다시 확인"; m.s = "깃허브 판 목록을 못 읽었습니다 · 지금 깔린 " + A.inst.tag + " 은 그대로 쓸 수 있습니다"; }
        else if (A.net == 0) { m.t = "확인 중…"; m.s = "깃허브에서 새 판이 있는지 보는 중"; m.en = false; }
        else { m.t = "최신판입니다"; m.s = A.inst.tag + " · 다시 넣으려면 아래 [다시 설치]"; m.en = false; m.kind = 1; }
        if (!A.gameOn.empty() && m.en) { m.s = "게임이 켜져 있습니다 — 게임을 끄면 누를 수 있습니다"; m.en = false; }
        return m;
    }

    // ------------------------------------------------ 그리기
    void Draw(Canvas &c) {
        std::lock_guard<std::recursive_mutex> sl(A.stateMu);
        std::lock_guard<std::mutex> lk(mu);
        hots.clear();
        c.fill(Rc{0, 0, 1240, 940}, C(BG));
        DrawHero(c); DrawVer(c); DrawButtons(c); DrawCoex(c); DrawStatus(c); DrawApplied(c); DrawRight(c); DrawFoot(c);
        if (ov != OV_NONE) DrawOverlay(c);
    }
    void DrawHero(Canvas &c) {
        Rc r{0, 0, 1240, 262};
        c.grad(r, C(0x1b1613), C(0x141110), true, 0);
        c.glow(1060, 20, 450, 280, C(RED, 56));
        // 오른쪽 그림 + 왼쪽·아래로 바탕색에 녹아듦
        Rc ir{640, 0, 600, 262};
        c.image(0, ir, 0.9f);
        c.grad(Rc{640, 0, 220, 262}, C(BG), C(BG, 0), false, 0);
        c.grad(Rc{640, 200, 600, 62}, C(BG, 0), C(BG), true, 0);
        // 프레임 칸 그림
        Rc sb{886, 178, 338, 72};
        c.round(sb, 0, C(0x100d0c, 184), C(0x8a6b3c, 150), 1);
        TR(c, "진짜 프레임 사이사이에 새로 만든 프레임", F(12.5f), 0xead6ab, 1210, 186);
        for (int i = 0; i < 7; i++) {
            Rc fr{898.f + i * 46, 216, 40, 26}; bool gen = i & 1;
            c.round(fr, 2, gen ? C(GOLD, 56) : C(BG, 140), gen ? C(GOLD) : C(INK, 166), 1.5f);
            TC(c, gen ? "생성" : "진짜", F(11, gen), gen ? GOLD : INK, fr);
        }
        T(c, "삼 국 지  1 4  ·  그 래 픽  모 드", F(13), GOLD, 36, 24);
        c.image(1, Rc{33, 44, 450, 82}, 1);
        T(c, "설치기", F(26, true), 0xd9cdb5, 500, 84);
        // 판 도장
        std::string tag = A.hasLocal ? A.local.tag : (A.Latest() ? A.Latest()->tag : (A.inst.kind == 1 ? A.inst.tag : "v1.0"));
        Fnt sf = F(22, true, 1); float sw = c.tw(tag, sf) + 18, sh = c.th(sf) + 6;
        float sx = 598, sy = 52;
        c.rot(sx + sw / 2, sy + sh / 2, 4);
        c.round(Rc{sx, sy, sw, sh}, 0, Col{0, 0, 0, 0}, C(RED), 3);
        T(c, tag, sf, RED, sx + 9, sy + 3);
        c.unrot();
        c.fill(Rc{36, 132, 52, 3}, C(RED));
        float x = 36; Fnt tf = F(19);
        T(c, "진짜 프레임 사이에 새 프레임을 끼워 넣어 지도가 ", tf, 0xe7dcc6, x, 146); x += c.tw("진짜 프레임 사이에 새 프레임을 끼워 넣어 지도가 ", tf);
        T(c, "두 배로 부드럽게", F(19, true), GOLD, x, 146); x += c.tw("두 배로 부드럽게", F(19, true));
        T(c, ". 엔비디아·라데온 모두.", tf, 0xe7dcc6, x, 146);
        // 칩
        std::vector<std::string> chips;
        auto l = A.Latest();
        chips.push_back((l && !l->game.empty() ? l->game : std::string("11월 5일 업데이트판")) + " 전용");
        chips.push_back("통합패치 함께");
        chips.push_back("계절 맵 · 2D · 기색 모드 함께");
        float cx = 36; Fnt cf = F(14);
        for (auto &s : chips) { float w = c.tw(s, cf) + 22; Rc rr{cx, 190, w, 30}; c.round(rr, 0, C(0x281e14, 166), C(0x8a6b3c), 1); TC(c, s, cf, 0xead6ab, rr); cx += w + 8; }
        { std::string s = "새 기능 · 엔진 성능 향상"; Fnt ef = F(14, true); float w = c.tw(s, ef) + 22; Rc rr{cx, 190, w, 30}; c.round(rr, 0, C(RED, 60), C(RED), 1.5f); TC(c, s, ef, 0xffd9c9, rr); }   // v1.1.0
    }
    void DrawVer(Canvas &c) {
        Rc r{24, 280, 673, 104};
        c.round(r, 0, C(BOX), C(BOXL), 1);
        T(c, "내 모드", F(14), LAB, 44, 294);
        std::string mine = A.game.empty() ? "—" : A.inst.kind == 1 ? A.inst.tag : A.inst.kind == 2 ? "?" : "없음";
        Fnt bf = F(42, true);
        T(c, mine, bf, A.inst.kind == 1 ? CREAM : DIM, 42, 312);
        T(c, A.game.empty() ? "게임 폴더를 못 찾음" : A.inst.kind == 1 ? "깔려 있음" : A.inst.kind == 2 ? "정보 없는 판 (시험판·직접 복사)" : "아직 안 깔림", F(13), DIM, 44, 362, 260);
        float mx = 44 + std::max(c.tw(mine, bf), 90.f) + 16;
        auto l = A.Latest(); bool isNew = A.UpdateAvail() || (l && A.inst.kind != 1);
        if (A.UpdateAvail()) { T(c, "→", F(40, true), RED, mx, 306); mx += 60; } else mx += 8;
        if (l) c.dot(mx + 4, 298.5f, 4.5f, isNew ? C(0xff8a3a) : C(GREEN));
        T(c, "깃허브 최신", F(14), LAB, mx + (l ? 15 : 0), 294);
        T(c, l ? l->tag : A.net == 0 ? "…" : "?", bf, A.UpdateAvail() ? ORANGE : CREAM, mx - 2, 312);
        T(c, l ? ShortDate(l->date) + " 공개" + (A.UpdateAvail() ? "" : " · 최신") : A.net == 0 ? "판 목록 읽는 중" : "깃허브 연결 실패", F(13), DIM, mx, 362, 200);
        // 게임 폴더
        bool ok = !A.game.empty();
        TR(c, ok ? "✔ 게임 폴더 찾음" : "✖ 게임 폴더를 골라 주세요", F(15, true), ok ? GREEN : 0xe7a08f, 677, 298);
        std::string gp = ok ? A.game : "Steam 폴더에서 자동으로 못 찾았습니다";
        std::string sp = gp; size_t k = sp.rfind("common"); if (k != std::string::npos && k > 0) sp = "…" + sp.substr(k - 1);
        sp = Fit(c, sp, F(13), 300);
        TR(c, sp, F(13), DIM, 677, 326);
        float bw = c.tw("바꾸기", F(13));
        Rc lr{677 - bw, 352, bw, 18}; T(c, "바꾸기", F(13), hover == H_FOLDER ? GOLD : LAB, lr.x, lr.y); c.line(lr.x, lr.y + 18, lr.x + bw, lr.y + 18, C(hover == H_FOLDER ? GOLD : LAB), 1);
        Hotspot(Rc{lr.x - 4, lr.y - 2, bw + 8, 22}, H_FOLDER);
    }
    void DrawButtons(Canvas &c) {
        Main m = MainState();
        Rc r{24, 396, 673, 96};
        bool hv = hover == H_MAIN && m.en, busy = ov == OV_PROG;
        if (m.en && !busy) {
            c.grad(r, hv ? C(0xb8402f) : C(0xa8392a), hv ? C(0x8d3022) : C(0x7f2a1f), true, 0);
            c.round(r, 0, Col{0, 0, 0, 0}, C(0xe2a65e), 1.5f);
            c.line(r.x + 1, r.y + 1.5f, r.x + r.w - 1, r.y + 1.5f, C(0xffdcaa, 90), 1);
        } else c.round(r, 0, C(m.kind == 1 ? 0x1f2a1e : 0x2a231c), C(m.kind == 1 ? 0x4f7a4c : 0x5b4a33), 1.5f);
        uint32_t tc = m.en ? 0xfff3dc : (m.kind == 1 ? GREEN : 0xb9ad96), sc = m.en ? 0xf3d6b3 : DIM;
        T(c, m.t, F(34, true), tc, 50, 408, 560);
        T(c, m.s, F(14), sc, 52, 456, 600);
        T(c, m.kind == 1 ? "✔" : "⟳", F(44), m.en ? 0xffeccd : DIM, 632, 410, 0, 140);
        Hotspot(r, H_MAIN, m.en && !busy);
        // 작은 버튼 2개
        bool can = !A.game.empty() && A.gameOn.empty() && !busy;
        bool canRoll = can && A.net == 1;
        bool canVer = can && A.inst.kind == 1;
        SmallBtn(c, Rc{24, 502, 331, 50}, A.inst.kind == 0 ? "예전 판 설치" : "버전 되돌리기", A.net == 1 ? "예전 판 고르기" : A.net == 0 ? "확인 중…" : "인터넷 필요", H_ROLL, canRoll);
        SmallBtn(c, Rc{366, 502, 331, 50}, "파일 검사", A.inst.kind == 1 ? "깨진 파일 찾아 고침" : "먼저 설치하세요", H_VERIFY, canVer);
        // 아래 줄: 안내 + 다시 설치·제거
        T(c, !A.gameOn.empty() ? "게임이 켜져 있어 버튼이 잠겼습니다 (" + A.gameOn + ")" : "게임이 켜져 있으면 버튼이 잠깁니다", F(13), !A.gameOn.empty() ? ORANGE : LAB, 24, 560, 420);
        float x = 697; Fnt lf = F(13);
        bool canRm = can && A.inst.kind != 0, canRe = can && A.inst.kind != 0 && (A.hasLocal || A.net == 1);
        for (int i = 0; i < 2; i++) {
            const char *s = i == 0 ? "제거" : "다시 설치"; int id = i == 0 ? H_REMOVE : H_REINST; bool en = i == 0 ? canRm : canRe;
            float w = c.tw(s, lf); x -= w; uint32_t col = !en ? 0x5d5446 : hover == id ? GOLD : (i == 0 ? 0xc98373 : LAB);
            T(c, s, lf, col, x, 560); c.line(x, 578, x + w, 578, C(col), 1); Hotspot(Rc{x - 4, 558, w + 8, 22}, id, en); x -= 16;
        }
    }
    void SmallBtn(Canvas &c, Rc r, const std::string &t, const std::string &s, int id, bool en) {
        bool hv = hover == id && en;
        c.round(r, 0, C(hv ? 0x33291f : 0x2a231c), C(en ? (hv ? 0x9a7a48 : 0x6b5636) : 0x3d3226), 1);
        T(c, t, F(16, true), en ? 0xe6d5b2 : 0x6f6450, r.x + 16, r.y + 13, 170);
        TR(c, s, F(13), en ? DIM : 0x5d5446, r.x + r.w - 16, r.y + 16);
        Hotspot(r, id, en);
    }
    void DrawCoex(Canvas &c) {
        Rc r{24, 588, 673, 150};
        c.round(r, 0, C(CARD), C(LINE), 1);
        T(c, "함께 쓰는 모드", F(15, true), CREAM, 40, 600);
        T(c, "설치 순서 상관없이 따로 작동 · 들어가는 파일 자리가 서로 안 겹침", F(13), DIM, 40 + c.tw("함께 쓰는 모드", F(15, true)) + 10, 602, 520);
        int n = std::min<int>(6, (int)A.mods.size());
        for (int i = 0; i < n; i++) {
            auto &m = A.mods[i];
            Rc cr{40.f + (i % 3) * 215, 630.f + (i / 3) * 42, 207, 34};
            c.round(cr, 0, C(0x171310), C(m.state == 2 ? 0x8a4a33 : 0x3a3024), 1);
            T(c, m.name, F(14), m.state ? 0xe7dcc6 : 0x7d725f, cr.x + 10, cr.y + 7, 100);
            std::string v = m.state == 1 ? "✔ " + (m.ver.empty() ? std::string("깔림") : m.ver) : m.state == 2 ? "! " + m.ver : "안 깔림";
            TR(c, Fit(c, v, F(13, m.state != 0), 90), F(13, m.state != 0), m.state == 1 ? GREEN : m.state == 2 ? ORANGE : 0x6f6450, cr.x + cr.w - 10, cr.y + 8);
        }
        if (A.game.empty()) T(c, "게임 폴더를 찾으면 깔린 모드를 보여 줍니다", F(14), DIM, 40, 650);
        T(c, "이 모드가 쓰는 자리: xinput1_3.dll 하나와 SAN14_DLSS 폴더 · 게임 원본 파일은 건드리지 않음", F(12.5f), DIM, 40, 716, 640);
    }
    void DrawStatus(Canvas &c) {
        std::string s = status; int pct = 0;
        if (ov == OV_PROG) { std::lock_guard<std::mutex> g(A.prog.m); s = A.prog.line; pct = A.prog.stage >= 3 ? 100 : A.prog.pct; }
        T(c, s, F(13.5f), 0xcfc4ad, 24, 750, 600);
        if (ov == OV_PROG) TR(c, std::to_string(pct) + "%", F(13.5f), 0xcfc4ad, 697, 750);
        Rc br{24, 774, 673, 12};
        c.round(br, 0, C(0x0f0d0c), C(0x3a3024), 1);
        if (pct > 0) c.grad(Rc{25, 775, 671.f * pct / 100, 10}, C(0xc9933f), C(0xf6dca0), false, 0);
    }
    void DrawApplied(Canvas &c) {
        Rc r{24, 800, 673, 54};
        c.round(r, 0, C(BOX), C(BOXL), 1);
        auto &ap = A.applied;
        T(c, ap.have ? "게임 적용 확인 (마지막 실행 " + ap.when + ")" : "게임 적용 확인", F(13), LAB, 38, 808, 640);
        if (!ap.have) { T(c, A.inst.kind == 0 ? "설치하고 게임을 한 번 켜면 실제로 켜졌는지 여기에 나옵니다" : "아직 게임을 켠 기록이 없습니다 — 게임을 한 번 켜면 나옵니다", F(14.5f), DIM, 38, 828, 640); return; }
        float x = 38;
        std::string head = ap.ok == 1 ? "✔ 정상" : "! 확인 필요"; Fnt hf = F(14.5f, true);
        T(c, head, hf, ap.ok == 1 ? GREEN : ORANGE, x, 828); x += c.tw(head, hf);
        std::string rest = " — " + ap.summary + (ap.fps.empty() ? "" : " · " + ap.fps) + (ap.ok == 1 ? ", 튕김 없음" : ", 튕김 기록 " + ap.crash);
        T(c, rest, F(14.5f), 0xe7dcc6, x, 828, 690 - x);
    }
    // ------------------------------------------------ 오른쪽 탭
    void DrawRight(Canvas &c) {
        Rc r{716, 280, 500, 574};
        c.round(r, 0, C(CARD), C(LINE), 1);
        const char *names[4] = {"기능 소개", "바뀐 내용", "함께 쓰기", "기록"};
        float x = 728;
        int newer = 0; if (A.inst.kind == 1) for (auto &rl : A.idx.rels) if (VerCmp(rl.tag, A.inst.tag) > 0) newer++;
        for (int i = 0; i < 4; i++) {
            Fnt f = F(16, true); float w = c.tw(names[i], f) + 32 + (i == 1 && newer ? 44 : 0);
            Rc tr{x, 281, w, 46};
            uint32_t col = tab == i ? GOLD : hover == H_TAB0 + i ? 0xd9c49a : 0x8a7a60;
            T(c, names[i], f, col, x + 16, 293);
            if (i == 1 && newer) { Rc nb{x + 16 + c.tw(names[i], f) + 6, 297, 38, 17}; c.round(nb, 2, C(RED), Col{0, 0, 0, 0}, 0); TC(c, "NEW", F(11, true), 0xffffff, nb); }
            if (tab == i) c.fill(Rc{x, 324, w, 2}, C(GOLD));
            Hotspot(tr, H_TAB0 + i); x += w;
        }
        c.line(717, 326.5f, 1215, 326.5f, C(LINE), 1);
        Rc body{730, 338, 472, 506};
        c.clip(body);
        if (tab == 0) TabFeatures(c, body);
        else if (tab == 1) TabNotes(c, body);
        else if (tab == 2) TabMods(c, body);
        else TabLog(c, body);
        c.unclip();
    }
    static std::string ShortGpu(std::string g) {   // "NVIDIA GeForce RTX 4080 SUPER" → "RTX 4080 SUPER"
        const char *cut[] = {"NVIDIA GeForce ", "NVIDIA ", "AMD Radeon(TM) ", "AMD Radeon ", "Intel(R) ", "Intel "};
        for (auto x : cut) if (g.compare(0, strlen(x), x) == 0) { g = g.substr(strlen(x)); if (strstr(x, "Radeon")) g = "라데온 " + g; break; }
        return g;
    }
    struct Feat { std::string n, d, b; int k; bool nw = false; };   // nw: 새 기능 표시   // k: 0 됨 1 일부 2 안 됨
    std::vector<Feat> Features() {
        auto &s = A.sys; bool nv = s.vendor == 0x10DE, amd = s.vendor == 0x1002, rtx = s.rtxGen >= 20, dg = s.rtxGen >= 40, mfg = s.rtxGen >= 50;
        std::vector<Feat> v;
        std::string fgb = dg ? (mfg ? "DLSS 여러 배" : "DLSS 2배까지") : "FSR 2배"; int fgk = dg && !mfg ? 1 : 0;
        std::string fgd = "진짜 프레임 사이에 새 프레임을 끼워 부드럽게. RTX 40 이상은 DLSS, 그 밖(라데온·인텔·RTX 20·30)은 FSR";
        if (dg && s.hags == 0) { fgb = "예약 기능 꺼짐"; fgk = 1; fgd = "DLSS 프레임 생성은 윈도우 '하드웨어 가속 GPU 예약'을 켜야 됩니다 (설정 → 디스플레이 → 그래픽)"; }
        v.push_back({"프레임 생성", fgd, fgb, fgk});
        v.push_back({"엔진 성능 향상", "턴(순)이 넘어갈 때 몰리는 계산을 화면과 따로 돌려 끊김을 1/3로, 컴퓨터 세력 차례도 더 빨리 넘어갑니다. 계산 결과는 원작 그대로", "✔ 켬", 0, true});
        v.push_back({"반응 줄이기", "프레임 생성으로 늦어지는 반응을 줄입니다 (리플렉스 / 안티랙 2)", nv ? "✔ 리플렉스" : amd ? "✔ 안티랙 2" : "없음", nv || amd ? 0 : 2});
        v.push_back({"DLSS 업스케일 · DLAA", "낮은 해상도를 모니터 해상도로 복원, 같으면 계단만 지움", rtx ? "✔ 됨" : "RTX 전용", rtx ? 0 : 2});
        v.push_back({"DLSS 화질", "자동 · 가볍게 · 선명하게 · 더 선명하게", rtx ? "✔ 됨" : "RTX 전용", rtx ? 0 : 2});
        v.push_back({"HDR", "밝은 곳은 더 밝게, 색은 살아 있게 (윈도우 HDR 필요)", s.hdr == 1 ? "✔ 됨" : s.hdr == 0 ? "HDR 꺼짐" : "확인 못 함", s.hdr == 1 ? 0 : 2});
        v.push_back({"화면 프레임 제한", "모니터 주사율에 맞춰 찢어짐 없이", "✔ 됨", 0});
        return v;
    }
    void TabFeatures(Canvas &c, Rc b) {
        Rc pc{b.x, b.y, b.w, 52};
        c.round(pc, 0, C(0x171310), C(0x3a3024), 1);
        T(c, "이 PC", F(12.5f), LAB, pc.x + 12, pc.y + 6);
        auto &s = A.sys;
        if (s.gpu.empty()) T(c, "그래픽카드를 읽지 못했습니다 " + s.gpuWhy, F(14.5f), ORANGE, pc.x + 12, pc.y + 25, pc.w - 24);
        else { Fnt bf = F(14.5f, true); std::string g = Fit(c, ShortGpu(s.gpu), bf, 250); T(c, g, bf, CREAM, pc.x + 12, pc.y + 25); float x = pc.x + 12 + c.tw(g, bf);
            T(c, " · 드라이버 " + s.driver + (s.display.empty() ? "" : " · " + s.display) + (s.hdr == 1 ? " · HDR 모니터" : ""), F(14.5f), DIM, x, pc.y + 25, pc.x + pc.w - 12 - x); }
        float y = b.y + 64;
        for (auto &f : Features()) {
            Fnt bf = F(12.5f, true); float bw = c.tw(f.b, bf) + 16;
            T(c, f.n, F(15.5f, true), CREAM, b.x, y);
            if (f.nw) { Fnt nf2 = F(11.5f, true); float nx = b.x + c.tw(f.n, F(15.5f, true)) + 8, nw2 = c.tw("새 기능", nf2) + 12; Rc nr{nx, y + 3, nw2, 18}; c.round(nr, 2, C(RED), Col{0, 0, 0, 0}, 0); TC(c, "새 기능", nf2, 0xffffff, nr); }
            Rc br{b.x + b.w - bw, y + 2, bw, 22};
            uint32_t col = f.k == 0 ? GREEN : f.k == 1 ? ORANGE : 0x8a7a60, line = f.k == 0 ? 0x4f7a4c : f.k == 1 ? 0x8a6233 : 0x4a3d2c;
            c.round(br, 0, f.k == 2 ? Col{0, 0, 0, 0} : C(col, 20), C(line), 1); TC(c, f.b, bf, col, br);
            auto lines = Wrap(c, f.d, F(13), b.w - bw - 14);
            float ly = y + 24; for (auto &l : lines) { T(c, l, F(13), DIM, b.x, ly); ly += 18; }
            y = ly + 10; c.line(b.x, y - 5, b.x + b.w, y - 5, C(0x2e261d), 1);
        }
        Fnt nf = F(12.5f); float x = b.x, ny = b.y + b.h - 20;
        T(c, "설정은 게임 안 ", nf, DIM, x, ny); x += c.tw("설정은 게임 안 ", nf);
        T(c, "환경설정 → 그래픽", F(12.5f, true), GOLD, x, ny); x += c.tw("환경설정 → 그래픽", F(12.5f, true));
        T(c, " 탭에서 바꿉니다. 바꾸면 바로 적용·저장.", nf, DIM, x, ny);
    }
    void TabNotes(Canvas &c, Rc b) {
        float y = b.y - scroll[1];
        if (A.idx.rels.empty()) {
            T(c, A.net == 0 ? "깃허브에서 판 목록을 읽는 중…" : "깃허브 판 목록을 읽지 못했습니다", F(15, true), CREAM, b.x, y);
            T(c, A.net == 2 ? "인터넷 연결을 확인하고 큰 버튼 [다시 확인]을 눌러 주세요." : "", F(13), DIM, b.x, y + 26);
            if (A.hasLocal) T(c, "설치기 옆 파일: " + A.local.tag, F(13), DIM, b.x, y + 50);
            return;
        }
        T(c, "판을 고르면 그 판으로 바꿀 수 있습니다 — 왼쪽 [버전 되돌리기]", F(12.5f), 0x8a7a60, b.x, y); y += 26;
        for (size_t i = 0; i < A.idx.rels.size(); i++) {
            auto &r = A.idx.rels[i];
            bool cur = A.inst.kind == 1 && r.tag == A.inst.tag, nw = A.inst.kind == 1 && VerCmp(r.tag, A.inst.tag) > 0;
            T(c, r.tag, F(18, true), i == 0 ? GOLD : 0xe9dcc0, b.x, y);
            float x = b.x + c.tw(r.tag, F(18, true)) + 10;
            T(c, ShortDate(r.date), F(13), 0x8a7a60, x, y + 4); x += c.tw(ShortDate(r.date), F(13)) + 8;
            if (cur || nw) { std::string m = cur ? "지금 깔린 판" : "새 판"; Fnt mf = F(11.5f, true); float w = c.tw(m, mf) + 12; Rc mr{x, y + 3, w, 18}; c.round(mr, 2, cur ? C(0x2a3a28) : C(RED), Col{0, 0, 0, 0}, 0); TC(c, m, mf, cur ? GREEN : 0xffffff, mr); }
            y += 28;
            if (!r.title.empty()) { for (auto &l : Wrap(c, r.title, F(14.5f, true), b.w)) { T(c, l, F(14.5f, true), 0xe7dcc6, b.x, y); y += 21; } }
            for (auto &n : r.notes) { auto ls = Wrap(c, n, F(13), b.w - 14); for (size_t k = 0; k < ls.size(); k++) { if (k == 0) T(c, "·", F(13), GOLD, b.x + 2, y); T(c, ls[k], F(13), 0xcfc4ad, b.x + 14, y); y += 19; } }
            y += 14; c.line(b.x, y - 7, b.x + b.w, y - 7, C(0x2e261d), 1);
        }
        scrollMax[1] = std::max(0.f, y + scroll[1] - b.y - b.h);
    }
    void TabMods(Canvas &c, Rc b) {
        float y = b.y;
        T(c, "다른 모드와 같이 쓰기", F(15.5f, true), CREAM, b.x, y); y += 26;
        for (auto &l : Wrap(c, "이 모드는 게임 폴더에 xinput1_3.dll 하나와 SAN14_DLSS 폴더만 넣습니다. 다른 모드가 쓰는 파일(dxgi.dll·d3d11.dll·dinput8.dll 등)과 자리가 겹치지 않아 설치 순서와 상관없이 같이 돌아갑니다.", F(13), b.w)) { T(c, l, F(13), DIM, b.x, y); y += 19; }
        y += 10;
        for (auto &m : A.mods) {
            Rc rr{b.x, y, b.w, 46}; c.round(rr, 0, C(0x171310), C(m.state == 2 ? 0x8a4a33 : 0x3a3024), 1);
            T(c, m.name, F(15, true), m.state ? CREAM : 0x7d725f, rr.x + 12, rr.y + 5, 200);
            T(c, "쓰는 파일: " + m.file, F(12.5f), 0x8a7a60, rr.x + 12, rr.y + 26, 300);
            std::string v = m.state == 1 ? "✔ " + (m.ver.empty() ? std::string("깔림") : m.ver) : m.state == 2 ? "! 자리 겹침" : "안 깔림";
            TR(c, v, F(14, true), m.state == 1 ? GREEN : m.state == 2 ? ORANGE : 0x6f6450, rr.x + rr.w - 12, rr.y + 13);
            y += 52;
            if (m.state == 2) { for (auto &l : Wrap(c, "게임 폴더의 xinput1_3.dll 은 이 모드 것이 아닙니다. 다른 프로그램이 넣은 것이면, 설치하면 이 모드 것으로 바뀝니다(원래 파일은 xinput1_3.dll.예전 으로 남김).", F(12.5f), b.w)) { T(c, l, F(12.5f), ORANGE, b.x, y); y += 18; } y += 8; }
        }
    }
    void TabLog(Canvas &c, Rc b) {
        float y = b.y - scroll[3];
        T(c, "설치기 기록 (SAN14_기록\\프레임생성모드_설치.log)", F(12.5f), 0x8a7a60, b.x, y); y += 24;
        if (A.logTail.empty()) T(c, "아직 기록이 없습니다", F(13), DIM, b.x, y);
        for (auto &l : A.logTail) { for (auto &w : Wrap(c, l, F(12, false, 2), b.w)) { T(c, w, F(12, false, 2), 0xb3a990, b.x, y); y += 17; } }
        scrollMax[3] = std::max(0.f, y + scroll[3] - b.y - b.h);
    }
    void DrawFoot(Canvas &c) {
        c.line(0, 866.5f, 1240, 866.5f, C(0x2b241c), 1);
        T(c, "삼국지 14 프레임 생성 모드 · 설치기 " + std::to_string(kInstallerVer) + " · 엔비디아 파일은 엔비디아 사용 조건, FSR 파일은 AMD 사용 조건을 따릅니다", F(12), 0x6f6450, 24, 886, 760);
        std::string repo = std::string("깃허브 ") + kOwner + "/" + kRepos[A.repoIdx];
        float w = c.tw(repo, F(12)); TR(c, repo, F(12), hover == H_GITHUB ? GOLD : 0xa99566, 1216, 886); Hotspot(Rc{1216 - w, 882, w, 20}, H_GITHUB);
        if (A.net == 1 && A.idx.installer > kInstallerVer) {
            std::string n = "● 새 설치기가 나왔습니다 — 눌러서 받기"; Fnt nf = F(13, true); float nw = c.tw(n, nf);
            TR(c, n, nf, hover == H_NEWINST ? 0xffd08a : ORANGE, 1216, 906); Hotspot(Rc{1216 - nw, 902, nw, 22}, H_NEWINST);
        }
    }
    // ------------------------------------------------ 겹쳐 뜨는 창
    void OvBtn(Canvas &c, Rc r, const std::string &t, int id, bool primary, bool en = true) {
        bool hv = hover == id && en;
        if (primary && en) { c.grad(r, hv ? C(0xb8402f) : C(0xa8392a), hv ? C(0x8d3022) : C(0x7f2a1f), true, 0); c.round(r, 0, Col{0, 0, 0, 0}, C(0xe2a65e), 1); }
        else c.round(r, 0, C(hv ? 0x33291f : 0x2a231c), C(en ? 0x6b5636 : 0x3d3226), 1);
        TC(c, t, F(15, true), !en ? 0x6f6450 : primary ? 0xfff3dc : 0xe6d5b2, r);
        Hotspot(r, id, en);
    }
    Rc Panel(Canvas &c, float w, float h, const std::string &title, uint32_t tcol) {
        c.fill(Rc{0, 0, 1240, 940}, C(0x000000, 150));
        Rc r{(1240 - w) / 2, (940 - h) / 2, w, h};
        c.round(r, 0, C(0x1a1613), C(0x8a6b3c), 1.5f);
        c.fill(Rc{r.x, r.y, r.w, 3}, C(tcol));
        T(c, title, F(22, true), tcol == RED ? 0xffd2c4 : CREAM, r.x + 28, r.y + 22, w - 56);
        return r;
    }
    void DrawOverlay(Canvas &c) {
        if (ov == OV_PROG) {
            Rc r = Panel(c, 620, 250, "작업 중", GOLD);
            std::lock_guard<std::mutex> g(A.prog.m);
            const char *st[4] = {"받기", "확인", "넣기", "끝"};
            float x = r.x + 28;
            for (int i = 0; i < 4; i++) {
                bool on = A.prog.stage == i + 1, done = A.prog.stage > i + 1;
                Rc sr{x, r.y + 70, 120, 34}; c.round(sr, 0, on ? C(GOLD, 40) : C(0x171310), on ? C(GOLD) : done ? C(0x4f7a4c) : C(0x3a3024), 1.2f);
                TC(c, (done ? "✔ " : "") + std::string(st[i]), F(15, on), on ? GOLD : done ? GREEN : 0x7d725f, sr); x += 140;
            }
            T(c, A.prog.line, F(14), 0xe7dcc6, r.x + 28, r.y + 120, 560);
            Rc br{r.x + 28, r.y + 148, 564, 14}; c.round(br, 0, C(0x0f0d0c), C(0x3a3024), 1);
            int pct = A.prog.stage >= 3 ? 100 : A.prog.pct;
            if (pct > 0) c.grad(Rc{br.x + 1, br.y + 1, (br.w - 2) * pct / 100, 12}, C(0xc9933f), C(0xf6dca0), false, 0);
            if (A.prog.stage == 1 && A.prog.total) T(c, HumanSize(A.prog.done) + " / " + HumanSize(A.prog.total), F(13), DIM, r.x + 28, r.y + 170);
            OvBtn(c, Rc{r.x + r.w - 168, r.y + r.h - 56, 140, 38}, "받기 멈추기", H_OV_CANCEL, false, A.prog.stage == 1);
        } else if (ov == OV_ERR) {
            float w = 760, h = 560;
            Rc r = Panel(c, w, h, err.title, RED);
            T(c, "오류 " + err.code, F(13, true), 0xff9d88, r.x + w - 28 - c.tw("오류 " + err.code, F(13, true)), r.y + 30);
            float y = r.y + 62;
            for (auto &l : Wrap(c, err.howto, F(15), w - 56)) { T(c, l, F(15), 0xe7dcc6, r.x + 28, y); y += 22; }
            y += 8;
            T(c, "자세한 내용 — 제보할 때 [이 내용 복사]를 눌러 댓글에 붙여 넣어 주세요", F(12.5f), LAB, r.x + 28, y); y += 22;
            Rc box{r.x + 28, y, w - 56, r.y + h - 70 - y};
            c.round(box, 0, C(0x0b0a09), C(0x2b241c), 1);
            c.clip(box);
            float ly = box.y + 8;
            for (auto &p : err.d) {
                std::string k = p.first + ": ";
                Fnt mf = F(12.5f, false, 2); float kw = c.tw(k, mf);
                T(c, k, mf, 0x8a7a60, box.x + 10, ly);
                auto ls = Wrap(c, p.second, mf, box.w - 20 - kw);
                for (auto &l : ls) { T(c, l, mf, 0xcfc4ad, box.x + 10 + kw, ly); ly += 17; }
            }
            c.unclip();
            OvBtn(c, Rc{r.x + 28, r.y + h - 56, 170, 38}, copied ? "복사했습니다" : "이 내용 복사", H_OV_COPY, true);
            OvBtn(c, Rc{r.x + 210, r.y + h - 56, 150, 38}, "기록 폴더 열기", H_OV_LOGDIR, false, !A.game.empty());
            OvBtn(c, Rc{r.x + w - 140, r.y + h - 56, 112, 38}, "닫기", H_OV_CLOSE, false);
        } else if (ov == OV_DONE) {
            float h = 150 + doneLines.size() * 22.f;
            Rc r = Panel(c, 600, h, doneTitle, GREEN);
            float y = r.y + 66; for (auto &l : doneLines) { T(c, l, F(14.5f), 0xe7dcc6, r.x + 28, y, 544); y += 22; }
            OvBtn(c, Rc{r.x + r.w - 140, r.y + h - 56, 112, 38}, "닫기", H_OV_CLOSE, true);
        } else if (ov == OV_ASK) {
            auto ls = Wrap(c, askText, F(15), 544);
            float h = 150 + ls.size() * 22.f;
            Rc r = Panel(c, 600, h, askTitle, GOLD);
            float y = r.y + 66; for (auto &l : ls) { T(c, l, F(15), 0xe7dcc6, r.x + 28, y); y += 22; }
            OvBtn(c, Rc{r.x + r.w - 300, r.y + h - 56, 160, 38}, askYes, H_OV_YES, true);
            OvBtn(c, Rc{r.x + r.w - 128, r.y + h - 56, 100, 38}, "아니오", H_OV_CLOSE, false);
        } else if (ov == OV_ROLL) {
            float h = 520; Rc r = Panel(c, 620, h, A.inst.kind == 0 ? "설치할 판 고르기" : "되돌릴 판 고르기", GOLD);
            T(c, "판을 누르고 아래 버튼을 누르세요. 그래픽 탭 설정은 그대로입니다. 최신판으로 돌아오려면 [업데이트].", F(13), DIM, r.x + 28, r.y + 60, 564);
            float y = r.y + 90;
            for (size_t i = 0; i < A.idx.rels.size() && y < r.y + h - 80; i++) {
                auto &rl = A.idx.rels[i]; bool cur = A.inst.kind == 1 && rl.tag == A.inst.tag;
                Rc rr{r.x + 28, y, 564, 52}; bool sel = rollSel == (int)i, hv = hover == H_ROW0 + (int)i;
                c.round(rr, 0, sel ? C(GOLD, 36) : hv ? C(0x231d18) : C(0x171310), sel ? C(GOLD) : C(0x3a3024), sel ? 1.5f : 1);
                T(c, rl.tag, F(17, true), i == 0 ? GOLD : 0xe9dcc0, rr.x + 14, rr.y + 6);
                T(c, ShortDate(rl.date) + (i == 0 ? " · 공개 최신판" : "") + (cur ? " · 지금 깔린 판" : ""), F(12.5f), 0x8a7a60, rr.x + 14, rr.y + 30, 260);
                T(c, rl.title, F(13.5f), 0xcfc4ad, rr.x + 280, rr.y + 16, 270);
                Hotspot(rr, H_ROW0 + (int)i, !cur);
                y += 58;
            }
            bool can = rollSel >= 0 && rollSel < (int)A.idx.rels.size();
            OvBtn(c, Rc{r.x + r.w - 300, r.y + h - 56, 160, 38}, can ? A.idx.rels[rollSel].tag + "(으)로 바꾸기" : "판을 고르세요", H_OV_GO, true, can);
            OvBtn(c, Rc{r.x + r.w - 128, r.y + h - 56, 100, 38}, "닫기", H_OV_CLOSE, false);
        }
    }

    // ------------------------------------------------ 입력
    int HitAt(float x, float y) {
        std::lock_guard<std::mutex> lk(mu);
        for (int i = (int)hots.size() - 1; i >= 0; i--) if (hots[i].r.in(x, y)) { if (ov != OV_NONE && hots[i].id < H_OV_CLOSE) return -1; return hots[i].en ? hots[i].id : -1; }
        return -1;
    }
    bool Move(float x, float y) { int h = HitAt(x, y); if (h != hover) { hover = h; return true; } return false; }
    void Wheel(float x, float y, float d) {
        if (ov != OV_NONE || !(Rc{716, 280, 500, 574}.in(x, y))) return;
        scroll[tab] = std::max(0.f, std::min(scrollMax[tab], scroll[tab] - d * 60));
    }
    void ShowErr(const ErrInfo &e) { std::lock_guard<std::mutex> lk(mu); err = e; copied = false; ov = OV_ERR; status = "오류 " + e.code + " — " + e.title; }
    void ShowDone(const std::string &t, std::vector<std::string> l) { std::lock_guard<std::mutex> lk(mu); doneTitle = t; doneLines = l; ov = OV_DONE; status = t; }
    void Ask(const std::string &t, const std::string &x, const std::string &yes, std::function<void()> go) { askTitle = t; askText = x; askYes = yes; askGo = go; ov = OV_ASK; }
    // 뒤에서 할 일
    void Job(std::function<void()> f) { { std::lock_guard<std::mutex> lk(mu); ov = OV_PROG; } A.prog.set(1, "시작하는 중"); { std::lock_guard<std::mutex> g(A.prog.m); A.prog.pct = 0; A.prog.done = A.prog.total = 0; } H.run(f); }
    bool SourceFor(const std::string &tag, Manifest &m, ErrInfo &er) {   // 그 판 목록: 설치기 옆 → 깃허브
        if (A.hasLocal && A.local.tag == tag) { m = A.local; if (A.net == 1) { for (auto &r : A.idx.rels) if (r.tag == tag) { Manifest g; ErrInfo e2; if (A.FetchManifest(r, g, e2)) { m = g; } break; } } return true; }
        for (auto &r : A.idx.rels) if (r.tag == tag) return A.FetchManifest(r, m, er);
        er = A.Err("E-NOTAG", tag + " 판을 찾지 못했습니다", "깃허브 판 목록에 이 판이 없습니다. [다시 확인] 뒤 다른 판을 골라 주세요."); er.add("찾은 판", tag); return false;
    }
    void DoInstallTag(const std::string &tag, const char *why, const std::string &doneT) {
        Job([this, tag, why, doneT] {
            Manifest m; ErrInfo er;
            if (!SourceFor(tag, m, er) || !A.Install(m, er, why)) { ShowErr(er); H.redraw(); return; }
            ShowDone(doneT, {m.tag + " 을(를) 넣었습니다. 게임을 켜면 바로 적용됩니다.", "설정(그래픽 탭)은 그대로입니다.", "게임 안 환경설정 → 그래픽 탭에서 기능을 바꿀 수 있습니다."});
            H.redraw();
        });
    }
    void Click(float x, float y) {
        int h = HitAt(x, y); if (h < 0) return;
        if (h == H_TAB0 || h == H_TAB1 || h == H_TAB2 || h == H_TAB3) { tab = h - H_TAB0; if (tab == 3) A.LoadLogTail(); return; }
        if (h == H_GITHUB) { H.open(std::string("https://github.com/") + kOwner + "/" + kRepos[A.repoIdx]); return; }
        if (h == H_FOLDER) { std::string p = H.pickFolder(); if (!p.empty()) { if (A.GameOk(p)) { A.game = p; A.Refresh(); status = "게임 폴더를 바꿨습니다"; } else { ErrInfo e = A.Err("E-DIR", "삼국지14 게임 폴더가 아닙니다", "SAN14CE_KO.exe 같은 게임 실행 파일이 있는 폴더(Romance_of_the_Three_Kingdoms_14)를 골라 주세요."); e.add("고른 폴더", p); ShowErr(e); } } return; }
        if (h == H_OV_CLOSE) { ov = OV_NONE; return; }
        if (h == H_OV_COPY) { H.copy(err.text()); copied = true; return; }
        if (h == H_OV_LOGDIR) { H.open(Join(A.game, "SAN14_기록")); return; }
        if (h == H_OV_CANCEL) { A.cancel = true; return; }
        if (h == H_OV_YES) { ov = OV_NONE; if (askGo) askGo(); return; }
        if (h >= H_ROW0) { rollSel = h - H_ROW0; return; }
        if (h == H_OV_GO) { if (rollSel >= 0 && rollSel < (int)A.idx.rels.size()) { std::string t = A.idx.rels[rollSel].tag; ov = OV_NONE; DoInstallTag(t, A.inst.kind == 0 ? "예전 판 설치" : "버전 되돌리기", t + "(으)로 바꿨습니다"); } return; }
        if (h == H_NEWINST) {
            Job([this] {
                A.prog.set(1, "새 설치기 받는 중"); HttpRes hr; std::string d;
                bool ok = A.P.http(A.base + A.idx.instUrl, d, hr, [&](uint64_t g, uint64_t t) { std::lock_guard<std::mutex> lk(A.prog.m); A.prog.done = g; A.prog.total = t; A.prog.pct = t ? (int)(g * 100 / t) : 0; }, &A.cancel);
                if (!ok || hr.status != 200 || ShaOf(d) != A.idx.instSha) {
                    ErrInfo e = A.Err(!ok || hr.status != 200 ? "E-SELF-DL-" + std::to_string(hr.status) : "E-SELF-SHA", "새 설치기를 받지 못했습니다", "인터넷 연결을 확인하고 다시 눌러 주세요. 지금 설치기는 그대로입니다.");
                    e.add("주소", A.base + A.idx.instUrl); e.add("HTTP 상태", std::to_string(hr.status)); e.add("받은 크기 / 맞는 크기", std::to_string(d.size()) + " / " + std::to_string(A.idx.instSize));
                    if (ok && hr.status == 200) { e.add("지문 (받은)", ShaOf(d)); e.add("지문 (맞는)", A.idx.instSha); }
                    A.LogErr(e); ShowErr(e); H.redraw(); return; }
                A.Log("새 설치기 받음 → 바꿔서 다시 엶"); H.replaceSelf(d);
            });
            return;
        }
        if (h == H_MAIN) {
            if (A.game.empty()) { std::string p = H.pickFolder(); if (!p.empty() && A.GameOk(p)) { A.game = p; A.Refresh(); } else if (!p.empty()) { ErrInfo e = A.Err("E-DIR", "삼국지14 게임 폴더가 아닙니다", "SAN14CE_KO.exe 같은 게임 실행 파일이 있는 폴더를 골라 주세요."); e.add("고른 폴더", p); ShowErr(e); } return; }
            auto l = A.Latest();
            if (A.inst.kind == 0) {
                if (A.hasLocal && (A.net != 1 || !l || VerCmp(A.local.tag, l->tag) >= 0)) { DoInstallTag(A.local.tag, "설치", "설치를 마쳤습니다"); return; }
                if (A.net == 1 && l) { DoInstallTag(l->tag, "설치", "설치를 마쳤습니다"); return; }
                Job([this] { A.FetchIndex(); { std::lock_guard<std::mutex> lk(mu); ov = OV_NONE; status = A.net == 1 ? "판 목록을 읽었습니다" : "판 목록을 못 읽었습니다"; } if (A.net == 2) ShowErr(A.netErr); H.redraw(); });
                return;
            }
            if (A.inst.kind == 2) { std::string t = A.hasLocal ? A.local.tag : l ? l->tag : ""; if (!t.empty()) DoInstallTag(t, "정식판으로 맞추기", "정식판으로 맞췄습니다"); return; }
            if (A.UpdateAvail()) { DoInstallTag(l->tag, "업데이트", "업데이트를 마쳤습니다"); return; }
            if (A.net == 2) { Job([this] { A.FetchIndex(); { std::lock_guard<std::mutex> lk(mu); ov = OV_NONE; status = A.net == 1 ? "판 목록을 읽었습니다" : "판 목록을 못 읽었습니다"; } if (A.net == 2) ShowErr(A.netErr); H.redraw(); }); return; }
            return;
        }
        if (h == H_ROLL) { rollSel = -1; ov = OV_ROLL; return; }
        if (h == H_REINST) { std::string t = A.inst.kind == 1 ? A.inst.tag : (A.hasLocal ? A.local.tag : A.Latest() ? A.Latest()->tag : ""); if (!t.empty()) Ask("다시 설치", t + " 을(를) 다시 넣습니다. 그래픽 탭 설정은 그대로입니다.", "다시 설치", [this, t] { DoInstallTag(t, "다시 설치", "다시 설치를 마쳤습니다"); }); return; }
        if (h == H_REMOVE) { Ask("제거", "프레임 생성 모드 파일을 지웁니다. 그래픽 탭 설정(설정.txt)과 기록은 남겨 둡니다. 게임은 모드 없이 원래대로 돌아갑니다.", "제거", [this] {
                Job([this] { ErrInfo er; if (!A.Remove(er)) { ShowErr(er); H.redraw(); return; } ShowDone("제거를 마쳤습니다", {"게임은 모드 없이 원래대로 켜집니다.", "다시 쓰려면 [설치]를 누르세요. 설정은 남아 있어 그대로 이어집니다."}); H.redraw(); }); }); return; }
        if (h == H_VERIFY) {
            Job([this] {
                A.prog.set(2, "파일 검사 중"); std::vector<std::string> bad; int n = A.Verify(bad);
                if (n == 0) { ShowDone("파일이 모두 맞습니다", {A.inst.tag + " 파일 " + std::to_string(A.inst.man.files.size()) + "개를 모두 확인했습니다.", "고칠 것이 없습니다."}); H.redraw(); return; }
                std::string list; for (size_t i = 0; i < bad.size() && i < 4; i++) list += (i ? ", " : "") + bad[i]; if (bad.size() > 4) list += " 외";
                { std::lock_guard<std::mutex> lk(mu); ov = OV_NONE; }
                std::string tag = A.inst.tag;
                { std::lock_guard<std::mutex> lk(mu); Ask("다른 파일 " + std::to_string(n) + "개", list + " 이(가) 정식판과 다릅니다. 고칠까요?", "고치기", [this, tag] { DoInstallTag(tag, "파일 고치기", "파일을 고쳤습니다"); }); }
                H.redraw();
            });
            return;
        }
    }
};
}  // namespace fg
