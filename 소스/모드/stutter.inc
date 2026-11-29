// ======================================================================================
// 11단계 R1 — 처음 보는 장면 끊김: 원인 재기 (시험 때만 켬, 늘 켜 두기에서는 감시만 걸고 재지 않음)
//
//  멈칫한 프레임이 무엇 때문인지 나눔:
//   · 셰이더 만들기(장치 CreateVertex/Pixel/Geometry/ComputeShader, 입력 배치)
//   · 그림 만들기(CreateTexture2D — 처음 데이터가 있으면 그래픽카드로 올리기까지)
//   · 버퍼 만들기, 그림·버퍼 고쳐 쓰기(UpdateSubresource, Map)
//   · 다른 스레드에서 한 위 일들(게임 불러오기 스레드 — 넘기기 스레드를 직접 막진 않지만 드라이버 잠금으로 막을 수 있음)
//   · 디스크 읽기(프로세스 전체 읽은 바이트 — 가로채지 않고 윈도우 계수기만 읽음)
//  넘기기 스레드(게임 그리기 스레드)에서 쓴 시간만 '막은 시간'으로 셈. 넘기기마다 모아 frames.csv 에 붙임.
// ======================================================================================
static size_t FmtBytes(DXGI_FORMAT f);   // tmdump.inc
static std::atomic<uint64_t> g_saN[SA_N], g_saT[SA_N], g_saB[SA_N];   // 횟수, 시간(0.01ms), 바이트
static std::atomic<DWORD> g_renderTid{0};
static inline void SaAdd(int k, int64_t t0, uint64_t bytes) {   // (fg.inc 에 앞 선언)
    int64_t d = Qpc() - t0;
    int kk = GetCurrentThreadId() == g_renderTid.load(std::memory_order_relaxed) ? k : SA_OTH;
    g_saN[kk].fetch_add(1, std::memory_order_relaxed);
    g_saT[kk].fetch_add((uint64_t)(d * 100000 / g_qpf.QuadPart), std::memory_order_relaxed);
    g_saB[kk].fetch_add(bytes, std::memory_order_relaxed);
}
static uint64_t g_saIoLast = 0;
// 넘기기 때: 이번 프레임 몫을 꺼내고 0 으로
static void SaTake(SaFrame &f) {
    memset(&f, 0, sizeof(f));
    if (!g_saOn.load(std::memory_order_relaxed)) return;
    for (int k = 0; k < SA_N; k++) {
        uint64_t n = g_saN[k].exchange(0, std::memory_order_relaxed), t = g_saT[k].exchange(0, std::memory_order_relaxed);
        uint64_t b = g_saB[k].exchange(0, std::memory_order_relaxed);
        f.n[k] = (uint16_t)std::min<uint64_t>(n, 65535);
        f.ms[k] = (float)(t / 100.0);
        if (k == SA_TEX) f.texMB = (float)(b / 1048576.0);
    }
    IO_COUNTERS io = {};
    if (GetProcessIoCounters(GetCurrentProcess(), &io)) {
        if (g_saIoLast && io.ReadTransferCount >= g_saIoLast) f.ioKB = (float)((io.ReadTransferCount - g_saIoLast) / 1024.0);
        g_saIoLast = io.ReadTransferCount;
    }
}
// 그림 크기 어림 (압축 형식 포함, 밉이 여러 장이면 4/3)
static uint64_t SaTexBytes(const D3D11_TEXTURE2D_DESC *d) {
    if (!d) return 0;
    double bpp;
    switch (d->Format) {
    case DXGI_FORMAT_BC1_TYPELESS: case DXGI_FORMAT_BC1_UNORM: case DXGI_FORMAT_BC1_UNORM_SRGB:
    case DXGI_FORMAT_BC4_TYPELESS: case DXGI_FORMAT_BC4_UNORM: case DXGI_FORMAT_BC4_SNORM: bpp = 0.5; break;
    case DXGI_FORMAT_BC2_TYPELESS: case DXGI_FORMAT_BC2_UNORM: case DXGI_FORMAT_BC2_UNORM_SRGB:
    case DXGI_FORMAT_BC3_TYPELESS: case DXGI_FORMAT_BC3_UNORM: case DXGI_FORMAT_BC3_UNORM_SRGB:
    case DXGI_FORMAT_BC5_TYPELESS: case DXGI_FORMAT_BC5_UNORM: case DXGI_FORMAT_BC5_SNORM:
    case DXGI_FORMAT_BC6H_TYPELESS: case DXGI_FORMAT_BC6H_UF16: case DXGI_FORMAT_BC6H_SF16:
    case DXGI_FORMAT_BC7_TYPELESS: case DXGI_FORMAT_BC7_UNORM: case DXGI_FORMAT_BC7_UNORM_SRGB: bpp = 1.0; break;
    default: bpp = (double)FmtBytes(d->Format);
    }
    double b = (double)d->Width * d->Height * std::max(1u, d->ArraySize) * bpp;
    if (d->MipLevels != 1) b *= 4.0 / 3.0;
    return (uint64_t)b;
}
// ---------------------------------------------------------------- 장치 함수 감싸기
typedef HRESULT(STDMETHODCALLTYPE *PFN_CTex2D)(ID3D11Device *, const D3D11_TEXTURE2D_DESC *, const D3D11_SUBRESOURCE_DATA *, ID3D11Texture2D **);
typedef HRESULT(STDMETHODCALLTYPE *PFN_CBuf)(ID3D11Device *, const D3D11_BUFFER_DESC *, const D3D11_SUBRESOURCE_DATA *, ID3D11Buffer **);
typedef HRESULT(STDMETHODCALLTYPE *PFN_CVS)(ID3D11Device *, const void *, SIZE_T, ID3D11ClassLinkage *, ID3D11VertexShader **);
typedef HRESULT(STDMETHODCALLTYPE *PFN_CGS)(ID3D11Device *, const void *, SIZE_T, ID3D11ClassLinkage *, ID3D11GeometryShader **);
typedef HRESULT(STDMETHODCALLTYPE *PFN_CCS)(ID3D11Device *, const void *, SIZE_T, ID3D11ClassLinkage *, ID3D11ComputeShader **);
typedef HRESULT(STDMETHODCALLTYPE *PFN_CIL)(ID3D11Device *, const D3D11_INPUT_ELEMENT_DESC *, UINT, const void *, SIZE_T, ID3D11InputLayout **);
static PFN_CTex2D o_CTex2D; static PFN_CBuf o_CBuf; static PFN_CVS o_CVS; static PFN_CGS o_CGS; static PFN_CCS o_CCS; static PFN_CIL o_CIL;
static HRESULT STDMETHODCALLTYPE Hk_CTex2D(ID3D11Device *d, const D3D11_TEXTURE2D_DESC *ds, const D3D11_SUBRESOURCE_DATA *init, ID3D11Texture2D **pp) {
    if (!g_saOn.load(std::memory_order_relaxed)) return o_CTex2D(d, ds, init, pp);
    int64_t t0 = Qpc();
    HRESULT hr = o_CTex2D(d, ds, init, pp);
    SaAdd(SA_TEX, t0, SaTexBytes(ds));
    return hr;
}
static HRESULT STDMETHODCALLTYPE Hk_CBuf(ID3D11Device *d, const D3D11_BUFFER_DESC *ds, const D3D11_SUBRESOURCE_DATA *init, ID3D11Buffer **pp) {
    if (!g_saOn.load(std::memory_order_relaxed)) return o_CBuf(d, ds, init, pp);
    int64_t t0 = Qpc();
    HRESULT hr = o_CBuf(d, ds, init, pp);
    SaAdd(SA_BUF, t0, ds ? ds->ByteWidth : 0);
    return hr;
}
static HRESULT STDMETHODCALLTYPE Hk_CVS(ID3D11Device *d, const void *bc, SIZE_T len, ID3D11ClassLinkage *cl, ID3D11VertexShader **pp) {
    if (!g_saOn.load(std::memory_order_relaxed)) return o_CVS(d, bc, len, cl, pp);
    int64_t t0 = Qpc();
    HRESULT hr = o_CVS(d, bc, len, cl, pp);
    SaAdd(SA_SH, t0, len);
    return hr;
}
static HRESULT STDMETHODCALLTYPE Hk_CGS(ID3D11Device *d, const void *bc, SIZE_T len, ID3D11ClassLinkage *cl, ID3D11GeometryShader **pp) {
    if (!g_saOn.load(std::memory_order_relaxed)) return o_CGS(d, bc, len, cl, pp);
    int64_t t0 = Qpc();
    HRESULT hr = o_CGS(d, bc, len, cl, pp);
    SaAdd(SA_SH, t0, len);
    return hr;
}
static HRESULT STDMETHODCALLTYPE Hk_CCS(ID3D11Device *d, const void *bc, SIZE_T len, ID3D11ClassLinkage *cl, ID3D11ComputeShader **pp) {
    if (!g_saOn.load(std::memory_order_relaxed)) return o_CCS(d, bc, len, cl, pp);
    int64_t t0 = Qpc();
    HRESULT hr = o_CCS(d, bc, len, cl, pp);
    SaAdd(SA_SH, t0, len);
    return hr;
}
static HRESULT STDMETHODCALLTYPE Hk_CIL(ID3D11Device *d, const D3D11_INPUT_ELEMENT_DESC *e, UINT n, const void *bc, SIZE_T len, ID3D11InputLayout **pp) {
    if (!g_saOn.load(std::memory_order_relaxed)) return o_CIL(d, e, n, bc, len, pp);
    int64_t t0 = Qpc();
    HRESULT hr = o_CIL(d, e, n, bc, len, pp);
    SaAdd(SA_IL, t0, 0);
    return hr;
}
static void STDMETHODCALLTYPE Hk_UpdSub(ID3D11DeviceContext *c, ID3D11Resource *r, UINT sub, const D3D11_BOX *box, const void *src, UINT rp, UINT dp) {
    if (!g_saOn.load(std::memory_order_relaxed)) { o_UpdSub(c, r, sub, box, src, rp, dp); return; }
    int64_t t0 = Qpc();
    o_UpdSub(c, r, sub, box, src, rp, dp);
    SaAdd(SA_UPD, t0, 0);
}
extern "C" { extern const int D_CreateBuffer, D_CreateGeometryShader, D_CreateComputeShader, D_CreateInputLayout; }
static void InstallStutterProbe(ID3D11Device *d) {
    static bool done = false;
    if (done || !d || g_keepMode) return;   // 늘 켜 두기에서는 걸지도 않음 (재기는 시험 때만)
    done = true;
    void **vt = *(void ***)d;
    bool a = PatchSlot(vt, D_CreateTexture2D, (void *)Hk_CTex2D, (void **)&o_CTex2D);
    bool b = PatchSlot(vt, D_CreateBuffer, (void *)Hk_CBuf, (void **)&o_CBuf);
    bool c = PatchSlot(vt, D_CreateVertexShader, (void *)Hk_CVS, (void **)&o_CVS);
    bool e = PatchSlot(vt, D_CreateGeometryShader, (void *)Hk_CGS, (void **)&o_CGS);
    bool f = PatchSlot(vt, D_CreateComputeShader, (void *)Hk_CCS, (void **)&o_CCS);
    bool g = PatchSlot(vt, D_CreateInputLayout, (void *)Hk_CIL, (void **)&o_CIL);
    g_saOn = true;
    LOG("11단계: 끊김 원인 재기 %s — 장치 칸 걸기 그림 %d 버퍼 %d VS %d GS %d CS %d 입력배치 %d (PS 는 지문 감시에서 같이 잼)", g_saOn.load() ? "켬(시험)" : "끔(늘 켜 두기)",
        a, b, c, e, f, g);
}
