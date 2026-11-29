// ======================================================================================
// 9단계 R2 — 게임 톤맵 셰이더 뽑기 (시험 때만) / R5 — 셰이더 지문은 늘 (진짜 HDR 이 톤맵 셰이더를 알아보는 데)
//
//  진짜 HDR(S9-R3)은 게임의 톤맵 셰이더를 HDR판으로 바꿔 끼움 → 원래 셰이더가 무엇을 하는지 알아야 함.
//  · 시험판에서만 장치의 픽셀 셰이더 만들기 칸을 감싸, 3D 그림(색보정 표)을 읽는 셰이더만 바이트코드를 기억 (S9-R2: 전부 기억하니 96MB 를 넘음)
//  · 톤맵 패스(톤맵 결과 그림이 그림판 0에 묶인 패스) 안에서 묶는 픽셀 셰이더를 PSSetShader 감시로 봄 (게임이 그린 뒤 바로 떼어 버림 — S9-R2)
//  · 톤맵 패스가 끝나고 다음 묶기가 올 때 남아 있는 상태를 한 번 통째로 읽음: 상수 버퍼 값, 입력 그림, 표본기, 결과 그림
//  · 시험 스레드가 파일로 씀: 기록 폴더\톤맵\ (셰이더는 d3dcompiler 로 풀어 쓴 글(.asm)도 같이)
//  · 톤맵 패스에서 본 픽셀 셰이더 종류(지문)를 시험 내내 세어 둠 → S9-R3 이 지문이 맞을 때만 바꿔 끼움
// ======================================================================================
#include <unordered_map>
static SRWLOCK g_bcLock = SRWLOCK_INIT;
static std::unordered_map<void *, std::vector<uint8_t>> *g_bc = nullptr;   // 셰이더 → 바이트코드 (시험 때만)
static std::unordered_map<void *, uint64_t> *g_psHash = nullptr;           // 셰이더 → 지문 (늘: 진짜 HDR 이 톤맵 셰이더를 알아봄, t3·t4 3D 인 것만이라 몇 개)
static size_t g_bcBytes = 0;
static uint64_t g_bcCount = 0;
static uint64_t Fnv64(const void *p, size_t n) {
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; i++) { h ^= ((const uint8_t *)p)[i]; h *= 1099511628211ull; }
    return h;
}
// DXBC 셰이더 코드에서 3D 그림으로 선언된 입력 칸(t0~t31) 표시 — 톤맵은 t3·t4 둘 다 3D 색보정 표 (S9-R2·R3 덤프)
// (3D 그림을 읽는 셰이더만 남겨도 3,600개·96MB 를 넘어 정작 톤맵 셰이더가 안 들어갔음 → t3·t4 둘 다 3D 인 것만)
static uint32_t BcTex3DRegs(const uint8_t *bc, size_t len) {
    if (len < 32 || memcmp(bc, "DXBC", 4) != 0) return 0;
    uint32_t nCh; memcpy(&nCh, bc + 28, 4);
    uint32_t mask = 0;
    for (uint32_t i = 0; i < nCh && 32 + 4 * i + 4 <= len; i++) {
        uint32_t off; memcpy(&off, bc + 32 + 4 * i, 4);
        if ((uint64_t)off + 8 > len) continue;
        if (memcmp(bc + off, "SHEX", 4) != 0 && memcmp(bc + off, "SHDR", 4) != 0) continue;
        uint32_t sz; memcpy(&sz, bc + off + 4, 4);
        if ((uint64_t)off + 8 + sz > len) return 0;
        const uint8_t *tk = bc + off + 8;
        uint32_t n = sz / 4;
        for (uint32_t k = 2; k < n;) {
            uint32_t tok; memcpy(&tok, tk + 4 * k, 4);
            uint32_t op = tok & 0x7ff, l = (tok >> 24) & 0x7f;
            if (op == 0x35 && k + 1 < n) memcpy(&l, tk + 4 * (k + 1), 4);   // customdata: 길이가 다음 칸
            if (op == 0x58 && ((tok >> 11) & 0x1f) == 5 && k + 2 < n) {     // dcl_resource, 차원 5 = texture3d
                uint32_t opnd; memcpy(&opnd, tk + 4 * (k + 1), 4);
                uint32_t idx; memcpy(&idx, tk + 4 * (k + ((opnd >> 31) ? 3 : 2)), 4);
                if (idx < 32) mask |= 1u << idx;
            }
            if (!l) break;
            k += l;
        }
    }
    return mask;
}
static uint64_t g_bcSeenPs = 0;
static void BcKeep(void *sh, const void *bc, SIZE_T len) {
    if (!sh) return;
    g_bcSeenPs++;
    uint32_t m3 = (bc && len && len <= (1u << 20)) ? BcTex3DRegs((const uint8_t *)bc, len) : 0;
    bool keep = (m3 & 0x18) == 0x18;   // t3·t4 둘 다 3D 인 것만
    uint64_t hs = keep ? Fnv64(bc, len) : 0;
    AcquireSRWLockExclusive(&g_bcLock);
    if (g_psHash) {
        if (keep) (*g_psHash)[sh] = hs;
        else if (!g_psHash->empty()) g_psHash->erase(sh);   // 같은 주소를 다른 셰이더가 다시 쓰면 지난 지문을 지움
    }
    if (keep && g_bc && g_bcBytes + len < (512u << 20)) {
        auto &v = (*g_bc)[sh];
        g_bcBytes -= v.size();
        v.assign((const uint8_t *)bc, (const uint8_t *)bc + len);
        g_bcBytes += len;
        g_bcCount++;
    }
    ReleaseSRWLockExclusive(&g_bcLock);
}
static uint64_t PsHashOf(void *ps) {
    uint64_t r = 0;
    AcquireSRWLockShared(&g_bcLock);
    if (g_psHash) { auto it = g_psHash->find(ps); if (it != g_psHash->end()) r = it->second; }
    ReleaseSRWLockShared(&g_bcLock);
    return r;
}
static bool BcGet(void *sh, std::vector<uint8_t> &out) {
    AcquireSRWLockShared(&g_bcLock);
    bool ok = false;
    if (g_bc) { auto it = g_bc->find(sh); if (it != g_bc->end()) { out = it->second; ok = true; } }
    ReleaseSRWLockShared(&g_bcLock);
    return ok;
}
static HRESULT STDMETHODCALLTYPE Hk_CreatePS(ID3D11Device *d, const void *bc, SIZE_T len, ID3D11ClassLinkage *cl, ID3D11PixelShader **pp) {
    int64_t st0 = g_saOn.load(std::memory_order_relaxed) ? Qpc() : 0;
    HRESULT hr = o_CreatePS(d, bc, len, cl, pp);
    if (st0) SaAdd(SA_SH, st0, len);
    if (SUCCEEDED(hr) && pp && *pp) BcKeep(*pp, bc, len);
    return hr;
}
static void InstallShaderCapture(ID3D11Device *d) {
    if (g_psHash || !d) return;
    g_psHash = new std::unordered_map<void *, uint64_t>();
    if (!g_keepMode) g_bc = new std::unordered_map<void *, std::vector<uint8_t>>();   // 바이트코드 통째는 시험 때만
    void **vt = *(void ***)d;
    bool a = PatchSlot(vt, D_CreatePixelShader, (void *)Hk_CreatePS, (void **)&o_CreatePS);
    LOG("픽셀 셰이더 지문 기억 (t3·t4 가 3D 그림인 것만 — 진짜 HDR 이 톤맵 셰이더를 알아봄%s) — %d(%s)", g_bc ? ", 시험: 바이트코드도" : "", a, ModOf((void *)o_CreatePS).c_str());
}

// ---------------------------------------------------------------- 톤맵 패스 상태 뽑기
struct TmTex { UINT slot = 0; int dim = 0; UINT w = 0, h = 0, dpt = 0, mips = 0, arr = 0; DXGI_FORMAT fmt = DXGI_FORMAT_UNKNOWN, viewFmt = DXGI_FORMAT_UNKNOWN;
               UINT rowBytes = 0; bool isHdrSrc = false, isOut = false; std::vector<uint8_t> data; std::string why; };
struct TmCb { UINT slot = 0, size = 0; std::vector<uint8_t> data; };
struct TmDump {
    std::atomic<int> state{0};   // 0 쉼, 1 바람, 2 톤맵 패스 지나는 중(다음 묶기에서 읽음), 3 읽음, 4 씀
    std::vector<uint8_t> ps, vs;
    uint64_t psHash = 0, vsHash = 0;
    std::vector<TmTex> tex;
    std::vector<TmCb> cb;
    std::vector<D3D11_SAMPLER_DESC> smp;
    std::vector<UINT> smpSlot;
    std::string note;
    int frames = 0;
    // 시험 내내: 톤맵 패스 픽셀 셰이더 종류
    struct Seen { void *ps; uint64_t hash; uint64_t n; };
    Seen seen[8] = {};
    int nSeen = 0;
    bool after = false;          // 바로 앞 묶기가 톤맵 패스였음
};
static TmDump g_tm;
static size_t FmtBytes(DXGI_FORMAT f) {
    switch (f) {
    case DXGI_FORMAT_R32G32B32A32_FLOAT: case DXGI_FORMAT_R32G32B32A32_TYPELESS: return 16;
    case DXGI_FORMAT_R16G16B16A16_FLOAT: case DXGI_FORMAT_R16G16B16A16_TYPELESS: case DXGI_FORMAT_R16G16B16A16_UNORM: case DXGI_FORMAT_R32G32_FLOAT: return 8;
    case DXGI_FORMAT_R8_UNORM: case DXGI_FORMAT_R8_TYPELESS: case DXGI_FORMAT_R8_UINT: case DXGI_FORMAT_R8_SNORM: case DXGI_FORMAT_R8_SINT:
    case DXGI_FORMAT_A8_UNORM: return 1;
    case DXGI_FORMAT_R16_FLOAT: case DXGI_FORMAT_R16_UNORM: case DXGI_FORMAT_R8G8_UNORM: return 2;
    default: return 4;
    }
}
// 그림 하나를 스테이징으로 복사해 바로 읽음 (한 번만, 시험 시작 때라 잠깐 멈춤은 괜찮음)
static void TmReadTex(ID3D11Resource *r, TmTex &t) {
    ID3D11Texture2D *t2 = nullptr;
    ID3D11Texture3D *t3 = nullptr;
    ID3D11Resource *st = nullptr;
    UINT sub = 0;
    if (SUCCEEDED(r->QueryInterface(__uuidof(ID3D11Texture2D), (void **)&t2)) && t2) {
        D3D11_TEXTURE2D_DESC d; t2->GetDesc(&d);
        t.dim = 2; t.w = d.Width; t.h = d.Height; t.dpt = 1; t.mips = d.MipLevels; t.arr = d.ArraySize; t.fmt = d.Format;
        if (d.SampleDesc.Count != 1) { t.why = "다중 표본"; SafeRel(t2); return; }
        d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ; d.MiscFlags = 0;
        d.MipLevels = 1; d.ArraySize = 1;
        ID3D11Texture2D *s = nullptr;
        if (SUCCEEDED(g_L.createTex2D(g_L.dev, &d, nullptr, &s)) && s) {
            g_L.imm->CopySubresourceRegion(s, 0, 0, 0, 0, t2, 0, nullptr);
            st = s;
        } else t.why = "스테이징 실패";
        SafeRel(t2);
    } else if (SUCCEEDED(r->QueryInterface(__uuidof(ID3D11Texture3D), (void **)&t3)) && t3) {
        D3D11_TEXTURE3D_DESC d; t3->GetDesc(&d);
        t.dim = 3; t.w = d.Width; t.h = d.Height; t.dpt = d.Depth; t.mips = d.MipLevels; t.arr = 1; t.fmt = d.Format;
        d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ; d.MiscFlags = 0; d.MipLevels = 1;
        ID3D11Texture3D *s = nullptr;
        if (SUCCEEDED(g_L.dev->CreateTexture3D(&d, nullptr, &s)) && s) {
            g_L.imm->CopySubresourceRegion(s, 0, 0, 0, 0, t3, 0, nullptr);
            st = s;
        } else t.why = "3D 스테이징 실패";
        SafeRel(t3);
    } else {
        t.why = "2D·3D 그림 아님";
        return;
    }
    if (!st) return;
    if ((t.fmt >= DXGI_FORMAT_BC1_TYPELESS && t.fmt <= DXGI_FORMAT_BC5_SNORM) || (t.fmt >= DXGI_FORMAT_BC6H_TYPELESS && t.fmt <= DXGI_FORMAT_BC7_UNORM_SRGB)) {
        t.why = "압축 형식(읽기 안 함)";
        st->Release();
        return;
    }
    D3D11_MAPPED_SUBRESOURCE m = {};
    if (SUCCEEDED(o_Map(g_L.imm, st, sub, D3D11_MAP_READ, 0, &m))) {
        size_t bpp = FmtBytes(t.fmt);
        t.rowBytes = (UINT)std::min<size_t>((size_t)t.w * bpp, m.RowPitch);   // 줄 너비를 넘겨 읽지 않게
        if ((uint64_t)t.rowBytes * t.h * t.dpt < (64ull << 20)) {
            t.data.resize((size_t)t.rowBytes * t.h * t.dpt);
            for (UINT z = 0; z < t.dpt; z++)
                for (UINT y = 0; y < t.h; y++)
                    memcpy(&t.data[((size_t)z * t.h + y) * t.rowBytes], (const uint8_t *)m.pData + (size_t)z * m.DepthPitch + (size_t)y * m.RowPitch, t.rowBytes);
        } else t.why = "너무 큼";
        o_Unmap(g_L.imm, st, sub);
    } else t.why = "읽기 실패";
    st->Release();
}
static void TmCapture(ID3D11Resource *rt0) {
    TmDump &d = g_tm;
    void *ps = g_tmPassPs;   // 톤맵 패스에서 묶은 셰이더 (지금은 떼어져 있음)
    bool okPs = ps && BcGet(ps, d.ps);
    bool okVs = false;
    d.psHash = okPs ? Fnv64(d.ps.data(), d.ps.size()) : 0;
    d.vsHash = 0;
    ID3D11ShaderResourceView *sv[16] = {};
    g_L.imm->PSGetShaderResources(0, 16, sv);
    for (UINT i = 0; i < 16; i++) {
        if (!sv[i]) continue;
        TmTex t;
        t.slot = i;
        D3D11_SHADER_RESOURCE_VIEW_DESC vd; sv[i]->GetDesc(&vd);
        t.viewFmt = vd.Format;
        ID3D11Resource *r = nullptr;
        sv[i]->GetResource(&r);
        if (r) {
            t.isHdrSrc = g_hdr.src11 && r == (ID3D11Resource *)g_hdr.src11;
            TmReadTex(r, t);
            r->Release();
        }
        d.tex.push_back(std::move(t));
        sv[i]->Release();
    }
    if (rt0) {   // 결과 그림(톤맵 결과): 이 묶기 바로 전 그리기가 끝난 값
        TmTex t;
        t.slot = 100;
        t.isOut = true;
        TmReadTex(rt0, t);
        d.tex.push_back(std::move(t));
    }
    ID3D11Buffer *cb[8] = {};
    g_L.imm->PSGetConstantBuffers(0, 8, cb);
    for (UINT i = 0; i < 8; i++) {
        if (!cb[i]) continue;
        D3D11_BUFFER_DESC bd; cb[i]->GetDesc(&bd);
        TmCb c; c.slot = i; c.size = bd.ByteWidth;
        D3D11_BUFFER_DESC sd = {};
        sd.ByteWidth = bd.ByteWidth; sd.Usage = D3D11_USAGE_STAGING; sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ID3D11Buffer *s = nullptr;
        if (SUCCEEDED(g_L.dev->CreateBuffer(&sd, nullptr, &s)) && s) {
            g_L.imm->CopyResource(s, cb[i]);
            D3D11_MAPPED_SUBRESOURCE m = {};
            if (SUCCEEDED(o_Map(g_L.imm, s, 0, D3D11_MAP_READ, 0, &m))) {
                c.data.assign((const uint8_t *)m.pData, (const uint8_t *)m.pData + bd.ByteWidth);
                o_Unmap(g_L.imm, s, 0);
            }
            s->Release();
        }
        d.cb.push_back(std::move(c));
        cb[i]->Release();
    }
    ID3D11SamplerState *sm[8] = {};
    g_L.imm->PSGetSamplers(0, 8, sm);
    for (UINT i = 0; i < 8; i++) {
        if (!sm[i]) continue;
        D3D11_SAMPLER_DESC sdsc; sm[i]->GetDesc(&sdsc);
        d.smp.push_back(sdsc); d.smpSlot.push_back(i);
        sm[i]->Release();
    }
    d.note = Fmt("픽셀 셰이더 %s(%zu바이트, 묶은 것 %s), 입력 그림 %zu, 상수 버퍼 %zu, 표본기 %zu", okPs ? "있음" : "바이트코드 못 찾음", d.ps.size(),
                 ps ? "봄" : "못 봄", d.tex.size(), d.cb.size(), d.smp.size());
    (void)okVs;
    d.state = 3;
    LOG("톤맵 패스 상태 읽음: %s", d.note.c_str());
}
// HdrOnOMSet 에서 부름 (묶기마다, 원래 OMSet 보다 먼저): tm = 이번 묶기가 톤맵 패스
static void TmOnOMSet(bool tm) {
    if (!g_bc) return;
    if (g_tm.after && !tm) {
        // 바로 앞 패스가 톤맵 → 그 패스에서 묶은 셰이더, 지금 남아 있는 입력은 톤맵 그리기 때 것
        void *ps = g_tmPassPs;
        if (ps) {
            int k = 0;
            for (; k < g_tm.nSeen; k++) if (g_tm.seen[k].ps == ps) { g_tm.seen[k].n++; break; }
            if (k == g_tm.nSeen && k < 8) {
                std::vector<uint8_t> bc;
                uint64_t h = BcGet(ps, bc) ? Fnv64(bc.data(), bc.size()) : 0;
                g_tm.seen[k] = {ps, h, 1};
                g_tm.nSeen++;
                LOG("톤맵 패스 픽셀 셰이더 %d번째 종류: 지문 %016llx (%zu바이트)", k + 1, (unsigned long long)h, bc.size());
            }
        }
        if (g_tm.state.load() == 2) {
            ID3D11RenderTargetView *rv = nullptr;
            g_L.imm->OMGetRenderTargets(1, &rv, nullptr);
            ID3D11Resource *r = nullptr;
            if (rv) { rv->GetResource(&r); rv->Release(); }
            TmCapture(r);
            SafeRel(r);
        }
    }
    if (tm && g_tm.state.load() == 1) g_tm.state = 2;
    g_tm.after = tm;
}
// 시험 스레드: 읽은 것을 파일로 (기록 폴더\톤맵\)
static std::string TmWrite() {
    TmDump &d = g_tm;
    CreateDirectoryW((g_runDir + L"톤맵").c_str(), nullptr);
    std::string txt, sum;
    txt += Fmt("톤맵 패스 상태 (%s)\r\n%s\r\n\r\n", LAYER_VERSION, d.note.c_str());
    txt += Fmt("픽셀 셰이더 지문 %016llx, 꼭짓점 %016llx\r\n\r\n", (unsigned long long)d.psHash, (unsigned long long)d.vsHash);
    HMODULE m = LoadLibraryW((std::wstring(g_sysDir) + L"\\d3dcompiler_47.dll").c_str());
    typedef HRESULT(WINAPI * PFN_Dis)(LPCVOID, SIZE_T, UINT, LPCSTR, ID3DBlob **);
    auto dis = m ? (PFN_Dis)GetProcAddress(m, "D3DDisassemble") : nullptr;
    auto dump = [&](const std::vector<uint8_t> &bc, const wchar_t *bin, const wchar_t *asmName) {
        if (bc.empty()) return std::string("없음");
        WriteAll(std::wstring(L"톤맵\\") + bin, bc.data(), bc.size());
        ID3DBlob *b = nullptr;
        if (dis && SUCCEEDED(dis(bc.data(), bc.size(), 0, nullptr, &b)) && b) {
            WriteAll(std::wstring(L"톤맵\\") + asmName, b->GetBufferPointer(), b->GetBufferSize() ? b->GetBufferSize() - 1 : 0);
            b->Release();
            return std::string("풀어 씀");
        }
        return std::string("바이트코드만 (풀기 실패)");
    };
    std::string a1 = dump(d.ps, L"톤맵_PS.dxbc", L"톤맵_PS.asm");
    txt += Fmt("픽셀 셰이더: %s\r\n\r\n[입력 그림]\r\n", a1.c_str());
    for (auto &t : d.tex) {
        std::wstring fn = t.isOut ? L"결과" : (L"t" + std::to_wstring(t.slot));
        fn += L"_" + std::to_wstring(t.w) + L"x" + std::to_wstring(t.h) + (t.dim == 3 ? L"x" + std::to_wstring(t.dpt) : L"") + L"_형식" + std::to_wstring((int)t.fmt) + L".bin";
        bool w = !t.data.empty() && WriteAll(L"톤맵\\" + fn, t.data.data(), t.data.size());
        std::string line = Fmt("%s %s: %dD %ux%u%s 형식 %d (보기 형식 %d) 밉 %u 배열 %u%s%s → %s", t.isOut ? "결과(그림판 0)" : Fmt("t%u", t.slot).c_str(),
                               t.isHdrSrc ? "[게임 HDR 원본]" : "", t.dim, t.w, t.h, t.dim == 3 ? Fmt("x%u", t.dpt).c_str() : "", (int)t.fmt, (int)t.viewFmt, t.mips, t.arr,
                               t.why.empty() ? "" : (" — " + t.why).c_str(), "", w ? W2U(fn).c_str() : "안 씀");
        txt += line + "\r\n";
        sum += Fmt("%s%s %dD %ux%u%s f%d; ", t.isOut ? "결과" : Fmt("t%u", t.slot).c_str(), t.isHdrSrc ? "(HDR원본)" : "", t.dim, t.w, t.h,
                   t.dim == 3 ? Fmt("x%u", t.dpt).c_str() : "", (int)t.fmt);
    }
    txt += "\r\n[상수 버퍼]\r\n";
    for (auto &c : d.cb) {
        txt += Fmt("b%u: %u바이트\r\n", c.slot, c.size);
        for (size_t i = 0; i + 16 <= c.data.size() && i < 4096; i += 16) {
            float f[4]; memcpy(f, &c.data[i], 16);
            uint32_t u[4]; memcpy(u, &c.data[i], 16);
            txt += Fmt("  c%-3zu %12.6g %12.6g %12.6g %12.6g   (%08x %08x %08x %08x)\r\n", i / 16, f[0], f[1], f[2], f[3], u[0], u[1], u[2], u[3]);
        }
        WriteAll(L"톤맵\\b" + std::to_wstring(c.slot) + L".bin", c.data.data(), c.data.size());
    }
    txt += "\r\n[표본기]\r\n";
    for (size_t i = 0; i < d.smp.size(); i++) {
        auto &s = d.smp[i];
        txt += Fmt("s%u: 거르기 0x%x, 주소 %d/%d/%d, 밉 기준 %.2f, 비교 %d, 밉 %.1f~%.1f\r\n", d.smpSlot[i], (unsigned)s.Filter, (int)s.AddressU, (int)s.AddressV,
                   (int)s.AddressW, s.MipLODBias, (int)s.ComparisonFunc, s.MinLOD, s.MaxLOD);
    }
    txt += "\r\n[시험 동안 톤맵 패스에서 본 픽셀 셰이더 종류]\r\n";
    for (int k = 0; k < d.nSeen; k++) txt += Fmt("  %d. 지문 %016llx — %llu번\r\n", k + 1, (unsigned long long)d.seen[k].hash, (unsigned long long)d.seen[k].n);
    WriteAll(L"톤맵\\톤맵_상태.txt", txt.data(), txt.size());
    // 메모리 놓기
    for (auto &t : d.tex) { t.data.clear(); t.data.shrink_to_fit(); }
    d.state = 4;
    return Fmt("%s | 셰이더 %s | %s", d.note.c_str(), a1.c_str(), sum.c_str());
}
static std::string TmSeenStr() {
    std::string s;
    for (int k = 0; k < g_tm.nSeen; k++) s += Fmt("%s%016llx×%llu", k ? ", " : "", (unsigned long long)g_tm.seen[k].hash, (unsigned long long)g_tm.seen[k].n);
    return s.empty() ? "없음" : s;
}
