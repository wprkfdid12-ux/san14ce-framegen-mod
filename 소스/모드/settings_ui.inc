// ======================================================================================
// 12단계 — 게임 환경설정 안 '그래픽' 탭 (우리가 그려 넣음, 2026-11-29 YOO 결정)
//
//  · 환경설정이 열렸는지: 게임 전역 값 exe+0x27D5FF8 = 지금 CEnvironmentState (들어올 때 넣고 나갈 때 0 — 기드라 FUN_140605600 / FUN_1406004d0)
//  · 게임 탭 3개(시스템설정1·2·키 배치)는 창 3개(state+0x470/0x478/0x480)이고 탭 줄도 각 창 안에 있음
//    → 우리 탭을 누르면 세 창을 숨기고(창 vt+200 = 보이기) 우리 탭 줄·목록·막대·설명 띠를 그림
//    → 우리가 그린 게임 탭을 누르면 게임 탭 바꾸기 함수(exe+0x63CF40, 눌린 칸 번호 +0x80)를 그대로 불러 돌아감
//  · 그리기: GDI+ 로 판을 그려(값·마우스 올림이 바뀔 때만) DX11 텍스처로 올리고, 넘기기 직전 게임 화면(가짜 화면판)에 반투명으로 얹음
//    → 게임 글자·메뉴와 같은 길로 DLSS·HDR·프레임 생성에 들어감 (글자 자리로 취급)
//  · 입력: 게임 창 메시지를 이어 받아(서브클래스), 우리 판 위의 마우스는 게임에 안 넘김. 실제 처리는 넘기기 스레드(=게임 한 바퀴 스레드)에서
//  · 스크롤(YOO 조건): 휠 한 칸 = 한 줄을 미끄럽게(프레임마다 따라감), 목록·줄 사이·막대 어디서나 휠, 손잡이는 넓게 잡히고 잡은 채 밖으로 나가도 따라옴,
//    화살표·막대 빈 곳은 누르고 있으면 계속, 마우스 올린 줄이 가려지면 보이게 당김
//  · 값: SAN14_DLSS\설정.txt (key=value). 바꾸는 즉시 적용 + 저장
//  · R2(YOO: 다른 버튼이랑 조화가 안 된다): 게임 버튼·탭·줄·스크롤 그림과 게임 한글 글꼴(G1N)을 게임 파일에서 읽어 그대로 씀(assets.inc),
//    자리·크기는 게임 화면(2560x1440 시험 그림)을 화소 단위로 재서 맞춤. '진짜 HDR' 줄은 뺌 — HDR 을 켜면 늘 새 방식, 셰이더가 안 맞을 때만 저절로 예전 방식
// ======================================================================================
#include <gdiplus.h>

static const uintptr_t kEnvStateRva = 0x27D5FF8, kEnvTabSwitchRva = 0x63CF40;
// R5: 게임 '초기화'(아래 버튼 줄 +0x4A0 = 3 → 확인 창 '예')에서만 불리는 설정 기본값 함수 (기드라 FUN_1403f2ee0, 부르는 곳은 FUN_14060ce40 하나)
//     → 걸어서 우리 그래픽 탭 값도 기본값으로. 아래 버튼(결정·뒤로·초기화)이 확인 창을 띄우는 동안(+0x4A0 ≠ 0)은 우리 판을 숨기고 입력도 안 가져감
static const uintptr_t kEnvCfgResetRva = 0x3F2EE0;
static const uint8_t kEnvCfgResetHead[9] = {0x33, 0xC0, 0xC7, 0x41, 0x30, 0x01, 0x00, 0x00, 0x00};
typedef void(__fastcall *PFN_EnvTabSwitch)(void *state, void *node);

// ---------------------------------------------------------------- 항목
struct UiItem {
    const char *key;
    const wchar_t *name;
    int nopt;
    const wchar_t *opt[8];
    int def;
    int wide;                 // 0 보통(188) 1 넓게(250) 2 좁게(150)
    const wchar_t *help;
    int (*get)();
    void (*set)(int);
    const wchar_t *(*why)(int);   // 못 고르는 이유 (nullptr = 고를 수 있음)
};
static bool UiHdrOn() { return g_hdrWant.load() == 1; }
static const wchar_t *WhyHdrSub(int) { return UiHdrOn() ? nullptr : L"HDR을 켜면 고를 수 있습니다."; }
static const wchar_t *WhySr(int o) {
    if (!g_sr.supported && o > 0) return L"DLSS 업스케일은 RTX 20 이상 엔비디아 그래픽카드에서만 쓸 수 있습니다.";
    return nullptr;
}
static UiItem g_uiItems[] = {
    {"fg", L"프레임 생성", 7, {L"끔", L"2배", L"3배", L"4배", L"5배", L"6배", L"자동"}, 1, 0,
     L"AI가 만든 그림을 끼워 넣어 화면을 부드럽게 합니다. 반응은 조금(2배 약 10ms) 늦어집니다.\n3배 이상은 RTX 50에서 됩니다. 자동은 화면 프레임 제한에 맞춰 배수를 스스로 바꿉니다.",
     [] { return std::max(0, std::min(6, g_fgWant.load())); }, [](int v) { g_fgWant = v; },
     [](int o) -> const wchar_t * {
         if (o >= 1 && !FgAvail()) return L"이 그래픽카드에서는 프레임 생성을 쓸 수 없습니다.";
         if (o == 6 && g_fgBackend == 2) return L"FSR 프레임 생성에는 자동 배수가 없습니다.";
         if (o >= 2 && g_fgBackend == 2) return L"FSR 프레임 생성은 2배까지입니다.";
         int gm = g_fg.genMax.load();
         if (o >= 2 && gm <= 0) return L"그래픽카드가 되는 배수를 아직 확인 중입니다(프레임 생성이 한 번 켜지면 알 수 있음).";
         if (o == 6) return g_fg.dynOk.load() == 1 ? nullptr : g_fg.dynOk.load() < 0 ? L"자동 배수가 되는지 아직 확인 중입니다." : L"자동 배수는 RTX 50과 드라이버 595.41 이상에서 됩니다.";
         if (o >= 2 && gm < o) {
             static wchar_t b[128];
             swprintf(b, 128, L"이 그래픽카드는 %d배까지 됩니다(그 위는 RTX 50과 최신 드라이버에서 됨).", gm + 1);
             return b;
         }
         return nullptr; }},
    {"fg_backend", L"프레임 생성 방식", 2, {L"DLSS", L"FSR"}, 0, 0,
     L"DLSS는 RTX 40 이상, FSR은 그 밖의 그래픽카드용입니다.\n바꾸면 게임을 다시 켜야 적용됩니다.",
     [] { int w = g_fgBackendWant.load(); return w == 2 ? 1 : w == 1 ? 0 : (g_fgBackend == 2 ? 1 : 0); },
     [](int v) { g_fgBackendWant = v == 1 ? 2 : 1; },
     [](int o) -> const wchar_t * { return (o == 0 && !g_fg.dlssgOk) ? L"DLSS 프레임 생성은 RTX 40 이상에서만 쓸 수 있습니다." : nullptr; }},
    {"reflex", L"리플렉스", 2, {L"끔", L"켬"}, 1, 0,
     L"키보드·마우스 반응 지연을 줄입니다.\n프레임 생성을 켜면 늘 켜집니다.",
     [] { return g_simNoReflex.load() ? 0 : 1; }, [](int v) { g_simNoReflex = v ? 0 : 1; },
     [](int o) -> const wchar_t * {
         if (!g_fg.reflexOk) return L"리플렉스는 엔비디아 그래픽카드에서만 쓸 수 있습니다.";
         if (o == 0 && g_fgWant.load() >= 1) return L"프레임 생성을 켜면 리플렉스를 끌 수 없습니다.";
         return nullptr; }},
    {"cap", L"화면 프레임 제한", 5, {L"모니터", L"끔", L"60", L"120", L"144"}, 0, 2,
     L"화면에 보이는 프레임의 상한입니다. 모니터는 모니터 주사율보다 조금 낮게 맞춥니다.\n끄면 조금(약 3ms) 빨라지지만 움직임이 덜 고를 수 있습니다.",
     [] { return g_uiCapSel.load(); }, [](int v) { g_uiCapSel = v; g_uiCapDirty = 1; }, nullptr},
    {"upscale", L"DLSS 업스케일", 2, {L"끔", L"켬"}, 1, 0,
     L"전체 화면에서 게임 해상도가 모니터보다 낮으면 맵을 AI로 모니터 해상도까지 복원합니다.\n글자·메뉴는 그대로 키웁니다. 단계는 게임 해상도가 정합니다(2560→4K 품질).",
     [] { return g_srOff ? 0 : 1; }, [](int v) { g_srOff = !v; g_srRecheck = 1; }, WhySr},
    {"dlaa", L"DLAA", 2, {L"끔", L"켬"}, 0, 0,
     L"게임 해상도와 모니터가 같을 때 계단 현상만 AI로 지웁니다.\n프레임이 조금 줄어듭니다.",
     [] { return g_srDlaaWant.load(); }, [](int v) { g_srDlaaWant = v; g_srRecheck = 1; }, WhySr},
    {"dlss_model", L"DLSS 화질", 4, {L"자동", L"가볍게", L"선명하게", L"더 선명하게"}, 0, 0,
     L"AI가 맵을 복원하는 방식입니다. 잘 모르겠으면 자동으로 두십시오(엔비디아 권장대로 고름).\n선명하게·더 선명하게는 더 또렷하지만 프레임이 조금 줄어듭니다(RTX 20·30은 많이 줄어듦).\n엔비디아 앱에서 DLSS 모델을 바꿔 두면 그쪽이 우선입니다.",
     [] { return std::max(0, std::min(3, g_srPresetWant.load())); }, [](int v) { g_srPresetWant = v; }, WhySr},
    {"sharp", L"선명도", 3, {L"끔", L"약하게", L"보통"}, 0, 0,
     L"AI로 복원한 맵을 또렷하게 다듬습니다. 글자·메뉴에는 들어가지 않습니다.",
     [] { int c = g_srCasPct.load(); return c >= 20 ? 2 : c >= 10 ? 1 : 0; }, [](int v) { g_srCasPct = v == 2 ? 20 : v == 1 ? 10 : 0; }, WhySr},
    {"jitter", L"화면 흔들기", 2, {L"끔", L"켬"}, 1, 0,
     L"DLSS가 세밀하게 복원하도록 화면을 아주 작게 흔듭니다.\n무늬가 반짝여 보일 때만 끄십시오(끄면 조금 흐려집니다).",
     [] { return g_srJitWant.load(); }, [](int v) { g_srJitWant = v; }, WhySr},
    {"mip", L"무늬 선명 보정", 2, {L"끔", L"켬"}, 1, 0,
     L"업스케일할 때 땅·건물 무늬를 모니터 해상도에 맞게 불러옵니다. 프레임 손해는 없습니다.",
     [] { return g_srBiasWant.load(); }, [](int v) { g_srBiasWant = v; }, WhySr},
    {"hdr", L"HDR", 2, {L"끔", L"켬"}, 0, 0,
     L"HDR 모니터에서 밝은 곳을 더 밝고 색이 살아 있게 보여 줍니다.\n윈도우 설정에서 HDR을 켜 두어야 합니다.",
     [] { return g_hdrWant.load(); }, [](int v) { g_hdrWant = v; g_hdrRecheck = 1; },
     [](int o) -> const wchar_t * { return (o == 1 && g_hdr.dispChecked && !g_hdr.displayHdr) ? L"윈도우 HDR이 켜진 HDR 모니터에서만 쓸 수 있습니다." : nullptr; }},
    {"hdr_pop", L"밝은 곳 세기", 3, {L"약", L"보통", L"강"}, 1, 0,
     L"HDR에서 밝은 곳을 얼마나 더 밝게 펼지 정합니다.",
     [] { return g_hdrPop.load(); }, [](int v) { g_hdrPop = v; }, WhyHdrSub},
    {"hdr_peak", L"최대 밝기", 2, {L"모니터 값", L"한 단계 낮게"}, 0, 1,
     L"가장 밝은 곳의 상한입니다. 눈부시면 한 단계 낮게로 바꾸십시오.",
     [] { return g_hdrPeakLow.load(); }, [](int v) { g_hdrPeakLow = v; }, WhyHdrSub},
    {"hdr_scene", L"장면 밝기", 3, {L"어둡게", L"윈도우와 같게", L"밝게"}, 1, 1,
     L"맵 전체의 기준 밝기입니다. 윈도우와 같게는 윈도우의 'SDR 콘텐츠 밝기'를 따릅니다.",
     [] { return g_hdrScene.load(); }, [](int v) { g_hdrScene = v; }, WhyHdrSub},
    {"hdr_ui", L"글자 밝기", 3, {L"어둡게", L"윈도우와 같게", L"밝게"}, 1, 1,
     L"글자·메뉴의 밝기입니다. 눈부시면 어둡게로 바꾸십시오.",
     [] { return g_hdrUi.load(); }, [](int v) { g_hdrUi = v; }, WhyHdrSub},
    {"hdr_gamma", L"어두운 곳 곡선", 2, {L"감마 2.2", L"sRGB"}, 0, 0,
     L"감마 2.2는 SDR 모니터에서 보던 어두운 곳 그대로, sRGB는 어두운 곳이 조금 더 밝아집니다.",
     [] { return g_hdrGamma.load(); }, [](int v) { g_hdrGamma = v; }, WhyHdrSub},
    {"eng_slice", L"순 처리 부드럽게", 4, {L"끔", L"약하게", L"강하게", L"프레임 맞춤"}, 3, 0,
     L"순(10일)마다 몰아서 하는 계산을 잘게 나눠, 그동안 프레임이 덜 떨어지게 합니다. 순 처리와 순 첫날에만 씁니다.\n강하게는 가장 부드럽지만 순이 조금 늦어지고, 프레임 맞춤은 초당 60장을 지킬 만큼만 나눕니다.",
     [] { return std::max(0, std::min(3, g_engSliceWant.load())); }, [](int v) { g_engSliceWant = v; g_engSliceFitMs = 8; EngSliceApply(); },
     [](int o) -> const wchar_t * { return (o > 0 && g_engSliceOk.load() == 0) ? L"다른 모드가 이 부분을 이미 바꿔 두어 쓸 수 없습니다." : nullptr; }},
    {"eng_async", L"순 계산 따로 하기", 2, {L"끔", L"켬"}, 1, 0,
     L"순(10일)이 바뀔 때 몰아서 하는 무거운 계산(수입·병참·정리 등)을 화면과 따로 돌려, 그동안에도 화면이 멈추지 않게 합니다.\n계산 내용과 순서는 그대로입니다. 켠 채 게임이 튕기면 다음 실행부터 저절로 꺼집니다.",
     [] { return (g_engAsyncWant.load() && !g_engAsyncOff.load()) ? 1 : 0; }, [](int v) { EngAsyncSet(v); },
     [](int o) -> const wchar_t * { return (o > 0 && g_engAsyncOk.load() == 0) ? L"다른 모드가 이 부분을 이미 바꿔 두었거나 게임 판이 달라 쓸 수 없습니다." : nullptr; }},
    {"eng_prep", L"전략 화면 멈칫 없애기", 2, {L"끔", L"켬"}, 1, 0,
     L"순이 바뀌어 전략 화면에 들어갈 때 한 번에 하던 거점 평가 계산(약 0.1초)을 화면과 따로 돌려, 그 순간 화면이 멈추지 않게 합니다.\n계산 내용과 결과는 그대로입니다.",
     [] { return g_engPrepWant.load() ? 1 : 0; }, [](int v) { g_engPrepWant = v; },
     [](int o) -> const wchar_t * { return (o > 0 && g_engPrepOk.load() == 0) ? L"다른 모드가 이 부분을 이미 바꿔 두었거나 게임 판이 달라 쓸 수 없습니다." : nullptr; }},
    {"eng_hop", L"세력 넘어갈 때 기다림 줄이기", 2, {L"끔", L"켬"}, 1, 0,
     L"컴퓨터 세력 차례가 넘어갈 때 게임이 화면 한 장에 하나씩 하던 '세력 내리기·다음 세력 올리기'를 같은 화면 안에서 이어서 합니다.\n세력마다 화면 2장만큼 빨리 넘어가며, 내 차례와 사건 창은 원작대로입니다.",
     [] { return g_engHopWant.load() ? 1 : 0; }, [](int v) { g_engHopWant = v; },
     [](int o) -> const wchar_t * { return (o > 0 && g_engHopOk.load() == 0) ? L"다른 모드가 이 부분을 이미 바꿔 두었거나 게임 판이 달라 쓸 수 없습니다." : nullptr; }},
    {"eng_bar", L"세력 차례 표시 빠르게", 2, {L"끔", L"켬"}, 1, 0,
     L"컴퓨터 세력 차례가 넘어갈 때 위쪽 세력 순서 막대가 4배 빨리 움직입니다.\n게임은 이 움직임이 끝나야 다음 세력으로 넘어가서, 순 경계가 그만큼 빨라집니다.",
     [] { return g_engBarWant.load() ? 1 : 0; }, [](int v) { g_engBarWant = v; EngBarApply(); },
     [](int o) -> const wchar_t * { return (o > 0 && g_engBarOk.load() == 0) ? L"다른 모드가 이 부분을 이미 바꿔 두었거나 게임 판이 달라 쓸 수 없습니다." : nullptr; }},
    {"eng_ov", L"지도 겹침 자료 올리기 빠르게", 2, {L"끔", L"켬"}, 1, 0,
     L"세력 색·이동 범위 같은 지도 겹침 자료를 매 프레임 그래픽카드에 올릴 때, 그래픽카드가 하던 일을 다 끝낼 때까지 기다리던 것을 없앱니다.\n올라가는 자료와 화면은 그대로입니다. 켠 채 게임이 튕기면 다음 실행부터 저절로 꺼집니다.",
     [] { return (g_engOvWant.load() && !g_engOvOff.load()) ? 1 : 0; }, [](int v) { EngOvSet(v); },
     [](int o) -> const wchar_t * { return (o > 0 && g_engOvOk.load() == 0) ? L"다른 모드가 이 부분을 이미 바꿔 두었거나 게임 판이 달라 쓸 수 없습니다." : nullptr; }},
    {"eng_up", L"그리기 자료 올리기 빠르게", 2, {L"끔", L"켬"}, 0, 0,
     L"게임이 부대 등의 그리기 자료를 그래픽카드에 올릴 때마다, 그래픽카드가 하던 일을 다 끝낼 때까지 기다리던 것을 없앱니다.\n대부분의 PC에서 프레임이 오르지 않아 기본은 꺼 둡니다. '지도 겹침 자료 올리기 빠르게'를 켜야 작동하고, 자료와 화면은 그대로입니다.",
     [] { return (g_engUpWant.load() && !g_engUpOff.load()) ? 1 : 0; }, [](int v) { EngUpSet(v); },
     [](int o) -> const wchar_t * { return (o > 0 && g_engUpOk.load() == 0) ? L"다른 모드가 이 부분을 이미 바꿔 두었거나 게임 판이 달라 쓸 수 없습니다." : (o > 0 && !(g_engOvWant.load() && !g_engOvOff.load())) ? L"'지도 겹침 자료 올리기 빠르게'를 켜야 작동합니다." : nullptr; }},
    {"eng_pace", L"날짜 진행 밀림 없애기", 2, {L"끔", L"켬"}, 1, 0,
     L"하루 계산이 다음 프레임으로 밀려도 날짜가 늦어지지 않게, 밀린 계산을 하는 프레임도 하루 기다림에 넣습니다.\n계산 내용과 순서는 그대로입니다.",
     [] { return g_engPaceWant.load() ? 1 : 0; }, [](int v) { g_engPaceWant = v; },
     [](int o) -> const wchar_t * { return (o > 0 && g_engPaceOk.load() == 0) ? L"다른 모드가 이 부분을 이미 바꿔 두었거나 게임 판이 달라 쓸 수 없습니다." : nullptr; }},
    {"al2", L"안티랙 2", 2, {L"끔", L"켬"}, 1, 0,
     L"AMD 그래픽카드의 입력 지연 줄이기입니다. FSR 프레임 제한도 맡습니다.",
     [] { return g_al2Want.load(); }, [](int v) { g_al2Want = v; },
     [](int) -> const wchar_t * { return g_al2.api ? nullptr : L"AMD 그래픽카드에서 FSR 방식일 때만 쓸 수 있습니다."; }},
};
static const int kUiN = (int)(sizeof(g_uiItems) / sizeof(g_uiItems[0]));
static const wchar_t *kUiHelpTab = L"DLSS 프레임 생성 모드가 더하는 그래픽 설정입니다.\n항목에 마우스를 올리면 설명이 나옵니다. 바꾸면 바로 적용되고 저장됩니다.";

// v1.0.2: DX12 로 못 바꾼 PC(지금 방식으로 돎)에서는 모든 칸을 못 고르게 하고 까닭을 보여 줌
static bool UiDx12On() { Proxy *p = g_px; return p && p->mode == 1; }
static const wchar_t *UiWhy(const UiItem &it, int o) {
    if (!UiDx12On() && strncmp(it.key, "eng_", 4)) return L"DX12로 바꾸지 못해 이 모드 기능이 꺼져 있습니다. 게임을 켤 때 화면 위에 뜬 알림의 오류 코드를 알려 주세요.";
    return it.why ? it.why(o) : nullptr;
}
static bool UiAllDisabled(const UiItem &it) {
    for (int o = 0; o < it.nopt; o++) if (!UiWhy(it, o)) return false;
    return true;
}
// ---------------------------------------------------------------- 저장
static std::wstring UiFile() { return g_gameDir + L"SAN14_DLSS\\설정.txt"; }
static void UiSave() {
    std::string s = "# 삼국지14 DLSS 모드 설정 (게임 환경설정의 '그래픽' 탭이 씀)\r\n";
    for (auto &it : g_uiItems) s += Fmt("%s=%d\r\n", it.key, it.get());
    s += "eng_slice_fit=1\r\n";   // R30: '순 처리 부드럽게' 새 기본값(프레임 맞춤)으로 옮긴 뒤 저장한 파일 표시
    HANDLE h = CreateFileW(UiFile().c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) { LOG("설정 저장 실패 (%lu)", GetLastError()); return; }
    DWORD wr = 0; WriteFile(h, s.data(), (DWORD)s.size(), &wr, nullptr); CloseHandle(h);
    // 프레임 생성 방식은 시작 때 읽는 파일도 같이 (게임을 다시 켜야 바뀜)
    HANDLE hb = CreateFileW((g_gameDir + L"SAN14_DLSS\\fg_backend.txt").c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hb != INVALID_HANDLE_VALUE) { const char *v = g_fgBackendWant.load() == 2 ? "fsr" : "dlss"; WriteFile(hb, v, (DWORD)strlen(v), &wr, nullptr); CloseHandle(hb); }
}
static void UiLoad() {
    HANDLE h = CreateFileW(UiFile().c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) { LOG("12단계 설정: 설정.txt 없음 — 기본값/예전 설정 파일 그대로"); return; }
    char buf[4096] = {}; DWORD rd = 0; ReadFile(h, buf, sizeof(buf) - 1, &rd, nullptr); CloseHandle(h);
    std::string all(buf, rd), log;
    const bool fitSeen = all.find("eng_slice_fit=1") != std::string::npos;   // R30: 없으면 예전 기본값 '강하게'(2)를 '프레임 맞춤'(3)으로 한 번 옮김
    size_t pos = 0;
    while (pos < all.size()) {
        size_t e = all.find('\n', pos); if (e == std::string::npos) e = all.size();
        std::string ln = all.substr(pos, e - pos); pos = e + 1;
        while (!ln.empty() && (ln.back() == '\r' || ln.back() == ' ')) ln.pop_back();
        if (ln.empty() || ln[0] == '#') continue;
        size_t eq = ln.find('='); if (eq == std::string::npos) continue;
        std::string k = ln.substr(0, eq); int v = atoi(ln.c_str() + eq + 1);
        if (k == "eng_slice" && v == 2 && !fitSeen) { v = 3; log += " (순 처리 부드럽게: 예전 기본 강하게 → 프레임 맞춤)"; }
        for (auto &it : g_uiItems)
            if (k == it.key && v >= 0 && v < it.nopt) {
                if (!(g_fgBackendTestFile && !strcmp(it.key, "fg_backend"))) it.set(v);   // R3: 시험으로 켠 때도 설정 그대로 (방식 시험 파일이 있을 때만 그게 먼저)
                log += Fmt(" %s=%d", it.key, v);
            }
    }
    LOG("12단계 설정 읽음:%s", log.c_str());
}

// ---------------------------------------------------------------- 상태
struct UiEvent { int type; float x, y; int wheel; };   // 1 움직임 2 누름 3 뗌 4 휠 (x,y = 1920x1080 단위)
struct UiState {
    bool open = false, active = false;
    void *state = nullptr;
    int gameTab = 0;               // 우리 탭을 누르기 전 게임 탭
    float scroll = 0, target = 0;  // 목록 위치 (UI 단위)
    int hoverRow = -1, hoverTab = -1, hoverBtn = -1;
    bool dragThumb = false; float dragY0 = 0, dragS0 = 0;
    int hold = 0; int64_t holdT = 0, holdNext = 0; float holdY = 0;   // 1 위 화살표 2 아래 화살표 3 막대 빈 곳
    float mx = -1, my = -1;
    const wchar_t *helpWhy = nullptr; int helpRow = -1;
    uint32_t verList = 1, verHelp = 1, verTabs = 1, verSb = 1;
    uint32_t rowVer[32] = {};      // 줄마다 (마우스 올림이 바뀐 줄만 다시 그림)
    int hoverSb = 0;               // 1 위 화살표 2 아래 화살표 3 손잡이
    int gaSeen = 0;                // 게임 그림 읽기 상태가 바뀌면 다 다시 그림
    int64_t lastQpc = 0;
    // 진단
    uint64_t msgSeen = 0, msgEaten = 0, clicks = 0, changes = 0, frames = 0, opens = 0, switches = 0, hideFix = 0;
    int maxRowsPerFrame = 0;
    std::string lastAct;
};
static UiState g_ui;
static SRWLOCK g_uiEvLock = SRWLOCK_INIT;
static std::vector<UiEvent> g_uiEv;
static std::atomic<bool> g_uiOpenA{false}, g_uiActiveA{false}, g_uiDialogA{false};
static std::atomic<int> g_uiResetReq{0}, g_uiRestoreReq{0};   // 초기화 요청 (1 게임 버튼 2 시험), 시험 뒤 되돌리기
static std::vector<int> g_uiRestoreVals;
static IHook g_uiResetHook;
typedef uintptr_t(__fastcall *PFN_CfgReset)(void *, uintptr_t, uintptr_t, uintptr_t);
static PFN_CfgReset o_CfgReset = nullptr;
static uintptr_t __fastcall Hk_CfgReset(void *a, uintptr_t b, uintptr_t c, uintptr_t d) {
    uintptr_t r = o_CfgReset(a, b, c, d);
    g_uiResetReq = 1;   // 넘기기 때 처리 (같은 게임 한 바퀴 스레드)
    return r;
}
static std::string g_uiResetHookWhy = "아직";
static void UiResetHookInstall() {
    static bool tried = false;
    ResolveExeSigs();
    if (tried || !g_uiExeOk) return;
    tried = true;
    if (!g_rvEnvReset) { g_uiResetHookWhy = "이 게임 판에서 함수를 못 찾음"; LOG("12단계 R5: 초기화 걸기 안 함 (%s)", g_uiResetHookWhy.c_str()); return; }
    uint8_t *t = (uint8_t *)(g_exeBase + g_rvEnvReset);
    if (!Readable(t, 16)) { g_uiResetHookWhy = "읽을 수 없음"; LOG("12단계 R5: 초기화 걸기 못 함 (%s)", g_uiResetHookWhy.c_str()); return; }
    bool known = !memcmp(t, kEnvCfgResetHead, sizeof(kEnvCfgResetHead)) || t[0] == 0xE9 || (t[0] == 0xFF && t[1] == 0x25);
    if (!known) { g_uiResetHookWhy = "함수 첫머리가 다름(게임 판이 다름?)"; LOG("12단계 R5: 초기화 걸기 안 함 (%s)", g_uiResetHookWhy.c_str()); return; }
    if (InstallInline(g_uiResetHook, t, (void *)Hk_CfgReset)) { o_CfgReset = (PFN_CfgReset)g_uiResetHook.tramp; g_uiResetHookWhy = "걸림 (" + g_uiResetHook.how + ")"; }
    else g_uiResetHookWhy = "실패: " + g_uiResetHook.how;
    LOG("12단계 R5: 게임 초기화 함수 걸기 %s", g_uiResetHookWhy.c_str());
}
static std::atomic<float> g_uiScrollA{0.f};
static WNDPROC g_uiOldProc = nullptr;
static HWND g_uiHwnd = nullptr;
static std::atomic<UINT> g_uiBbW{0}, g_uiBbH{0};

// 배치 (1920x1080 단위) — R2: 게임 화면(2560x1440)을 화소 단위로 재서 맞춤 (2560 픽셀 × 0.75 = UI 단위)
//  탭: 590,142 285x53 (간격 285.4) · 탭 밑 금줄 y196~198 x548~2030 · 줄: x538~2018, 첫 줄 y230, 높이 67, 간격 82.67
//  버튼: 줄 안 y+8, 높이 51, 첫 버튼 x1030, 너비 240 (붙어 있음) · 글자: 줄 이름 x573 · 설명 띠: 금줄 y1073·1245, x480~2060, 글자 x600
//  스크롤(키 배치 탭과 같은 모양): 가운데 x2042, 위 화살표 y230~250, 아래 940~960, 손잡이 너비 21
static const float kTabX0 = 442.5f, kTabY = 106.5f, kTabW = 213.75f, kTabH = 40.5f, kTabStep = 214.05f;
static const float kLineX0 = 411.f, kLineX1 = 1522.5f, kLineY = 147.f;
static const float kListX = 403.5f, kListY = 172.5f, kListW = 1110.f, kRowH = 50.25f, kRowStep = 62.f;
static const float kListH = 8 * kRowStep + kRowH;   // 9줄 (게임 시스템설정1 과 같은 칸)
static const float kCtlX = 369.f, kBtnY = 6.f, kBtnH = 38.25f, kLabelX = 26.25f, kTxtDy = 2.25f;
static const float kSbX = 1520.f, kSbW = 24.f, kSbY = 172.5f, kSbH = 547.5f, kSbArrow = 17.5f, kSbCx = 1532.f;
static const float kHelpX = 360.f, kHelpY = 800.f, kHelpW = 1185.f, kHelpH = 138.f, kHelpTxtX = 448.f, kHelpCy = 873.f, kHelpLh = 34.5f, kHelpMaxW = 1075.f;
static const float kRowPad = 10.f;
static float UiTabX(int i) { return kTabX0 + i * kTabStep; }
static float UiBtnW(const UiItem &it) { return it.nopt >= 7 ? 104.f : it.nopt == 6 ? 121.f : it.nopt == 5 ? 146.f : 180.f; }   // R6: 7칸(프레임 생성)도 목록 안에
static float UiContentH() { return kUiN * kRowStep - (kRowStep - kRowH); }
static float UiMaxScroll() { return std::max(0.f, UiContentH() - kListH); }
static float UiThumbH() { float tr = kSbH - 2 * kSbArrow; float m = UiMaxScroll(); return m <= 0 ? tr : std::max(40.f, tr * kListH / (kListH + m)); }
static float UiThumbY(float s) { float tr = kSbH - 2 * kSbArrow, th = UiThumbH(), m = UiMaxScroll(); return kSbY + kSbArrow + (m > 0 ? (tr - th) * s / m : 0); }

// 화면(창 안쪽) 좌표 → UI 단위 (게임은 창 크기 → 게임 해상도로 나눠 씀, 게임 UI 는 1920x1080 기준을 고르게 키움)
static bool UiToUnits(HWND hw, int cx, int cy, float &ux, float &uy) {
    RECT rc; if (!GetClientRect(hw, &rc)) return false;
    float cw = (float)std::max(1L, rc.right - rc.left), ch = (float)std::max(1L, rc.bottom - rc.top);
    float s = std::min(cw / 1920.f, ch / 1080.f), ox = (cw - 1920.f * s) / 2, oy = (ch - 1080.f * s) / 2;
    ux = (cx - ox) / s; uy = (cy - oy) / s;
    return true;
}
static bool UiInRect(float x, float y, float x0, float y0, float w, float h) { return x >= x0 && x < x0 + w && y >= y0 && y < y0 + h; }
// 이 자리 마우스를 우리가 가져가는지 (창 스레드에서 바로 정함)
static bool UiWants(float x, float y, bool active) {
    if (UiInRect(x, y, UiTabX(3), kTabY, kTabW, kTabH)) return true;   // 우리 탭
    if (!active) return false;
    if (UiInRect(x, y, kTabX0, kTabY, kTabStep * 3, kTabH)) return true;          // 우리가 그린 게임 탭
    if (UiInRect(x, y, kListX - 10, kListY - 10, kSbX + kSbW + 36 - (kListX - 10), kListH + 20)) return true;   // 목록 + 막대 (넓게)
    if (UiInRect(x, y, kHelpX, kHelpY, kHelpW, kHelpH)) return true;
    return false;
}
static LRESULT CALLBACK UiWndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (g_uiOpenA.load(std::memory_order_relaxed) && (m == WM_MOUSEMOVE || m == WM_LBUTTONDOWN || m == WM_LBUTTONUP || m == WM_LBUTTONDBLCLK ||
                                                    m == WM_MOUSEWHEEL || m == WM_RBUTTONDOWN || m == WM_RBUTTONUP)) {
        g_ui.msgSeen++;
        POINT pt = {(short)LOWORD(l), (short)HIWORD(l)};
        if (m == WM_MOUSEWHEEL) ScreenToClient(h, &pt);   // 휠은 화면 좌표로 옴
        float ux = 0, uy = 0;
        if (UiToUnits(h, pt.x, pt.y, ux, uy)) {
            bool active = g_uiActiveA.load(std::memory_order_relaxed) && !g_uiDialogA.load(std::memory_order_relaxed);
            bool captured = GetCapture() == h && active;
            bool want = !g_uiDialogA.load(std::memory_order_relaxed) && (UiWants(ux, uy, active) || captured);
            UiEvent ev = {m == WM_MOUSEMOVE ? 1 : (m == WM_LBUTTONDOWN || m == WM_LBUTTONDBLCLK) ? 2 : m == WM_LBUTTONUP ? 3 : m == WM_MOUSEWHEEL ? 4 : 0, ux, uy,
                          m == WM_MOUSEWHEEL ? (short)HIWORD(w) : 0};
            if (ev.type == 1 || want) {
                AcquireSRWLockExclusive(&g_uiEvLock);
                if (g_uiEv.size() < 256) g_uiEv.push_back(ev);
                ReleaseSRWLockExclusive(&g_uiEvLock);
            }
            if (want && ev.type == 2) SetCapture(h);
            if (ev.type == 3 && GetCapture() == h) ReleaseCapture();
            if (want && m != WM_MOUSEMOVE) { g_ui.msgEaten++; return 0; }   // 누르기·휠은 게임에 안 넘김 (움직임은 게임도 받음 — 커서 그리기)
        }
    }
    return CallWindowProcW(g_uiOldProc, h, m, w, l);
}
static void UiHook(HWND hw) {
    if (!hw || g_uiHwnd == hw) return;
    WNDPROC old = (WNDPROC)SetWindowLongPtrW(hw, GWLP_WNDPROC, (LONG_PTR)UiWndProc);
    if (!old) { LOG("12단계: 게임 창 메시지 잇기 실패 (%lu)", GetLastError()); return; }
    g_uiOldProc = old; g_uiHwnd = hw;
    LOG("12단계: 게임 창 메시지 이음 (앞 처리기 %s)", ModOf((void *)old).c_str());
}

// ---------------------------------------------------------------- 게임 창 숨기기·탭 바꾸기 (넘기기 스레드 = 게임 한 바퀴 스레드에서만)
static void **UiWins(void *st, int i) { return (void **)((uint8_t *)st + 0x470 + 8 * i); }
static void UiSetVisible(void *win, int v) {
    if (!win) return;
    void **vt = *(void ***)win;
    typedef void(__fastcall * PFN)(void *, int);
    ((PFN)vt[200 / 8])(win, v);
}
static bool UiWinVisible(void *win) { return win && (*(uint32_t *)((uint8_t *)win + 0x40) & 1); }
static void UiActivate() {
    void *st = g_ui.state; if (!st) return;
    g_ui.gameTab = *(int *)((uint8_t *)st + 0x4A4);
    for (int i = 0; i < 3; i++) UiSetVisible(*UiWins(st, i), 0);
    g_ui.active = true; g_uiActiveA = true;
    g_ui.verTabs++; g_ui.verHelp++; g_ui.verList++;
    g_ui.helpRow = -1; g_ui.helpWhy = nullptr;
    g_ui.switches++;
    g_ui.lastAct = Fmt("그래픽 탭 켬 (게임 탭 %d 숨김)", g_ui.gameTab);
    LOG("12단계: %s", g_ui.lastAct.c_str());
}
static void UiToGameTab(int t) {
    void *st = g_ui.state; if (!st || t < 0 || t > 2) return;
    alignas(16) uint8_t node[0x100] = {};
    *(int *)(node + 0x80) = t;
    ((PFN_EnvTabSwitch)(g_exeBase + g_rvEnvTab))(st, node);
    g_ui.active = false; g_uiActiveA = false;
    g_ui.dragThumb = false; g_ui.hold = 0;
    g_ui.verTabs++;
    g_ui.switches++;
    g_ui.lastAct = Fmt("게임 탭 %d 로 (+0x4A4=%d, 창 보임 %d%d%d)", t, *(int *)((uint8_t *)st + 0x4A4), UiWinVisible(*UiWins(st, 0)), UiWinVisible(*UiWins(st, 1)),
                       UiWinVisible(*UiWins(st, 2)));
    LOG("12단계: %s", g_ui.lastAct.c_str());
}

// ---------------------------------------------------------------- 입력 처리 (넘기기 스레드)
static int UiRowAt(float x, float y, int *btn) {
    if (btn) *btn = -1;
    if (!UiInRect(x, y, kListX, kListY, kListW, kListH)) return -1;
    float cy = y - kListY + g_ui.scroll;
    int r = (int)(cy / kRowStep);
    if (r < 0 || r >= kUiN || cy - r * kRowStep > kRowH) return -1;
    if (btn) {
        const UiItem &it = g_uiItems[r];
        float bw = UiBtnW(it), bx = kListX + kCtlX, by = kListY + r * kRowStep - g_ui.scroll + kBtnY;
        for (int o = 0; o < it.nopt; o++)
            if (UiInRect(x, y, bx + o * bw, by - 3, bw, kBtnH + 6)) { *btn = o; break; }
    }
    return r;
}
static void UiRowDirty(int r) { if (r >= 0 && r < 32) g_ui.rowVer[r]++; }
static void UiScrollTo(float v) { g_ui.target = std::max(0.f, std::min(UiMaxScroll(), v)); }
static void UiSetHelpRow(int r, const wchar_t *why) {
    if (r == g_ui.helpRow && why == g_ui.helpWhy) return;
    g_ui.helpRow = r; g_ui.helpWhy = why; g_ui.verHelp++;
}
static void UiChange(int r, int o) {
    UiItem &it = g_uiItems[r];
    if (UiWhy(it, o)) { UiSetHelpRow(r, UiWhy(it, o)); return; }
    if (it.get() == o) return;
    it.set(o);
    // 묶인 규칙: 프레임 생성을 켜면 리플렉스도 켬
    if (!strcmp(it.key, "fg") && o >= 1) g_simNoReflex = 0;
    g_ui.changes++;
    g_ui.lastAct = Fmt("%s → %s", W2U(it.name).c_str(), W2U(it.opt[o]).c_str());
    LOG("12단계 값 바꿈: %s", g_ui.lastAct.c_str());
    g_ui.verList++;
    UiSetHelpRow(r, nullptr);
    if (!strcmp(it.key, "fg_backend")) { g_ui.helpWhy = L"프레임 생성 방식은 게임을 다시 켜면 바뀝니다."; g_ui.verHelp++; }
    UiSave();
}
// 초기화: 모든 줄을 기본값으로 (기본값을 이 PC 에서 못 고르면 고를 수 있는 첫 칸), 바로 적용·저장
static uint64_t g_uiResets = 0;
static void UiResetAll(const char *why) {
    std::string log;
    for (auto &it : g_uiItems) {
        int v = it.def;
        if (UiWhy(it, v)) for (int o = 0; o < it.nopt; o++) if (!UiWhy(it, o)) { v = o; break; }
        if (it.get() != v) { it.set(v); log += Fmt(" %s=%d", it.key, v); }
    }
    if (g_fgWant.load() >= 1) g_simNoReflex = 0;
    g_ui.verList++; g_ui.verHelp++; g_ui.verTabs++;
    g_uiResets++;
    g_ui.lastAct = std::string("초기화(") + why + ")";
    LOG("12단계 R5: 그래픽 탭 초기화 (%s) — 바뀐 값:%s", why, log.empty() ? " 없음(이미 기본값)" : log.c_str());
    UiSave();
}
static void UiHandle(const UiEvent &e) {
    if (g_uiDialogA.load()) return;   // 게임 확인 창이 떠 있음
    float x = e.x, y = e.y;
    g_ui.mx = x; g_ui.my = y;
    bool onOurTab = UiInRect(x, y, UiTabX(3), kTabY, kTabW, kTabH);
    int ht = onOurTab ? 3 : (g_ui.active && UiInRect(x, y, kTabX0, kTabY, kTabStep * 3, kTabH) ? (int)((x - kTabX0) / kTabStep) : -1);
    if (ht != g_ui.hoverTab) { g_ui.hoverTab = ht; g_ui.verTabs++; }
    if (e.type == 2) g_ui.clicks++;
    if (!g_ui.active) {
        if (e.type == 2 && onOurTab) UiActivate();
        return;
    }
    // 잡은 손잡이
    if (g_ui.dragThumb) {
        if (e.type == 1) {
            float tr = kSbH - 2 * kSbArrow, th = UiThumbH(), k = UiMaxScroll() / std::max(1.f, tr - th);
            float v = std::max(0.f, std::min(UiMaxScroll(), g_ui.dragS0 + (y - g_ui.dragY0) * k));
            g_ui.target = g_ui.scroll = v;   // 끄는 동안은 마우스에 바로 붙음
        }
        if (e.type == 3) g_ui.dragThumb = false;
        return;
    }
    if (e.type == 3) { g_ui.hold = 0; return; }
    if (e.type == 4) {   // 휠: 목록·줄 사이·막대 어디서나 (UiWants 가 넓게 받음)
        int notches = e.wheel / 120; if (!notches) notches = e.wheel > 0 ? 1 : -1;
        UiScrollTo(g_ui.target - notches * kRowStep);
        return;
    }
    int btn = -1, r = UiRowAt(x, y, &btn);
    if (e.type == 1) {
        g_ui.hoverRow = r; g_ui.hoverBtn = btn;   // 올린 버튼이 노랗게 (게임과 같음) — 그 버튼만 덧그림
        int hs = 0;
        if (UiInRect(x, y, kSbX - 6, kSbY - 6, kSbW + 40, kSbH + 12)) {
            float ty = UiThumbY(g_ui.scroll), th = UiThumbH();
            hs = y < kSbY + kSbArrow + 4 ? 1 : y >= kSbY + kSbH - kSbArrow - 4 ? 2 : (y >= ty - 10 && y < ty + th + 10) ? 3 : 0;
        }
        if (hs != g_ui.hoverSb) { g_ui.hoverSb = hs; g_ui.verSb++; }
        if (r >= 0) {
            UiSetHelpRow(r, UiAllDisabled(g_uiItems[r]) ? UiWhy(g_uiItems[r], 0) : nullptr);
            // 마우스 올린 줄이 가려져 있으면 보이게 당김
            float top = r * kRowStep;
            if (top < g_ui.target) UiScrollTo(top);
            else if (top + kRowH > g_ui.target + kListH) UiScrollTo(top + kRowH - kListH);
        } else if (UiInRect(x, y, kListX, kListY, kListW, kListH) == false && UiInRect(x, y, kHelpX, kHelpY, kHelpW, kHelpH) == false) UiSetHelpRow(-1, nullptr);
        return;
    }
    if (e.type != 2) return;
    if (ht >= 0 && ht <= 2) { UiToGameTab(ht); return; }
    if (onOurTab) return;
    // 스크롤 막대 (손잡이·화살표는 넓게 잡힘 — 오른쪽 36 까지)
    if (UiInRect(x, y, kSbX - 6, kSbY - 6, kSbW + 40, kSbH + 12)) {
        int64_t now = Qpc();
        if (y < kSbY + kSbArrow + 4) { UiScrollTo(g_ui.target - kRowStep); g_ui.hold = 1; }
        else if (y >= kSbY + kSbH - kSbArrow - 4) { UiScrollTo(g_ui.target + kRowStep); g_ui.hold = 2; }
        else {
            float ty = UiThumbY(g_ui.scroll), th = UiThumbH();
            if (y >= ty - 10 && y < ty + th + 10) { g_ui.dragThumb = true; g_ui.dragY0 = y; g_ui.dragS0 = g_ui.scroll; return; }   // 손잡이는 넓게
            UiScrollTo(g_ui.target + (y < ty ? -kListH * 0.8f : kListH * 0.8f)); g_ui.hold = 3; g_ui.holdY = y;
        }
        g_ui.holdT = now; g_ui.holdNext = now + g_qpf.QuadPart * 350 / 1000;
        return;
    }
    if (r >= 0 && btn >= 0) UiChange(r, btn);
}
static void UiTick() {
    // 누르고 있으면 계속 (350ms 뒤부터 70ms 마다)
    if (g_ui.hold && !(GetAsyncKeyState(VK_LBUTTON) & 0x8000)) g_ui.hold = 0;
    if (g_ui.hold) {
        int64_t now = Qpc();
        if (now >= g_ui.holdNext) {
            g_ui.holdNext = now + g_qpf.QuadPart * 70 / 1000;
            if (g_ui.hold == 1) UiScrollTo(g_ui.target - kRowStep);
            else if (g_ui.hold == 2) UiScrollTo(g_ui.target + kRowStep);
            else { float ty = UiThumbY(g_ui.scroll), th = UiThumbH(); if (g_ui.holdY < ty) UiScrollTo(g_ui.target - kListH * 0.8f); else if (g_ui.holdY > ty + th) UiScrollTo(g_ui.target + kListH * 0.8f); }
        }
    }
    if (g_ui.dragThumb && !(GetAsyncKeyState(VK_LBUTTON) & 0x8000)) g_ui.dragThumb = false;
    // 미끄럽게 따라감 (65ms 시간 상수)
    int64_t now = Qpc();
    double dt = g_ui.lastQpc ? std::min(50.0, TicksMs(now - g_ui.lastQpc)) : 16.0;
    g_ui.lastQpc = now;
    float d = g_ui.target - g_ui.scroll;
    if (fabsf(d) < 0.3f) g_ui.scroll = g_ui.target;
    else g_ui.scroll += d * (float)(1.0 - exp(-dt / 65.0));
    g_uiScrollA = g_ui.scroll;
}

// ---------------------------------------------------------------- GDI+ 로 그리기 (R2: 게임 그림·글꼴)
static ULONG_PTR g_gdipTok = 0;
static bool g_gdipOk = false, g_gdipTried = false;
struct UiTex { ID3D11Texture2D *tex = nullptr; ID3D11ShaderResourceView *srv = nullptr; UINT w = 0, h = 0; uint32_t ver = 0; float s = 0; };
static UiTex g_utTabs, g_utTab1, g_utHelp, g_utSb, g_utThumb;
static UiTex g_utRow[32], g_utHover;
using namespace Gdiplus;
static Color Cc(uint32_t rgb, int a = 255) { return Color((BYTE)a, (BYTE)(rgb >> 16), (BYTE)(rgb >> 8), (BYTE)rgb); }
static const wchar_t *UiFontName() {   // 게임 글꼴을 못 읽었을 때만
    static const wchar_t *name = nullptr;
    if (!name) {
        static const wchar_t *cand[] = {L"맑은 고딕", L"Malgun Gothic", L"굴림", L"Gulim"};
        for (auto c : cand) { FontFamily ff(c); if (ff.IsAvailable()) { name = c; break; } }
        if (!name) name = L"Malgun Gothic";
        LOG("12단계: 대신 쓰는 글꼴 %s", W2U(name).c_str());
    }
    return name;
}
static void UiText(Graphics &g, const wchar_t *t, float x, float y, float w, float h, float px, bool bold, uint32_t col, int align /*0 왼 1 가운데*/,
                   uint32_t shadow = 0x000000, int shA = 0) {
    FontFamily ff(UiFontName());
    Font f(&ff, px, bold ? FontStyleBold : FontStyleRegular, UnitPixel);
    StringFormat sf;
    sf.SetAlignment(align ? StringAlignmentCenter : StringAlignmentNear);
    sf.SetLineAlignment(StringAlignmentCenter);
    sf.SetFormatFlags(StringFormatFlagsNoWrap);
    if (shA) { SolidBrush sb(Cc(shadow, shA)); RectF r2(x + px * 0.05f, y + px * 0.07f, w, h); g.DrawString(t, -1, &f, r2, &sf, &sb); }
    SolidBrush b(Cc(col));
    RectF r(x, y, w, h);
    g.DrawString(t, -1, &f, r, &sf, &b);
}
// 게임 그림을 못 읽었을 때만 쓰는 버튼 (예전 모양)
static void UiButtonOld(Graphics &g, float x, float y, float w, float h, int state, float fpx, const wchar_t *t) {
    RectF r(x, y, w, h);
    bool on = state == 2, dis = state >= 3, hov = state == 1;
    if (dis) { SolidBrush bb(Cc(0x4a4644)); g.FillRectangle(&bb, r); UiText(g, t, r.X, r.Y, r.Width, r.Height, fpx, false, 0x86807a, 1); return; }
    if (on) {
        LinearGradientBrush ob(PointF(0, r.Y), PointF(0, r.Y + r.Height), Cc(0xd8672e), Cc(0x7e2f14));
        g.FillRectangle(&ob, r);
        UiText(g, t, r.X, r.Y, r.Width, r.Height, fpx, true, 0xffe46e, 1, 0x5a1e08, 255);
    } else {
        LinearGradientBrush cb(PointF(0, r.Y), PointF(0, r.Y + r.Height), Cc(hov ? 0xfbe27a : 0xe2e4dc), Cc(hov ? 0xf0c840 : 0xd8d2b0));
        g.FillRectangle(&cb, r);
        UiText(g, t, r.X, r.Y, r.Width, r.Height, fpx, false, 0x4a3f33, 1);
    }
}
static bool UiGdipInit() {
    if (g_gdipTried) return g_gdipOk;
    g_gdipTried = true;
    GdiplusStartupInput si;
    g_gdipStat = (int)GdiplusStartup(&g_gdipTok, &si, nullptr);
    g_gdipOk = g_gdipStat == Ok;
    LOG("12단계: GDI+ %s", g_gdipOk ? "준비" : "실패");
    return g_gdipOk;
}
// ---- 게임 그림 → GDI+ 비트맵 (미리 곱한 알파)
struct GpSkin { Bitmap *bmp = nullptr; std::vector<uint32_t> pm; };
static GpSkin g_gps[SK_N];
static ImageAttributes *g_gpIa = nullptr;
static Bitmap *GpSkinBmp(int id) {
    if (!GaSkins() || id < 0 || id >= SK_N || !g_ga.sk[id].ok()) return nullptr;
    GpSkin &g = g_gps[id];
    if (!g.bmp) {
        const ga::Skin &s = g_ga.sk[id];
        g.pm.resize(s.rgba.size());
        for (size_t i = 0; i < s.rgba.size(); i++) {
            uint32_t c = s.rgba[i], a = c >> 24, r = c & 255, gg = (c >> 8) & 255, b = (c >> 16) & 255;
            r = (r * a + 127) / 255; gg = (gg * a + 127) / 255; b = (b * a + 127) / 255;
            g.pm[i] = b | (gg << 8) | (r << 16) | (a << 24);
        }
        g.bmp = new Bitmap(s.w, s.h, s.w * 4, PixelFormat32bppPARGB, (BYTE *)g.pm.data());
    }
    if (!g_gpIa) { g_gpIa = new ImageAttributes(); g_gpIa->SetWrapMode(WrapModeTileFlipXY); }
    return g.bmp;
}
// 9칸 늘이기: 그림의 '보이는 칸'(알파 200 이상)을 (X0,Y0)-(X1,Y1) 픽셀에 맞추고, 모서리 cx·cy(그림 픽셀)는 k 배로 그대로
// (게임 UI 그림 1픽셀 = UI 단위 1 — 2560 화면 버튼과 화소 비교로 확인)
static void Draw9(Graphics &g, int id, float X0, float Y0, float X1, float Y1, float k, float cx, float cy) {
    Bitmap *bm = GpSkinBmp(id); if (!bm) return;
    const ga::Skin &s = g_ga.sk[id];
    float vw = (X1 - X0) / k, vh = (Y1 - Y0) / k;
    float cxx = std::min(std::min(cx, vw / 2), (s.bx1 - s.bx0) / 2.f), cyy = std::min(std::min(cy, vh / 2), (s.by1 - s.by0) / 2.f);
    float sx[4] = {0, s.bx0 + cxx, s.bx1 - cxx, (float)s.w}, sy[4] = {0, s.by0 + cyy, s.by1 - cyy, (float)s.h};
    float dx[4] = {X0 - s.bx0 * k, X0 + cxx * k, X1 - cxx * k, X1 + (s.w - s.bx1) * k};
    float dy[4] = {Y0 - s.by0 * k, Y0 + cyy * k, Y1 - cyy * k, Y1 + (s.h - s.by1) * k};
    for (auto &v : dx) v = roundf(v);   // 조각 사이 틈 없게 정수로
    for (auto &v : dy) v = roundf(v);
    for (int j = 0; j < 3; j++)
        for (int i = 0; i < 3; i++) {
            float sw = sx[i + 1] - sx[i], sh = sy[j + 1] - sy[j], dw = dx[i + 1] - dx[i], dh = dy[j + 1] - dy[j];
            if (sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) continue;
            g.DrawImage(bm, RectF(dx[i], dy[j], dw, dh), sx[i], sy[j], sw, sh, UnitPixel, g_gpIa);
        }
}
// 버튼 사이 구분선: 게임은 붙은 버튼 사이에 1픽셀 어두운 선이 또렷함 ((99,96,83), 2560 화면) — 같은 그림을 늘여 그리면 2픽셀로 번져서 따로 그음
static void DrawSeam(Graphics &g, float xPx, float y0, float y1, float s) {
    SolidBrush br(Color(217, 100, 88, 72));
    float x = roundf(xPx), t = roundf(y0 + 1.5f * s), b = roundf(y1 - 1.5f * s);
    if (b > t) g.FillRectangle(&br, RectF(x, t, std::max(1.f, roundf(0.75f * s)), b - t));
}
// ---- 게임 글꼴 글줄 (모양별 캐시)
struct UiTxtStyle { float scale; uint32_t fill, outline; float outA, outR, bold, blur; };
enum { TS_LABEL, TS_LABELDIM, TS_BTN, TS_BTNSEL, TS_BTNDIS, TS_BTNDISSEL, TS_TAB, TS_TABSEL, TS_HELP, TS_WHY, TS_N };
// 크기 = UI 단위 / 글꼴 픽셀(칸 32), 효과 반지름 = UI 단위 — 2560 게임 글자와 화소 비교로 맞춘 값
static const UiTxtStyle kTS[TS_N] = {
    {0.93f, 0xECECEC, 0x0F0A08, 0.6f, 0.9f, 0.75f, 0.45f},   // 줄 이름
    {0.93f, 0x8F8A84, 0x0F0A08, 0.5f, 0.9f, 0.6f, 0.45f},    // 줄 이름 (못 고름)
    {0.84f, 0x402A22, 0, 0, 0, 0.35f, 0.f},                   // 버튼 (게임 글자 가장 진한 곳 (65,40,33))
    {0.84f, 0xFFE26E, 0x5A2208, 0.5f, 0.9f, 0.6f, 0.45f},    // 고른 버튼
    {0.84f, 0x8E8A86, 0, 0, 0, 0.3f, 0.45f},                  // 못 고르는 버튼
    {0.84f, 0xC09868, 0x2A1408, 0.4f, 0.9f, 0.5f, 0.45f},    // 못 고르지만 지금 값
    {0.915f, 0x402A22, 0, 0, 0, 0.35f, 0.f},                  // 탭
    {0.915f, 0xFFE26E, 0x5A2208, 0.5f, 0.9f, 0.6f, 0.45f},   // 고른 탭
    {0.825f, 0xECECEC, 0x0F0A08, 0.6f, 0.9f, 0.75f, 0.45f},  // 설명
    {0.825f, 0xFFB07A, 0x0F0A08, 0.6f, 0.9f, 0.75f, 0.45f},  // 못 고르는 이유
};
struct UiTxt { ga::TextImg img; Bitmap *bmp = nullptr; };
static std::unordered_map<std::wstring, UiTxt *> g_txtCache;
static float g_txtCacheS = 0;
static UiTxt *UiGetTxt(const std::wstring &t, int st, float s, float shrink = 1.f) {
    if (s != g_txtCacheS) {
        for (auto &kv : g_txtCache) { delete kv.second->bmp; delete kv.second; }
        g_txtCache.clear(); g_txtCacheS = s;
    }
    std::wstring key = std::to_wstring(st) + L"|" + std::to_wstring((int)(shrink * 1000)) + L"|" + t;
    auto it = g_txtCache.find(key);
    if (it != g_txtCache.end()) return it->second;
    if (g_txtCache.size() > 600) { for (auto &kv : g_txtCache) { delete kv.second->bmp; delete kv.second; } g_txtCache.clear(); }
    const UiTxtStyle &y = kTS[st];
    ga::TextStyle ts;
    ts.fill = y.fill; ts.outline = y.outline; ts.outA = y.outA; ts.outR = y.outR * s; ts.bold = y.bold * s; ts.blur = y.blur * s;
    UiTxt *u = new UiTxt();
    ga::TextRender(g_ga.font, t, y.scale * s * shrink, ts, u->img);
    u->bmp = new Bitmap(u->img.w, u->img.h, u->img.w * 4, PixelFormat32bppPARGB, (BYTE *)u->img.px.data());
    g_txtCache[key] = u;
    return u;
}
static float UiTxtW(const std::wstring &t, int st) { return GaFont() ? ga::TextWidth(g_ga.font, t) * kTS[st].scale : (float)t.size() * 22.f; }
// (x,y) 픽셀: align 0 = 글자 칸 왼쪽, 1 = 가운데 / y = 글자 칸 가운데
static void UiDrawTxt(Graphics &g, const std::wstring &t, int st, float s, float x, float y, int align, float shrink = 1.f) {
    if (t.empty()) return;
    if (GaFont()) {
        UiTxt *u = UiGetTxt(t, st, s, shrink);
        float left = align ? x - u->img.penW / 2 - u->img.padL : x - u->img.padL;
        float top = y - u->img.cellH / 2 - u->img.padT;
        // 1:1 그대로 (쌍선형으로 그리면 GDI+ 가 반 픽셀 흐리게 해서 글자가 옅어짐 — R3 시험에서 버튼 글자 (95,85,77) vs 게임 (69,46,37))
        InterpolationMode im = g.GetInterpolationMode(); PixelOffsetMode pm = g.GetPixelOffsetMode();
        g.SetInterpolationMode(InterpolationModeNearestNeighbor); g.SetPixelOffsetMode(PixelOffsetModeHalf);
        g.DrawImage(u->bmp, Rect((INT)lroundf(left), (INT)lroundf(top), u->img.w, u->img.h), 0, 0, u->img.w, u->img.h, UnitPixel);
        g.SetInterpolationMode(im); g.SetPixelOffsetMode(pm);
        return;
    }
    const UiTxtStyle &yy = kTS[st];
    float px = 32 * yy.scale * s * 0.78f * shrink;
    bool lightTxt = (yy.fill >> 16) > 0xA0;
    UiText(g, t.c_str(), align ? x - 600 * s : x, y - px, 1200 * s, px * 2, px, false, yy.fill, align, 0, lightTxt ? 200 : 0);
}
// 비트맵 → DX11 텍스처 (미리 곱한 알파 BGRA)
static void UiUpload(UiTex &t, Bitmap &bmp, bool srgb) {
    UINT w = bmp.GetWidth(), h = bmp.GetHeight();
    if (!w || !h) return;
    if (t.tex && (t.w != w || t.h != h)) { SafeRel(t.srv); SafeRel(t.tex); }
    if (!t.tex) {
        D3D11_TEXTURE2D_DESC d = {};
        d.Width = w; d.Height = h; d.MipLevels = 1; d.ArraySize = 1; d.SampleDesc.Count = 1;
        d.Format = srgb ? DXGI_FORMAT_B8G8R8A8_UNORM_SRGB : DXGI_FORMAT_B8G8R8A8_UNORM;
        d.Usage = D3D11_USAGE_DEFAULT; d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(g_L.createTex2D(g_L.dev, &d, nullptr, &t.tex))) return;
        if (FAILED(g_L.dev->CreateShaderResourceView(t.tex, nullptr, &t.srv))) { SafeRel(t.tex); return; }
        t.w = w; t.h = h;
    }
    BitmapData bd;
    Rect rc(0, 0, (INT)w, (INT)h);
    if (bmp.LockBits(&rc, ImageLockModeRead, PixelFormat32bppPARGB, &bd) != Ok) return;
    g_L.imm->UpdateSubresource(t.tex, 0, nullptr, bd.Scan0, (UINT)bd.Stride, 0);
    bmp.UnlockBits(&bd);
}
static void UiPrepG(Graphics &g) {
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetInterpolationMode(InterpolationModeHighQualityBilinear);
    g.SetPixelOffsetMode(PixelOffsetModeHalf);
    g.SetCompositingQuality(CompositingQualityHighQuality);
    g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
    g.Clear(Color(0, 0, 0, 0));
}
// 탭 하나 (보이는 칸 x,y,w,h 픽셀) — kind 0 왼 1 가운데 2 오른쪽, state 0 보통 1 올림 2 고름
static void UiTab(Graphics &g, float s, float x, float y, float w, float h, int kind, int state, const wchar_t *name) {
    if (GaSkins()) Draw9(g, (kind == 0 ? SK_TL0 : kind == 1 ? SK_TC0 : SK_TR0) + state, x, y, x + w, y + h, s, 12, 12);
    else UiButtonOld(g, x, y, w, h, state, 26 * s, L"");
    UiDrawTxt(g, name, state == 2 ? TS_TABSEL : TS_TAB, s, x + w / 2, y + h / 2 + kTxtDy * s, 1);
}
// 탭 줄: 고르면 4개 + 금줄, 안 고르면 우리 탭 하나
static const float kTabsX = kLineX0 - 4, kTabsY = kTabY - 14;
static void UiRenderTabs(UiTex &t, float s, bool srgb, bool full) {
    static const wchar_t *names[4] = {L"시스템설정1", L"시스템설정2", L"키 배치", L"그래픽"};
    float ox = full ? kTabsX : UiTabX(3) - 10, oy = kTabsY;
    float W = full ? kLineX1 + 4 - kTabsX : kTabW + 20, H = full ? kLineY + 7 - kTabsY : kTabH + 28;
    UINT w = (UINT)ceilf(W * s), h = (UINT)ceilf(H * s);
    Bitmap bmp((INT)w, (INT)h, PixelFormat32bppPARGB);
    Graphics g(&bmp);
    UiPrepG(g);
    if (full) {
        // 금줄 (게임: y196~198 세 줄 색 (150,135,78)(173,158,90)(124,105,63), 끝은 옅게)
        static const uint32_t lc[3] = {0x96874E, 0xAD9E5A, 0x7C693F};
        float lx0 = (kLineX0 - ox) * s, lx1 = (kLineX1 - ox) * s, ly = (kLineY - oy) * s, lh = 0.75f * s;
        for (int k = 0; k < 3; k++) {
            LinearGradientBrush lb(PointF(lx0, 0), PointF(lx1, 0), Cc(lc[k], 0), Cc(lc[k], 0));
            Color cs[4] = {Cc(lc[k], 0), Cc(lc[k]), Cc(lc[k]), Cc(lc[k], 0)}; REAL ps[4] = {0, 0.02f, 0.98f, 1};
            lb.SetInterpolationColors(cs, ps, 4);
            g.FillRectangle(&lb, RectF(lx0, ly + k * lh, lx1 - lx0, lh + 0.3f));
        }
        for (int i = 0; i < 4; i++)
            UiTab(g, s, (UiTabX(i) - ox) * s, (kTabY - oy) * s, kTabW * s, kTabH * s, i == 0 ? 0 : i == 3 ? 2 : 1, i == 3 ? 2 : g_ui.hoverTab == i ? 1 : 0, names[i]);
    } else {
        UiTab(g, s, 10 * s, (kTabY - oy) * s, kTabW * s, kTabH * s, 2, g_ui.hoverTab == 3 ? 1 : 0, names[3]);
    }
    UiUpload(t, bmp, srgb);
}
// 줄 하나 (바탕 + 이름 + 버튼) — 줄마다 텍스처 (마우스 올린 줄만 다시 그림)
static void UiRenderRow(UiTex &t, int r, float s, bool srgb) {
    const UiItem &it = g_uiItems[r];
    UINT w = (UINT)ceilf((kListW + 2 * kRowPad) * s), h = (UINT)ceilf((kRowH + 2 * kRowPad) * s);
    Bitmap bmp((INT)w, (INT)h, PixelFormat32bppPARGB);
    Graphics g(&bmp);
    UiPrepG(g);
    float P = kRowPad * s;
    if (GaSkins() && g_ga.sk[SK_ROWBG].ok()) Draw9(g, SK_ROWBG, P, P, P + kListW * s, P + kRowH * s, s, 10, 10);
    else {
        SolidBrush bg(Cc(0x1e1a15, 230)); g.FillRectangle(&bg, RectF(P, P, kListW * s, kRowH * s));
        Pen bp(Cc(0x5f5a43, 200), 1.f * s); g.DrawRectangle(&bp, RectF(P, P, kListW * s, kRowH * s));
    }
    bool dim = UiAllDisabled(it);
    UiDrawTxt(g, it.name, dim ? TS_LABELDIM : TS_LABEL, s, P + kLabelX * s, P + (kRowH / 2 + kTxtDy) * s, 0);
    int cur = it.get();
    float bw = UiBtnW(it);
    for (int o = 0; o < it.nopt; o++) {
        bool dis = UiWhy(it, o) != nullptr, on = o == cur;
        int state = dis ? 3 : on ? 2 : 0;   // 마우스 올림(노랑)은 따로 덧그림 (UiRenderHoverBtn) — 줄 전체를 다시 그리지 않게
        float bx = P + (kCtlX + o * bw) * s, by = P + kBtnY * s;
        if (GaSkins()) Draw9(g, (o == 0 ? SK_RL0 : o == it.nopt - 1 ? SK_RR0 : SK_RC0) + state, bx, by, bx + bw * s, by + kBtnH * s, s, 12, 12);
        else UiButtonOld(g, bx, by, bw * s, kBtnH * s, state, 24 * s, L"");
        int ts = dis ? (on ? TS_BTNDISSEL : TS_BTNDIS) : on ? TS_BTNSEL : TS_BTN;
        float tw = UiTxtW(it.opt[o], ts), shrink = tw > bw - 12 ? (bw - 12) / tw : 1.f;   // 글자가 버튼보다 길면 줄여서 (겹침 없게)
        UiDrawTxt(g, it.opt[o], ts, s, bx + bw * s / 2, by + (kBtnH / 2 + kTxtDy) * s, 1, shrink);
    }
    if (GaSkins()) for (int o = 1; o < it.nopt; o++) DrawSeam(g, P + (kCtlX + o * bw) * s, P + kBtnY * s, P + (kBtnY + kBtnH) * s, s);
    UiUpload(t, bmp, srgb);
}
// 마우스 올린 버튼 하나만 (게임처럼 노랗게) — 작은 텍스처라 올릴 때마다 그려도 가벼움
static const float kHovPad = 10.f;
static float g_uiOx = 0;   // 화면 가로 여백 (구분선을 줄 텍스처와 같은 픽셀에 긋기 위해)
static bool UiHoverNeeded() {
    int r = g_ui.hoverRow, o = g_ui.hoverBtn;
    if (r < 0 || r >= kUiN || o < 0 || o >= g_uiItems[r].nopt) return false;
    const UiItem &it = g_uiItems[r];
    return !(o == it.get() && !UiWhy(it, o));   // 고른 버튼은 올려도 그대로
}
static void UiRenderHoverBtn(UiTex &t, float s, bool srgb) {
    int r = g_ui.hoverRow, o = g_ui.hoverBtn;
    const UiItem &it = g_uiItems[r];
    float bw = UiBtnW(it);
    UINT w = (UINT)ceilf((bw + 2 * kHovPad) * s), h = (UINT)ceilf((kBtnH + 2 * kHovPad) * s);
    Bitmap bmp((INT)w, (INT)h, PixelFormat32bppPARGB);
    Graphics g(&bmp);
    UiPrepG(g);
    bool dis = UiWhy(it, o) != nullptr, on = o == it.get();
    int state = dis ? 4 : 1;
    float bx = kHovPad * s, by = kHovPad * s;
    if (GaSkins()) Draw9(g, (o == 0 ? SK_RL0 : o == it.nopt - 1 ? SK_RR0 : SK_RC0) + state, bx, by, bx + bw * s, by + kBtnH * s, s, 12, 12);
    else UiButtonOld(g, bx, by, bw * s, kBtnH * s, state, 24 * s, L"");
    int ts = dis ? (on ? TS_BTNDISSEL : TS_BTNDIS) : TS_BTN;
    float tw = UiTxtW(it.opt[o], ts), shrink = tw > bw - 12 ? (bw - 12) / tw : 1.f;
    UiDrawTxt(g, it.opt[o], ts, s, bx + bw * s / 2, by + (kBtnH / 2 + kTxtDy) * s, 1, shrink);
    if (GaSkins()) {   // 줄 텍스처의 구분선과 똑같은 화면 픽셀에
        float hovX = roundf(g_uiOx + (kListX + kCtlX + o * bw - kHovPad) * s), rowX = roundf(g_uiOx + (kListX - kRowPad) * s);
        for (int e : {o, o + 1})
            if (e > 0 && e < it.nopt) DrawSeam(g, rowX + roundf(kRowPad * s + (kCtlX + e * bw) * s) - hovX, by, by + kBtnH * s, s);
    }
    UiUpload(t, bmp, srgb);
}
// 설명 띠 (게임: 000_cmn_base_advice — 금줄 두 줄 사이 어두운 띠, 양끝 옅게)
static void UiWrap(const std::wstring &txt, int st, float maxW, std::vector<std::wstring> &out) {
    size_t p0 = 0;
    while (p0 <= txt.size()) {
        size_t e = txt.find(L'\n', p0); if (e == std::wstring::npos) e = txt.size();
        std::wstring ln = txt.substr(p0, e - p0);
        while (!ln.empty() && UiTxtW(ln, st) > maxW) {   // 띄어쓰기에서 나눔
            size_t cut = std::wstring::npos;
            for (size_t k = ln.size(); k-- > 1;) if (ln[k] == L' ' && UiTxtW(ln.substr(0, k), st) <= maxW) { cut = k; break; }
            if (cut == std::wstring::npos) break;
            out.push_back(ln.substr(0, cut)); ln = ln.substr(cut + 1);
        }
        out.push_back(ln);
        if (e == txt.size()) break;
        p0 = e + 1;
    }
}
static void UiRenderHelp(UiTex &t, float s, bool srgb) {
    UINT w = (UINT)ceilf(kHelpW * s), h = (UINT)ceilf(kHelpH * s);
    Bitmap bmp((INT)w, (INT)h, PixelFormat32bppPARGB);
    Graphics g(&bmp);
    UiPrepG(g);
    float l0 = (804.75f - kHelpY) * s, l1 = (933.75f - kHelpY) * s, bx0 = (360.f - kHelpX) * s, bx1 = (1545.f - kHelpX) * s;
    Bitmap *adv = GaSkins() ? GpSkinBmp(SK_ADVICE) : nullptr;
    if (adv) {
        // 그림 줄 7 = 위 금줄, 줄 20 = 아래 금줄 → 그 사이만 씀 (가로는 양끝 80 을 그대로, 가운데 늘임)
        const ga::Skin &sk = g_ga.sk[SK_ADVICE];
        float sxs[4] = {0, 80, (float)sk.w - 80, (float)sk.w}, sys[4] = {7, 10, 18, 21};
        float dxs[4] = {roundf(bx0), roundf(bx0 + 80 * s), roundf(bx1 - 80 * s), roundf(bx1)}, dys[4] = {roundf(l0), roundf(l0 + 3 * s), roundf(l1 - 2 * s), roundf(l1 + 1 * s)};
        for (int j = 0; j < 3; j++)
            for (int i = 0; i < 3; i++)
                if (dxs[i + 1] > dxs[i] && dys[j + 1] > dys[j])
                    g.DrawImage(adv, RectF(dxs[i], dys[j], dxs[i + 1] - dxs[i], dys[j + 1] - dys[j]), sxs[i], sys[j], sxs[i + 1] - sxs[i], sys[j + 1] - sys[j], UnitPixel, g_gpIa);
    } else {
        SolidBrush bg(Cc(0x292312, 230)); g.FillRectangle(&bg, RectF(bx0, l0, bx1 - bx0, l1 - l0));
        Pen ln(Cc(0x867d62), 1.5f * s); g.DrawLine(&ln, bx0, l0, bx1, l0); g.DrawLine(&ln, bx0, l1, bx1, l1);
    }
    std::wstring txt = g_ui.helpRow >= 0 ? g_uiItems[g_ui.helpRow].help : kUiHelpTab;
    std::vector<std::wstring> lines; std::vector<int> sts;
    UiWrap(txt, TS_HELP, kHelpMaxW, lines);
    sts.assign(lines.size(), TS_HELP);
    if (g_ui.helpWhy) {
        std::wstring wy = std::wstring(L"지금은 고를 수 없습니다: ") + g_ui.helpWhy;
        if (!wcsncmp(g_ui.helpWhy, L"프레임 생성 방식은", 9)) wy = g_ui.helpWhy;
        std::vector<std::wstring> wl; UiWrap(wy, TS_WHY, kHelpMaxW, wl);
        for (auto &x : wl) { lines.push_back(x); sts.push_back(TS_WHY); }
    }
    int n = (int)lines.size();
    float lh = kHelpLh, shrink = 1.f;
    if (n > 3) { shrink = 3.f / n; lh = kHelpLh * shrink; }   // 띠 안에 다 들어가게 (글자 겹침 없게)
    for (int i = 0; i < n; i++) {
        float cy = kHelpCy + (i - (n - 1) / 2.f) * lh + kTxtDy;
        UiDrawTxt(g, lines[i], sts[i], s, (kHelpTxtX - kHelpX) * s, (cy - kHelpY) * s, 0, shrink);
    }
    UiUpload(t, bmp, srgb);
}
// 스크롤: 화살표 두 개 + 길 (키 배치 탭과 같은 그림)
static void UiRenderSb(UiTex &t, float s, bool srgb) {
    float oy = kSbY - 4;
    UINT w = (UINT)ceilf(kSbW * s), h = (UINT)ceilf((kSbH + 8) * s);
    Bitmap bmp((INT)w, (INT)h, PixelFormat32bppPARGB);
    Graphics g(&bmp);
    UiPrepG(g);
    float cx = (kSbCx - kSbX) * s;
    bool atTop = g_ui.target <= 0.5f, atBot = g_ui.target >= UiMaxScroll() - 0.5f;
    (void)atTop; (void)atBot;   // 게임(키 배치)은 끝에 닿아도 화살표가 하얀 그대로 — 똑같이
    int su = g_ui.hold == 1 ? 2 : g_ui.hoverSb == 1 ? 1 : 0, sd = g_ui.hold == 2 ? 2 : g_ui.hoverSb == 2 ? 1 : 0;
    if (GaSkins()) {
        // 길 (보이는 너비 4)
        Draw9(g, SK_SBASE, cx - 2 * s, (192.f - oy) * s, cx + 2 * s, (700.f - oy) * s, s, 2, 8);
        // 화살표: 보이는 세모 14x13 을 15.75 UI 너비로 (게임 2560 화면 21 픽셀)
        float k = 1.125f * s;
        auto arrow = [&](int id, float cyU) {
            const ga::Skin &sk = g_ga.sk[id];
            float vw = (sk.bx1 - sk.bx0) * k, vh = (sk.by1 - sk.by0) * k, cy = (cyU - oy) * s;
            Draw9(g, id, cx - vw / 2, cy - vh / 2, cx + vw / 2, cy + vh / 2, k, 0, 0);
        };
        arrow(SK_SBTNU0 + su, 180.f);
        arrow(SK_SBTN0 + sd, 712.5f);
    } else {
        SolidBrush bu(Cc(su == 3 ? 0x777066 : 0xf4ecd4)), bd(Cc(sd == 3 ? 0x777066 : 0xf4ecd4));
        PointF up[3] = {PointF(cx, (172.5f - oy) * s), PointF(cx + 8 * s, (187.5f - oy) * s), PointF(cx - 8 * s, (187.5f - oy) * s)};
        PointF dn[3] = {PointF(cx, (720.f - oy) * s), PointF(cx + 8 * s, (705.f - oy) * s), PointF(cx - 8 * s, (705.f - oy) * s)};
        g.FillPolygon(&bu, up, 3); g.FillPolygon(&bd, dn, 3);
        SolidBrush tr(Cc(0xd8d0bc, 200)); g.FillRectangle(&tr, RectF(cx - 2 * s, (192.f - oy) * s, 4 * s, 508 * s));
    }
    UiUpload(t, bmp, srgb);
}
static void UiRenderThumb(UiTex &t, float s, bool srgb, int state) {
    float th = UiThumbH();
    UINT w = (UINT)ceilf(kSbW * s), h = (UINT)ceilf((th + 12) * s);
    Bitmap bmp((INT)w, (INT)h, PixelFormat32bppPARGB);
    Graphics g(&bmp);
    UiPrepG(g);
    float cx = (kSbCx - kSbX) * s;
    if (GaSkins()) Draw9(g, SK_SBAR0 + state, cx - 8 * s, 6 * s, cx + 8 * s, (6 + th) * s, s, 8, 12);
    else { SolidBrush br(Cc(state ? 0xf8d860 : 0xe9e1c4)); g.FillRectangle(&br, RectF(cx - 7 * s, 6 * s, 14 * s, th * s)); }
    UiUpload(t, bmp, srgb);
}

// ---------------------------------------------------------------- DX11 로 얹기
static const char kUiHlsl[] =
    "cbuffer C : register(b0) { float4 dst; float4 src; float4 clipR; float2 inv; float alpha; float pad; };\n"
    "Texture2D T : register(t0); SamplerState S : register(s0);\n"
    "struct VO { float4 p : SV_Position; float2 uv : TEXCOORD0; };\n"
    "VO VS(uint id : SV_VertexID) { float2 t = float2(id & 1, id >> 1); VO o; float2 px = lerp(dst.xy, dst.zw, t);\n"
    "  o.p = float4(px.x * inv.x * 2 - 1, 1 - px.y * inv.y * 2, 0, 1); o.uv = lerp(src.xy, src.zw, t); return o; }\n"
    "float4 PS(VO i) : SV_Target { if (i.p.x < clipR.x || i.p.y < clipR.y || i.p.x > clipR.z || i.p.y > clipR.w) discard;\n"
    "  return T.SampleLevel(S, i.uv, 0) * alpha; }\n";
struct UiPipe {
    bool ok = false, tried = false;
    ID3D11VertexShader *vs = nullptr; ID3D11PixelShader *ps = nullptr;
    ID3D11Buffer *cb = nullptr; ID3D11BlendState *bs = nullptr; ID3D11SamplerState *ss = nullptr; ID3D11RasterizerState *rs = nullptr;
    ID3D11RenderTargetView *rtv = nullptr; ID3D11Texture2D *rtvOf = nullptr; bool srgb = false;
    // R2b: 게임 화면판이 sRGB 면 우리 그림을 '감마 공간'에서 합침 (게임 글자·버튼과 같은 섞임 — 선형으로 섞으면 어두운 글자가 옅고 가장자리가 흐려 보임)
    //      같은 무리(B8G8R8A8_TYPELESS)의 UNORM 임시 그림판에 그 칸을 복사 → 거기에 그림 → 다시 복사
    ID3D11Texture2D *tmp = nullptr; ID3D11RenderTargetView *tmpRtv = nullptr; bool gamma = false;
};
static UiPipe g_up;
static std::string g_upWhy = "아직";   // v1.0.3: 오류 창용
static HRESULT g_upRtvHr = S_OK;
static bool UiPipeInit() {
    if (g_up.ok) return true;
    if (g_up.tried) return false;
    g_up.tried = true;
    HMODULE m = LoadCompiler();
    typedef HRESULT(WINAPI * PFN_Compile)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO *, ID3DInclude *, LPCSTR, LPCSTR, UINT, UINT, ID3DBlob **, ID3DBlob **);
    auto comp = m ? (PFN_Compile)GetProcAddress(m, "D3DCompile") : nullptr;
    if (!comp) { g_upWhy = m ? "D3DCompile 함수 없음" : "셰이더 컴파일러(d3dcompiler_47/46)를 못 찾음"; return false; }
    ID3DBlob *bv = nullptr, *bp = nullptr, *err = nullptr;
    if (FAILED(comp(kUiHlsl, sizeof(kUiHlsl) - 1, "san14_ui", nullptr, nullptr, "VS", "vs_5_0", 0, 0, &bv, &err))) { g_upWhy = std::string("VS 컴파일 실패: ") + (err ? (char *)err->GetBufferPointer() : "?"); LOG("12단계 VS 컴파일 실패: %s", err ? (char *)err->GetBufferPointer() : ""); SafeRel(err); return false; }
    SafeRel(err);
    if (FAILED(comp(kUiHlsl, sizeof(kUiHlsl) - 1, "san14_ui", nullptr, nullptr, "PS", "ps_5_0", 0, 0, &bp, &err))) { g_upWhy = std::string("PS 컴파일 실패: ") + (err ? (char *)err->GetBufferPointer() : "?"); LOG("12단계 PS 컴파일 실패: %s", err ? (char *)err->GetBufferPointer() : ""); SafeRel(err); SafeRel(bv); return false; }
    SafeRel(err);
    bool ok = SUCCEEDED(g_L.dev->CreateVertexShader(bv->GetBufferPointer(), bv->GetBufferSize(), nullptr, &g_up.vs)) &&
              SUCCEEDED(o_CreatePS ? o_CreatePS(g_L.dev, bp->GetBufferPointer(), bp->GetBufferSize(), nullptr, &g_up.ps)
                                   : g_L.dev->CreatePixelShader(bp->GetBufferPointer(), bp->GetBufferSize(), nullptr, &g_up.ps));
    SafeRel(bv); SafeRel(bp);
    if (!ok) { g_upWhy = "셰이더 만들기(CreateVertex/PixelShader) 실패"; return false; }
    D3D11_BUFFER_DESC bd = {}; bd.ByteWidth = 64; bd.Usage = D3D11_USAGE_DEFAULT; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_BLEND_DESC bl = {};
    bl.RenderTarget[0].BlendEnable = TRUE;
    bl.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE; bl.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA; bl.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bl.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE; bl.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA; bl.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bl.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    D3D11_SAMPLER_DESC sd = {}; sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP; sd.MaxLOD = D3D11_FLOAT32_MAX;
    D3D11_RASTERIZER_DESC rd = {}; rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE;
    ok = SUCCEEDED(g_L.dev->CreateBuffer(&bd, nullptr, &g_up.cb)) && SUCCEEDED(g_L.dev->CreateBlendState(&bl, &g_up.bs)) &&
         SUCCEEDED(g_L.dev->CreateSamplerState(&sd, &g_up.ss)) && SUCCEEDED(g_L.dev->CreateRasterizerState(&rd, &g_up.rs));
    g_up.ok = ok;
    if (!ok) g_upWhy = "버퍼·블렌드·샘플러·래스터 상태 만들기 실패";
    LOG("12단계: 그리기 준비 %s", ok ? "끝" : "실패");
    return ok;
}
static bool UiRtv(ID3D11Texture2D *bb) {
    if (g_up.rtv && g_up.rtvOf == bb) return true;
    SafeRel(g_up.rtv); g_up.rtvOf = nullptr;
    D3D11_TEXTURE2D_DESC d; bb->GetDesc(&d);
    D3D11_RENDER_TARGET_VIEW_DESC rv = {};
    rv.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
    rv.Format = d.Format;
    if (d.Format == DXGI_FORMAT_R8G8B8A8_TYPELESS) rv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    if (d.Format == DXGI_FORMAT_B8G8R8A8_TYPELESS) rv.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    if (FAILED(g_upRtvHr = g_L.dev->CreateRenderTargetView(bb, &rv, &g_up.rtv))) { LOG("12단계: 화면 그림판 보기 실패 (형식 %d)", (int)d.Format); return false; }
    g_up.rtvOf = bb;
    g_up.srgb = rv.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || rv.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    SafeRel(g_up.tmpRtv); SafeRel(g_up.tmp); g_up.gamma = false;
    if (g_up.srgb && d.SampleDesc.Count == 1) {
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = d.Width; td.Height = d.Height; td.MipLevels = 1; td.ArraySize = 1; td.SampleDesc.Count = 1;
        td.Format = rv.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB ? DXGI_FORMAT_B8G8R8A8_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM;
        td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_RENDER_TARGET;
        if (SUCCEEDED(g_L.createTex2D(g_L.dev, &td, nullptr, &g_up.tmp)) && SUCCEEDED(g_L.dev->CreateRenderTargetView(g_up.tmp, nullptr, &g_up.tmpRtv))) g_up.gamma = true;
        else { SafeRel(g_up.tmp); LOG("12단계: 감마 합치기용 임시 그림판 실패 — 선형으로 합침"); }
    }
    LOG("12단계: 화면 그림판 %ux%u 형식 %d (sRGB %d, 합치기 %s)", d.Width, d.Height, (int)rv.Format, g_up.srgb, g_up.gamma ? "감마 공간" : "그대로");
    // 형식이 바뀌면 텍스처도 다시
    for (UiTex *t : {&g_utTabs, &g_utTab1, &g_utHelp, &g_utSb, &g_utThumb}) { SafeRel(t->srv); SafeRel(t->tex); t->w = t->h = 0; t->ver = 0; }
    for (auto &t : g_utRow) { SafeRel(t.srv); SafeRel(t.tex); t.w = t.h = 0; t.ver = 0; }
    SafeRel(g_utHover.srv); SafeRel(g_utHover.tex); g_utHover.w = g_utHover.h = 0; g_utHover.ver = 0;
    return true;
}
struct UiQuad { float x0, y0, x1, y1, u0, v0, u1, v1, cx0, cy0, cx1, cy1; };
static void UiDrawTex(ID3D11DeviceContext *c, UiTex &t, float s, float ox, float oy, float ux, float uy, float uvY0, float uvY1, float clipX0, float clipY0, float clipX1, float clipY1, UINT bbW, UINT bbH) {
    if (!t.srv) return;
    float px = roundf(ox + ux * s), py = roundf(oy + uy * s);   // 정수 픽셀에 (흐려지지 않게)
    float hpx = (float)t.h * (uvY1 - uvY0);
    float cbd[16] = {px, py, px + (float)t.w, py + hpx, 0, uvY0, 1, uvY1, ox + clipX0 * s, oy + clipY0 * s, ox + clipX1 * s, oy + clipY1 * s,
                     1.f / bbW, 1.f / bbH, 1.f, 0};
    c->UpdateSubresource(g_up.cb, 0, nullptr, cbd, 0, 0);
    c->PSSetShaderResources(0, 1, &t.srv);
    c->Draw(4, 0);
}

// ---------------------------------------------------------------- 넘기기 직전 (게임 한 바퀴 스레드)
static uint32_t g_uiLastVerList = 0;
static float g_uiLastScroll = -1;
static void UiFrame(Proxy *p) {
    g_uiFrameCalls++;
    ResolveExeSigs();   // v1.0.1: 다른 게임 판이면 여기서 한 번 자리 찾기
    if (!g_uiExeOk) {
        auto nt = (IMAGE_NT_HEADERS64 *)(g_exeBase + ((IMAGE_DOS_HEADER *)g_exe)->e_lfanew);
        Notice("E-VER", Fmt("이 게임 판에서 그래픽 탭 자리를 못 찾아 탭을 못 넣음\n· 실행 파일: 도장 %08X, 크기 0x%X (11월 5일판은 6AD06F53 / 0x2A02000)\n· 자리 찾기: %s\n· 찾은 결과:%s",
                            (unsigned)nt->FileHeader.TimeDateStamp, (unsigned)nt->OptionalHeader.SizeOfImage, g_sigWhy.c_str(), g_sigDetail.c_str()));
        UiStep("게임 판 자리를 못 찾아 그리지 않음"); return;
    }
    if (!p || !p->fake) { UiStep("게임 화면(가짜 화면판) 없음"); return; }
    GaStart();   // 게임 그림·글꼴 읽기 (처음 한 번, 낮은 우선순위 스레드)
    void *st = *(void **)(g_exeBase + g_rvEnvState);
    bool open = st != nullptr;
    if (open != g_ui.open || (open && st != g_ui.state)) {
        g_ui.open = open; g_ui.state = st; g_uiOpenA = open;
        g_ui.active = false; g_uiActiveA = false; g_ui.dragThumb = false; g_ui.hold = 0;
        g_ui.scroll = g_ui.target = 0; g_ui.hoverRow = g_ui.hoverTab = g_ui.hoverBtn = -1; g_ui.helpRow = -1; g_ui.helpWhy = nullptr;
        g_ui.verTabs++; g_ui.verList++; g_ui.verHelp++;
        if (open) { g_ui.opens++; UiHook(p->hwnd); }
        AcquireSRWLockExclusive(&g_uiEvLock); g_uiEv.clear(); ReleaseSRWLockExclusive(&g_uiEvLock);
        LOG("12단계: 환경설정 %s (상태 %p)", open ? "열림" : "닫힘", st);
    }
    UiResetHookInstall();
    if (int rq = g_uiResetReq.exchange(0)) UiResetAll(rq == 2 ? "시험" : "게임 초기화 버튼");
#ifndef SAN14_RELEASE
    if (g_uiRestoreReq.exchange(0)) {   // 시험 뒤 되돌리기 (설정 창 시험 도구가 씀 — 정식판에는 없음)
        for (int i = 0; i < kUiN && i < (int)g_uiRestoreVals.size(); i++) if (g_uiItems[i].get() != g_uiRestoreVals[i]) g_uiItems[i].set(g_uiRestoreVals[i]);
        if (g_fgWant.load() >= 1) g_simNoReflex = 0;
        g_ui.verList++; UiSave();
        LOG("12단계 R5: 시험 뒤 설정 되돌림");
    }
#endif
    if (!open) { UiStep("환경설정 닫힘(정상)"); return; }
    g_ui.frames++;
    {   // 아래 버튼(결정·뒤로·초기화) 처리 중 = 게임 확인 창이 뜰 수 있음 → 우리 판 숨김
        bool dlg = *(int *)((uint8_t *)st + 0x4A0) != 0;
        if (dlg != g_uiDialogA.load()) {
            g_uiDialogA = dlg; g_ui.dragThumb = false; g_ui.hold = 0;
            if (GetCapture() == g_uiHwnd && g_uiHwnd) ReleaseCapture();
            LOG("12단계 R5: 게임 아래 버튼 처리 %s (+0x4A0=%d)", dlg ? "시작 — 우리 판 숨김" : "끝", *(int *)((uint8_t *)st + 0x4A0));
        }
    }
    std::vector<UiEvent> ev;
    AcquireSRWLockExclusive(&g_uiEvLock); ev.swap(g_uiEv); ReleaseSRWLockExclusive(&g_uiEvLock);
    for (auto &e : ev) UiHandle(e);
    UiTick();
    if (g_ui.active) {   // 게임이 창을 다시 보이게 하면(초기화 등) 다시 숨김
        for (int i = 0; i < 3; i++) { void *w = *UiWins(st, i); if (UiWinVisible(w)) { UiSetVisible(w, 0); g_ui.hideFix++; } }
    }
    if (!UiGdipInit()) { Notice("E-UI-GDIP", Fmt("그래픽 탭 그리기 준비 실패 (GDI+)\n· GdiplusStartup 결과: %d", (int)g_gdipStat)); UiStep("GDI+ 실패"); return; }
    if (!UiPipeInit()) { Notice("E-UI-SHADER", "그래픽 탭 셰이더를 못 만듦\n· 까닭: " + g_upWhy); UiStep("셰이더 실패: " + g_upWhy); return; }
    D3D11_TEXTURE2D_DESC bd; p->fake->GetDesc(&bd);
    if (!UiRtv(p->fake)) { Notice("E-UI-RTV", Fmt("게임 화면에 그래픽 탭을 그릴 판을 못 만듦\n· 게임 화면 형식 %d, %ux%u, 결과 %s", (int)bd.Format, bd.Width, bd.Height, HrText(g_upRtvHr).c_str())); UiStep("화면 그림판 보기 실패"); return; }
    UINT bbW = bd.Width, bbH = bd.Height;
    g_uiBbW = bbW; g_uiBbH = bbH;
    float s = std::min(bbW / 1920.f, bbH / 1080.f), ox = (bbW - 1920.f * s) / 2, oy = (bbH - 1080.f * s) / 2;
    if (s < 0.25f) { UiStep(Fmt("게임 화면이 너무 작음 %ux%u", bbW, bbH)); return; }   // 창이 너무 작음(최소화 등)
    bool sr = g_up.srgb && !g_up.gamma;   // 감마 합치기면 우리 텍스처도 UNORM (GDI+ 값 그대로)
    g_uiOx = ox;
    // 게임 그림을 다 읽었으면 다시 그림
    int gst = g_ga.state.load();
    if (gst != g_ui.gaSeen) { g_ui.gaSeen = gst; g_ui.verTabs++; g_ui.verHelp++; g_ui.verList++; g_ui.verSb++; g_utThumb.ver = 0; }
    static int lastGen = -1, lastHdrDisp = -1, lastDyn = -2;   // 그래픽카드 배수·자동 배수·HDR 모니터 여부를 늦게 알면 못 고르는 칸을 다시 그림
    int hd = g_hdr.dispChecked ? (g_hdr.displayHdr ? 1 : 0) : -1;
    if (g_fg.genMax.load() != lastGen || hd != lastHdrDisp || g_fg.dynOk.load() != lastDyn) { lastGen = g_fg.genMax.load(); lastHdrDisp = hd; lastDyn = g_fg.dynOk.load(); g_ui.verList++; }
    if (g_ui.verList != g_uiLastVerList) { g_uiLastVerList = g_ui.verList; for (auto &v : g_ui.rowVer) v++; }
    // 마우스는 그대로인데 목록이 미끄러지면 올린 줄·버튼도 다시 셈
    if (g_ui.active && g_ui.scroll != g_uiLastScroll) {
        g_uiLastScroll = g_ui.scroll;
        int b2 = -1, r2 = UiRowAt(g_ui.mx, g_ui.my, &b2);
        g_ui.hoverRow = r2; g_ui.hoverBtn = b2;
    }
    // 바뀐 것만 다시 그림
    auto need = [&](UiTex &t, uint32_t v) { return !t.tex || t.ver != v || t.s != s; };
    int rowsDrawn = 0;
    if (g_ui.active) {
        if (need(g_utTabs, g_ui.verTabs)) { UiRenderTabs(g_utTabs, s, sr, true); g_utTabs.ver = g_ui.verTabs; g_utTabs.s = s; }
        for (int r = 0; r < kUiN && r < 32; r++) {
            float y = kListY + r * kRowStep - g_ui.scroll;
            if (y + kRowH < kListY - 4 || y > kListY + kListH + 4) continue;   // 보이는 줄만
            if (need(g_utRow[r], g_ui.rowVer[r] + 1)) { UiRenderRow(g_utRow[r], r, s, sr); g_utRow[r].ver = g_ui.rowVer[r] + 1; g_utRow[r].s = s; rowsDrawn++; }
        }
        if (UiHoverNeeded()) {
            uint32_t hv = (uint32_t)(g_ui.hoverRow * 8 + g_ui.hoverBtn + 1) * 4096 + (g_ui.verList & 4095);
            if (need(g_utHover, hv)) { UiRenderHoverBtn(g_utHover, s, sr); g_utHover.ver = hv; g_utHover.s = s; }
        }
        if (need(g_utHelp, g_ui.verHelp)) { UiRenderHelp(g_utHelp, s, sr); g_utHelp.ver = g_ui.verHelp; g_utHelp.s = s; }
        bool atTop = g_ui.target <= 0.5f, atBot = g_ui.target >= UiMaxScroll() - 0.5f;
        uint32_t sbv = g_ui.verSb * 64 + g_ui.hold * 16 + g_ui.hoverSb * 4 + (atTop ? 1 : 0) + (atBot ? 2 : 0);
        if (need(g_utSb, sbv)) { UiRenderSb(g_utSb, s, sr); g_utSb.ver = sbv; g_utSb.s = s; }
        int thst = g_ui.dragThumb ? 2 : g_ui.hoverSb == 3 ? 1 : 0;
        uint32_t thv = 1 + thst + 4 * g_ui.gaSeen;
        if (need(g_utThumb, thv)) { UiRenderThumb(g_utThumb, s, sr, thst); g_utThumb.ver = thv; g_utThumb.s = s; }
    } else {
        uint32_t tv = 1 + (g_ui.hoverTab == 3) + 4 * g_ui.gaSeen;
        if (need(g_utTab1, tv)) { UiRenderTabs(g_utTab1, s, sr, false); g_utTab1.ver = tv; g_utTab1.s = s; }
    }
    if (rowsDrawn > g_ui.maxRowsPerFrame) g_ui.maxRowsPerFrame = rowsDrawn;
    // 상태 저장 → 그리기 → 되돌림
    ID3D11DeviceContext *c = g_L.imm;
    ID3D11VertexShader *ovs = nullptr; ID3D11PixelShader *ops = nullptr; ID3D11GeometryShader *ogs = nullptr;
    c->VSGetShader(&ovs, nullptr, nullptr); c->PSGetShader(&ops, nullptr, nullptr); c->GSGetShader(&ogs, nullptr, nullptr);
    ID3D11InputLayout *oil = nullptr; D3D11_PRIMITIVE_TOPOLOGY otp; c->IAGetInputLayout(&oil); c->IAGetPrimitiveTopology(&otp);
    ID3D11RasterizerState *ors = nullptr; c->RSGetState(&ors);
    UINT nvp = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE; D3D11_VIEWPORT ovp[16]; c->RSGetViewports(&nvp, ovp);
    ID3D11BlendState *obs = nullptr; FLOAT obf[4]; UINT obm = 0; c->OMGetBlendState(&obs, obf, &obm);
    ID3D11DepthStencilState *ods = nullptr; UINT oref = 0; c->OMGetDepthStencilState(&ods, &oref);
    ID3D11RenderTargetView *ortv[8] = {}; ID3D11DepthStencilView *odsv = nullptr; c->OMGetRenderTargets(8, ortv, &odsv);
    ID3D11Buffer *ovcb = nullptr, *opcb = nullptr; c->VSGetConstantBuffers(0, 1, &ovcb); c->PSGetConstantBuffers(0, 1, &opcb);
    ID3D11ShaderResourceView *osrv = nullptr; c->PSGetShaderResources(0, 1, &osrv);
    ID3D11SamplerState *oss = nullptr; c->PSGetSamplers(0, 1, &oss);
    c->VSSetShader(g_up.vs, nullptr, 0); o_PSSetShader(c, g_up.ps, nullptr, 0); if (ogs) c->GSSetShader(nullptr, nullptr, 0);
    c->IASetInputLayout(nullptr); c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    c->RSSetState(g_up.rs);
    D3D11_VIEWPORT vp = {0, 0, (FLOAT)bbW, (FLOAT)bbH, 0, 1}; c->RSSetViewports(1, &vp);
    c->OMSetBlendState(g_up.bs, nullptr, 0xFFFFFFFF); c->OMSetDepthStencilState(nullptr, 0);
    // 감마 합치기: 그릴 칸만 임시 그림판에 복사 → 거기에 그림 → 되돌려 복사
    D3D11_BOX box = {};
    if (g_up.gamma) {
        float bx0 = g_ui.active ? 350.f : UiTabX(3) - 14, bx1 = g_ui.active ? 1590.f : UiTabX(3) + kTabW + 14;
        float by0 = g_ui.active ? 86.f : kTabsY - 4, by1 = g_ui.active ? 945.f : kTabY + kTabH + 18;
        box.left = (UINT)std::max(0.f, floorf(ox + bx0 * s)); box.right = (UINT)std::min((float)bbW, ceilf(ox + bx1 * s));
        box.top = (UINT)std::max(0.f, floorf(oy + by0 * s)); box.bottom = (UINT)std::min((float)bbH, ceilf(oy + by1 * s));
        box.front = 0; box.back = 1;
        c->CopySubresourceRegion(g_up.tmp, 0, box.left, box.top, 0, p->fake, 0, &box);
        o_OMSetRT(c, 1, &g_up.tmpRtv, nullptr);
    } else o_OMSetRT(c, 1, &g_up.rtv, nullptr);
    c->VSSetConstantBuffers(0, 1, &g_up.cb); c->PSSetConstantBuffers(0, 1, &g_up.cb); c->PSSetSamplers(0, 1, &g_up.ss);
    const float BIG = 100000;
    if (g_ui.active) {
        UiDrawTex(c, g_utTabs, s, ox, oy, kTabsX, kTabsY, 0, 1, -BIG, -BIG, BIG, BIG, bbW, bbH);
        // 목록: 줄마다 지금 위치에 (미끄러운 스크롤), 목록 칸 밖은 잘림 — 게임 확인 창이 떠 있으면 안 그림
        for (int r = 0; r < kUiN && r < 32 && !g_uiDialogA.load(); r++) {
            float y = kListY + r * kRowStep - g_ui.scroll;
            if (y + kRowH < kListY - 4 || y > kListY + kListH + 4) continue;
            UiDrawTex(c, g_utRow[r], s, ox, oy, kListX - kRowPad, y - kRowPad, 0, 1, -BIG, kListY - 3, BIG, kListY + kListH + 3, bbW, bbH);
        }
        if (UiHoverNeeded() && g_utHover.tex && !g_uiDialogA.load()) {
            const UiItem &hit = g_uiItems[g_ui.hoverRow];
            float hx = kListX + kCtlX + g_ui.hoverBtn * UiBtnW(hit) - kHovPad, hy = kListY + g_ui.hoverRow * kRowStep - g_ui.scroll + kBtnY - kHovPad;
            UiDrawTex(c, g_utHover, s, ox, oy, hx, hy, 0, 1, -BIG, kListY - 3, BIG, kListY + kListH + 3, bbW, bbH);
        }
        if (!g_uiDialogA.load()) {
            UiDrawTex(c, g_utSb, s, ox, oy, kSbX, kSbY - 4, 0, 1, -BIG, -BIG, BIG, BIG, bbW, bbH);
            if (UiMaxScroll() > 0) UiDrawTex(c, g_utThumb, s, ox, oy, kSbX, UiThumbY(g_ui.scroll) - 6, 0, 1, -BIG, -BIG, BIG, BIG, bbW, bbH);
            UiDrawTex(c, g_utHelp, s, ox, oy, kHelpX, kHelpY, 0, 1, -BIG, -BIG, BIG, BIG, bbW, bbH);
        }
    } else {
        UiDrawTex(c, g_utTab1, s, ox, oy, UiTabX(3) - 10, kTabsY, 0, 1, -BIG, -BIG, BIG, BIG, bbW, bbH);
    }
    if (g_up.gamma && box.right > box.left && box.bottom > box.top) {
        ID3D11RenderTargetView *none = nullptr; o_OMSetRT(c, 1, &none, nullptr);
        c->CopySubresourceRegion(p->fake, 0, box.left, box.top, 0, g_up.tmp, 0, &box);
    }
    UINT nrt = 0; for (UINT k = 0; k < 8; k++) if (ortv[k]) nrt = k + 1;
    o_OMSetRT(c, nrt, ortv, odsv);
    c->OMSetDepthStencilState(ods, oref); c->OMSetBlendState(obs, obf, obm);
    c->RSSetViewports(nvp, ovp); c->RSSetState(ors);
    c->IASetPrimitiveTopology(otp); c->IASetInputLayout(oil);
    c->VSSetConstantBuffers(0, 1, &ovcb); c->PSSetConstantBuffers(0, 1, &opcb); c->PSSetShaderResources(0, 1, &osrv); c->PSSetSamplers(0, 1, &oss);
    o_PSSetShader(c, ops, nullptr, 0); c->VSSetShader(ovs, nullptr, 0); if (ogs) c->GSSetShader(ogs, nullptr, 0);
    for (auto &v : ortv) SafeRel(v);
    SafeRel(odsv); SafeRel(ods); SafeRel(obs); SafeRel(ors); SafeRel(oil); SafeRel(ops); SafeRel(ovs); SafeRel(ogs);
    SafeRel(ovcb); SafeRel(opcb); SafeRel(osrv); SafeRel(oss);
    g_uiDrawn++; UiStep("그림");
}
static std::string UiStatStr() {
    int gs = g_ga.state.load();
    std::string gas = gs == 2 ? Fmt("게임 그림 %d개·글꼴 %s (%.0fms)", g_ga.skinsOk, g_ga.font.ok ? "됨" : ("못 씀 " + g_ga.why).c_str(), g_ga.ms)
                    : gs == 3 ? "게임 그림 못 씀 — " + g_ga.why : gs == 1 ? "게임 그림 읽는 중" : "게임 그림 아직";
    return gas + Fmt(", 한 프레임에 다시 그린 줄 최대 %d, 초기화 걸기 %s · 초기화 %llu번 · ", g_ui.maxRowsPerFrame, g_uiResetHookWhy.c_str(), (unsigned long long)g_uiResets) + Fmt("설정 창: 열림 %llu번, 그린 프레임 %llu, 메시지 %llu(가져감 %llu), 누름 %llu, 값 바꿈 %llu, 탭 바꿈 %llu, 다시 숨김 %llu, 지금 %s/%s, 목록 %.0f/%.0f, 마지막: %s",
               (unsigned long long)g_ui.opens, (unsigned long long)g_ui.frames, (unsigned long long)g_ui.msgSeen, (unsigned long long)g_ui.msgEaten,
               (unsigned long long)g_ui.clicks, (unsigned long long)g_ui.changes, (unsigned long long)g_ui.switches, (unsigned long long)g_ui.hideFix,
               g_ui.open ? "열림" : "닫힘", g_ui.active ? "그래픽 탭" : "게임 탭", g_ui.scroll, UiMaxScroll(), g_ui.lastAct.empty() ? "-" : g_ui.lastAct.c_str());
}
