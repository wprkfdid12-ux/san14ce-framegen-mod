// ======================================================================================
// 8단계 — DLSS 업스케일·DLAA  — fg.inc 끝에서 포함됨
//
//  방식 (S8-R2, 2026-11-28 — R1 시험 뒤 바꿈)
//  · 게임은 게임 설정 해상도(R) 그대로 3D·글자를 그림 — 게임 그리기 순서·셰이더는 안 건드림
//  · 진짜 화면판(DX12)은 게임 창 안쪽 크기(O, 전체 화면이면 모니터 4K)로 만듦
//  · 넘기기 때 DX12 에서: 3D 합치기 직후 복사해 둔 글자 없는 화면(R) → DLSS → O
//    그다음 합치기 그리기: 글자·메뉴가 있는 자리(글자 없는 화면과 최종 화면이 다른 곳)는 게임 최종 화면(R)을 부드럽게(캣멀-롬) 키워 올림
//    (R1 은 글자를 O 판에 다시 그리게 했는데, 게임이 글자 그림을 점 찍듯 읽어 1.5배에서 계단이 생김 → 버림)
//  · 미세 흔들기: 카메라 행렬(카메라 버퍼 + 물체별 버퍼의 같은 행렬 사본)을 점 하나 미만 옮김 — 3D 합치기 전까지만
//    (R1 의 화면 영역 옮기기는 d3d11 이 Draw 칸을 프레임마다 바꿔 써서 일부 그리기를 놓침 → 버림)
//  · 그림 고르는 기준(밉): 3D 패스에서만 샘플러 기준을 log2(R/O) 만큼 낮춤
//  · R = O 이면 DLAA (켜 둘 때만)
// ======================================================================================

static DXGI_FORMAT TypelessOf(DXGI_FORMAT f) {
    switch (f) {
    case DXGI_FORMAT_B8G8R8A8_UNORM: case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: case DXGI_FORMAT_B8G8R8A8_TYPELESS: return DXGI_FORMAT_B8G8R8A8_TYPELESS;
    case DXGI_FORMAT_R8G8B8A8_UNORM: case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_TYPELESS;
    case DXGI_FORMAT_R10G10B10A2_UNORM: case DXGI_FORMAT_R10G10B10A2_TYPELESS: return DXGI_FORMAT_R10G10B10A2_TYPELESS;
    case DXGI_FORMAT_R16G16B16A16_FLOAT: case DXGI_FORMAT_R16G16B16A16_TYPELESS: return DXGI_FORMAT_R16G16B16A16_TYPELESS;
    default: return f;
    }
}
static bool IsSrgb(DXGI_FORMAT f) { return f == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB || f == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB; }
static DXGI_FORMAT SrgbOf(DXGI_FORMAT f) {
    if (f == DXGI_FORMAT_B8G8R8A8_UNORM) return DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    if (f == DXGI_FORMAT_R8G8B8A8_UNORM) return DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    return f;
}

// ---------------------------------------------------------------- 스트림라인 DLSS 함수
static void SrAfterSlAttach(const sl::AdapterInfo &ai) {
    g_sr.loaded = g_srLoadedFlag;
    if (!g_sr.loaded) { g_sr.why = "sl.dlss.dll 없음"; return; }
    sl::Result r = g_sl.isSupported(sl::kFeatureDLSS, ai);
    g_sr.supported = r == sl::Result::eOk;
    if (!g_sr.supported) g_sr.why = Fmt("지원 안 함 (코드 %d)", (int)r);
    void *f = nullptr;
    if (g_sl.getFn(sl::kFeatureDLSS, "slDLSSGetOptimalSettings", f) == sl::Result::eOk) g_sra.getOpt = (PFun_slDLSSGetOptimalSettings *)f;
    f = nullptr;
    if (g_sl.getFn(sl::kFeatureDLSS, "slDLSSSetOptions", f) == sl::Result::eOk) g_sra.setOpt = (PFun_slDLSSSetOptions *)f;
    f = nullptr;
    if (g_sl.getFn(sl::kFeatureDLSS, "slDLSSGetState", f) == sl::Result::eOk) g_sra.getState = (PFun_slDLSSGetState *)f;
    g_sra.evaluate = (PFun_slEvaluateFeature *)GetProcAddress(g_sl.mod, "slEvaluateFeature");
    g_sra.freeRes = (PFun_slFreeResources *)GetProcAddress(g_sl.mod, "slFreeResources");
    if (g_sr.supported && (!g_sra.getOpt || !g_sra.setOpt || !g_sra.evaluate)) { g_sr.supported = false; g_sr.why = "DLSS 함수가 모자람"; }
    LOG("DLSS 업스케일 지원=%d %s (함수: 최적=%d 설정=%d 실행=%d)", g_sr.supported, g_sr.why.c_str(), !!g_sra.getOpt, !!g_sra.setOpt, !!g_sra.evaluate);
}

// ---------------------------------------------------------------- 출력 크기 정하기
//  창 안쪽이 게임 그림(R)보다 크고(5% 넘게) 가로세로 비율이 같으면 그 크기(O)로 내보냄. 최소화 중이면 지금 값 유지.
static bool ComposeInit();
static const char *ComposeWhy();
static void SrDecideOut(Proxy *p, UINT &ow, UINT &oh) {
    UINT rw = p->desc.BufferDesc.Width, rh = p->desc.BufferDesc.Height;
    ow = rw; oh = rh;
    if (g_srOff || !g_sr.supported || !rw || !rh) return;
    if (!ComposeInit()) {   // 키워 합치는 그리기를 못 만들면 키우지 않음 (지금처럼 게임 크기 화면판)
        static bool logged = false;
        if (!logged) { logged = true; LOG("합치기 그리기 준비 실패 (%s) → 출력은 게임 해상도 그대로", ComposeWhy()); }
        return;
    }
    if (IsIconic(p->hwnd)) { if (p->outW && p->outH) { ow = p->outW; oh = p->outH; } return; }
    RECT c = {};
    if (!GetClientRect(p->hwnd, &c)) return;
    UINT cw = (UINT)(c.right - c.left), ch = (UINT)(c.bottom - c.top);
    if (!cw || !ch) return;
    if ((uint64_t)cw * 100 < (uint64_t)rw * 105 || (uint64_t)ch * 100 < (uint64_t)rh * 105) return;
    if (cw > rw * 3 + 8 || ch > rh * 3 + 8) return;
    double ar = (double)cw / ch, br = (double)rw / rh;
    if (fabs(ar - br) > br * 0.02) return;
    ow = cw; oh = ch;
}
static const char *SrModeKo(sl::DLSSMode m) {
    switch (m) {
    case sl::DLSSMode::eDLAA: return "DLAA";
    case sl::DLSSMode::eMaxQuality: return "품질";
    case sl::DLSSMode::eBalanced: return "균형";
    case sl::DLSSMode::eMaxPerformance: return "성능";
    case sl::DLSSMode::eUltraPerformance: return "최대 성능";
    case sl::DLSSMode::eUltraQuality: return "최고 품질";
    default: return "끔";
    }
}
// R·O 에 맞는 DLSS 단계 고르기 (게임 해상도가 단계를 정함)
static void SrPickMode() {
    g_sr.mode = sl::DLSSMode::eOff;
    g_sr.modeName = "끔";
    g_sr.optW = g_sr.optH = 0;
    if (!g_sr.supported || !g_sr.rw || !g_sr.ow) return;
    if (!g_sr.upscale) {
        if (g_srDlaaWant.load()) { g_sr.mode = sl::DLSSMode::eDLAA; g_sr.modeName = "DLAA"; g_sr.optW = g_sr.rw; g_sr.optH = g_sr.rh; }
        return;
    }
    static const sl::DLSSMode ms[] = {sl::DLSSMode::eMaxQuality, sl::DLSSMode::eBalanced, sl::DLSSMode::eMaxPerformance,
                                      sl::DLSSMode::eUltraPerformance, sl::DLSSMode::eUltraQuality};
    double bestD = 1e18;
    std::string tab;
    for (auto m : ms) {
        sl::DLSSOptions o{};
        o.mode = m; o.outputWidth = g_sr.ow; o.outputHeight = g_sr.oh;
        sl::DLSSOptimalSettings s{};
        if (g_sra.getOpt(o, s) != sl::Result::eOk || !s.optimalRenderWidth) continue;
        bool hasRange = s.renderWidthMax > 0;
        bool in = !hasRange || (g_sr.rw >= s.renderWidthMin && g_sr.rw <= s.renderWidthMax && g_sr.rh >= s.renderHeightMin && g_sr.rh <= s.renderHeightMax);
        double d = fabs((double)s.optimalRenderWidth - g_sr.rw) + fabs((double)s.optimalRenderHeight - g_sr.rh);
        tab += Fmt(" %s=%ux%u(%ux%u~%ux%u)", SrModeKo(m), s.optimalRenderWidth, s.optimalRenderHeight, s.renderWidthMin, s.renderHeightMin, s.renderWidthMax,
                   s.renderHeightMax);
        if ((in || !hasRange) && d < bestD) { bestD = d; g_sr.mode = m; g_sr.optW = s.optimalRenderWidth; g_sr.optH = s.optimalRenderHeight; }
    }
    g_sr.modeName = SrModeKo(g_sr.mode);
    LOG("DLSS 단계 고르기: 게임 %ux%u → 출력 %ux%u, 고른 단계 %s (단계별 권장%s)", g_sr.rw, g_sr.rh, g_sr.ow, g_sr.oh, g_sr.modeName.c_str(), tab.c_str());
}


// ---------------------------------------------------------------- 그림 고르는 기준(밉) 낮춘 샘플러 (3D 패스만)
struct SmpPair { ID3D11SamplerState *g, *o; };
static std::vector<SmpPair> g_smp;
static ID3D11SamplerState *SmpOrig(ID3D11SamplerState *s) {
    if (!s) return s;
    for (auto &e : g_smp) if (e.o == s && e.o != e.g) return e.g;
    return s;
}
static ID3D11SamplerState *SmpBiased(ID3D11SamplerState *s) {
    if (!s) return s;
    for (auto &e : g_smp) if (e.g == s) return e.o;
    D3D11_SAMPLER_DESC d;
    s->GetDesc(&d);
    UINT f = (UINT)d.Filter;
    bool elig = ((f & 0x1) || (f & 0x40)) && !(f & 0x80) && f < 0x100 && d.MaxLOD > d.MinLOD;
    ID3D11SamplerState *o = s;
    if (elig && g_smp.size() < 512) {
        d.MipLODBias = std::max(-16.f, std::min(15.99f, d.MipLODBias + g_sr.bias));
        ID3D11SamplerState *n = nullptr;
        if (SUCCEEDED(g_L.dev->CreateSamplerState(&d, &n)) && n) { o = n; g_sr.smpClones++; }
    }
    g_smp.push_back({s, o});
    return o;
}
static void SmpDrop() {
    for (auto &e : g_smp) if (e.o && e.o != e.g) e.o->Release();
    g_smp.clear();
}
static void STDMETHODCALLTYPE Hk_PSSetSamplers(ID3D11DeviceContext *c, UINT start, UINT n, ID3D11SamplerState *const *s) {
    if (c == g_L.imm && g_smpMode && n <= 16 && s) {
        ID3D11SamplerState *t[16];
        for (UINT i = 0; i < n; i++) t[i] = SmpBiased(SmpOrig(s[i]));
        o_PSSetSamplers(c, start, n, t);
        return;
    }
    o_PSSetSamplers(c, start, n, s);
}
static void SrSmpMode(ID3D11DeviceContext *c, int want) {
    ID3D11SamplerState *cur[16] = {}, *t[16];
    c->PSGetSamplers(0, 16, cur);
    for (int i = 0; i < 16; i++) t[i] = want ? SmpBiased(SmpOrig(cur[i])) : SmpOrig(cur[i]);
    o_PSSetSamplers(c, 0, 16, t);
    for (int i = 0; i < 16; i++) SafeRel(cur[i]);
    g_smpMode = want;
    g_sr.smpSwitch++;
}
// 묶기가 바뀐 뒤: 3D 패스(장면 깊이 묶임, 합치기 전)면 밉 낮춘 샘플러로
static void SrAfterOM(ID3D11DeviceContext *c) {
    int sm = (g_sr.armed && g_srBiasWant.load() && g_sr.bias < -0.01f && g_fg.curDsvScene && !g_fg.hudDone) ? 1 : 0;
    if (sm != g_smpMode) SrSmpMode(c, sm);
}
static void SrEndFrame(ID3D11DeviceContext *c) {
    if (g_smpMode) SrSmpMode(c, 0);
}

// ---------------------------------------------------------------- 카메라 행렬 흔들기 (상수 버퍼 그림자)
//  카메라 버퍼(80B)·물체별 버퍼(160·272B)를 WRITE_DISCARD 로 열면 게임에는 우리 메모리를 주고, 닫을 때 앞 64바이트가
//  이번 카메라 행렬과 같으면 흔든 행렬로 바꿔서 진짜 버퍼에 복사 (게임이 쓰는 값을 GPU 메모리에서 다시 읽지 않음)
struct CbShadow { ID3D11Resource *r; void *real; UINT size; bool on; };
static CbShadow g_cbs[8];
alignas(16) static uint8_t g_cbBuf[8][288];
static bool g_jitApplied = false;   // 이번 프레임에 흔든 행렬을 실제로 넣었는지
static void SrUpdateJit() {
    g_sr.jitReady = false;
    if (!g_sr.vpOk || !g_fg.orientDecided || !g_sr.rw || !g_sr.rh) return;
    if (!(g_sr.armed && g_srJitWant.load() && (g_sr.vx != 0 || g_sr.vy != 0))) return;
    float ax = 2.0f * g_sr.vx / g_sr.rw, ay = -2.0f * g_sr.vy / g_sr.rh;
    memcpy(g_sr.vpJit, g_sr.vpCur, sizeof(g_sr.vpJit));
    float *m = g_sr.vpJit;
    for (int r = 0; r < 4; r++) {
        if (!g_fg.transposed) { m[r * 4 + 0] += ax * m[r * 4 + 3]; m[r * 4 + 1] += ay * m[r * 4 + 3]; }
        else { m[0 * 4 + r] += ax * m[3 * 4 + r]; m[1 * 4 + r] += ay * m[3 * 4 + r]; }
    }
    g_sr.jitReady = true;
}
// Map 뒤 (fg.inc 의 Hk_Map 이 부름)
static void SrCbMap(ID3D11Resource *r, D3D11_MAP t, D3D11_MAPPED_SUBRESOURCE *m) {
    if (!g_sr.jitReady || g_fg.hudDone || t != D3D11_MAP_WRITE_DISCARD || !m || !m->pData) return;
    D3D11_RESOURCE_DIMENSION dim = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    r->GetType(&dim);
    if (dim != D3D11_RESOURCE_DIMENSION_BUFFER) return;
    D3D11_BUFFER_DESC bd;
    static_cast<ID3D11Buffer *>(r)->GetDesc(&bd);
    if (!(bd.BindFlags & D3D11_BIND_CONSTANT_BUFFER)) return;
    if (bd.ByteWidth != 80 && bd.ByteWidth != 160 && bd.ByteWidth != 272) { g_sr.cbOtherSize++; return; }
    for (int i = 0; i < 8; i++) {
        if (g_cbs[i].on) continue;
        g_cbs[i] = {r, m->pData, bd.ByteWidth, true};
        m->pData = g_cbBuf[i];
        g_sr.cbShadow++;
        return;
    }
}
// Unmap 앞: 그림자 칸 (없으면 -1)
static int SrCbFind(ID3D11Resource *r) {
    for (int i = 0; i < 8; i++) if (g_cbs[i].on && g_cbs[i].r == r) return i;
    return -1;
}
static void SrCbFinish(int i, bool isCam) {
    CbShadow &s = g_cbs[i];
    uint8_t *b = g_cbBuf[i];
    if (g_sr.jitReady && s.size >= 64 && memcmp(b, g_sr.vpCur, 64) == 0) {
        memcpy(b, g_sr.vpJit, 64);
        g_jitApplied = true;
        if (isCam) g_sr.cbPatchedCam++; else g_sr.cbPatched++;
    }
    memcpy(s.real, b, s.size);
    s.on = false;
}
// 카메라 버퍼 값이 확인될 때 (fg.inc Hk_Unmap): 이번 카메라 행렬로 흔든 행렬 다시 계산
static void SrCamUpdated(const float *v) {
    memcpy(g_sr.vpCur, v, sizeof(g_sr.vpCur));
    g_sr.vpOk = true;
    SrUpdateJit();
}

// ---------------------------------------------------------------- DX12 합치기 (DLSS 3D + 게임 글자·메뉴)
static const char kComposeHlsl[] =
    // 상수 16개: 12개는 8단계 그대로 + 9단계 HDR (글자 밝기·장면 밝기·최대 밝기 nit, 표시: 1=게임 HDR 원본 있음, 2=글자 없는 화면 바름, 4=sRGB 곡선, 8=진짜 HDR 비율)
    "cbuffer C : register(b0) { float2 outInv; float2 inSize; float2 inInv; float mode; float sharp; float fLinear; float t0; float t1; float encOut;\n"
    "                          float uiNits; float sceneNits; float peakNits; float flags; };\n"
    "Texture2D<float4> D : register(t0);\n"   // DLSS 결과 (O, UNORM 보기 = sRGB 부호 값)
    "Texture2D<float4> F : register(t1);\n"   // 게임 최종 화면 (R, 글자 포함)
    "Texture2D<float4> H : register(t2);\n"   // 글자 없는 화면 (R, UNORM 보기 = sRGB 부호 값)
    "Texture2D<float4> G : register(t3);\n"   // 9단계: 톤맵 전 게임 HDR 그림 (R, 직선 값) / R5 진짜 HDR: 색마다 HDR÷SDR 비율 + a = 게임 SDR 밝기
    "ByteAddressBuffer ST : register(t4);\n"  // 9단계: 장면 밝기 비율(log2) 다듬은 값 (8번째 바이트)
    "SamplerState S : register(s0);\n"
    "float3 ToLin(float3 c) { c = saturate(c); return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4); }\n"
    "float3 ToEnc(float3 c) { c = saturate(c); return c <= 0.0031308 ? c * 12.92 : 1.055 * pow(c, 1.0 / 2.4) - 0.055; }\n"
    "float4 Out(float3 c) { return float4(encOut > 0.5 ? ToEnc(c) : c, 1); }\n"   // FSR 화면판: sRGB 보기 대신 직접 부호화
    "float3 CatRomT(Texture2D<float4> T, float2 uv) {\n"
    "  float2 sp = uv * inSize; float2 t1p = floor(sp - 0.5) + 0.5; float2 f = sp - t1p;\n"
    "  float2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f)); float2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);\n"
    "  float2 w2 = f * (0.5 + f * (2.0 - 1.5 * f)); float2 w3 = f * f * (-0.5 + 0.5 * f);\n"
    "  float2 w12 = w1 + w2; float2 o12 = w2 / w12;\n"
    "  float2 c0 = (t1p - 1.0) * inInv, c3 = (t1p + 2.0) * inInv, c12 = (t1p + o12) * inInv;\n"
    "  float3 r = T.SampleLevel(S, float2(c0.x, c0.y), 0).rgb * (w0.x * w0.y);\n"
    "  r += T.SampleLevel(S, float2(c12.x, c0.y), 0).rgb * (w12.x * w0.y);\n"
    "  r += T.SampleLevel(S, float2(c3.x, c0.y), 0).rgb * (w3.x * w0.y);\n"
    "  r += T.SampleLevel(S, float2(c0.x, c12.y), 0).rgb * (w0.x * w12.y);\n"
    "  r += T.SampleLevel(S, float2(c12.x, c12.y), 0).rgb * (w12.x * w12.y);\n"
    "  r += T.SampleLevel(S, float2(c3.x, c12.y), 0).rgb * (w3.x * w12.y);\n"
    "  r += T.SampleLevel(S, float2(c0.x, c3.y), 0).rgb * (w0.x * w3.y);\n"
    "  r += T.SampleLevel(S, float2(c12.x, c3.y), 0).rgb * (w12.x * w3.y);\n"
    "  r += T.SampleLevel(S, float2(c3.x, c3.y), 0).rgb * (w3.x * w3.y);\n"
    "  return max(r, 0);\n"
    "}\n"
    // 글자 자리 판정: 게임 그림 점 하나에서 최종 화면과 글자 없는 화면이 다르면 1 (같은 부호 공간에서 비교, 거르기 없이)
    "float UiM(int2 q) {\n"
    "  q = clamp(q, int2(0, 0), int2(inSize) - 1);\n"
    "  float3 fb = F.Load(int3(q, 0)).rgb; if (fLinear > 0.5) fb = ToEnc(fb);\n"
    "  float3 dd = abs(fb - H.Load(int3(q, 0)).rgb);\n"
    "  return saturate((max(max(dd.r, dd.g), dd.b) - t0) / (t1 - t0));\n"
    "}\n"
    "float UiMask(float2 uv) {\n"
    "  float2 sp = uv * inSize - 0.5; int2 i0 = int2(floor(sp)); float2 fr = sp - floor(sp);\n"
    "  return lerp(lerp(UiM(i0), UiM(i0 + int2(1, 0)), fr.x), lerp(UiM(i0 + int2(0, 1)), UiM(i0 + int2(1, 1)), fr.x), fr.y);\n"
    "}\n"
    "float3 DlssCas(int2 p) {\n"
    "  float3 e = D.Load(int3(p, 0)).rgb;\n"
    "  if (sharp > 0) {\n"
    "    int2 mx = int2(1.0 / outInv) - 1;\n"
    "    float3 b = D.Load(int3(clamp(p + int2(0, -1), int2(0, 0), mx), 0)).rgb;\n"
    "    float3 d = D.Load(int3(clamp(p + int2(-1, 0), int2(0, 0), mx), 0)).rgb;\n"
    "    float3 g = D.Load(int3(clamp(p + int2(1, 0), int2(0, 0), mx), 0)).rgb;\n"
    "    float3 h = D.Load(int3(clamp(p + int2(0, 1), int2(0, 0), mx), 0)).rgb;\n"
    "    float3 mn = min(min(min(d, e), min(g, b)), h), mxv = max(max(max(d, e), max(g, b)), h);\n"
    "    float3 amp = sqrt(saturate(min(mn, 2.0 - mxv) / max(mxv, 1e-5)));\n"
    "    float3 w = amp * (-1.0 / lerp(8.0, 5.0, saturate(sharp)));\n"
    "    e = saturate((b * w + d * w + g * w + h * w + e) / (1.0 + 4.0 * w));\n"
    "  }\n"
    "  return e;\n"
    "}\n"
    "void VS(uint id : SV_VertexID, out float4 pos : SV_Position) {\n"
    "  float2 uv = float2((id << 1) & 2, id & 2);\n"
    "  pos = float4(uv.x * 2 - 1, 1 - uv.y * 2, 0, 1);\n"
    "}\n"
    "float4 PS(float4 pos : SV_Position) : SV_Target {\n"
    "  float2 uv = pos.xy * outInv;\n"
    "  float3 f = CatRomT(F, uv);\n"
    "  float3 fLin = fLinear > 0.5 ? f : ToLin(f);\n"
    "  if (mode < 0.5) return Out(fLin);\n"
    "  float m = UiMask(uv);\n"
    "  float3 e = DlssCas(int2(pos.xy));\n"
    "  return Out(lerp(ToLin(e), fLin, m));\n"
    "}\n"
    // ---- 9단계 HDR: 출력 = HDR10 (BT.2020 + PQ), 두 장 = 최종 화면 / 글자 없는 화면(프레임 생성용)
    "float Lum(float3 c) { return dot(c, float3(0.2126, 0.7152, 0.0722)); }\n"
    "float3 PQ(float3 nits) { float3 L = pow(saturate(nits / 10000.0), 0.1593017578125); return pow((0.8359375 + 18.8515625 * L) / (1.0 + 18.6875 * L), 78.84375); }\n"
    "float3 Enc2020(float3 n709) {\n"
    "  float3 n = float3(dot(n709, float3(0.627404, 0.329283, 0.043313)), dot(n709, float3(0.069097, 0.919540, 0.011362)), dot(n709, float3(0.016391, 0.088013, 0.895595)));\n"
    "  return PQ(max(n, 0));\n"
    "}\n"
    // 장면 밝게 펴기: 색(게임 색보정)은 SDR 그대로, 밝기만. 게임 HDR 원본이 있으면 SDR 하얀색 근처에서 원본이 더 밝은 곳만 올림,
    // 없으면 하얀색 근처를 부드럽게 펴는 곡선. 끝으로 최대 밝기 앞에서 부드럽게 눌러 하얗게 뭉개지지 않게 함
    "float3 Expand(float3 c, float2 uv) {\n"
    "  float Y = Lum(c);\n"
    "  float Yt = Y;\n"
    "  uint fl = (uint)flags;\n"
    "  if (fl & 1) {\n"
    "    float2 o = 0.5 * inInv;\n"
    "    float3 g = 0.25 * (G.SampleLevel(S, uv + float2(-o.x, -o.y), 0).rgb + G.SampleLevel(S, uv + float2(o.x, -o.y), 0).rgb +\n"
    "                       G.SampleLevel(S, uv + float2(-o.x, o.y), 0).rgb + G.SampleLevel(S, uv + float2(o.x, o.y), 0).rgb);\n"
    "    float k = exp2(asfloat(ST.Load(8)));\n"
    "    float Yg = Lum(max(g, 0)) * k;\n"
    "    Yt = lerp(Y, max(Y, Yg), smoothstep(0.55, 0.9, Y));\n"
    "  } else {\n"
    "    float Yi = Y / max(1.0 - 0.75 * Y, 0.25);\n"
    "    Yt = lerp(Y, Yi, smoothstep(0.6, 1.0, Y));\n"
    "  }\n"
    "  float L = Yt * sceneNits;\n"
    "  float knee = peakNits * 0.7;\n"
    "  if (L > knee) L = knee + (peakNits - knee) * (1.0 - exp(-(L - knee) / max(peakNits - knee, 1.0)));\n"
    "  return Y > 1e-6 ? c * (L / Y) : c * sceneNits;\n"
    "}\n"
    // 9단계 R5 진짜 HDR: 게임 톤맵을 HDR 로 다시 그린 '색마다 HDR÷SDR 비율'(게임 그림 크기)을 DLSS 결과에 곱함.
    // 늘릴 때 둘레 4점을 쓰되, 밝기가 지금 점(DLSS 결과)과 많이 다른 점은 덜 씀 → 밝은 곳 가장자리가 어두운 쪽으로 번져 빛나지 않게
    "#ifdef REAL_HDR\n"   // 컴파일이 안 되면 이 부분만 빼고 다시 (SDR·예전 HDR 은 그대로)
    "float3 Real(float3 c, float3 e, float2 uv) {\n"
    "  float2 gs; G.GetDimensions(gs.x, gs.y);\n"
    "  float2 sp = uv * gs - 0.5; float2 fl0 = floor(sp); float2 fr = sp - fl0; int2 i0 = int2(fl0);\n"
    "  float yd = log2(Lum(ToLin(e)) + 0.01);\n"
    "  float3 acc = 0, accB = 0; float ws = 0;\n"
    "  [unroll] for (int k = 0; k < 4; k++) {\n"
    "    int2 o = int2(k & 1, k >> 1);\n"
    "    float4 t = G.Load(int3(clamp(i0 + o, int2(0, 0), int2(gs) - 1), 0));\n"
    "    float wb = (o.x ? fr.x : 1 - fr.x) * (o.y ? fr.y : 1 - fr.y);\n"
    "    float d = yd - log2(max(t.a, 0) + 0.01);\n"
    "    float w = wb * exp2(-d * d * 3.0);\n"
    "    acc += max(t.rgb, 0) * w; ws += w; accB += max(t.rgb, 0) * wb;\n"
    "  }\n"
    "  float3 r = ws > 1e-3 ? acc / ws : accB;\n"
    "  float3 L = c * r * sceneNits;\n"
    "  float Y = Lum(L);\n"
    "  float knee = peakNits * 0.7;\n"
    "  if (Y > knee) { float Yr = knee + (peakNits - knee) * (1.0 - exp(-(Y - knee) / max(peakNits - knee, 1.0))); L *= Yr / Y; }\n"
    "  float mx = max(max(L.r, L.g), L.b);\n"
    "  if (mx > peakNits) L *= peakNits / mx;\n"   // 한 색 칸만 최대를 넘는 진한 색: 색 그대로 낮춤
    "  return L;\n"
    "}\n"
    "#endif\n"
    // SDR 부호 값 → 직선: 감마 2.2(기본, SDR 모니터에서 보던 어두운 곳 그대로) 또는 sRGB(윈도우가 SDR 을 HDR 에 얹는 방식, 어두운 곳이 조금 뜸)
    "float3 Dec(float3 e) { e = saturate(e); return ((uint)flags & 4) ? ToLin(e) : pow(e, 2.2); }\n"
    "struct HO { float4 c : SV_Target0; float4 h : SV_Target1; };\n"
    "HO PSH(float4 pos : SV_Position) {\n"
    "  float2 uv = pos.xy * outInv;\n"
    "  uint fl = (uint)flags;\n"
    "  float3 ui = CatRomT(F, uv); ui = Dec(fLinear > 0.5 ? ToEnc(ui) : ui);\n"
    "  HO o;\n"
    "  if (!(fl & 2)) { o.c = float4(Enc2020(ui * uiNits), 1); o.h = o.c; return o; }\n"   // 메뉴·불러오기: 전부 글자 밝기
    "  float m = UiMask(uv);\n"
    "  float3 se = mode > 0.5 ? DlssCas(int2(pos.xy)) : CatRomT(H, uv);\n"
    "  float3 sc = Dec(se);\n"
    "  float3 sh;\n"
    "#ifdef REAL_HDR\n"
    "  if (fl & 8) sh = Real(sc, se, uv); else\n"
    "#endif\n"
    "  sh = Expand(sc, uv);\n"
    "  o.c = float4(Enc2020(lerp(sh, ui * uiNits, m)), 1);\n"
    "  o.h = float4(Enc2020(sh), 1);\n"
    "  return o;\n"
    "}\n";
// 9단계: 장면 밝기 비율 — 글자 없는 화면(SDR)과 게임 HDR 원본의 중간 밝기 비율(log2) 평균을 모아 천천히 따라감
static const char kHdrStatHlsl[] =
    "cbuffer C : register(b0) { float2 inSize; float gam; float pad; };\n"
    "Texture2D<float4> H : register(t0);\n"
    "Texture2D<float4> G : register(t1);\n"
    "RWByteAddressBuffer B : register(u0);\n"
    "float3 ToLin(float3 c) { c = saturate(c); return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4); }\n"
    "float Lum(float3 c) { return dot(c, float3(0.2126, 0.7152, 0.0722)); }\n"
    "[numthreads(8, 8, 1)] void CS(uint3 id : SV_DispatchThreadID) {\n"
    "  int2 q = int2(id.xy) * 4 + 2;\n"
    "  if (q.x >= (int)inSize.x || q.y >= (int)inSize.y) return;\n"
    "  float3 e = saturate(H.Load(int3(q, 0)).rgb);\n"
    "  float Y = Lum(gam > 0.5 ? ToLin(e) : pow(e, 2.2));\n"
    "  float Yg = Lum(max(G.Load(int3(q, 0)).rgb, 0));\n"
    "  if (Y > 0.15 && Y < 0.45 && Yg > 1e-6) {\n"
    "    int v = (int)round(clamp(log2(Y / Yg), -30.0, 30.0) * 256.0);\n"
    "    uint o;\n"
    "    B.InterlockedAdd(0, (uint)v, o);\n"
    "    B.InterlockedAdd(4, 1u, o);\n"
    "  }\n"
    "}\n"
    "[numthreads(1, 1, 1)] void CS2(uint3 id : SV_DispatchThreadID) {\n"
    "  int s = asint(B.Load(0)); uint n = B.Load(4);\n"
    "  float cur = asfloat(B.Load(8)); uint init = B.Load(12);\n"
    "  if (n > 200) { float m = (float)s / 256.0 / (float)n; cur = init ? lerp(cur, m, 0.08) : m; init = 1u; }\n"
    "  B.Store(8, asuint(cur)); B.Store(12, init); B.Store(16, n); B.Store(0, 0u); B.Store(4, 0u);\n"
    "}\n";
struct ComposePipe {
    bool ok = false, tried = false;
    std::string why;
    ID3D12RootSignature *rs = nullptr;
    struct { DXGI_FORMAT f; ID3D12PipelineState *pso; } p[4] = {};
    int np = 0;
    ID3DBlob *vs = nullptr, *ps = nullptr, *psh = nullptr;
    ID3D12DescriptorHeap *srvHeap = nullptr, *rtvHeap = nullptr;
    UINT srvInc = 0, rtvInc = 0;
    // 9단계 HDR
    ID3D12PipelineState *hdrPso = nullptr;
    bool realOk = false; std::string realWhy;   // 9단계 R5: 진짜 HDR 합치기 컴파일 됨
    ID3D12RootSignature *statRs = nullptr;
    ID3D12PipelineState *statPso = nullptr, *statPso2 = nullptr;
    ID3D12Resource *statBuf = nullptr, *statRb = nullptr;   // 32바이트 + 읽기 3칸
    bool hdrOk = false, hdrTried = false;
    std::string hdrWhy;
    void *compile = nullptr;
};
static ComposePipe g_cmp;
static const char *ComposeWhy() { return g_cmp.why.c_str(); }
static bool ComposeInit() {
    if (g_cmp.ok) return true;
    if (g_cmp.tried) return false;
    g_cmp.tried = true;
    HMODULE m = LoadLibraryW((std::wstring(g_sysDir) + L"\\d3dcompiler_47.dll").c_str());
    typedef HRESULT(WINAPI * PFN_Compile)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO *, ID3DInclude *, LPCSTR, LPCSTR, UINT, UINT, ID3DBlob **, ID3DBlob **);
    auto comp = m ? (PFN_Compile)GetProcAddress(m, "D3DCompile") : nullptr;
    if (!comp) { g_cmp.why = "D3DCompile 없음"; return false; }
    g_cmp.compile = (void *)comp;
    ID3DBlob *err = nullptr;
    HRESULT hr = comp(kComposeHlsl, sizeof(kComposeHlsl) - 1, "san14_compose", nullptr, nullptr, "VS", "vs_5_0", 1u << 15, 0, &g_cmp.vs, &err);
    if (FAILED(hr)) { g_cmp.why = "합치기 VS 컴파일 실패: " + std::string(err ? (const char *)err->GetBufferPointer() : ""); SafeRel(err); return false; }
    SafeRel(err);
    hr = comp(kComposeHlsl, sizeof(kComposeHlsl) - 1, "san14_compose", nullptr, nullptr, "PS", "ps_5_0", 1u << 15, 0, &g_cmp.ps, &err);
    if (FAILED(hr)) { g_cmp.why = "합치기 PS 컴파일 실패: " + std::string(err ? (const char *)err->GetBufferPointer() : ""); SafeRel(err); return false; }
    SafeRel(err);
    auto ser = (PFN_D3D12_SERIALIZE_ROOT_SIGNATURE)GetProcAddress(GetModuleHandleW((std::wstring(g_sysDir) + L"\\d3d12.dll").c_str()), "D3D12SerializeRootSignature");
    if (!ser) { g_cmp.why = "D3D12SerializeRootSignature 없음"; return false; }
    D3D12_DESCRIPTOR_RANGE rg = {};
    rg.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; rg.NumDescriptors = 4; rg.BaseShaderRegister = 0;
    D3D12_ROOT_PARAMETER pr[3] = {};
    pr[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    pr[0].Constants.ShaderRegister = 0; pr[0].Constants.Num32BitValues = 16;
    pr[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    pr[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    pr[1].DescriptorTable.NumDescriptorRanges = 1; pr[1].DescriptorTable.pDescriptorRanges = &rg;
    pr[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    pr[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;   // 9단계: 장면 밝기 비율 버퍼
    pr[2].Descriptor.ShaderRegister = 4;
    pr[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_STATIC_SAMPLER_DESC ss = {};
    ss.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    ss.AddressU = ss.AddressV = ss.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    ss.MaxLOD = D3D12_FLOAT32_MAX;
    ss.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_ROOT_SIGNATURE_DESC rsd = {};
    rsd.NumParameters = 3; rsd.pParameters = pr; rsd.NumStaticSamplers = 1; rsd.pStaticSamplers = &ss;
    ID3DBlob *rsb = nullptr;
    hr = ser(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &rsb, &err);
    SafeRel(err);
    if (FAILED(hr)) { g_cmp.why = "합치기 루트 서명 실패"; return false; }
    hr = g_L.d12->CreateRootSignature(0, rsb->GetBufferPointer(), rsb->GetBufferSize(), __uuidof(ID3D12RootSignature), (void **)&g_cmp.rs);
    SafeRel(rsb);
    if (FAILED(hr)) { g_cmp.why = "합치기 루트 서명 만들기 실패 " + HrStr(hr); return false; }
    D3D12_DESCRIPTOR_HEAP_DESC hd = {};
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV; hd.NumDescriptors = 24; hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;   // 합치기 3칸×4 + HDR 비율 3칸×3
    if (FAILED(g_L.d12->CreateDescriptorHeap(&hd, __uuidof(ID3D12DescriptorHeap), (void **)&g_cmp.srvHeap))) { g_cmp.why = "합치기 설명자 힙 실패"; return false; }
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV; hd.NumDescriptors = 8; hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;   // 최종 3칸 + HDR 글자 없는 화면 3칸
    if (FAILED(g_L.d12->CreateDescriptorHeap(&hd, __uuidof(ID3D12DescriptorHeap), (void **)&g_cmp.rtvHeap))) { g_cmp.why = "합치기 그림판 힙 실패"; return false; }
    g_cmp.srvInc = g_L.d12->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    g_cmp.rtvInc = g_L.d12->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    {   // 9단계: 장면 밝기 비율 버퍼(32바이트, 처음 0) — SDR 합치기도 루트 SRV 칸을 채워야 해서 늘 만듦
        D3D12_HEAP_PROPERTIES hp = {}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC bd = {};
        bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; bd.Width = 256; bd.Height = 1; bd.DepthOrArraySize = 1; bd.MipLevels = 1;
        bd.SampleDesc.Count = 1; bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR; bd.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        if (FAILED(g_L.d12->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COMMON, nullptr,   // 쉬는 상태 = COMMON (버퍼는 늘 COMMON 으로 만들어짐)
                                                    __uuidof(ID3D12Resource), (void **)&g_cmp.statBuf))) { g_cmp.why = "HDR 비율 버퍼 실패"; return false; }
    }
    g_cmp.ok = true;
    LOG("합치기 그리기 준비 끝 (DLSS 3D + 게임 글자·메뉴, 캣멀-롬 키우기)");
    return true;
}
static ID3D12PipelineState *ComposePso(DXGI_FORMAT f) {
    for (int i = 0; i < g_cmp.np; i++) if (g_cmp.p[i].f == f) return g_cmp.p[i].pso;
    if (g_cmp.np >= 4) return nullptr;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC d = {};
    d.pRootSignature = g_cmp.rs;
    d.VS.pShaderBytecode = g_cmp.vs->GetBufferPointer(); d.VS.BytecodeLength = g_cmp.vs->GetBufferSize();
    d.PS.pShaderBytecode = g_cmp.ps->GetBufferPointer(); d.PS.BytecodeLength = g_cmp.ps->GetBufferSize();
    d.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    d.SampleMask = 0xFFFFFFFF;
    d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    d.RasterizerState.DepthClipEnable = TRUE;
    d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    d.NumRenderTargets = 1;
    d.RTVFormats[0] = f;
    d.SampleDesc.Count = 1;
    ID3D12PipelineState *pso = nullptr;
    HRESULT hr = g_L.d12->CreateGraphicsPipelineState(&d, __uuidof(ID3D12PipelineState), (void **)&pso);
    if (FAILED(hr)) { LOG("합치기 파이프라인(형식%d) 실패 %s", (int)f, HrStr(hr).c_str()); return nullptr; }
    g_cmp.p[g_cmp.np++] = {f, pso};
    return pso;
}
// 넘기기 때: dst(O, 상태 PRESENT) ← sr 이면 DLSS 결과 + 글자 자리는 게임 화면 키움, 아니면 게임 화면을 키움.
// 끝나면 src = COPY_SOURCE, dst = COPY_DEST (PresentB 의 나머지 흐름과 맞춤). slot = 0~2 (넘기기 고리)
static bool SrCompose(ID3D12GraphicsCommandList *L, int slot, ID3D12Resource *src, DXGI_FORMAT srcFmt, ID3D12Resource *dst, DXGI_FORMAT dstUnorm, bool sr) {
    if (!ComposeInit()) return false;
    // 보통 화면판 버퍼는 sRGB 보기 허용 → 직선 값으로 그리면 저절로 부호화. FSR 화면판 버퍼(일반 텍스처)는 형식 그대로 보기 + 셰이더가 부호화
    bool enc = g_bbNoSrgbView;
    DXGI_FORMAT rtvFmt = enc ? dstUnorm : SrgbOf(dstUnorm);
    ID3D12PipelineState *pso = ComposePso(rtvFmt);
    if (!pso) return false;
    D3D12_RESOURCE_DESC sd = src->GetDesc(), dd = dst->GetDesc();
    Bar(L, src, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    if (sr) {
        Bar(L, g_fg.hud12, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        Bar(L, g_sr.out12, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }
    Bar(L, dst, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
    D3D12_CPU_DESCRIPTOR_HANDLE hc = g_cmp.srvHeap->GetCPUDescriptorHandleForHeapStart();
    hc.ptr += (SIZE_T)(slot % 3) * 4 * g_cmp.srvInc;
    D3D12_SHADER_RESOURCE_VIEW_DESC v = {};
    v.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D; v.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; v.Texture2D.MipLevels = 1;
    D3D12_CPU_DESCRIPTOR_HANDLE h0 = hc, h1 = hc, h2 = hc;
    h1.ptr += g_cmp.srvInc; h2.ptr += 2 * g_cmp.srvInc;
    v.Format = sr ? g_sr.outFmt : srcFmt; g_L.d12->CreateShaderResourceView(sr ? g_sr.out12 : src, &v, h0);
    v.Format = srcFmt; g_L.d12->CreateShaderResourceView(src, &v, h1);
    v.Format = sr ? g_sr.unormFmt : srcFmt; g_L.d12->CreateShaderResourceView(sr ? g_fg.hud12 : src, &v, h2);
    D3D12_CPU_DESCRIPTOR_HANDLE h3 = hc; h3.ptr += 3 * g_cmp.srvInc;
    v.Format = srcFmt; g_L.d12->CreateShaderResourceView(src, &v, h3);   // 9단계 칸(SDR 에선 안 씀)
    D3D12_CPU_DESCRIPTOR_HANDLE rc = g_cmp.rtvHeap->GetCPUDescriptorHandleForHeapStart();
    rc.ptr += (SIZE_T)(slot % 3) * g_cmp.rtvInc;
    D3D12_RENDER_TARGET_VIEW_DESC rd = {};
    rd.Format = rtvFmt; rd.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
    g_L.d12->CreateRenderTargetView(dst, &rd, rc);
    D3D12_GPU_DESCRIPTOR_HANDLE hg = g_cmp.srvHeap->GetGPUDescriptorHandleForHeapStart();
    hg.ptr += (UINT64)(slot % 3) * 4 * g_cmp.srvInc;
    ID3D12DescriptorHeap *heaps[] = {g_cmp.srvHeap};
    L->SetDescriptorHeaps(1, heaps);
    L->SetGraphicsRootSignature(g_cmp.rs);
    L->SetPipelineState(pso);
    float cas = g_srCasPct.load() / 100.0f;
    float c[16] = {1.0f / (float)dd.Width, 1.0f / (float)dd.Height, (float)sd.Width, (float)sd.Height, 1.0f / (float)sd.Width, 1.0f / (float)sd.Height,
                   sr ? 1.0f : 0.0f, cas, IsSrgb(srcFmt) ? 1.0f : 0.0f, 2.0f / 255.0f, 10.0f / 255.0f, enc ? 1.0f : 0.0f, 0, 0, 0, 0};
    L->SetGraphicsRoot32BitConstants(0, 16, c, 0);
    L->SetGraphicsRootDescriptorTable(1, hg);
    L->SetGraphicsRootShaderResourceView(2, g_cmp.statBuf->GetGPUVirtualAddress());
    L->OMSetRenderTargets(1, &rc, FALSE, nullptr);
    D3D12_VIEWPORT vp = {0, 0, (float)dd.Width, (float)dd.Height, 0, 1};
    D3D12_RECT sc = {0, 0, (LONG)dd.Width, (LONG)dd.Height};
    L->RSSetViewports(1, &vp);
    L->RSSetScissorRects(1, &sc);
    L->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    L->DrawInstanced(3, 1, 0, 0);
    Bar(L, dst, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_DEST);
    if (sr) {
        Bar(L, g_sr.out12, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        Bar(L, g_fg.hud12, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON);
    }
    Bar(L, src, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_SOURCE);
    if (sr) g_sr.composed++; else g_sr.stretched++;
    return true;
}

// ---------------------------------------------------------------- 자원
// DX12 가 다 끝난 뒤 부를 것
static void SrReset(const char *why) {
    if (!g_sr.resOk && !g_sr.resTried) return;
    g_sr.frameDone = false; g_sr.armed = false; g_sr.jitReady = false;
    SmpDrop();
    g_smpMode = 0;
    SafeRel(g_sr.out12);
    g_sr.resOk = g_sr.resTried = false;
    g_sr.optSet = false;
    if (g_sra.freeRes && g_sr.loaded) g_sra.freeRes(sl::kFeatureDLSS, sl::ViewportHandle(0u));
    LOG("DLSS 업스케일 자원 다시 만들기 (%s)", why);
}
// 크기가 정해진 뒤(화면판 만들기·크기 바꾸기·전체 화면) 부름. 크기가 바뀌었으면 자원을 버림 (DX12 가 다 끝난 뒤)
static void SrConfigure(Proxy *p) {
    UINT rw = p->desc.BufferDesc.Width, rh = p->desc.BufferDesc.Height, ow = p->outW ? p->outW : rw, oh = p->outH ? p->outH : rh;
    bool dlaa = g_srDlaaWant.load() != 0;
    static bool lastDlaa = false;
    if (rw == g_sr.rw && rh == g_sr.rh && ow == g_sr.ow && oh == g_sr.oh && dlaa == lastDlaa) return;
    lastDlaa = dlaa;
    SrReset("크기 바뀜");
    g_sr.rw = rw; g_sr.rh = rh; g_sr.ow = ow; g_sr.oh = oh;
    g_sr.upscale = ow != rw || oh != rh;
    g_sr.gameFmt = p->desc.BufferDesc.Format;
    g_sr.unormFmt = FlipFormat(p->desc.BufferDesc.Format);
    double ratio = rw ? (double)ow / rw : 1.0;
    g_sr.phases = std::max<uint32_t>(8, (uint32_t)ceil(8.0 * ratio * ratio));
    g_sr.bias = rw && ow ? (float)log2((double)rw / ow) : 0.f;
    if (g_sr.supported && g_sra.getOpt) SrPickMode();
    LOG("출력 크기: 게임 그림 %ux%u → 화면판 %ux%u (%s, DLSS 단계 %s, 흔들기 %u칸, 밉 기준 %.2f)", rw, rh, ow, oh, g_sr.upscale ? "업스케일" : "같음",
        g_sr.modeName.c_str(), g_sr.phases, g_sr.bias);
}
static bool SrEnsureRes(Proxy *p) {
    if (g_sr.resOk) return true;
    if (g_sr.resTried) return false;
    g_sr.resTried = true;
    auto fail = [&](const std::string &w) { g_sr.resWhy = w; LOG("DLSS 업스케일 준비 실패: %s", w.c_str()); return false; };
    if (!g_sr.ow || !g_sr.oh) return fail("크기 없음");
    D3D12_FEATURE_DATA_FORMAT_SUPPORT fs = {};
    fs.Format = g_sr.unormFmt;
    bool uavOk = SUCCEEDED(g_L.d12->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &fs, sizeof(fs))) &&
                 (fs.Support1 & D3D12_FORMAT_SUPPORT1_TYPED_UNORDERED_ACCESS_VIEW);
    g_sr.outFmt = uavOk ? g_sr.unormFmt : DXGI_FORMAT_R8G8B8A8_UNORM;
    g_sr.out12 = MkTex12(g_sr.ow, g_sr.oh, g_sr.outFmt);
    if (!g_sr.out12) return fail("DLSS 결과 판 못 만듦");
    if (!g_sr.qh) {
        D3D12_QUERY_HEAP_DESC qd = {};
        qd.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP; qd.Count = 6;
        if (FAILED(g_L.d12->CreateQueryHeap(&qd, __uuidof(ID3D12QueryHeap), (void **)&g_sr.qh))) g_sr.qh = nullptr;
        g_sr.tsRb = MkBuf(64, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
    }
    if (!ComposeInit()) return fail("합치기 준비 실패: " + g_cmp.why);
    g_sr.resOk = true;
    LOG("DLSS 업스케일 준비 끝: DLSS 결과 %ux%u 형식%d", g_sr.ow, g_sr.oh, (int)g_sr.outFmt);
    (void)p;
    return true;
}

// ---------------------------------------------------------------- 시험용: DLSS 결과·최종 화면 일부를 읽어 옴
struct SrCap {
    std::atomic<int> state{0};   // 0 없음, 1 요청(그리기 스레드가 복사), 2 복사를 GPU 에 올림(val), 3 실패
    int point = 0;               // 0 DLSS 결과(글자 없음), 1 최종(넘기기 직전, 글자 있음)
    UINT x = 0, y = 0, w = 0, h = 0;
    int n = 0, got = 0;
    ID3D12Resource *rb[12] = {};
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp = {};
    DXGI_FORMAT fmt = DXGI_FORMAT_UNKNOWN;
    uint64_t val = 0;
};
static SrCap g_cap;
static void SrCapCopy(ID3D12GraphicsCommandList *L, int point, ID3D12Resource *src, D3D12_RESOURCE_STATES st, DXGI_FORMAT fmt) {
    if (g_cap.state.load() != 1 || g_cap.point != point || g_cap.got >= g_cap.n || !g_cap.rb[g_cap.got]) return;
    D3D12_RESOURCE_DESC rd = src->GetDesc();
    if (g_cap.x + g_cap.w > rd.Width || g_cap.y + g_cap.h > rd.Height) { g_cap.state = 3; return; }
    if (st != D3D12_RESOURCE_STATE_COPY_SOURCE) Bar(L, src, st, D3D12_RESOURCE_STATE_COPY_SOURCE);
    D3D12_TEXTURE_COPY_LOCATION a = {}, b = {};
    a.pResource = g_cap.rb[g_cap.got]; a.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; a.PlacedFootprint = g_cap.fp;
    b.pResource = src; b.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; b.SubresourceIndex = 0;
    D3D12_BOX box = {g_cap.x, g_cap.y, 0, g_cap.x + g_cap.w, g_cap.y + g_cap.h, 1};
    L->CopyTextureRegion(&a, 0, 0, 0, &b, &box);
    if (st != D3D12_RESOURCE_STATE_COPY_SOURCE) Bar(L, src, D3D12_RESOURCE_STATE_COPY_SOURCE, st);
    g_cap.fmt = fmt;
    g_cap.got++;
}
static void SrCapSubmitted(uint64_t v) {
    if (g_cap.state.load() == 1 && g_cap.got >= g_cap.n) { g_cap.val = v; g_cap.state = 2; }
}


// ---------------------------------------------------------------- 넘기기 때 DX12: 움직임 → DLSS (slot = 넘기기 고리 0~2, 그 칸 GPU 일은 끝나 있음)
// 12단계 R6: DLSS 화질(모델) (스트림라인 2.14.16 + DLSS 310.9 에 남은 것: J·K = 1세대 트랜스포머, M·L = 2세대. A~F 옛 모델은 빠짐)
//   YOO: 이름이 어렵다 → 하는 일로 이름 붙임. J 는 K 와 거의 같아(엔비디아도 K 를 권함) 뺌
static sl::DLSSPreset SrPresetOf(int w) {
    switch (w) {
    case 1: return sl::DLSSPreset::ePresetK;
    case 2: return sl::DLSSPreset::ePresetM;
    case 3: return sl::DLSSPreset::ePresetL;
    default: return sl::DLSSPreset::eDefault;
    }
}
static const char *SrPresetKo(int w) {
    static const char *n[] = {"자동(엔비디아 권장)", "가볍게(K)", "선명하게(M)", "더 선명하게(L)"};
    return (w >= 0 && w <= 3) ? n[w] : "?";
}
static void SrSetOptions() {
    int pw = std::max(0, std::min(3, g_srPresetWant.load()));
    if (g_sr.optSet && g_sr.setMode == g_sr.mode && g_sr.setOw == g_sr.ow && g_sr.setOh == g_sr.oh && g_sr.setPreset == pw) return;
    sl::DLSSOptions o{};
    o.mode = g_sr.mode;
    o.outputWidth = g_sr.ow; o.outputHeight = g_sr.oh;
    o.colorBuffersHDR = sl::Boolean::eFalse;   // 톤맵·색보정 끝난 화면을 넣음
    o.useAutoExposure = sl::Boolean::eFalse;
    sl::DLSSPreset pr = SrPresetOf(pw);        // 모든 단계에 같은 모델 (자동이면 단계마다 엔비디아 권장)
    o.dlaaPreset = o.qualityPreset = o.balancedPreset = o.performancePreset = o.ultraPerformancePreset = o.ultraQualityPreset = pr;
    sl::Result r = g_sra.setOpt(sl::ViewportHandle(0u), o);
    LOG("DLSS 설정: 단계 %s, 출력 %ux%u, 모델 %s → %d", SrModeKo(g_sr.mode), g_sr.ow, g_sr.oh, SrPresetKo(pw), (int)r);
    g_sr.optSet = r == sl::Result::eOk;
    g_sr.setMode = g_sr.mode; g_sr.setOw = g_sr.ow; g_sr.setOh = g_sr.oh; g_sr.setPreset = pw;
}
static bool SrRecordPresent(Proxy *p, ID3D12GraphicsCommandList *L, int s) {
    if (!g_sr.armed || !g_sr.resOk || g_sr.mode == sl::DLSSMode::eOff || !p) return false;
    if (!g_fg.frameValid || !g_fg.slOk || !g_fg.token) { g_sr.skipped++; return false; }
    if (g_sr.qh && g_sr.tsRb && g_L.tsFreq) {   // 3프레임 전 이 칸의 DLSS 시간 (PresentB 가 그 칸 끝을 이미 기다림)
        uint64_t *ts = nullptr;
        D3D12_RANGE rr = {(SIZE_T)s * 16, (SIZE_T)s * 16 + 16};
        if (SUCCEEDED(g_sr.tsRb->Map(0, &rr, (void **)&ts))) {
            uint64_t a = ts[s * 2], b = ts[s * 2 + 1];
            D3D12_RANGE nr = {0, 0};
            g_sr.tsRb->Unmap(0, &nr);
            if (b > a && b - a < g_L.tsFreq) { g_sr.gpuMsSum += (double)(b - a) * 1000.0 / (double)g_L.tsFreq; g_sr.gpuMsN++; }
            ts = nullptr;
        }
    }
    sl::Constants k{};
    float mvM[16];
    bool reset = false;
    if (!FgCameraConstants(k, mvM, reset)) { g_sr.skipped++; return false; }
    float vx = g_jitApplied ? g_sr.vx : 0.f, vy = g_jitApplied ? g_sr.vy : 0.f;   // 이번 프레임에 실제로 흔든 값
    k.jitterOffset = sl::float2(g_srSignX.load() * vx, g_srSignY.load() * vy);
    g_fg.kFrame = k;
    memcpy(g_fg.mvFrame, mvM, sizeof(mvM));
    g_fg.kFrameOk = true;
    if (g_sr.qh) L->EndQuery(g_sr.qh, D3D12_QUERY_TYPE_TIMESTAMP, s * 2);
    RecordMvec(L, mvM, vx, vy);
    Bar(L, g_fg.hud12, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE);
    sl::Extent ext{0, 0, g_sr.rw, g_sr.rh}, extO{0, 0, g_sr.ow, g_sr.oh};
    sl::Resource rIn(sl::ResourceType::eTex2d, g_fg.hud12, nullptr, nullptr, (uint32_t)D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE);
    sl::Resource rOut(sl::ResourceType::eTex2d, g_sr.out12, nullptr, nullptr, (uint32_t)D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    sl::Resource rD(sl::ResourceType::eTex2d, g_fg.dout12, nullptr, nullptr, (uint32_t)D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    sl::Resource rMv(sl::ResourceType::eTex2d, g_fg.mvec12, nullptr, nullptr, (uint32_t)D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    sl::ResourceTag tags[4] = {
        sl::ResourceTag(&rIn, sl::kBufferTypeScalingInputColor, sl::ResourceLifecycle::eOnlyValidNow, &ext),
        sl::ResourceTag(&rOut, sl::kBufferTypeScalingOutputColor, sl::ResourceLifecycle::eOnlyValidNow, &extO),
        sl::ResourceTag(&rD, sl::kBufferTypeDepth, sl::ResourceLifecycle::eOnlyValidNow, &ext),
        sl::ResourceTag(&rMv, sl::kBufferTypeMotionVectors, sl::ResourceLifecycle::eOnlyValidNow, &ext),
    };
    sl::Result rt = g_sl.setTag(*g_fg.token, sl::ViewportHandle(0u), tags, 4, (sl::CommandBuffer *)L);
    sl::Result rc = g_sl.setConsts(k, *g_fg.token, sl::ViewportHandle(0u));
    SrSetOptions();
    sl::Result re = sl::Result::eErrorInvalidParameter;
    if (rt == sl::Result::eOk && rc == sl::Result::eOk && g_sr.optSet) {
        sl::ViewportHandle vp(0u);
        const sl::BaseStructure *ins[] = {&vp};
        re = g_sra.evaluate(sl::kFeatureDLSS, *g_fg.token, ins, 1, (sl::CommandBuffer *)L);
    }
    Bar(L, g_fg.hud12, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON);
    if (g_sr.qh) {
        L->EndQuery(g_sr.qh, D3D12_QUERY_TYPE_TIMESTAMP, s * 2 + 1);
        if (g_sr.tsRb) L->ResolveQueryData(g_sr.qh, D3D12_QUERY_TYPE_TIMESTAMP, s * 2, 2, g_sr.tsRb, (UINT64)s * 16);
    }
    g_sr.lastEval = (int)re; g_sr.lastTag = (int)rt; g_sr.lastConst = (int)rc;
    if (re != sl::Result::eOk) {
        g_sr.evalFail++;
        if (g_sr.logged < 12) { g_sr.logged++; LOG("DLSS 실행 실패: 표시 %d, 상수 %d, 실행 %d → 이번 프레임은 그냥 키움", (int)rt, (int)rc, (int)re); }
        return false;
    }
    SrCapCopy(L, 0, g_sr.out12, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, g_sr.outFmt);
    g_sr.runs++;
    if (g_sr.runs == 1) LOG("DLSS 첫 실행 성공 (%s, %ux%u → %ux%u)", g_sr.modeName.c_str(), g_sr.rw, g_sr.rh, g_sr.ow, g_sr.oh);
    g_sr.frameDone = true;
    return true;
}
// 넘긴 뒤: 다음 프레임 흔들기·DLSS 할지 정함
static float Halton(uint32_t i, uint32_t b) {
    float f = 1, r = 0;
    while (i) { f /= (float)b; r += f * (float)(i % b); i /= b; }
    return r;
}
static void SrArm(Proxy *p) {
    bool want = !g_srOff && g_sr.supported && g_srRunWant.load() && p && g_sr.mode != sl::DLSSMode::eOff && g_fg.inputsOk;
    if (want && !g_sr.resOk) SrEnsureRes(p);
    g_sr.armed = want && g_sr.resOk;
    if (g_sr.armed && g_srJitWant.load()) {
        g_sr.phase = (g_sr.phase % std::max<uint32_t>(1, g_sr.phases)) + 1;
        g_sr.vx = Halton(g_sr.phase, 2) - 0.5f;
        g_sr.vy = Halton(g_sr.phase, 3) - 0.5f;
    } else {
        g_sr.vx = g_sr.vy = 0;
    }
    g_jitApplied = false;
    SrUpdateJit();
}
static std::string SrStatStr() {
    return Fmt("DLSS 실행 %llu번, 실패 %llu, 건너뜀 %llu, 그래픽카드 시간 평균 %.2fms(움직임 계산 포함), 합치기 %llu / 그냥 키움 %llu, "
               "카메라 행렬 흔들기: 그림자 버퍼 %llu, 바꿈 카메라 %llu · 물체 %llu (다른 크기 상수 버퍼 %llu), 밉 샘플러 %llu개(바꿈 %llu번)",
               (unsigned long long)g_sr.runs, (unsigned long long)g_sr.evalFail, (unsigned long long)g_sr.skipped, g_sr.gpuMsN ? g_sr.gpuMsSum / g_sr.gpuMsN : 0.0,
               (unsigned long long)g_sr.composed, (unsigned long long)g_sr.stretched, (unsigned long long)g_sr.cbShadow, (unsigned long long)g_sr.cbPatchedCam,
               (unsigned long long)g_sr.cbPatched, (unsigned long long)g_sr.cbOtherSize, (unsigned long long)g_sr.smpClones, (unsigned long long)g_sr.smpSwitch);
}
