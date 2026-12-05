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
static double SaFmtBpp(DXGI_FORMAT f) {   // 한 화소 바이트 (압축 형식은 4x4 칸 평균)
    switch (f) {
    case DXGI_FORMAT_BC1_TYPELESS: case DXGI_FORMAT_BC1_UNORM: case DXGI_FORMAT_BC1_UNORM_SRGB:
    case DXGI_FORMAT_BC4_TYPELESS: case DXGI_FORMAT_BC4_UNORM: case DXGI_FORMAT_BC4_SNORM: return 0.5;
    case DXGI_FORMAT_BC2_TYPELESS: case DXGI_FORMAT_BC2_UNORM: case DXGI_FORMAT_BC2_UNORM_SRGB:
    case DXGI_FORMAT_BC3_TYPELESS: case DXGI_FORMAT_BC3_UNORM: case DXGI_FORMAT_BC3_UNORM_SRGB:
    case DXGI_FORMAT_BC5_TYPELESS: case DXGI_FORMAT_BC5_UNORM: case DXGI_FORMAT_BC5_SNORM:
    case DXGI_FORMAT_BC6H_TYPELESS: case DXGI_FORMAT_BC6H_UF16: case DXGI_FORMAT_BC6H_SF16:
    case DXGI_FORMAT_BC7_TYPELESS: case DXGI_FORMAT_BC7_UNORM: case DXGI_FORMAT_BC7_UNORM_SRGB: return 1.0;
    default: return (double)FmtBytes(f);
    }
}
static uint64_t Sa12Bytes(const D3D12_RESOURCE_DESC *d) {   // S14-R34: D3D12 자원 크기 어림
    if (!d) return 0;
    if (d->Dimension == D3D12_RESOURCE_DIMENSION_BUFFER) return d->Width;
    double b = (double)d->Width * std::max(1u, d->Height) * std::max<UINT16>(1, d->DepthOrArraySize) * SaFmtBpp(d->Format);
    if (d->MipLevels != 1) b *= 4.0 / 3.0;
    return (uint64_t)b;
}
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
// S14-R33: 성능 시험 때만 — 그림·버퍼를 누가 만들었고 지워졌는지 (health.inc HrOnCreate: 만든 쪽 적고, 지워질 때 알림 꼬리표)
//  R34: kind 0 DX11 그림 · 1 DX11 버퍼 · 2 DX12 자원(따로 메모리) · 3 DX12 메모리 묶음(heap) · 4 DX12 묶음 안 자원(메모리는 묶음 몫) · desc = 그 만들기의 설명 구조체
static void (*g_saResFn)(int kind, uint64_t bytes, IUnknown *res, const void *desc, const uintptr_t *sp) = nullptr;
static HRESULT STDMETHODCALLTYPE Hk_CTex2D(ID3D11Device *d, const D3D11_TEXTURE2D_DESC *ds, const D3D11_SUBRESOURCE_DATA *init, ID3D11Texture2D **pp) {
    if (!g_saOn.load(std::memory_order_relaxed)) return o_CTex2D(d, ds, init, pp);
    int64_t t0 = Qpc();
    HRESULT hr = o_CTex2D(d, ds, init, pp);
    uint64_t by = SaTexBytes(ds);
    SaAdd(SA_TEX, t0, by);
    if (g_saResFn && SUCCEEDED(hr) && pp && *pp) g_saResFn(0, by, *pp, ds, (const uintptr_t *)__builtin_frame_address(0));
    return hr;
}
static HRESULT STDMETHODCALLTYPE Hk_CBuf(ID3D11Device *d, const D3D11_BUFFER_DESC *ds, const D3D11_SUBRESOURCE_DATA *init, ID3D11Buffer **pp) {
    if (!g_saOn.load(std::memory_order_relaxed)) return o_CBuf(d, ds, init, pp);
    int64_t t0 = Qpc();
    HRESULT hr = o_CBuf(d, ds, init, pp);
    SaAdd(SA_BUF, t0, ds ? ds->ByteWidth : 0);
    if (g_saResFn && SUCCEEDED(hr) && pp && *pp && ds && ds->ByteWidth >= 4096) g_saResFn(1, ds->ByteWidth, *pp, ds, (const uintptr_t *)__builtin_frame_address(0));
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
// ---------------------------------------------------------------- S14-R34: DX12 자원 만들기 + 우리 DX11 그림 — 성능 시험(자동 시험)에서만 걺
//  R33 은 DX11 게임 장치만 봐서, DX12 쪽(우리 화면 넘기기·프레임 생성·스트림라인·드라이버)이 늘리는 건 안 보였음
extern "C" { extern const int D12_CreateCommittedResource, D12_CreateHeap, D12_CreatePlacedResource, D12_CreateCommittedResource1, D12_CreateHeap1,
                              D12_CreateCommittedResource2, D12_CreatePlacedResource1, D12_CreateCommittedResource3, D12_CreatePlacedResource2; }
typedef HRESULT(STDMETHODCALLTYPE *PFN_D12CR)(ID3D12Device *, const D3D12_HEAP_PROPERTIES *, D3D12_HEAP_FLAGS, const D3D12_RESOURCE_DESC *, D3D12_RESOURCE_STATES,
                                             const D3D12_CLEAR_VALUE *, REFIID, void **);
typedef HRESULT(STDMETHODCALLTYPE *PFN_D12CH)(ID3D12Device *, const D3D12_HEAP_DESC *, REFIID, void **);
typedef HRESULT(STDMETHODCALLTYPE *PFN_D12PR)(ID3D12Device *, ID3D12Heap *, UINT64, const D3D12_RESOURCE_DESC *, D3D12_RESOURCE_STATES, const D3D12_CLEAR_VALUE *,
                                             REFIID, void **);
typedef HRESULT(STDMETHODCALLTYPE *PFN_D12CR1)(ID3D12Device *, const D3D12_HEAP_PROPERTIES *, D3D12_HEAP_FLAGS, const D3D12_RESOURCE_DESC *, D3D12_RESOURCE_STATES,
                                              const D3D12_CLEAR_VALUE *, ID3D12ProtectedResourceSession *, REFIID, void **);   // CR1·CR2 (DESC1 앞부분 = DESC)
typedef HRESULT(STDMETHODCALLTYPE *PFN_D12CH1)(ID3D12Device *, const D3D12_HEAP_DESC *, ID3D12ProtectedResourceSession *, REFIID, void **);
typedef HRESULT(STDMETHODCALLTYPE *PFN_D12PR1)(ID3D12Device *, ID3D12Heap *, UINT64, const D3D12_RESOURCE_DESC *, D3D12_RESOURCE_STATES, const D3D12_CLEAR_VALUE *,
                                              REFIID, void **);
typedef HRESULT(STDMETHODCALLTYPE *PFN_D12CR3)(ID3D12Device *, const D3D12_HEAP_PROPERTIES *, D3D12_HEAP_FLAGS, const D3D12_RESOURCE_DESC *, D3D12_BARRIER_LAYOUT,
                                              const D3D12_CLEAR_VALUE *, ID3D12ProtectedResourceSession *, UINT32, DXGI_FORMAT *, REFIID, void **);
typedef HRESULT(STDMETHODCALLTYPE *PFN_D12PR2)(ID3D12Device *, ID3D12Heap *, UINT64, const D3D12_RESOURCE_DESC *, D3D12_BARRIER_LAYOUT, const D3D12_CLEAR_VALUE *, UINT32,
                                              DXGI_FORMAT *, REFIID, void **);
static PFN_D12CR o_D12CR; static PFN_D12CH o_D12CH; static PFN_D12PR o_D12PR; static PFN_D12CR1 o_D12CR1, o_D12CR2; static PFN_D12CH1 o_D12CH1;
static PFN_D12PR1 o_D12PR1; static PFN_D12CR3 o_D12CR3; static PFN_D12PR2 o_D12PR2;
// 자원 설명 → kind 2 에 넘길 것: 힙 종류를 Alignment 칸 대신 따로 못 넘기니, 설명 구조체 복사본에 힙 종류를 얹어 넘김
struct SaD12Info { D3D12_RESOURCE_DESC d; D3D12_HEAP_TYPE heap; D3D12_HEAP_FLAGS flags; };
static inline void SaD12Res(int kind, HRESULT hr, void **pp, const D3D12_RESOURCE_DESC *ds, const D3D12_HEAP_PROPERTIES *hp, D3D12_HEAP_FLAGS hf, const uintptr_t *sp) {
    if (!g_saResFn || FAILED(hr) || !pp || !*pp || !ds) return;
    SaD12Info in; in.d = *ds; in.heap = hp ? hp->Type : (D3D12_HEAP_TYPE)0; in.flags = hf;
    g_saResFn(kind, kind == 2 ? Sa12Bytes(ds) : 0, (IUnknown *)*pp, &in, sp);
}
#define SA_SP ((const uintptr_t *)__builtin_frame_address(0))
static HRESULT STDMETHODCALLTYPE Hk_D12CR(ID3D12Device *d, const D3D12_HEAP_PROPERTIES *hp, D3D12_HEAP_FLAGS hf, const D3D12_RESOURCE_DESC *ds, D3D12_RESOURCE_STATES st,
                                          const D3D12_CLEAR_VALUE *cv, REFIID id, void **pp) {
    HRESULT hr = o_D12CR(d, hp, hf, ds, st, cv, id, pp);
    SaD12Res(2, hr, pp, ds, hp, hf, SA_SP);
    return hr;
}
static HRESULT STDMETHODCALLTYPE Hk_D12CR1(ID3D12Device *d, const D3D12_HEAP_PROPERTIES *hp, D3D12_HEAP_FLAGS hf, const D3D12_RESOURCE_DESC *ds, D3D12_RESOURCE_STATES st,
                                           const D3D12_CLEAR_VALUE *cv, ID3D12ProtectedResourceSession *ps, REFIID id, void **pp) {
    HRESULT hr = o_D12CR1(d, hp, hf, ds, st, cv, ps, id, pp);
    SaD12Res(2, hr, pp, ds, hp, hf, SA_SP);
    return hr;
}
static HRESULT STDMETHODCALLTYPE Hk_D12CR2(ID3D12Device *d, const D3D12_HEAP_PROPERTIES *hp, D3D12_HEAP_FLAGS hf, const D3D12_RESOURCE_DESC *ds, D3D12_RESOURCE_STATES st,
                                           const D3D12_CLEAR_VALUE *cv, ID3D12ProtectedResourceSession *ps, REFIID id, void **pp) {
    HRESULT hr = o_D12CR2(d, hp, hf, ds, st, cv, ps, id, pp);
    SaD12Res(2, hr, pp, ds, hp, hf, SA_SP);
    return hr;
}
static HRESULT STDMETHODCALLTYPE Hk_D12CR3(ID3D12Device *d, const D3D12_HEAP_PROPERTIES *hp, D3D12_HEAP_FLAGS hf, const D3D12_RESOURCE_DESC *ds, D3D12_BARRIER_LAYOUT lay,
                                           const D3D12_CLEAR_VALUE *cv, ID3D12ProtectedResourceSession *ps, UINT32 nf, DXGI_FORMAT *fm, REFIID id, void **pp) {
    HRESULT hr = o_D12CR3(d, hp, hf, ds, lay, cv, ps, nf, fm, id, pp);
    SaD12Res(2, hr, pp, ds, hp, hf, SA_SP);
    return hr;
}
static inline void SaD12Heap(HRESULT hr, void **pp, const D3D12_HEAP_DESC *ds, const uintptr_t *sp) {
    if (!g_saResFn || FAILED(hr) || !pp || !*pp || !ds) return;
    g_saResFn(3, ds->SizeInBytes, (IUnknown *)*pp, ds, sp);
}
static HRESULT STDMETHODCALLTYPE Hk_D12CH(ID3D12Device *d, const D3D12_HEAP_DESC *ds, REFIID id, void **pp) {
    HRESULT hr = o_D12CH(d, ds, id, pp);
    SaD12Heap(hr, pp, ds, SA_SP);
    return hr;
}
static HRESULT STDMETHODCALLTYPE Hk_D12CH1(ID3D12Device *d, const D3D12_HEAP_DESC *ds, ID3D12ProtectedResourceSession *ps, REFIID id, void **pp) {
    HRESULT hr = o_D12CH1(d, ds, ps, id, pp);
    SaD12Heap(hr, pp, ds, SA_SP);
    return hr;
}
static HRESULT STDMETHODCALLTYPE Hk_D12PR(ID3D12Device *d, ID3D12Heap *h, UINT64 off, const D3D12_RESOURCE_DESC *ds, D3D12_RESOURCE_STATES st, const D3D12_CLEAR_VALUE *cv,
                                          REFIID id, void **pp) {
    HRESULT hr = o_D12PR(d, h, off, ds, st, cv, id, pp);
    SaD12Res(4, hr, pp, ds, nullptr, D3D12_HEAP_FLAG_NONE, SA_SP);
    return hr;
}
static HRESULT STDMETHODCALLTYPE Hk_D12PR1(ID3D12Device *d, ID3D12Heap *h, UINT64 off, const D3D12_RESOURCE_DESC *ds, D3D12_RESOURCE_STATES st, const D3D12_CLEAR_VALUE *cv,
                                           REFIID id, void **pp) {
    HRESULT hr = o_D12PR1(d, h, off, ds, st, cv, id, pp);
    SaD12Res(4, hr, pp, ds, nullptr, D3D12_HEAP_FLAG_NONE, SA_SP);
    return hr;
}
static HRESULT STDMETHODCALLTYPE Hk_D12PR2(ID3D12Device *d, ID3D12Heap *h, UINT64 off, const D3D12_RESOURCE_DESC *ds, D3D12_BARRIER_LAYOUT lay, const D3D12_CLEAR_VALUE *cv,
                                           UINT32 nf, DXGI_FORMAT *fm, REFIID id, void **pp) {
    HRESULT hr = o_D12PR2(d, h, off, ds, lay, cv, nf, fm, id, pp);
    SaD12Res(4, hr, pp, ds, nullptr, D3D12_HEAP_FLAG_NONE, SA_SP);
    return hr;
}
// 우리 DX11 그림 (원본 함수를 바로 불러 장치 칸 걸기를 안 지남) — 감싸서 같은 기록에 넣음
static PFN_CTex2D g_saOurTex2D = nullptr;
static HRESULT STDMETHODCALLTYPE Hk_OurTex2D(ID3D11Device *d, const D3D11_TEXTURE2D_DESC *ds, const D3D11_SUBRESOURCE_DATA *init, ID3D11Texture2D **pp) {
    HRESULT hr = g_saOurTex2D(d, ds, init, pp);
    if (g_saResFn && SUCCEEDED(hr) && pp && *pp) g_saResFn(0, SaTexBytes(ds), *pp, ds, SA_SP);
    return hr;
}
static std::string g_saD12How = "안 걺";
static void InstallResProbe(ID3D12Device *d12) {   // 장치 준비 끝에서 — 14단계 자동 시험일 때만
    static bool done = false;
    if (done || g_pfMode.load() != 2) return;
    done = true;
    if (g_L.createTex2D && !g_saOurTex2D) { g_saOurTex2D = (PFN_CTex2D)g_L.createTex2D; g_L.createTex2D = Hk_OurTex2D; }
    if (!d12) { g_saD12How = "DX12 장치 없음"; return; }
    void **vt = *(void ***)d12;
    int lv = 0;   // 장치가 받는 가장 높은 판 (같은 함수표여야 그 칸을 고침)
    auto has = [&](REFIID id, int v) {
        void *p = nullptr;
        if (SUCCEEDED(d12->QueryInterface(id, &p)) && p) { bool same = *(void ***)p == vt; ((IUnknown *)p)->Release(); if (same) lv = v; return same; }
        return false;
    };
    has(__uuidof(ID3D12Device4), 4); has(__uuidof(ID3D12Device8), 8); has(__uuidof(ID3D12Device10), 10);
    int ok = 0, n = 0;
    auto P = [&](int slot, void *fn, void **orig) { n++; if (PatchSlot(vt, slot, fn, orig)) ok++; };
    P(D12_CreateCommittedResource, (void *)Hk_D12CR, (void **)&o_D12CR);
    P(D12_CreateHeap, (void *)Hk_D12CH, (void **)&o_D12CH);
    P(D12_CreatePlacedResource, (void *)Hk_D12PR, (void **)&o_D12PR);
    if (lv >= 4) { P(D12_CreateCommittedResource1, (void *)Hk_D12CR1, (void **)&o_D12CR1); P(D12_CreateHeap1, (void *)Hk_D12CH1, (void **)&o_D12CH1); }
    if (lv >= 8) { P(D12_CreateCommittedResource2, (void *)Hk_D12CR2, (void **)&o_D12CR2); P(D12_CreatePlacedResource1, (void *)Hk_D12PR1, (void **)&o_D12PR1); }
    if (lv >= 10) { P(D12_CreateCommittedResource3, (void *)Hk_D12CR3, (void **)&o_D12CR3); P(D12_CreatePlacedResource2, (void *)Hk_D12PR2, (void **)&o_D12PR2); }
    g_saD12How = Fmt("장치 판 %d까지 · 칸 %d곳 중 %d곳 걺 · 우리 DX11 그림 %s", lv, n, ok, g_saOurTex2D ? "감쌈" : "못 감쌈");
    LOG("14단계 점검(R34): DX12 자원 만들기 %s", g_saD12How.c_str());
}
static void InstallStutterProbe(ID3D11Device *d) {
    static bool done = false;
    if (done || !d || (g_keepMode && !g_pfMode.load())) return;   // 늘 켜 두기에서는 걸지도 않음 (재기는 시험 때만 · 14단계 성능 시험 때)
    done = true;
    void **vt = *(void ***)d;
    bool a = PatchSlot(vt, D_CreateTexture2D, (void *)Hk_CTex2D, (void **)&o_CTex2D);
    bool b = PatchSlot(vt, D_CreateBuffer, (void *)Hk_CBuf, (void **)&o_CBuf);
    bool c = PatchSlot(vt, D_CreateVertexShader, (void *)Hk_CVS, (void **)&o_CVS);
    bool e = PatchSlot(vt, D_CreateGeometryShader, (void *)Hk_CGS, (void **)&o_CGS);
    bool f = PatchSlot(vt, D_CreateComputeShader, (void *)Hk_CCS, (void **)&o_CCS);
    bool g = PatchSlot(vt, D_CreateInputLayout, (void *)Hk_CIL, (void **)&o_CIL);
#ifdef SAN14_MEASURE
    g_saOn = true;
#endif
    LOG("11단계: 끊김 원인 재기 %s — 장치 칸 걸기 그림 %d 버퍼 %d VS %d GS %d CS %d 입력배치 %d (PS 는 지문 감시에서 같이 잼)", g_saOn.load() ? "켬(시험)" : "끔(늘 켜 두기)",
        a, b, c, e, f, g);
}
