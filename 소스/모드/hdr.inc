// ======================================================================================
// 9단계 — HDR 출력  (fg.inc 끝, fsr.inc 다음에 포함)
//
//  · 출력 형식: HDR10 = R10G10B10A2 + BT.2020 + PQ (DLSS 프레임 생성은 FP16·scRGB 를 지원 안 함 — 안내서 11장)
//  · 장면: 게임이 톤맵·색보정까지 끝낸 SDR 색을 그대로 쓰고 밝기만 HDR 로 폄 (색감 그대로)
//      - 게임 HDR 원본(톤맵 전 그림, 2단계 지도의 자원 183)이 있으면: SDR 하얀색 근처에서 원본이 더 밝은 곳(해·불빛·물 반짝임)만 올림
//        원본 단위 → SDR 단위 비율은 중간 밝기 점들에서 프레임마다 재서 천천히 따라감 (계산 셰이더)
//      - 없으면: 하얀색 근처를 부드럽게 펴는 곡선
//      - 최대 밝기 앞에서 부드럽게 눌러 하얗게 뭉개지지 않게
//  · 글자·메뉴: 8단계 글자 자리 지도 그대로 → 글자 밝기(nit)로 고정 (기본 = 윈도우 'SDR 콘텐츠 밝기')
//  · 프레임 생성: 글자 없는 화면도 같은 HDR10 으로 따로 그림(두 번째 그림판) → DLSS-G·FSR 에 넘김
//  · 켜고 끄기: 진짜 화면판 형식·색 공간을 바꿈(ResizeBuffers + SetColorSpace1). HDR 모니터(윈도우 HDR 켜짐)일 때만
//  · 설정: hdr.txt — on/off, 'peak low'(최대 밝기 한 단계 낮게), 'ui dark'/'ui bright'(글자 밝기), 'scene dark'/'scene bright'(장면 밝기)
//    (12단계 설정 창에서 다 고를 수 있게 함)
// ======================================================================================
struct HdrState {
    // 모니터
    bool dispChecked = false, displayHdr = false;
    float maxNits = 0, minNits = 0, fullNits = 0, sdrWhite = 0;
    std::string dispWhy;
    // 지금
    bool active = false;                 // 진짜 화면판이 HDR10
    DXGI_FORMAT sdrFmt = DXGI_FORMAT_UNKNOWN;
    float uiNits = 200, sceneNits = 200, peakNits = 600;
    // 게임 HDR 원본
    ID3D11Resource *tmOut = nullptr;      // 톤맵 결과(합치기 입력) — 비교용, 참조 안 잡음
    ID3D11Texture2D *src11 = nullptr;     // 게임 HDR 그림 (참조 잡음)
    ID3D11Texture2D *copy11 = nullptr;
    ID3D12Resource *copy12 = nullptr;
    UINT sw = 0, sh = 0;
    DXGI_FORMAT sfmt = DXGI_FORMAT_UNKNOWN;
    bool srcFailed = false;
    std::string srcWhy;
    uint64_t copyFrame = 0, frameNo = 0;  // 이번 프레임에 원본을 복사했는지
    // 글자 없는 화면 (HDR10, 출력 크기)
    ID3D12Resource *hud12 = nullptr;
    UINT hw = 0, hh = 0;
    UINT tmW = 0, tmH = 0;                // 톤맵 결과 크기 (원본 찾을 때 비교, 진짜 HDR 그림 크기)
    ID3D11Resource *tmSizeOf = nullptr;   // tmW/tmH 를 읽은 그림 (비교만)
    bool srcStale = false;                // 톤맵 그림이 바뀜 → 원본 다시 찾기 (넘기기 쪽에서 놓음)
    bool hudFrameOk = false;              // 이번 넘기기에 HDR 글자 없는 화면을 그림 (프레임 생성에 넘김)
    bool broken = false;                  // HDR 합치기가 안 됨 → 끔
    float metaPeak = 0;
    // 통계
    uint64_t composed = 0, withG = 0, withReal = 0, noHud = 0, switches = 0, switchFail = 0, composeFail = 0, copies = 0;
    float lastK = 0; uint32_t lastN = 0;
    std::string lastSwitch;
};
static HdrState g_hdr;
static std::atomic<int> g_hdrWant{0};    // 0 끔, 1 켬 (hdr.txt)
static std::atomic<int> g_hdrPeakLow{0};  // 1 = 최대 밝기 한 단계 낮게 (모니터 값 × 0.75)
static std::atomic<int> g_hdrUi{1};       // 글자 밝기: 0 어둡게(×0.8), 1 윈도우와 같게, 2 밝게(×1.25)
static std::atomic<int> g_hdrScene{1};    // 장면 밝기: 0 어둡게(×0.8), 1 윈도우와 같게, 2 밝게(×1.25)
static std::atomic<int> g_hdrGamma{0};    // SDR 그림을 풀 때 곡선: 0 감마 2.2(SDR 모니터에서 보던 그대로, 어두운 곳 덜 뜸), 1 sRGB(윈도우 방식)
static std::atomic<int> g_hdrReal{1};     // 9단계 R5: 1 진짜 HDR(게임 톤맵을 HDR 로 다시 그림), 0 밝기 펴기(예전 방식)
static std::atomic<int> g_hdrPop{1};      // 진짜 HDR 밝은 곳 세기: 0 약, 1 보통, 2 강
static std::atomic<int> g_hdrRecheck{0};
// 픽셀 셰이더 지문 (tmdump.inc 에 몸통): 장치의 셰이더 만들기 칸을 감싸 't3·t4 가 3D 그림'인 셰이더만 지문을 기억
typedef HRESULT(STDMETHODCALLTYPE *PFN_CreatePS)(ID3D11Device *, const void *, SIZE_T, ID3D11ClassLinkage *, ID3D11PixelShader **);
static PFN_CreatePS o_CreatePS;
static uint64_t PsHashOf(void *ps);
typedef HRESULT(WINAPI *PFN_CF2)(UINT, REFIID, void **);
static PFN_CF2 g_pCF2 = nullptr;          // 원래 CreateDXGIFactory2 (모니터 정보를 새로 읽을 때)

// ---------------------------------------------------------------- 모니터 HDR 정보
#ifndef DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL
#define DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL ((DISPLAYCONFIG_DEVICE_INFO_TYPE)11)
#endif
struct SdrWhiteInfo { DISPLAYCONFIG_DEVICE_INFO_HEADER header; ULONG SDRWhiteLevel; };
static float QuerySdrWhite(const wchar_t *gdiName) {
    UINT32 np = 0, nm = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &np, &nm) != ERROR_SUCCESS || !np) return 0;
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(np);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(nm);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &np, paths.data(), &nm, modes.data(), nullptr) != ERROR_SUCCESS) return 0;
    for (UINT32 i = 0; i < np; i++) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME sn = {};
        sn.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        sn.header.size = sizeof(sn);
        sn.header.adapterId = paths[i].sourceInfo.adapterId;
        sn.header.id = paths[i].sourceInfo.id;
        if (DisplayConfigGetDeviceInfo(&sn.header) != ERROR_SUCCESS) continue;
        if (_wcsicmp(sn.viewGdiDeviceName, gdiName) != 0) continue;
        SdrWhiteInfo w = {};
        w.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL;
        w.header.size = sizeof(w);
        w.header.adapterId = paths[i].targetInfo.adapterId;
        w.header.id = paths[i].targetInfo.id;
        if (DisplayConfigGetDeviceInfo(&w.header) != ERROR_SUCCESS) return 0;
        return w.SDRWhiteLevel / 1000.0f * 80.0f;
    }
    return 0;
}
static void HdrQueryDisplay(HWND hwnd) {
    g_hdr.dispChecked = true;
    g_hdr.displayHdr = false;
    HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    IDXGIFactory1 *f = nullptr;
    if (g_pCF2) { Inside in; g_pCF2(0, __uuidof(IDXGIFactory1), (void **)&f); }
    if (!f) { g_hdr.dispWhy = "팩토리 못 만듦"; return; }
    bool found = false;
    for (UINT ai = 0; !found; ai++) {
        IDXGIAdapter1 *a = nullptr;
        if (f->EnumAdapters1(ai, &a) == DXGI_ERROR_NOT_FOUND) break;
        for (UINT oi = 0; !found; oi++) {
            IDXGIOutput *o = nullptr;
            if (a->EnumOutputs(oi, &o) == DXGI_ERROR_NOT_FOUND) break;
            DXGI_OUTPUT_DESC od = {};
            o->GetDesc(&od);
            if (od.Monitor == mon) {
                found = true;
                IDXGIOutput6 *o6 = nullptr;
                if (SUCCEEDED(o->QueryInterface(__uuidof(IDXGIOutput6), (void **)&o6)) && o6) {
                    DXGI_OUTPUT_DESC1 d1 = {};
                    if (SUCCEEDED(o6->GetDesc1(&d1))) {
                        g_hdr.displayHdr = d1.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
                        g_hdr.maxNits = d1.MaxLuminance; g_hdr.minNits = d1.MinLuminance; g_hdr.fullNits = d1.MaxFullFrameLuminance;
                        g_hdr.dispWhy = Fmt("%s, 색 공간 %d, 최대 %.0f nit, 화면 전체 %.0f nit, 최소 %.3f nit", W2U(od.DeviceName).c_str(), (int)d1.ColorSpace,
                                            d1.MaxLuminance, d1.MaxFullFrameLuminance, d1.MinLuminance);
                    }
                    o6->Release();
                } else g_hdr.dispWhy = "IDXGIOutput6 없음(윈도우가 오래됨)";
                g_hdr.sdrWhite = QuerySdrWhite(od.DeviceName);
            }
            o->Release();
        }
        a->Release();
    }
    f->Release();
    if (!found) g_hdr.dispWhy = "게임 창 모니터를 못 찾음";
    LOG("HDR 모니터 정보: %s → %s, 윈도우 SDR 콘텐츠 밝기 %.0f nit", g_hdr.dispWhy.c_str(), g_hdr.displayHdr ? "HDR 켜짐" : "HDR 아님",
        g_hdr.sdrWhite);
}
static void HdrUpdateLevels() {
    float white = g_hdr.sdrWhite >= 80 ? g_hdr.sdrWhite : 200.0f;
    int ui = g_hdrUi.load();
    g_hdr.uiNits = white * (ui == 0 ? 0.8f : ui == 2 ? 1.25f : 1.0f);
    int sc = g_hdrScene.load();
    g_hdr.sceneNits = white * (sc == 0 ? 0.8f : sc == 2 ? 1.25f : 1.0f);
    float peak = g_hdr.maxNits >= 300 ? g_hdr.maxNits : 600.0f;
    if (g_hdrPeakLow.load()) peak *= 0.75f;
    g_hdr.peakNits = std::max(peak, g_hdr.sceneNits * 1.2f);
}

// ---------------------------------------------------------------- 게임 HDR 원본 잡기 (DX11 감시에서 부름)
// 합치기 입력(톤맵 결과)을 찾으면 그 그림판을 기억 → 그 그림판이 묶인 패스(톤맵)에서 PS 입력 중 같은 크기 부동소수 그림 = 원본
static void HdrNoteTonemapOut(ID3D11Resource *r) {
    if (g_hdr.tmOut == r || !r) return;
    if (g_hdr.tmOut && g_hdr.src11 && !g_hdr.srcStale) { g_hdr.srcStale = true; g_hdrRecheck = 1; }   // 게임이 그림판을 새로 만듦 → 옛 원본은 넘기기 쪽에서 놓고 다시 찾음
    g_hdr.tmOut = r;
}
static bool HdrTryCandidate(ID3D11ShaderResourceView *sv, UINT slot);
// ---------------------------------------------------------------- 진짜 HDR (S9-R5): 게임 톤맵을 HDR 로 한 번 더 그림 (DX11, 게임 그림 크기)
// 게임 톤맵 셰이더(S9-R4 에서 뽑음, 지문 2366d37273431fe2, 5220바이트)를 그대로 옮겨 적고 끝만 바꿈:
//   장면(t0) → (방사형 흐림) → ×노출(t2) → (해 빛 번짐 t1) → (가장자리 어둡게) → 로그 → 색보정·톤맵 3D 표(t3) = SDR (게임과 같음, 셈 오차 평균 0.0007)
//   그다음 밝은 곳만: 입력 밝기가 무릎(0.5) 위면, 색은 '무릎 밝기로 낮춘 같은 색'을 표에 넣어 얻고(하얗게 바래기 전 색감),
//   밝기는 표의 회색 곡선을 무릎에서 어깨 없이 이어 늘림(기울기 = 밝은 곳 세기 약 1.0 / 보통 1.2 / 강 1.45) → SDR 하얀색 = 1 인 직선 값(1 넘음)
// 게임 SDR 그림은 그대로 두고(DLSS·글자 없는 화면·프레임 생성 다 그대로), 이 그림은 색마다 'HDR ÷ SDR' 비율로 내보내
// 넘기기 때 DLSS 결과에 곱함 (비율 1 = 안 바뀜: 어두운 곳·중간 밝기는 SDR 과 똑같음)
static const uint64_t kTonemapPsHash = 0x2366d37273431fe2ull;
static const char kRealHdrHlsl[] =
    "#ifndef POP\n#define POP 1.2\n#endif\n"   // S9-R5: VS 컴파일엔 이 값이 없어 실패했음
    "cbuffer cbComposite : register(b2) {\n"
    "  float4 g_vSceneTexSize; float4 g_vCompositeInfo; float4 g_vSun2dInfo; float4 g_vEtcEffect; float4 g_vBloomInfo;\n"
    "  float4 g_vLimbDarkenningInfo; float4 g_vFxaaParams; float4 g_vGammaCorrection; float4 g_vRadialBlurCenter;\n"
    "  float4 g_vRadialBlurInfo; float4 g_vFxaaQualityParams; float4 g_vCompositeLastViewport; float4 g_vMaxUV; };\n"
    "Texture2D<float4> tScene : register(t0);\n"
    "Texture2D<float4> tFlare : register(t1);\n"
    "Texture2D<float4> tExpo : register(t2);\n"
    "Texture3D<float4> tHdrLut : register(t3);\n"
    "Texture3D<float4> tLdrLut : register(t4);\n"
    "SamplerState sLin : register(s7);\n"
    "static const float3 icb[12] = { float3(0,0,1), float3(0,1,0), float3(1,0,0), float3(1,0,0), float3(0,1,0), float3(0,0,1),\n"
    "                                float3(0,1,0), float3(1,0,0), float3(1,0,1), float3(1,0,1), float3(1,0,0), float3(0,1,0) };\n"
    "struct VO { float4 pos : SV_Position; float2 uv : TEXCOORD0; };\n"
    "VO VS(uint id : SV_VertexID) { VO o; float2 t = float2((id << 1) & 2, id & 2); o.pos = float4(t.x * 2 - 1, 1 - t.y * 2, 0, 1); o.uv = t; return o; }\n"
    "float Lum(float3 c) { return dot(c, float3(0.2126, 0.7152, 0.0722)); }\n"
    "float3 Shaper(float3 c) { return saturate(log2(max(c, 0) * 5.555556 + 0.047996) * 0.0735 + 0.386036); }\n"
    "float3 Lut(float3 c) { return tHdrLut.SampleLevel(sLin, Shaper(c), 0).rgb; }\n"
    "float3 Scene(float2 uv) { return min(tScene.SampleLevel(sLin, uv, 0).rgb, 65024.0); }\n"
    "float4 PS(VO i) : SV_Target {\n"
    "  float ex = tExpo.Load(int3(0, 0, 0)).x;\n"
    "  float expo = g_vCompositeInfo.z < 0 ? ex : (0 < g_vCompositeInfo.z ? g_vCompositeInfo.z : 1.0);\n"
    "  float2 uv = i.uv * g_vCompositeLastViewport.zw + g_vCompositeLastViewport.xy;\n"
    "  float3 c = Scene(uv);\n"
    "  if (0 < g_vEtcEffect.x) {\n"
    "    uint idx = (uint)g_vEtcEffect.y;\n"
    "    float2 d = uv * 2 - 1; d *= dot(d, d); d *= g_vEtcEffect.x;\n"
    "    float2 px = -d * g_vSceneTexSize.xy * 0.5;\n"
    "    int n = clamp((int)sqrt(dot(px, px)), 3, 16);\n"
    "    float fn = (float)n;\n"
    "    float2 st = -d / fn;\n"
    "    float3 w0 = icb[idx], w1 = icb[idx + 1], w2 = icb[idx + 2];\n"
    "    float3 acc = c * w0, ws = w0;\n"
    "    float2 p = uv;\n"
    "    [loop] for (int k = 1; k < n; k++) {\n"
    "      p += st;\n"
    "      float t = k / fn;\n"
    "      float3 w = t < 0.5 ? w0 + (t + t) * (w1 - w0) : w1 + (t * 2 - 1) * (w2 - w1);\n"
    "      acc += Scene(p) * w; ws += w;\n"
    "    }\n"
    "    c = acc / ws;\n"
    "  }\n"
    "  c *= expo;\n"
    "  if (0 < g_vSun2dInfo.z) {\n"
    "    float3 sun = Scene(g_vSun2dInfo.xy) * expo;\n"
    "    float3 fl = min(tFlare.SampleLevel(sLin, uv, 0).rgb, 65024.0);\n"
    "    float on = g_vEtcEffect.w < dot(sun, float3(0.222015, 0.706655, 0.071330)) ? g_vEtcEffect.z : 0;\n"
    "    c += sun * fl * on;\n"
    "  }\n"
    "  if (0 < g_vLimbDarkenningInfo.w) {\n"
    "    float2 q = float2((uv.x - 0.5) * g_vCompositeInfo.x, uv.y - 0.5);\n"
    "    float d2 = dot(q, q); float a = sqrt(d2) - g_vLimbDarkenningInfo.y;\n"
    "    float f1 = 0 < a ? saturate(1 - a * g_vLimbDarkenningInfo.z) : 1.0;\n"
    "    float f2 = 0 < f1 ? (g_vLimbDarkenningInfo.x / (d2 + g_vLimbDarkenningInfo.x)) : 1.0;\n"
    "    float f = f1 * (0 < f1 ? f2 * f2 : 1.0);\n"
    "    c *= f * g_vLimbDarkenningInfo.w + (1 - g_vLimbDarkenningInfo.w);\n"
    "  }\n"
    "  float3 g = Lut(c);\n"                                   // 게임과 같은 SDR (직선)
    "  float3 gg = g, o = g;\n"
    "  if (0 < g_vCompositeInfo.y) { gg = lerp(g, tLdrLut.SampleLevel(sLin, pow(saturate(g), 0.454545), 0).rgb, g_vCompositeInfo.y); o = gg; }\n"
    "  else {\n"
    "    const float yk = 0.5;\n"                              // 무릎: 입력 밝기 0.5 (회색 곡선 약 0.35 — 어깨 시작)
    "    float Yin = Lum(c);\n"
    "    if (Yin > yk) {\n"
    "      float Tk = Lum(Lut(float3(yk, yk, yk)));\n"
    "      float3 gl = Lut(c * (yk / Yin));\n"                   // 같은 색을 무릎 밝기로 낮춰 표에 넣은 색 (하얗게 바래기 전 색감)
    "      float Ye = max(Lum(g), Tk * pow(Yin / yk, POP));\n"   // 밝기: 무릎에서 어깨 없이 이어 늘림 (POP = 밝은 곳 세기)
    "      float3 h = gl / max(Lum(gl), 1e-4) * Ye;\n"
    "      float w = smoothstep(0.0, 1.0, saturate((Yin - yk) / yk));\n"
    "      o = lerp(g, h, w);\n"
    "    }\n"
    "  }\n"
    "  if (g_vGammaCorrection.x != 1.0) { gg = pow(abs(gg), g_vGammaCorrection.x); o = pow(abs(o), g_vGammaCorrection.x); }\n"
    "  gg *= g_vRadialBlurCenter.z; o *= g_vRadialBlurCenter.z;\n"
    // 내보내기: 색마다 'HDR / 게임 SDR' 비율 (어두운 색 칸이 튀지 않게 0.01 더함) + 게임 SDR 밝기 (DX12 에서 늘릴 때 가장자리 안내)
    "  return float4((o + 0.01) / (gg + 0.01), Lum(gg));\n"
    "}\n";
struct RealHdr {
    bool tried = false, ok = false;
    std::string why;
    ID3D11VertexShader *vs = nullptr;
    ID3D11PixelShader *ps[3] = {};   // 밝은 곳 세기 0 약 / 1 보통 / 2 강
    ID3D11RasterizerState *rs = nullptr;
    ID3D11Texture2D *tex11 = nullptr;
    ID3D12Resource *tex12 = nullptr;
    ID3D11RenderTargetView *rtv = nullptr;
    UINT w = 0, h = 0;
    void *lastPs = nullptr; bool lastPsOk = false; uint64_t lastHash = 0;
    uint64_t drawn = 0, skipped = 0, frame = 0;   // frame: 이 넘기기(g_hdr.frameNo+1)에 그렸는지
    std::string skipWhy;
};
static RealHdr g_rh;
static bool RealInit() {
    if (g_rh.ok) return true;
    if (g_rh.tried) return false;
    g_rh.tried = true;
    HMODULE m = LoadLibraryW((std::wstring(g_sysDir) + L"\\d3dcompiler_47.dll").c_str());
    typedef HRESULT(WINAPI * PFN_Compile)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO *, ID3DInclude *, LPCSTR, LPCSTR, UINT, UINT, ID3DBlob **, ID3DBlob **);
    auto comp = m ? (PFN_Compile)GetProcAddress(m, "D3DCompile") : nullptr;
    if (!comp) { g_rh.why = "D3DCompile 없음"; return false; }
    ID3DBlob *bv = nullptr, *bp = nullptr, *err = nullptr;
    HRESULT hr = comp(kRealHdrHlsl, sizeof(kRealHdrHlsl) - 1, "san14_realhdr", nullptr, nullptr, "VS", "vs_5_0", 1u << 15, 0, &bv, &err);
    if (FAILED(hr)) { g_rh.why = "VS 컴파일 실패: " + std::string(err ? (const char *)err->GetBufferPointer() : ""); SafeRel(err); return false; }
    SafeRel(err);
    hr = g_L.dev->CreateVertexShader(bv->GetBufferPointer(), bv->GetBufferSize(), nullptr, &g_rh.vs);
    SafeRel(bv);
    if (FAILED(hr)) { g_rh.why = "VS 만들기 실패 " + HrStr(hr); return false; }
    static const char *kPop[3] = {"1.0", "1.2", "1.45"};
    for (int k = 0; k < 3; k++) {
        D3D_SHADER_MACRO mac[] = {{"POP", kPop[k]}, {nullptr, nullptr}};
        hr = comp(kRealHdrHlsl, sizeof(kRealHdrHlsl) - 1, "san14_realhdr", mac, nullptr, "PS", "ps_5_0", 1u << 15, 0, &bp, &err);
        if (FAILED(hr)) { g_rh.why = "PS 컴파일 실패: " + std::string(err ? (const char *)err->GetBufferPointer() : ""); SafeRel(err); return false; }
        SafeRel(err);
        hr = o_CreatePS ? o_CreatePS(g_L.dev, bp->GetBufferPointer(), bp->GetBufferSize(), nullptr, &g_rh.ps[k])
                        : g_L.dev->CreatePixelShader(bp->GetBufferPointer(), bp->GetBufferSize(), nullptr, &g_rh.ps[k]);
        SafeRel(bp);
        if (FAILED(hr)) { g_rh.why = "PS 만들기 실패 " + HrStr(hr); return false; }
    }
    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = TRUE;
    if (FAILED(g_L.dev->CreateRasterizerState(&rd, &g_rh.rs))) { g_rh.why = "래스터 상태 실패"; return false; }
    g_rh.ok = true;
    LOG("진짜 HDR 톤맵 셰이더 준비 끝");
    return true;
}
static void RealRelease() {   // 크기 바뀜 등 (부르는 쪽이 DX12 를 다 기다린 뒤)
    SafeRel(g_rh.rtv); SafeRel(g_rh.tex11); SafeRel(g_rh.tex12);
    g_rh.w = g_rh.h = 0;
    g_rh.frame = 0;
}
static bool RealEnsureTex(UINT w, UINT h) {
    if (g_rh.tex11 && g_rh.w == w && g_rh.h == h) return true;
    if (g_rh.tex11) { g_hdr.srcStale = true; g_hdrRecheck = 1; return false; }   // 크기가 바뀜 → 넘기기 쪽(HdrCheck)이 GPU 를 기다린 뒤 놓고 다시 만듦
    std::string why;
    if (!MakeShared2(DXGI_FORMAT_R16G16B16A16_FLOAT, w, h, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, &g_rh.tex11, &g_rh.tex12, why)) {
        g_rh.why = "공유 그림 실패: " + why; g_rh.ok = false; return false;
    }
    if (FAILED(g_L.dev->CreateRenderTargetView(g_rh.tex11, nullptr, &g_rh.rtv))) { g_rh.why = "그림판 보기 실패"; g_rh.ok = false; return false; }
    g_rh.w = w; g_rh.h = h;
    LOG("진짜 HDR 그림 만듦 %ux%u (R16G16B16A16F, DX12 와 나눔)", w, h);
    return true;
}
// 톤맵 패스가 끝나고 다음 묶기가 오는 순간 (원래 OMSet 보다 먼저): 남아 있는 톤맵 입력으로 우리 HDR 톤맵을 한 번 그림
static void RealDraw() {
    void *ps = g_tmPassPs;
    if (!ps) { g_rh.skipped++; g_rh.skipWhy = "톤맵 셰이더 못 봄"; return; }
    if (ps != g_rh.lastPs) {
        uint64_t hs = PsHashOf(ps);
        g_rh.lastPs = ps;
        g_rh.lastPsOk = hs == kTonemapPsHash;
        g_rh.lastHash = hs;
        LOG("톤맵 셰이더 %s (지문 %016llx)", g_rh.lastPsOk ? "맞음 → 진짜 HDR 씀" : "다름 → 밝기 펴기로", (unsigned long long)hs);
    }
    if (!g_rh.lastPsOk) { g_rh.skipped++; g_rh.skipWhy = "톤맵 셰이더 지문 다름"; return; }
    if (!RealInit() || !g_hdr.tmW || !RealEnsureTex(g_hdr.tmW, g_hdr.tmH)) { g_rh.skipped++; g_rh.skipWhy = g_rh.why.empty() ? "준비 안 됨" : g_rh.why; return; }
    ID3D11DeviceContext *c = g_L.imm;
    // 톤맵 입력이 아직 묶여 있는지 (t0 장면, t3 3D 표, b2 상수)
    ID3D11ShaderResourceView *sv[5] = {};
    c->PSGetShaderResources(0, 5, sv);
    ID3D11Buffer *cb = nullptr;
    c->PSGetConstantBuffers(2, 1, &cb);
    bool inOk = sv[0] && sv[2] && sv[3] && cb;
    for (auto &v : sv) SafeRel(v);
    SafeRel(cb);
    if (!inOk) { g_rh.skipped++; g_rh.skipWhy = "톤맵 입력이 이미 풀림"; return; }
    // 상태 저장
    ID3D11VertexShader *ovs = nullptr; ID3D11PixelShader *ops = nullptr;
    c->VSGetShader(&ovs, nullptr, nullptr); c->PSGetShader(&ops, nullptr, nullptr);
    ID3D11GeometryShader *ogs = nullptr; ID3D11HullShader *ohs = nullptr; ID3D11DomainShader *ods2 = nullptr;
    c->GSGetShader(&ogs, nullptr, nullptr); c->HSGetShader(&ohs, nullptr, nullptr); c->DSGetShader(&ods2, nullptr, nullptr);
    ID3D11InputLayout *oil = nullptr; D3D11_PRIMITIVE_TOPOLOGY otp;
    c->IAGetInputLayout(&oil); c->IAGetPrimitiveTopology(&otp);
    ID3D11RasterizerState *ors = nullptr; c->RSGetState(&ors);
    UINT nvp = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE; D3D11_VIEWPORT ovp[16]; c->RSGetViewports(&nvp, ovp);
    ID3D11BlendState *obs = nullptr; FLOAT obf[4]; UINT obm = 0; c->OMGetBlendState(&obs, obf, &obm);
    ID3D11DepthStencilState *ods = nullptr; UINT oref = 0; c->OMGetDepthStencilState(&ods, &oref);
    ID3D11RenderTargetView *ortv[8] = {}; ID3D11DepthStencilView *odsv = nullptr; c->OMGetRenderTargets(8, ortv, &odsv);
    // 우리 그리기
    c->VSSetShader(g_rh.vs, nullptr, 0);
    if (ogs) c->GSSetShader(nullptr, nullptr, 0);
    if (ohs) c->HSSetShader(nullptr, nullptr, 0);
    if (ods2) c->DSSetShader(nullptr, nullptr, 0);
    o_PSSetShader(c, g_rh.ps[std::min(2, std::max(0, g_hdrPop.load()))], nullptr, 0);
    c->IASetInputLayout(nullptr);
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c->RSSetState(g_rh.rs);
    D3D11_VIEWPORT vp = {0, 0, (FLOAT)g_rh.w, (FLOAT)g_rh.h, 0, 1};
    c->RSSetViewports(1, &vp);
    c->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    c->OMSetDepthStencilState(nullptr, 0);
    o_OMSetRT(c, 1, &g_rh.rtv, nullptr);
    c->Draw(3, 0);
    // 되돌림
    UINT nrt = 0; for (UINT k = 0; k < 8; k++) if (ortv[k]) nrt = k + 1;
    o_OMSetRT(c, nrt, ortv, odsv);
    c->OMSetDepthStencilState(ods, oref);
    c->OMSetBlendState(obs, obf, obm);
    c->RSSetViewports(nvp, ovp);
    c->RSSetState(ors);
    c->IASetPrimitiveTopology(otp);
    c->IASetInputLayout(oil);
    o_PSSetShader(c, ops, nullptr, 0);
    c->VSSetShader(ovs, nullptr, 0);
    if (ogs) c->GSSetShader(ogs, nullptr, 0);
    if (ohs) c->HSSetShader(ohs, nullptr, 0);
    if (ods2) c->DSSetShader(ods2, nullptr, 0);
    SafeRel(ogs); SafeRel(ohs); SafeRel(ods2);
    for (auto &v : ortv) SafeRel(v);
    SafeRel(odsv); SafeRel(ods); SafeRel(obs); SafeRel(ors); SafeRel(oil); SafeRel(ops); SafeRel(ovs);
    g_rh.drawn++;
    g_rh.frame = g_hdr.frameNo + 1;
}
static void TmOnOMSet(bool tm);   // tmdump.inc (9단계 R2 시험: 톤맵 셰이더 뽑기)
static void HdrOnOMSet(ID3D11Resource *rt0, bool fake) {
    bool tm = !fake && rt0 && rt0 == g_hdr.tmOut;
    TmOnOMSet(tm);                                  // 지난 패스가 톤맵이었으면 그 셰이더(g_tmPassPs)로 기록
    if (g_tmInPass && !tm && g_hdr.active && g_hdrReal.load() && g_hdr.frameNo + 1 != g_rh.frame) RealDraw();   // 진짜 HDR (톤맵 패스 바로 뒤)
    if (tm && rt0 != g_hdr.tmSizeOf) {              // 톤맵 결과 크기 (진짜 HDR 그림 크기)
        ID3D11Texture2D *t = nullptr;
        if (SUCCEEDED(rt0->QueryInterface(__uuidof(ID3D11Texture2D), (void **)&t)) && t) { D3D11_TEXTURE2D_DESC d; t->GetDesc(&d); g_hdr.tmW = d.Width; g_hdr.tmH = d.Height; t->Release(); }
        g_hdr.tmSizeOf = rt0;
    }
    if (tm && !g_tmInPass) g_tmPassPs = g_lastPsSet; // 새 톤맵 패스 (셰이더를 먼저 묶었으면 그것, 패스 안에서 묶으면 그걸로 바뀜)
    g_tmInPass = tm;
    g_hdrTmArm = tm && g_hdrWant.load() == 1 && !g_hdr.src11 && !g_hdr.srcFailed && !g_hdr.srcStale;
    if (g_hdrTmArm) {
        // 묶인 그림판(살아 있음)에서 크기를 읽어 둠 + 이미 묶여 있는 PS 입력부터 봄 (입력을 먼저 묶는 경우)
        ID3D11Texture2D *t = nullptr;
        if (SUCCEEDED(rt0->QueryInterface(__uuidof(ID3D11Texture2D), (void **)&t)) && t) {
            D3D11_TEXTURE2D_DESC d; t->GetDesc(&d);
            g_hdr.tmW = d.Width; g_hdr.tmH = d.Height;
            t->Release();
        } else { g_hdrTmArm = false; return; }
        ID3D11ShaderResourceView *bound[16] = {};
        g_L.imm->PSGetShaderResources(0, 16, bound);
        for (UINT i = 0; i < 16; i++) {
            if (bound[i] && g_hdrTmArm && HdrTryCandidate(bound[i], i)) g_hdrTmArm = false;
            SafeRel(bound[i]);
        }
    }
    // 톤맵 그리기 바로 앞: 원본(톤맵 입력)은 이미 다 그려져 있음 → 한 프레임에 한 번 복사
    if (tm && g_hdr.active && !(g_hdrReal.load() && g_rh.ok && g_rh.lastPsOk) && g_hdr.src11 && g_hdr.copy11 && !g_hdr.srcStale && g_hdr.copyFrame != g_hdr.frameNo + 1) {
        g_L.imm->CopyResource(g_hdr.copy11, g_hdr.src11);
        g_hdr.copyFrame = g_hdr.frameNo + 1;   // 다음 넘기기가 이 프레임
        g_hdr.copies++;
    }
}
// 후보 하나: 톤맵 결과와 같은 크기 부동소수 그림(톤맵 결과 자신은 뺌)이면 원본으로 잡음
static bool HdrTryCandidate(ID3D11ShaderResourceView *sv, UINT slot) {
    ID3D11Resource *r = nullptr;
    sv->GetResource(&r);
    if (!r) return false;
    bool got = false;
    if (r != g_hdr.tmOut) {
        ID3D11Texture2D *t = nullptr;
        if (SUCCEEDED(r->QueryInterface(__uuidof(ID3D11Texture2D), (void **)&t)) && t) {
            D3D11_TEXTURE2D_DESC d; t->GetDesc(&d);
            bool fl = d.Format == DXGI_FORMAT_R11G11B10_FLOAT || d.Format == DXGI_FORMAT_R16G16B16A16_FLOAT;
            if (fl && d.Width == g_hdr.tmW && d.Height == g_hdr.tmH && d.ArraySize == 1 && d.SampleDesc.Count == 1 && d.MipLevels == 1) {
                g_hdr.src11 = t;   // 참조 그대로 가짐
                t = nullptr;
                g_hdr.sw = d.Width; g_hdr.sh = d.Height; g_hdr.sfmt = d.Format;
                got = true;
                std::string why;
                if (!MakeShared2(d.Format, d.Width, d.Height, D3D11_BIND_SHADER_RESOURCE, &g_hdr.copy11, &g_hdr.copy12, why)) {
                    g_hdr.srcFailed = true; g_hdr.srcWhy = why;
                    LOG("게임 HDR 원본은 찾았는데 나눠 쓸 그림을 못 만듦 (%s) → 밝기 펴기 곡선으로만", why.c_str());
                    SafeRel(g_hdr.src11);
                } else {
                    LOG("게임 HDR 원본 찾음: 톤맵 입력 %u번 칸, %ux%u 형식%d (HDR 켤 때 프레임마다 복사)", slot, d.Width, d.Height, (int)d.Format);
                }
            }
            SafeRel(t);
        }
    }
    r->Release();
    return got;
}
static void HdrOnPSSetSRV(UINT start, UINT num, ID3D11ShaderResourceView *const *v) {
    if (!g_hdrTmArm || !v) return;
    for (UINT i = 0; i < num && i < 16; i++)
        if (v[i] && HdrTryCandidate(v[i], start + i)) { g_hdrTmArm = false; return; }
}
// 화면판 크기가 바뀌어 게임 그림판이 새로 만들어질 때
static void RealRelease();
static void HdrResetSource(const char *why) {
    RealRelease();
    g_hdr.tmSizeOf = nullptr;
    if (!g_hdr.src11 && !g_hdr.copy11 && !g_hdr.tmOut && !g_hdr.srcStale) return;
    SafeRel(g_hdr.src11);
    SafeRel(g_hdr.copy11);
    SafeRel(g_hdr.copy12);   // DX12 가 다 끝난 뒤 불림(FgResetInputs)
    g_hdr.tmOut = nullptr;
    g_hdrTmArm = false;
    g_hdr.srcFailed = false;
    g_hdr.srcStale = false;
    g_hdr.copyFrame = 0;
    LOG("게임 HDR 원본 다시 찾기 (%s)", why);
}

// ---------------------------------------------------------------- 파이프라인
static bool HdrInit() {
    if (g_cmp.hdrOk) return true;
    if (g_cmp.hdrTried || !ComposeInit()) return false;
    g_cmp.hdrTried = true;
    typedef HRESULT(WINAPI * PFN_Compile)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO *, ID3DInclude *, LPCSTR, LPCSTR, UINT, UINT, ID3DBlob **, ID3DBlob **);
    auto comp = (PFN_Compile)g_cmp.compile;
    ID3DBlob *err = nullptr, *cs = nullptr, *cs2 = nullptr;
    D3D_SHADER_MACRO mac[] = {{"REAL_HDR", "1"}, {nullptr, nullptr}};
    HRESULT hr = comp(kComposeHlsl, sizeof(kComposeHlsl) - 1, "san14_compose", mac, nullptr, "PSH", "ps_5_0", 1u << 15, 0, &g_cmp.psh, &err);
    g_cmp.realOk = SUCCEEDED(hr);
    if (FAILED(hr)) {   // 진짜 HDR 부분만 빼고 다시 (예전 밝기 펴기로)
        g_cmp.realWhy = err ? (const char *)err->GetBufferPointer() : HrStr(hr);
        LOG("HDR 합치기: 진짜 HDR 부분 컴파일 실패 → 빼고 다시: %s", g_cmp.realWhy.c_str());
        SafeRel(err);
        hr = comp(kComposeHlsl, sizeof(kComposeHlsl) - 1, "san14_compose", nullptr, nullptr, "PSH", "ps_5_0", 1u << 15, 0, &g_cmp.psh, &err);
    }
    if (FAILED(hr)) { g_cmp.hdrWhy = "HDR 합치기 컴파일 실패: " + std::string(err ? (const char *)err->GetBufferPointer() : ""); SafeRel(err); return false; }
    SafeRel(err);
    hr = comp(kHdrStatHlsl, sizeof(kHdrStatHlsl) - 1, "san14_hdrstat", nullptr, nullptr, "CS", "cs_5_0", 1u << 15, 0, &cs, &err);
    if (FAILED(hr)) { g_cmp.hdrWhy = "HDR 비율 컴파일 실패: " + std::string(err ? (const char *)err->GetBufferPointer() : ""); SafeRel(err); return false; }
    SafeRel(err);
    hr = comp(kHdrStatHlsl, sizeof(kHdrStatHlsl) - 1, "san14_hdrstat", nullptr, nullptr, "CS2", "cs_5_0", 1u << 15, 0, &cs2, &err);
    if (FAILED(hr)) { g_cmp.hdrWhy = "HDR 비율2 컴파일 실패"; SafeRel(err); SafeRel(cs); return false; }
    SafeRel(err);
    // HDR 합치기: 그림판 2장(최종 + 글자 없는 화면), 둘 다 HDR10
    D3D12_GRAPHICS_PIPELINE_STATE_DESC d = {};
    d.pRootSignature = g_cmp.rs;
    d.VS.pShaderBytecode = g_cmp.vs->GetBufferPointer(); d.VS.BytecodeLength = g_cmp.vs->GetBufferSize();
    d.PS.pShaderBytecode = g_cmp.psh->GetBufferPointer(); d.PS.BytecodeLength = g_cmp.psh->GetBufferSize();
    d.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    d.BlendState.RenderTarget[1].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    d.SampleMask = 0xFFFFFFFF;
    d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    d.RasterizerState.DepthClipEnable = TRUE;
    d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    d.NumRenderTargets = 2;
    d.RTVFormats[0] = DXGI_FORMAT_R10G10B10A2_UNORM;
    d.RTVFormats[1] = DXGI_FORMAT_R10G10B10A2_UNORM;
    d.SampleDesc.Count = 1;
    hr = g_L.d12->CreateGraphicsPipelineState(&d, __uuidof(ID3D12PipelineState), (void **)&g_cmp.hdrPso);
    if (FAILED(hr)) { g_cmp.hdrWhy = "HDR 합치기 파이프라인 실패 " + HrStr(hr); SafeRel(cs); SafeRel(cs2); return false; }
    // 비율 계산: 상수 4개 + (SRV 2 + UAV 1) 표
    auto ser = (PFN_D3D12_SERIALIZE_ROOT_SIGNATURE)GetProcAddress(GetModuleHandleW((std::wstring(g_sysDir) + L"\\d3d12.dll").c_str()), "D3D12SerializeRootSignature");
    D3D12_DESCRIPTOR_RANGE rg[2] = {};
    rg[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; rg[0].NumDescriptors = 2; rg[0].BaseShaderRegister = 0; rg[0].OffsetInDescriptorsFromTableStart = 0;
    rg[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV; rg[1].NumDescriptors = 1; rg[1].BaseShaderRegister = 0; rg[1].OffsetInDescriptorsFromTableStart = 2;
    D3D12_ROOT_PARAMETER pr[2] = {};
    pr[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS; pr[0].Constants.Num32BitValues = 4;
    pr[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE; pr[1].DescriptorTable.NumDescriptorRanges = 2; pr[1].DescriptorTable.pDescriptorRanges = rg;
    D3D12_ROOT_SIGNATURE_DESC rsd = {};
    rsd.NumParameters = 2; rsd.pParameters = pr;
    ID3DBlob *rsb = nullptr;
    hr = ser ? ser(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &rsb, &err) : E_FAIL;
    SafeRel(err);
    if (SUCCEEDED(hr)) hr = g_L.d12->CreateRootSignature(0, rsb->GetBufferPointer(), rsb->GetBufferSize(), __uuidof(ID3D12RootSignature), (void **)&g_cmp.statRs);
    SafeRel(rsb);
    if (FAILED(hr)) { g_cmp.hdrWhy = "HDR 비율 루트 서명 실패 " + HrStr(hr); SafeRel(cs); SafeRel(cs2); return false; }
    D3D12_COMPUTE_PIPELINE_STATE_DESC cd = {};
    cd.pRootSignature = g_cmp.statRs;
    cd.CS.pShaderBytecode = cs->GetBufferPointer(); cd.CS.BytecodeLength = cs->GetBufferSize();
    hr = g_L.d12->CreateComputePipelineState(&cd, __uuidof(ID3D12PipelineState), (void **)&g_cmp.statPso);
    if (SUCCEEDED(hr)) {
        cd.CS.pShaderBytecode = cs2->GetBufferPointer(); cd.CS.BytecodeLength = cs2->GetBufferSize();
        hr = g_L.d12->CreateComputePipelineState(&cd, __uuidof(ID3D12PipelineState), (void **)&g_cmp.statPso2);
    }
    SafeRel(cs); SafeRel(cs2);
    if (FAILED(hr)) { g_cmp.hdrWhy = "HDR 비율 파이프라인 실패 " + HrStr(hr); return false; }
    g_cmp.statRb = MkBuf(3 * 256, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
    g_cmp.hdrOk = true;
    LOG("HDR 합치기 준비 끝 (HDR10 두 장, 장면 밝기 비율 계산)");
    return true;
}
static bool HdrEnsureHud(UINT w, UINT h) {
    if (g_hdr.hud12 && g_hdr.hw == w && g_hdr.hh == h) return true;
    SafeRel(g_hdr.hud12);   // 부르는 쪽이 DX12 가 다 끝난 뒤 부름 (HdrCheck)
    D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC rd = {};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; rd.Width = w; rd.Height = h; rd.DepthOrArraySize = 1; rd.MipLevels = 1;
    rd.Format = DXGI_FORMAT_R10G10B10A2_UNORM; rd.SampleDesc.Count = 1; rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    HRESULT hr = g_L.d12->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE, nullptr,
                                                  __uuidof(ID3D12Resource), (void **)&g_hdr.hud12);
    if (FAILED(hr)) { g_hdr.hud12 = nullptr; LOG("HDR 글자 없는 화면 못 만듦 %s", HrStr(hr).c_str()); return false; }
    g_hdr.hw = w; g_hdr.hh = h;
    return true;
}

// ---------------------------------------------------------------- 넘기기 때 HDR 합치기 (PresentB, SrCompose 대신)
// dst = 진짜 화면판(HDR10, 상태 PRESENT). 끝나면 src = COPY_SOURCE, dst = COPY_DEST (SrCompose 와 같음). g_hdr.hud12 = ALL_SHADER_RESOURCE
static bool HdrCompose(ID3D12GraphicsCommandList *L, int slot, ID3D12Resource *src, DXGI_FORMAT srcFmt, ID3D12Resource *dst, bool sr, bool hudOk) {
    g_hdr.hudFrameOk = false;
    if (!HdrInit() || !g_hdr.hud12) return false;
    D3D12_RESOURCE_DESC sd = src->GetDesc(), dd = dst->GetDesc();
    if (g_hdr.hw != dd.Width || g_hdr.hh != dd.Height) return false;
    bool rOk = g_cmp.realOk && hudOk && g_fg.hud12 && g_rh.tex12 && g_rh.frame == g_hdr.frameNo + 1;   // 진짜 HDR 비율이 이번 프레임에 그려짐
    bool gOk = !rOk && hudOk && g_hdr.copy12 && g_hdr.copyFrame == g_hdr.frameNo + 1 && g_fg.hud12;
    g_hdr.frameNo++;
    if (rOk) g_hdr.withReal++;
    // 1) 장면 밝기 비율 (게임 HDR 원본이 이번 프레임에 있을 때)
    if (gOk) {
        Bar(L, g_cmp.statBuf, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        Bar(L, g_fg.hud12, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        Bar(L, g_hdr.copy12, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE);
        D3D12_CPU_DESCRIPTOR_HANDLE hc = g_cmp.srvHeap->GetCPUDescriptorHandleForHeapStart();
        hc.ptr += (SIZE_T)(12 + (slot % 3) * 3) * g_cmp.srvInc;
        D3D12_SHADER_RESOURCE_VIEW_DESC v = {};
        v.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D; v.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; v.Texture2D.MipLevels = 1;
        v.Format = g_sr.unormFmt; g_L.d12->CreateShaderResourceView(g_fg.hud12, &v, hc);
        D3D12_CPU_DESCRIPTOR_HANDLE h1 = hc; h1.ptr += g_cmp.srvInc;
        v.Format = g_hdr.sfmt; g_L.d12->CreateShaderResourceView(g_hdr.copy12, &v, h1);
        D3D12_CPU_DESCRIPTOR_HANDLE h2 = hc; h2.ptr += 2 * g_cmp.srvInc;
        D3D12_UNORDERED_ACCESS_VIEW_DESC u = {};
        u.ViewDimension = D3D12_UAV_DIMENSION_BUFFER; u.Format = DXGI_FORMAT_R32_TYPELESS; u.Buffer.NumElements = 64; u.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_RAW;
        g_L.d12->CreateUnorderedAccessView(g_cmp.statBuf, nullptr, &u, h2);
        D3D12_GPU_DESCRIPTOR_HANDLE hg = g_cmp.srvHeap->GetGPUDescriptorHandleForHeapStart();
        hg.ptr += (UINT64)(12 + (slot % 3) * 3) * g_cmp.srvInc;
        ID3D12DescriptorHeap *heaps[] = {g_cmp.srvHeap};
        L->SetDescriptorHeaps(1, heaps);
        L->SetComputeRootSignature(g_cmp.statRs);
        float c[4] = {(float)sd.Width, (float)sd.Height, g_hdrGamma.load() ? 1.0f : 0.0f, 0};
        L->SetComputeRoot32BitConstants(0, 4, c, 0);
        L->SetComputeRootDescriptorTable(1, hg);
        L->SetPipelineState(g_cmp.statPso);
        L->Dispatch(((UINT)sd.Width / 4 + 7) / 8, ((UINT)sd.Height / 4 + 7) / 8, 1);
        D3D12_RESOURCE_BARRIER ub = {};
        ub.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV; ub.UAV.pResource = g_cmp.statBuf;
        L->ResourceBarrier(1, &ub);
        L->SetPipelineState(g_cmp.statPso2);
        L->Dispatch(1, 1, 1);
        L->ResourceBarrier(1, &ub);
        Bar(L, g_fg.hud12, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON);
        // 시험 기록용: 3칸 읽기 버퍼에 비율·점 수
        Bar(L, g_cmp.statBuf, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
        if (g_cmp.statRb) L->CopyBufferRegion(g_cmp.statRb, (UINT64)(slot % 3) * 256, g_cmp.statBuf, 0, 32);
        Bar(L, g_cmp.statBuf, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON);
        g_hdr.withG++;
    }
    // 2) 합치기: 최종(HDR10) + 글자 없는 화면(HDR10)
    Bar(L, src, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    bool useHud = hudOk && g_fg.hud12;
    if (useHud) Bar(L, g_fg.hud12, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    if (sr) Bar(L, g_sr.out12, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    if (gOk) Bar(L, g_hdr.copy12, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    if (rOk) Bar(L, g_rh.tex12, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    Bar(L, g_cmp.statBuf, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    Bar(L, dst, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
    Bar(L, g_hdr.hud12, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
    D3D12_CPU_DESCRIPTOR_HANDLE hc = g_cmp.srvHeap->GetCPUDescriptorHandleForHeapStart();
    hc.ptr += (SIZE_T)(slot % 3) * 4 * g_cmp.srvInc;
    D3D12_SHADER_RESOURCE_VIEW_DESC v = {};
    v.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D; v.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; v.Texture2D.MipLevels = 1;
    D3D12_CPU_DESCRIPTOR_HANDLE h0 = hc, h1 = hc, h2 = hc, h3 = hc;
    h1.ptr += g_cmp.srvInc; h2.ptr += 2 * g_cmp.srvInc; h3.ptr += 3 * g_cmp.srvInc;
    v.Format = sr ? g_sr.outFmt : srcFmt; g_L.d12->CreateShaderResourceView(sr ? g_sr.out12 : src, &v, h0);
    v.Format = srcFmt; g_L.d12->CreateShaderResourceView(src, &v, h1);
    v.Format = useHud ? g_sr.unormFmt : srcFmt; g_L.d12->CreateShaderResourceView(useHud ? g_fg.hud12 : src, &v, h2);
    if (rOk) { v.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; g_L.d12->CreateShaderResourceView(g_rh.tex12, &v, h3); }
    else { v.Format = gOk ? g_hdr.sfmt : srcFmt; g_L.d12->CreateShaderResourceView(gOk ? g_hdr.copy12 : src, &v, h3); }
    D3D12_CPU_DESCRIPTOR_HANDLE rc[2];
    rc[0] = g_cmp.rtvHeap->GetCPUDescriptorHandleForHeapStart(); rc[0].ptr += (SIZE_T)(slot % 3) * g_cmp.rtvInc;
    rc[1] = g_cmp.rtvHeap->GetCPUDescriptorHandleForHeapStart(); rc[1].ptr += (SIZE_T)(4 + slot % 3) * g_cmp.rtvInc;
    D3D12_RENDER_TARGET_VIEW_DESC rd = {};
    rd.Format = DXGI_FORMAT_R10G10B10A2_UNORM; rd.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
    g_L.d12->CreateRenderTargetView(dst, &rd, rc[0]);
    g_L.d12->CreateRenderTargetView(g_hdr.hud12, &rd, rc[1]);
    D3D12_GPU_DESCRIPTOR_HANDLE hg = g_cmp.srvHeap->GetGPUDescriptorHandleForHeapStart();
    hg.ptr += (UINT64)(slot % 3) * 4 * g_cmp.srvInc;
    ID3D12DescriptorHeap *heaps[] = {g_cmp.srvHeap};
    L->SetDescriptorHeaps(1, heaps);
    L->SetGraphicsRootSignature(g_cmp.rs);
    L->SetPipelineState(g_cmp.hdrPso);
    float cas = g_srCasPct.load() / 100.0f;
    float flags = (gOk ? 1.0f : 0.0f) + (useHud ? 2.0f : 0.0f) + (g_hdrGamma.load() ? 4.0f : 0.0f) + (rOk ? 8.0f : 0.0f);
    float c[16] = {1.0f / (float)dd.Width, 1.0f / (float)dd.Height, (float)sd.Width, (float)sd.Height, 1.0f / (float)sd.Width, 1.0f / (float)sd.Height,
                   sr ? 1.0f : 0.0f, cas, IsSrgb(srcFmt) ? 1.0f : 0.0f, 2.0f / 255.0f, 10.0f / 255.0f, 0,
                   g_hdr.uiNits, g_hdr.sceneNits, g_hdr.peakNits, flags};
    L->SetGraphicsRoot32BitConstants(0, 16, c, 0);
    L->SetGraphicsRootDescriptorTable(1, hg);
    L->SetGraphicsRootShaderResourceView(2, g_cmp.statBuf->GetGPUVirtualAddress());
    L->OMSetRenderTargets(2, rc, FALSE, nullptr);
    D3D12_VIEWPORT vp = {0, 0, (float)dd.Width, (float)dd.Height, 0, 1};
    D3D12_RECT sc = {0, 0, (LONG)dd.Width, (LONG)dd.Height};
    L->RSSetViewports(1, &vp);
    L->RSSetScissorRects(1, &sc);
    L->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    L->DrawInstanced(3, 1, 0, 0);
    Bar(L, g_hdr.hud12, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE);
    Bar(L, dst, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_DEST);
    Bar(L, g_cmp.statBuf, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON);
    if (gOk) Bar(L, g_hdr.copy12, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON);
    if (rOk) Bar(L, g_rh.tex12, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON);
    if (sr) Bar(L, g_sr.out12, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    if (useHud) Bar(L, g_fg.hud12, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON);
    Bar(L, src, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_SOURCE);
    g_hdr.composed++;
    g_hdr.hudFrameOk = useHud;
    if (!useHud) g_hdr.noHud++;
    if (sr) g_sr.composed++; else g_sr.stretched++;
    return true;
}
// 그 칸의 GPU 일이 끝난 뒤(PresentB 가 칸을 기다린 뒤): 지난 비율 읽기
static void HdrReadStat(int slot) {
    if (!g_cmp.statRb || !g_hdr.active) return;
    uint8_t *m = nullptr;
    D3D12_RANGE rr = {(SIZE_T)(slot % 3) * 256, (SIZE_T)(slot % 3) * 256 + 32};
    if (FAILED(g_cmp.statRb->Map(0, &rr, (void **)&m)) || !m) return;
    const uint8_t *b = m + (slot % 3) * 256;
    float k; memcpy(&k, b + 8, 4);
    uint32_t n; memcpy(&n, b + 16, 4);
    D3D12_RANGE nr = {0, 0};
    g_cmp.statRb->Unmap(0, &nr);
    if (n) { g_hdr.lastK = k; g_hdr.lastN = n; }
}

// ---------------------------------------------------------------- 켜고 끄기 (넘기기 잠금 안, PresentCore 가 30프레임마다 + 요청 때)
static HRESULT RealRebuffer(Proxy *p, const char *why);
static void WaitIdle12();
static const DXGI_COLOR_SPACE_TYPE kCsHdr = DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020, kCsSdr = DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
static bool HdrActive() { return g_hdr.active; }
static ID3D12Resource *HdrHudReady() { return g_hdr.active && g_hdr.hudFrameOk ? g_hdr.hud12 : nullptr; }
// HDR 표시 정보(최대 밝기) — 모니터·드라이버가 넘치는 밝기를 누르는 기준
static void HdrSendMeta(Proxy *p) {
    IDXGISwapChain4 *s4 = nullptr;
    if (FAILED(Hooked(p)->QueryInterface(__uuidof(IDXGISwapChain4), (void **)&s4)) || !s4) return;
    DXGI_HDR_METADATA_HDR10 md = {};
    md.RedPrimary[0] = 35400; md.RedPrimary[1] = 14600; md.GreenPrimary[0] = 8500; md.GreenPrimary[1] = 39850;
    md.BluePrimary[0] = 6550; md.BluePrimary[1] = 2300; md.WhitePoint[0] = 15635; md.WhitePoint[1] = 16450;
    md.MaxMasteringLuminance = (UINT)g_hdr.peakNits; md.MinMasteringLuminance = 1;
    md.MaxContentLightLevel = (UINT16)g_hdr.peakNits; md.MaxFrameAverageLightLevel = (UINT16)std::min(g_hdr.peakNits, g_hdr.sceneNits * 1.5f);
    HRESULT hr = s4->SetHDRMetaData(DXGI_HDR_METADATA_TYPE_HDR10, sizeof(md), &md);
    s4->Release();
    g_hdr.metaPeak = g_hdr.peakNits;
    static int n = 0;
    if (n++ < 6) LOG("HDR 표시 정보: 최대 %.0f nit → %s", g_hdr.peakNits, HrStr(hr).c_str());
}
// 화면판 버퍼를 다시 잡은 뒤(크기·전체 화면): HDR 이면 글자 없는 화면 크기·색 공간을 맞춤 (부르는 쪽이 GPU 를 다 기다린 뒤)
static void HdrAfterResize(Proxy *p) {
    if (!g_hdr.active || !p || !p->real) return;
    HdrEnsureHud(p->outW, p->outH);
    Hooked(p)->SetColorSpace1(kCsHdr);
}
static void HdrCheck(Proxy *p) {
    if (!p || p->mode != 1 || !p->real) return;
    if (g_hdr.srcStale) { WaitIdle12(); HdrResetSource("톤맵 그림판이 바뀜"); }
    bool want = g_hdrWant.load() == 1;
    static bool lastWant = false;
    if (want && (!g_hdr.dispChecked || !lastWant || g_hdrRecheck.load() == 2)) HdrQueryDisplay(p->hwnd);
    lastWant = want;
    HdrUpdateLevels();
    if (!want) g_hdr.broken = false;
    bool on = want && g_hdr.displayHdr && !g_hdr.broken && HdrInit();
    if (on == g_hdr.active) {
        if (on && fabsf(g_hdr.metaPeak - g_hdr.peakNits) > 1) HdrSendMeta(p);
        return;
    }
    if (g_hdr.sdrFmt == DXGI_FORMAT_UNKNOWN || (!g_hdr.active && p->realFmt != DXGI_FORMAT_R10G10B10A2_UNORM)) g_hdr.sdrFmt = p->realFmt;
    IDXGISwapChain3 *sc = Hooked(p);
    if (on) {
        UINT sup = 0;
        p->real->CheckColorSpaceSupport(kCsHdr, &sup);
        if (!(sup & DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT)) {
            static int n = 0;
            if (n++ < 3) LOG("HDR 못 켬: 화면판이 HDR10 색 공간을 지원 안 함 (지원 0x%x)", sup);
            g_hdr.switchFail++;
            g_hdr.broken = true;
            return;
        }
        WaitIdle12();
        if (!HdrEnsureHud(p->outW ? p->outW : p->desc.BufferDesc.Width, p->outH ? p->outH : p->desc.BufferDesc.Height)) { g_hdr.switchFail++; g_hdr.broken = true; return; }
    }
    DXGI_FORMAT old = p->realFmt;
    p->realFmt = on ? DXGI_FORMAT_R10G10B10A2_UNORM : g_hdr.sdrFmt;
    g_fgBlock = 1;
    HRESULT hr = RealRebuffer(p, on ? "HDR 켬" : "HDR 끔");
    HRESULT hc = S_OK;
    if (SUCCEEDED(hr)) hc = sc->SetColorSpace1(on ? kCsHdr : kCsSdr);
    g_fgBlock = 0;
    if (FAILED(hr) || FAILED(hc)) {
        p->realFmt = old;
        RealRebuffer(p, "HDR 바꾸기 실패 → 되돌림");
        sc->SetColorSpace1(old == DXGI_FORMAT_R10G10B10A2_UNORM ? kCsHdr : kCsSdr);
        g_hdr.switchFail++;
        if (on) g_hdr.broken = true;
        g_hdr.lastSwitch = Fmt("%s 실패 (버퍼 %s, 색 공간 %s)", on ? "켜기" : "끄기", HrStr(hr).c_str(), HrStr(hc).c_str());
        LOG("HDR %s", g_hdr.lastSwitch.c_str());
        return;
    }
    if (on) HdrEnsureHud(p->outW, p->outH);   // 버퍼를 다시 잡으며 크기가 바뀌었을 수 있음 (GPU 는 RealRebuffer 가 다 기다림)
    g_hdr.active = on;
    g_hdr.switches++;
    g_hdr.hudFrameOk = false;
    if (!on) g_hdr.copyFrame = 0;
    if (on) HdrSendMeta(p);
    g_hdr.lastSwitch = Fmt("%s → 형식 %d, 색 공간 %d, 글자 %.0f / 장면 %.0f / 최대 %.0f nit, 곡선 %s", on ? "켬" : "끔", (int)p->realFmt, (int)(on ? kCsHdr : kCsSdr),
                           g_hdr.uiNits, g_hdr.sceneNits, g_hdr.peakNits, g_hdrGamma.load() ? "sRGB" : "감마 2.2");
    LOG("HDR %s", g_hdr.lastSwitch.c_str());
}
// 넘기기 때 HDR 합치기가 안 되면: 다음 확인에서 끔
static void HdrMarkBroken(const char *why) {
    g_hdr.composeFail++;
    if (!g_hdr.broken) LOG("HDR 합치기 실패 (%s) → HDR 끔", why);
    g_hdr.broken = true;
    g_hdrRecheck = 1;
}
static std::string HdrStatStr() {
    return Fmt("HDR: 모니터 %s(%s), 지금 %s, 바꿈 %llu번 / 실패 %llu, 합치기 %llu(원본 써서 %llu, 메뉴 등 %llu, 실패 %llu), 원본 복사 %llu, 원본 %s%s, 비율 log2 %.2f(점 %u), 글자 %.0f / 장면 %.0f / 최대 %.0f nit",
               g_hdr.displayHdr ? "HDR" : "SDR", g_hdr.dispWhy.c_str(), g_hdr.active ? "켬" : "끔", (unsigned long long)g_hdr.switches,
               (unsigned long long)g_hdr.switchFail, (unsigned long long)g_hdr.composed, (unsigned long long)g_hdr.withG, (unsigned long long)g_hdr.noHud,
               (unsigned long long)g_hdr.composeFail, (unsigned long long)g_hdr.copies,
               g_hdr.copy12 ? Fmt("%ux%u 형식%d", g_hdr.sw, g_hdr.sh, (int)g_hdr.sfmt).c_str() : "못 찾음",
               g_hdr.srcFailed ? (" — " + g_hdr.srcWhy).c_str() : "", g_hdr.lastK, g_hdr.lastN, g_hdr.uiNits, g_hdr.sceneNits, g_hdr.peakNits) +
           Fmt(" | 진짜 HDR: 설정 %s·세기 %d, 합치기 %s, 셰이더 %s(지문 %016llx), 그림 %ux%u, 그림 %llu번 / 못 그림 %llu(%s), 합치기에 씀 %llu",
               g_hdrReal.load() ? "켬" : "끔", g_hdrPop.load(), g_cmp.realOk ? "됨" : (g_cmp.hdrTried ? ("안 됨 " + g_cmp.realWhy.substr(0, 160)).c_str() : "아직"), g_rh.ok ? "준비" : (g_rh.tried ? ("실패 " + g_rh.why).c_str() : "아직"),
               (unsigned long long)g_rh.lastHash, g_rh.w, g_rh.h, (unsigned long long)g_rh.drawn, (unsigned long long)g_rh.skipped,
               g_rh.skipWhy.empty() ? "-" : g_rh.skipWhy.c_str(), (unsigned long long)g_hdr.withReal);
}
// 배너 점(BGRA8 sRGB) → HDR10 32비트 (글자 밝기)
static uint32_t HdrPackPixel(uint32_t bgra) {
    auto lin = [](float c) { return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f); };
    float b = lin((bgra & 0xFF) / 255.0f), g = lin(((bgra >> 8) & 0xFF) / 255.0f), r = lin(((bgra >> 16) & 0xFF) / 255.0f);
    float n = g_hdr.uiNits;
    float R = (0.627404f * r + 0.329283f * g + 0.043313f * b) * n, G = (0.069097f * r + 0.919540f * g + 0.011362f * b) * n,
          B = (0.016391f * r + 0.088013f * g + 0.895595f * b) * n;
    auto pq = [](float nits) {
        float L = powf(std::min(std::max(nits / 10000.0f, 0.0f), 1.0f), 0.1593017578125f);
        return powf((0.8359375f + 18.8515625f * L) / (1.0f + 18.6875f * L), 78.84375f);
    };
    uint32_t R10 = (uint32_t)(pq(R) * 1023.0f + 0.5f), G10 = (uint32_t)(pq(G) * 1023.0f + 0.5f), B10 = (uint32_t)(pq(B) * 1023.0f + 0.5f);
    return R10 | (G10 << 10) | (B10 << 20) | (3u << 30);
}
// HDR10 32비트 → nit (BT.709 휘도 근사: BT.2020 휘도 계수)
static float HdrPixelNits(uint32_t v) {
    auto ipq = [](float e) {
        float p = powf(std::max(e, 0.0f), 1.0f / 78.84375f);
        float L = powf(std::max(p - 0.8359375f, 0.0f) / (18.8515625f - 18.6875f * p), 1.0f / 0.1593017578125f);
        return L * 10000.0f;
    };
    float R = ipq((v & 1023) / 1023.0f), G = ipq(((v >> 10) & 1023) / 1023.0f), B = ipq(((v >> 20) & 1023) / 1023.0f);
    return 0.2627f * R + 0.6780f * G + 0.0593f * B;
}
