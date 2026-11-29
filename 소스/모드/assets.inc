// ======================================================================================
// 12단계 R2 — 환경설정 '그래픽' 탭을 게임과 똑같이: 게임 버튼·탭·줄·막대 그림과 게임 한글 글꼴을 게임 파일에서 읽음
//  · ScreenLayout.rdb: 공용 UI 그림 묶음(ktid 301526D7) + 스프라이트 표(FEA5F28C) + 줄 바탕 그림(F86EF5F1)
//  · RRPreview.rdb: 한글 글꼴 G1N (ktid 7764456B, 없으면 BC32A530)
//  · 시작할 때 낮은 우선순위 스레드에서 한 번 읽음(약 0.5초). 못 읽으면 예전처럼 직접 그림 + 기록에 이유
// ======================================================================================
#include "assets_core.h"

enum SkinId {
    SK_RL0 = 0, SK_RC0 = 5, SK_RR0 = 10,          // 라디오 버튼 왼·가운데·오른쪽 × (0 보통 1 올림 2 고름 3 못 고름 4 못 고름+올림)
    SK_TL0 = 15, SK_TC0 = 19, SK_TR0 = 23,        // 탭 왼·가운데·오른쪽 × (0 보통 1 올림 2 고름 3 못 고름)
    SK_SBAR0 = 27,                                // 스크롤 손잡이 × 3 (0 보통 1 올림 2 누름)
    SK_SBASE = 30,                                // 스크롤 길
    SK_SBTN0 = 31,                                // 아래 화살표 × 4 (0 보통 1 올림 2 누름 3 못 누름)
    SK_SBTNU0 = 35,                               // 위 화살표 × 4 (아래 화살표를 뒤집음)
    SK_ADVICE = 39,                               // 설명 띠
    SK_ROWBG = 40,                                // 줄 바탕 (02_sho_base_dialog_s)
    SK_N = 41
};
static const char *kSkinNames[SK_N] = {
    "000_cmn_btn_radio_l_0", "000_cmn_btn_radio_l_1", "000_cmn_btn_radio_l_2", "000_cmn_btn_radio_l_3", "000_cmn_btn_radio_l_4",
    "000_cmn_btn_radio_c_0", "000_cmn_btn_radio_c_1", "000_cmn_btn_radio_c_2", "000_cmn_btn_radio_c_3", "000_cmn_btn_radio_c_4",
    "000_cmn_btn_radio_r_0", "000_cmn_btn_radio_r_1", "000_cmn_btn_radio_r_2", "000_cmn_btn_radio_r_3", "000_cmn_btn_radio_r_4",
    "000_cmn_btn_tab_l_0", "000_cmn_btn_tab_l_1", "000_cmn_btn_tab_l_2", "000_cmn_btn_tab_l_3",
    "000_cmn_btn_tab__0", "000_cmn_btn_tab__1", "000_cmn_btn_tab__2", "000_cmn_btn_tab__3",
    "000_cmn_btn_tab_r_0", "000_cmn_btn_tab_r_1", "000_cmn_btn_tab_r_2", "000_cmn_btn_tab_r_3",
    "000_cmn_scr_bar_0", "000_cmn_scr_bar_1", "000_cmn_scr_bar_2",
    "000_cmn_scr_base",
    "000_cmn_scr_btn_0", "000_cmn_scr_btn_1", "000_cmn_scr_btn_2", "000_cmn_scr_btn_3",
    nullptr, nullptr, nullptr, nullptr,
    "000_cmn_base_advice",
    nullptr};

struct GameAssets {
    std::atomic<int> state{0};   // 0 아직 1 읽는 중 2 됨 3 실패
    std::string why;
    double ms = 0;
    ga::Font font;
    ga::Skin sk[SK_N];
    int skinsOk = 0;
};
static GameAssets g_ga;

static bool GaReadFile(const std::wstring &path, std::vector<uint8_t> &out, std::string &why) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) { why = "파일 없음 " + W2U(path); return false; }
    LARGE_INTEGER sz = {}; GetFileSizeEx(h, &sz);
    if (sz.QuadPart <= 0 || sz.QuadPart > (64ll << 20)) { CloseHandle(h); why = "크기 이상 " + W2U(path); return false; }
    out.resize((size_t)sz.QuadPart);
    DWORD rd = 0; BOOL ok = ReadFile(h, out.data(), (DWORD)out.size(), &rd, nullptr);
    CloseHandle(h);
    if (!ok || rd != out.size()) { why = "읽기 실패 " + W2U(path); return false; }
    return true;
}
static bool GaReadAt(const std::wstring &path, uint64_t off, uint64_t n, std::vector<uint8_t> &out, std::string &why) {
    if (n > (256ull << 20)) { why = "항목 크기 이상"; return false; }
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) { why = "파일 없음 " + W2U(path); return false; }
    LARGE_INTEGER li; li.QuadPart = (LONGLONG)off;
    out.resize((size_t)n);
    DWORD rd = 0;
    BOOL ok = SetFilePointerEx(h, li, nullptr, FILE_BEGIN) && ReadFile(h, out.data(), (DWORD)n, &rd, nullptr);
    CloseHandle(h);
    if (!ok || rd != n) { why = "읽기 실패 " + W2U(path); return false; }
    return true;
}
// rdb 색인에서 ktid 를 찾아 본문을 풀어 옴
static bool GaEntry(const std::wstring &rdb, const std::vector<uint8_t> &idx, uint32_t ktid, std::vector<uint8_t> &out, std::string &why) {
    ga::RdbEnt e;
    if (!ga::RdbFind(idx, ktid, e)) { why = Fmt("색인에 %08X 없음", ktid); return false; }
    if (!e.loc) { why = Fmt("%08X 자리 없음", ktid); return false; }
    std::wstring bin = rdb + L".bin" + (e.bin >= 0 ? std::to_wstring(e.bin) : L"");
    std::vector<uint8_t> raw;
    if (!GaReadAt(bin, e.off, e.csz, raw, why)) return false;
    if (!ga::IdrkUnpack(raw.data(), raw.size(), out, why)) { why = Fmt("%08X ", ktid) + why; return false; }
    return true;
}
static void GaFlip(const ga::Skin &a, ga::Skin &b) {
    b = a;
    for (int y = 0; y < a.h; y++)
        for (int x = 0; x < a.w; x++) b.rgba[(size_t)y * a.w + x] = a.rgba[(size_t)(a.h - 1 - y) * a.w + (a.w - 1 - x)];
    b.Bbox();
}
static DWORD WINAPI GaThread(void *) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    int64_t t0 = Qpc();
    std::string why;
    std::wstring sl = g_gameDir + L"0002\\ScreenLayout.rdb", rr = g_gameDir + L"0002\\RRPreview.rdb";
    std::vector<uint8_t> slIdx, rrIdx, atlas, table, rowg, fontd;
    bool ok = GaReadFile(sl, slIdx, why) && GaEntry(sl, slIdx, 0x301526d7, atlas, why) && GaEntry(sl, slIdx, 0xfea5f28c, table, why);
    std::vector<ga::G1TTex> pages;
    if (ok && !ga::G1TList(atlas, pages)) { ok = false; why = "UI 그림 묶음 머리 이상"; }
    int nOk = 0;
    if (ok) {
        for (int i = 0; i < SK_N; i++)
            if (kSkinNames[i] && ga::SkinFromAtlas(atlas, pages, table, kSkinNames[i], g_ga.sk[i])) nOk++;
            else if (kSkinNames[i]) LOG("12단계 R2: 게임 그림 '%s' 못 찾음", kSkinNames[i]);
        for (int k = 0; k < 4; k++) if (g_ga.sk[SK_SBTN0 + k].ok()) { GaFlip(g_ga.sk[SK_SBTN0 + k], g_ga.sk[SK_SBTNU0 + k]); nOk++; }
        // 줄 바탕 (설정 줄 레이아웃 전용 64x64 그림)
        std::string w2;
        std::vector<ga::G1TTex> rp;
        if (GaEntry(sl, slIdx, 0xf86ef5f1, rowg, w2) && ga::G1TList(rowg, rp) && !rp.empty() &&
            ga::G1TRect(rowg, rp[0], 0, 0, rp[0].w, rp[0].h, g_ga.sk[SK_ROWBG].rgba)) {
            g_ga.sk[SK_ROWBG].w = rp[0].w; g_ga.sk[SK_ROWBG].h = rp[0].h; g_ga.sk[SK_ROWBG].Bbox(); nOk++;
        } else LOG("12단계 R2: 줄 바탕 그림 못 읽음 (%s)", w2.c_str());
        // 꼭 있어야 하는 것: 버튼 3종 보통·고름, 탭 3종
        for (int i : {(int)SK_RL0, SK_RL0 + 2, (int)SK_RC0, SK_RC0 + 2, (int)SK_RR0, SK_RR0 + 2, (int)SK_TL0, (int)SK_TC0, (int)SK_TR0, SK_TR0 + 2})
            if (!g_ga.sk[i].ok()) { ok = false; why = Fmt("꼭 필요한 그림 '%s' 없음", kSkinNames[i]); }
    }
    atlas.clear(); atlas.shrink_to_fit();
    std::string fwhy;
    bool fok = GaReadFile(rr, rrIdx, fwhy) && (GaEntry(rr, rrIdx, 0x7764456b, fontd, fwhy) || GaEntry(rr, rrIdx, 0xbc32a530, fontd, fwhy)) &&
               ga::FontLoad(fontd, g_ga.font, fwhy);
    fontd.clear(); fontd.shrink_to_fit();
    g_ga.skinsOk = nOk;
    g_ga.ms = TicksMs(Qpc() - t0);
    if (!fok) LOG("12단계 R2: 게임 글꼴 못 읽음 (%s) — 윈도우 글꼴로 대신", fwhy.c_str());
    if (ok) {
        g_ga.why = fok ? "" : ("글꼴: " + fwhy);
        g_ga.state = 2;
        LOG("12단계 R2: 게임 그림 %d개·글꼴 %s 읽음 (%.0fms)", nOk, fok ? Fmt("%d자", g_ga.font.nglyph).c_str() : "못 읽음", g_ga.ms);
    } else {
        g_ga.why = why;
        g_ga.state = 3;
        LOG("12단계 R2: 게임 그림 못 읽음 (%s, %.0fms) — 직접 그린 모양으로 대신", why.c_str(), g_ga.ms);
    }
    return 0;
}
static void GaStart() {
    int z = 0;
    if (!g_ga.state.compare_exchange_strong(z, 1)) return;
    HANDLE h = CreateThread(nullptr, 0, GaThread, nullptr, 0, nullptr);
    if (h) CloseHandle(h); else { g_ga.why = "스레드 실패"; g_ga.state = 3; }
}
static bool GaSkins() { return g_ga.state.load() == 2; }
static bool GaFont() { return g_ga.state.load() == 2 && g_ga.font.ok; }
