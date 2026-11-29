// ======================================================================================
// 12단계 R2 — 게임 그림·글꼴을 게임 파일에서 직접 읽는 부분 (윈도우 없는 순수 계산만, 리눅스에서 시험함)
//  · RDB 색인(.rdb) → 항목 자리(.rdb.binN, 위치·크기) → IDRK 묶음 풀기(zlib 조각)
//  · G1T(그림 묶음) 한 쪽의 한 칸을 BC3/BC1/BGRA 에서 풀기
//  · 스프라이트 표(이름 → 쪽·uv)
//  · G1N 글꼴(게임 한글 글꼴 font_KR) 글자 그림 + 글줄 그리기(테두리)
//  모드 파일에 게임 그림을 넣지 않음 — 사용자 PC 의 게임 파일에서 실행 때 읽음
// ======================================================================================
#pragma once
#include <cstdint>
#include <cstring>
#include <cmath>
#include <string>
#include <vector>
#include <unordered_map>
#include <algorithm>

namespace ga {

// ---------------------------------------------------------------- inflate (RFC1951, zlib 머리 2바이트는 건너뜀)
struct InfIn {
    const uint8_t *p, *e;
    uint32_t bb = 0; int bc = 0; bool err = false;
    int bit() {
        if (!bc) { if (p >= e) { err = true; return 0; } bb = *p++; bc = 8; }
        int b = bb & 1; bb >>= 1; bc--; return b;
    }
    int bits(int n) {
        uint32_t v = bb; int have = bc;
        while (have < n) { if (p >= e) { err = true; return 0; } v |= (uint32_t)(*p++) << have; have += 8; }
        bb = v >> n; bc = have - n;
        return (int)(v & ((1u << n) - 1));
    }
};
struct Huff { uint16_t cnt[16]; uint16_t sym[320]; };
static int HuffBuild(Huff &h, const uint8_t *len, int n) {
    memset(h.cnt, 0, sizeof(h.cnt));
    for (int i = 0; i < n; i++) h.cnt[len[i]]++;
    if (h.cnt[0] == n) return 0;
    int left = 1;
    for (int l = 1; l < 16; l++) { left <<= 1; left -= h.cnt[l]; if (left < 0) return -1; }
    uint16_t offs[16]; offs[1] = 0;
    for (int l = 1; l < 15; l++) offs[l + 1] = offs[l] + h.cnt[l];
    for (int i = 0; i < n; i++) if (len[i]) h.sym[offs[len[i]]++] = (uint16_t)i;
    return left;
}
static int HuffDec(InfIn &in, const Huff &h) {
    int code = 0, first = 0, index = 0;
    for (int l = 1; l < 16; l++) {
        code |= in.bit();
        int count = h.cnt[l];
        if (code - count < first) return h.sym[index + (code - first)];
        index += count; first += count; first <<= 1; code <<= 1;
        if (in.err) return -1;
    }
    return -1;
}
static const uint16_t kLBase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
static const uint8_t kLExt[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
static const uint16_t kDBase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
static const uint8_t kDExt[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
static bool InfCodes(InfIn &in, std::vector<uint8_t> &out, const Huff &lc, const Huff &dc) {
    for (;;) {
        int s = HuffDec(in, lc);
        if (s < 0 || in.err) return false;
        if (s < 256) { out.push_back((uint8_t)s); continue; }
        if (s == 256) return true;
        s -= 257; if (s >= 29) return false;
        int len = kLBase[s] + in.bits(kLExt[s]);
        int d = HuffDec(in, dc); if (d < 0 || d >= 30) return false;
        size_t dist = kDBase[d] + in.bits(kDExt[d]);
        if (in.err || dist > out.size()) return false;
        size_t from = out.size() - dist;
        for (int i = 0; i < len; i++) out.push_back(out[from + i]);
    }
}
// zlib 한 덩어리 → out 뒤에 붙임
static bool Inflate(const uint8_t *src, size_t n, std::vector<uint8_t> &out) {
    if (n < 2 || (src[0] & 15) != 8 || ((src[0] << 8) | src[1]) % 31) return false;
    InfIn in{src + 2, src + n};
    static Huff fl, fd; static bool fixedOk = false;
    if (!fixedOk) {
        uint8_t l[320];
        for (int i = 0; i < 144; i++) l[i] = 8;
        for (int i = 144; i < 256; i++) l[i] = 9;
        for (int i = 256; i < 280; i++) l[i] = 7;
        for (int i = 280; i < 288; i++) l[i] = 8;
        HuffBuild(fl, l, 288);
        for (int i = 0; i < 30; i++) l[i] = 5;
        HuffBuild(fd, l, 30);
        fixedOk = true;
    }
    int last;
    do {
        last = in.bit();
        int type = in.bits(2);
        if (in.err) return false;
        if (type == 0) {
            in.bb = 0; in.bc = 0;
            if (in.e - in.p < 4) return false;
            unsigned len = in.p[0] | (in.p[1] << 8), nlen = in.p[2] | (in.p[3] << 8);
            in.p += 4;
            if ((len ^ 0xffff) != nlen || (size_t)(in.e - in.p) < len) return false;
            out.insert(out.end(), in.p, in.p + len); in.p += len;
        } else if (type == 1) {
            if (!InfCodes(in, out, fl, fd)) return false;
        } else if (type == 2) {
            int nlen = in.bits(5) + 257, ndist = in.bits(5) + 1, ncode = in.bits(4) + 4;
            static const uint8_t ord[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
            uint8_t lens[320] = {};
            for (int i = 0; i < ncode; i++) lens[ord[i]] = (uint8_t)in.bits(3);
            Huff lh; if (HuffBuild(lh, lens, 19) != 0) return false;
            int idx = 0; memset(lens, 0, sizeof(lens));
            while (idx < nlen + ndist) {
                int sym = HuffDec(in, lh);
                if (sym < 0) return false;
                if (sym < 16) lens[idx++] = (uint8_t)sym;
                else {
                    int len = 0, rep;
                    if (sym == 16) { if (!idx) return false; len = lens[idx - 1]; rep = 3 + in.bits(2); }
                    else if (sym == 17) rep = 3 + in.bits(3);
                    else rep = 11 + in.bits(7);
                    if (idx + rep > nlen + ndist) return false;
                    while (rep--) lens[idx++] = (uint8_t)len;
                }
            }
            Huff lc, dc;
            int e1 = HuffBuild(lc, lens, nlen);
            if (e1 < 0 || (e1 > 0 && nlen - lc.cnt[0] != 1)) return false;
            int e2 = HuffBuild(dc, lens + nlen, ndist);
            if (e2 < 0 || (e2 > 0 && ndist - dc.cnt[0] != 1)) return false;
            if (!InfCodes(in, out, lc, dc)) return false;
        } else return false;
    } while (!last);
    return true;
}

// ---------------------------------------------------------------- RDB 색인
struct RdbEnt { uint32_t ktid = 0, type = 0; uint64_t fsz = 0, off = 0, csz = 0; int bin = -1; bool loc = false; };
static inline uint64_t U64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return v; }
static inline uint32_t U32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static inline uint16_t U16(const uint8_t *p) { uint16_t v; memcpy(&v, p, 2); return v; }
static inline float F32(const uint8_t *p) { float v; memcpy(&v, p, 4); return v; }
static bool RdbFind(const std::vector<uint8_t> &idx, uint32_t ktid, RdbEnt &out) {
    if (idx.size() < 32 || memcmp(idx.data(), "_DRK0000", 8)) return false;
    size_t i = 0, n = idx.size();
    auto next = [&](size_t from) { for (size_t k = from; k + 8 <= n; k++) if (!memcmp(&idx[k], "IDRK0000", 8)) return k; return n; };
    i = next(8);
    while (i + 0x30 <= n) {
        uint64_t esz = U64(&idx[i + 8]), slen = U64(&idx[i + 16]);
        if (esz < 0x30 || i + esz > n || slen > esz) { i = next(i + 8); continue; }
        uint32_t id = U32(&idx[i + 36]);
        if (id == ktid) {
            out.ktid = id; out.type = U32(&idx[i + 40]); out.fsz = U64(&idx[i + 24]);
            std::string s((const char *)&idx[i + esz - slen], (size_t)slen);
            s = s.c_str();
            size_t at = s.find('@'), hs = s.find('#'), am = s.find('&');
            if (at == std::string::npos) { out.loc = false; return true; }
            out.off = strtoull(s.substr(0, at).c_str(), nullptr, 16);
            size_t e1 = std::min(hs, am);
            out.csz = strtoull(s.substr(at + 1, e1 == std::string::npos ? std::string::npos : e1 - at - 1).c_str(), nullptr, 16);
            out.bin = -1;
            if (hs != std::string::npos) {
                size_t e2 = am == std::string::npos || am < hs ? std::string::npos : am - hs - 1;
                out.bin = (int)strtol(s.substr(hs + 1, e2).c_str(), nullptr, 16);
            }
            out.loc = true;
            return true;
        }
        i += (size_t)esz;
        if (i + 8 <= n && memcmp(&idx[i], "IDRK0000", 8)) i = next(i);
    }
    return false;
}
// IDRK 묶음 → 풀린 본문
static bool IdrkUnpack(const uint8_t *b, size_t n, std::vector<uint8_t> &out, std::string &why) {
    if (n < 0x38 || memcmp(b, "IDRK0000", 8)) { why = "IDRK 머리 아님"; return false; }
    uint64_t total = U64(b + 8), dsize = U64(b + 16), usize = U64(b + 24);
    if (usize > (1ull << 31)) { why = "크기 이상"; return false; }
    out.clear();
    if (dsize == usize) {
        if (total < dsize || total > n) { why = "평문 크기 이상"; return false; }
        out.assign(b + (total - dsize), b + total);
        return true;
    }
    out.reserve((size_t)usize);
    auto okHdr = [&](size_t k) {
        if (k + 6 > n) return false;
        uint32_t cs = U32(b + k);
        return cs > 0 && cs < 0x200000 && k + 4 + cs <= n && b[k + 4] == 0x78 && ((b[k + 4] << 8) | b[k + 5]) % 31 == 0;
    };
    size_t k = 0x30;
    while (k < n && !okHdr(k)) k++;
    while (out.size() < usize && k < n) {
        uint32_t cs = U32(b + k);
        if (!Inflate(b + k + 4, cs, out)) { why = "zlib 풀기 실패"; return false; }
        k += 4 + cs;
        if (out.size() >= usize) break;
        while (k < n && !okHdr(k)) k++;
    }
    if (out.size() < usize) { why = "본문 모자람"; return false; }
    out.resize((size_t)usize);
    return true;
}

// ---------------------------------------------------------------- G1T
struct G1TTex { int fmt = 0, w = 0, h = 0; size_t off = 0, size = 0; };
static bool G1TList(const std::vector<uint8_t> &g, std::vector<G1TTex> &v) {
    if (g.size() < 0x20 || memcmp(g.data(), "GT1G", 4)) return false;
    uint32_t toff = U32(&g[0xC]), cnt = U32(&g[0x10]);
    if (toff + 4ull * cnt > g.size() || cnt > 4096) return false;
    v.clear();
    for (uint32_t k = 0; k < cnt; k++) {
        size_t p = toff + U32(&g[toff + 4 * k]);
        size_t end = k + 1 < cnt ? toff + U32(&g[toff + 4 * (k + 1)]) : g.size();
        if (p + 8 > g.size() || end > g.size() || end < p) return false;
        G1TTex t;
        t.fmt = g[p + 1];
        t.w = 1 << (g[p + 2] & 15); t.h = 1 << (g[p + 2] >> 4);
        size_t hs = 8;
        uint32_t es = p + 12 <= g.size() ? U32(&g[p + 8]) : 0;
        if (es == 0xc || es == 0x10 || es == 0x14 || es == 0x18) hs = 8 + es;
        t.off = p + hs; t.size = end - t.off;
        v.push_back(t);
    }
    return true;
}
static inline void Rgb565(uint16_t c, int &r, int &g, int &b) { r = ((c >> 11) & 31) * 255 / 31; g = ((c >> 5) & 63) * 255 / 63; b = (c & 31) * 255 / 31; }
// 한 쪽에서 (x,y,w,h) 칸을 RGBA(곧은 알파) 로
static bool G1TRect(const std::vector<uint8_t> &g, const G1TTex &t, int x0, int y0, int w, int h, std::vector<uint32_t> &rgba) {
    if (x0 < 0 || y0 < 0 || w <= 0 || h <= 0 || x0 + w > t.w || y0 + h > t.h) return false;
    rgba.assign((size_t)w * h, 0);
    const uint8_t *d = g.data() + t.off;
    if (t.fmt == 0x5b || t.fmt == 0x59) {   // BC3 / BC1
        int bsz = t.fmt == 0x5b ? 16 : 8, bw = (t.w + 3) / 4;
        if ((size_t)bw * ((t.h + 3) / 4) * bsz > t.size) return false;
        for (int by = y0 / 4; by <= (y0 + h - 1) / 4; by++)
            for (int bx = x0 / 4; bx <= (x0 + w - 1) / 4; bx++) {
                const uint8_t *blk = d + ((size_t)by * bw + bx) * bsz;
                uint8_t al[16];
                if (bsz == 16) {
                    int a0 = blk[0], a1 = blk[1], pal[8] = {a0, a1};
                    if (a0 > a1) for (int i = 1; i < 7; i++) pal[i + 1] = ((7 - i) * a0 + i * a1) / 7;
                    else { for (int i = 1; i < 5; i++) pal[i + 1] = ((5 - i) * a0 + i * a1) / 5; pal[6] = 0; pal[7] = 255; }
                    uint64_t bitsA = 0; for (int i = 0; i < 6; i++) bitsA |= (uint64_t)blk[2 + i] << (8 * i);
                    for (int i = 0; i < 16; i++) al[i] = (uint8_t)pal[(bitsA >> (3 * i)) & 7];
                    blk += 8;
                } else memset(al, 255, 16);
                uint16_t c0 = U16(blk), c1 = U16(blk + 2); uint32_t idx = U32(blk + 4);
                int r[4], gg[4], b[4];
                Rgb565(c0, r[0], gg[0], b[0]); Rgb565(c1, r[1], gg[1], b[1]);
                bool four = bsz == 16 || c0 > c1;
                if (four) { r[2] = (2 * r[0] + r[1]) / 3; gg[2] = (2 * gg[0] + gg[1]) / 3; b[2] = (2 * b[0] + b[1]) / 3; r[3] = (r[0] + 2 * r[1]) / 3; gg[3] = (gg[0] + 2 * gg[1]) / 3; b[3] = (b[0] + 2 * b[1]) / 3; }
                else { r[2] = (r[0] + r[1]) / 2; gg[2] = (gg[0] + gg[1]) / 2; b[2] = (b[0] + b[1]) / 2; r[3] = gg[3] = b[3] = 0; }
                for (int py = 0; py < 4; py++)
                    for (int px = 0; px < 4; px++) {
                        int X = bx * 4 + px - x0, Y = by * 4 + py - y0;
                        if (X < 0 || Y < 0 || X >= w || Y >= h) continue;
                        int i = py * 4 + px, ci = (idx >> (2 * i)) & 3;
                        uint8_t a = bsz == 16 ? al[i] : (uint8_t)((!four && ci == 3) ? 0 : 255);
                        rgba[(size_t)Y * w + X] = (uint32_t)r[ci] | ((uint32_t)gg[ci] << 8) | ((uint32_t)b[ci] << 16) | ((uint32_t)a << 24);
                    }
            }
        return true;
    }
    if (t.fmt == 0x00 || t.fmt == 0x01) {   // RGBA / BGRA
        if ((size_t)t.w * t.h * 4 > t.size) return false;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                const uint8_t *q = d + ((size_t)(y0 + y) * t.w + x0 + x) * 4;
                uint8_t R = t.fmt == 0 ? q[0] : q[2], G = q[1], B = t.fmt == 0 ? q[2] : q[0], A = q[3];
                rgba[(size_t)y * w + x] = R | (G << 8) | (B << 16) | ((uint32_t)A << 24);
            }
        return true;
    }
    return false;
}

// ---------------------------------------------------------------- 스프라이트 표 (f20de437)
struct SprRect { int page; float x0, y0, x1, y1; };
static bool SprFind(const std::vector<uint8_t> &t, const char *name, SprRect &r) {
    if (t.size() < 4) return false;
    uint32_t c = U32(t.data());
    if (4 + 104ull * c > t.size()) return false;
    for (uint32_t i = 0; i < c; i++) {
        const uint8_t *e = t.data() + 4 + 104 * i;
        if (strncmp((const char *)e, name, 64)) continue;
        r.page = (int)U32(e + 64);
        float f[8]; for (int k = 0; k < 8; k++) f[k] = F32(e + 68 + 4 * k);
        r.x0 = std::min(std::min(f[0], f[2]), std::min(f[4], f[6])); r.x1 = std::max(std::max(f[0], f[2]), std::max(f[4], f[6]));
        r.y0 = std::min(std::min(f[1], f[3]), std::min(f[5], f[7])); r.y1 = std::max(std::max(f[1], f[3]), std::max(f[5], f[7]));
        return true;
    }
    return false;
}

// ---------------------------------------------------------------- 스킨 (곧은 알파 RGBA + 보이는 칸)
struct Skin {
    int w = 0, h = 0;
    std::vector<uint32_t> rgba;
    int bx0 = 0, by0 = 0, bx1 = 0, by1 = 0;   // 알파 200 이상 칸
    bool ok() const { return w > 0 && h > 0; }
    void Bbox() {
        bx0 = w; by0 = h; bx1 = by1 = 0;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
                if ((rgba[(size_t)y * w + x] >> 24) >= 200) { bx0 = std::min(bx0, x); by0 = std::min(by0, y); bx1 = std::max(bx1, x + 1); by1 = std::max(by1, y + 1); }
        if (bx1 <= bx0) { bx0 = by0 = 0; bx1 = w; by1 = h; }
    }
};
static bool SkinFromAtlas(const std::vector<uint8_t> &g1t, const std::vector<G1TTex> &pages, const std::vector<uint8_t> &table, const char *name, Skin &s) {
    SprRect r;
    if (!SprFind(table, name, r) || r.page < 0 || r.page >= (int)pages.size()) return false;
    const G1TTex &t = pages[r.page];
    int x0 = (int)lroundf(r.x0 * t.w), y0 = (int)lroundf(r.y0 * t.h), x1 = (int)lroundf(r.x1 * t.w), y1 = (int)lroundf(r.y1 * t.h);
    if (!G1TRect(g1t, t, x0, y0, x1 - x0, y1 - y0, s.rgba)) return false;
    s.w = x1 - x0; s.h = y1 - y0; s.Bbox();
    return true;
}

// ---------------------------------------------------------------- G1N 글꼴 (첫 글꼴만 남김)
struct Font {
    bool ok = false;
    std::vector<uint16_t> map;      // 65536
    std::vector<uint8_t> ents;      // 12바이트씩
    std::vector<uint8_t> bits;      // 4비트 글자 그림
    int nglyph = 0;
    struct G { int w, h, adv; const uint8_t *nib; };
    bool Get(uint32_t c, G &g) const {
        if (!ok || c > 0xffff) return false;
        uint32_t gi = map[c];
        if (!gi && c) return false;
        if ((int)gi >= nglyph) return false;
        const uint8_t *e = &ents[gi * 12];
        g.w = e[0]; g.h = e[1]; g.adv = e[4];
        uint32_t off = U32(e + 8);
        if (off + (size_t)g.w * g.h / 2 > bits.size()) return false;
        g.nib = &bits[off];
        return true;
    }
    // 글자 하나의 자리: 영어 대문자는 게임 글꼴의 반각 대문자가 작은 대문자처럼 섞여 있어서(예: dLSS) 전각 대문자를 촘촘히 씀
    bool Layout(uint32_t c, G &g, float &left, float &adv) const {
        if (c >= 'A' && c <= 'Z' && Get(c - 'A' + 0xFF21, g)) {
            int x0 = g.w, x1 = -1;
            for (int y = 0; y < g.h; y++)
                for (int x = 0; x < g.w; x++) {
                    int k = y * g.w + x;
                    if (((g.nib[k >> 1] >> ((k & 1) ? 0 : 4)) & 15) > 2) { x0 = std::min(x0, x); x1 = std::max(x1, x); }
                }
            if (x1 >= x0) { left = 1.f - x0; adv = (float)(x1 - x0 + 3); return true; }
        }
        if (!Get(c, g)) return false;
        left = g.adv * 0.5f - g.w * 0.5f; adv = (float)g.adv;
        return true;
    }
};
static bool FontLoad(const std::vector<uint8_t> &d, Font &f, std::string &why) {
    if (d.size() < 0x40 || memcmp(d.data(), "_N1G", 4)) { why = "G1N 머리 아님"; return false; }
    uint32_t bm = U32(&d[0x14]), nf = U32(&d[0x1c]);
    if (nf < 1 || nf > 64) { why = "글꼴 수 이상"; return false; }
    uint32_t o0 = U32(&d[0x20]), o1 = nf > 1 ? U32(&d[0x24]) : bm;
    if (o0 + 0x20000ull > d.size() || o1 > d.size() || o1 < o0 + 0x20000 || bm > d.size()) { why = "표 자리 이상"; return false; }
    f.map.resize(65536);
    memcpy(f.map.data(), &d[o0], 0x20000);
    f.nglyph = (int)((o1 - o0 - 0x20000) / 12);
    f.ents.assign(d.begin() + o0 + 0x20000, d.begin() + o0 + 0x20000 + (size_t)f.nglyph * 12);
    uint64_t mx = 0;
    for (int i = 0; i < f.nglyph; i++) {
        const uint8_t *e = &f.ents[i * 12];
        mx = std::max<uint64_t>(mx, U32(e + 8) + (uint64_t)e[0] * e[1] / 2);
    }
    if (bm + mx > d.size()) { why = "글자 그림 모자람"; return false; }
    f.bits.assign(d.begin() + bm, d.begin() + bm + mx);
    f.ok = true;
    return true;
}
// 글줄 → 미리 곱한 BGRA (가로 w, 세로 h). scale = 화면 픽셀 / 글꼴 픽셀(글꼴 칸 32)
struct TextStyle { uint32_t fill = 0xffffff, outline = 0; float outA = 0, outR = 0, alpha = 1, bold = 0, blur = 0; };
struct TextImg { int w = 0, h = 0, padL = 0, padT = 0; float cellH = 0, penW = 0; std::vector<uint32_t> px; };
static float TextWidth(const Font &f, const std::wstring &s) {
    float x = 0, l, a; Font::G g;
    for (wchar_t c : s) { if (f.Layout((uint32_t)c, g, l, a)) x += a; else x += 16; }
    return x;
}
static void TextRender(const Font &f, const std::wstring &s, float scale, const TextStyle &st, TextImg &out) {
    // 1) 글꼴 해상도 바탕에 글자 알파를 깜 (겹치면 큰 값)
    int W = (int)ceilf(TextWidth(f, s)) + 34, H = 32;
    std::vector<float> a((size_t)W * H, 0.f);
    float pen = 3;
    Font::G g;
    for (wchar_t c : s) {
        float lo, ad;
        if (!f.Layout((uint32_t)c, g, lo, ad)) { pen += 16; continue; }
        int left = (int)lroundf(pen + lo) + 1;
        for (int y = 0; y < g.h && y < H; y++)
            for (int x = 0; x < g.w; x++) {
                int k = y * g.w + x;
                int v = (g.nib[k >> 1] >> ((k & 1) ? 0 : 4)) & 15;
                int X = left + x; if (X < 0 || X >= W || !v) continue;
                float &dst = a[(size_t)y * W + X];
                dst = std::max(dst, v / 15.f);
            }
        pen += ad;
    }
    // 2) 화면 크기로 (넓이 평균 / 쌍선형)
    int pad = (int)ceilf(st.outR + st.bold + 2 * st.blur) + 2;
    int ow = (int)ceilf(W * scale) + 2 * pad, oh = (int)ceilf(H * scale) + 2 * pad;
    std::vector<float> b((size_t)ow * oh, 0.f);
    float inv = 1.f / scale;
    for (int y = 0; y < oh; y++)
        for (int x = 0; x < ow; x++) {
            float gx0 = (x - pad) * inv, gy0 = (y - pad) * inv, gx1 = gx0 + inv, gy1 = gy0 + inv;
            float v = 0;
            if (scale >= 1.f) {   // 키움: 쌍선형
                float sx = (x - pad + 0.5f) * inv - 0.5f, sy = (y - pad + 0.5f) * inv - 0.5f;
                int ix = (int)floorf(sx), iy = (int)floorf(sy); float fx = sx - ix, fy = sy - iy;
                auto at = [&](int X, int Y) { return (X < 0 || Y < 0 || X >= W || Y >= H) ? 0.f : a[(size_t)Y * W + X]; };
                v = at(ix, iy) * (1 - fx) * (1 - fy) + at(ix + 1, iy) * fx * (1 - fy) + at(ix, iy + 1) * (1 - fx) * fy + at(ix + 1, iy + 1) * fx * fy;
            } else {               // 줄임: 넓이 평균
                float sum = 0, area = 0;
                for (int Y = (int)floorf(gy0); Y < (int)ceilf(gy1); Y++)
                    for (int X = (int)floorf(gx0); X < (int)ceilf(gx1); X++) {
                        float wx = std::min(gx1, (float)X + 1) - std::max(gx0, (float)X), wy = std::min(gy1, (float)Y + 1) - std::max(gy0, (float)Y);
                        if (wx <= 0 || wy <= 0) continue;
                        float vv = (X < 0 || Y < 0 || X >= W || Y >= H) ? 0.f : a[(size_t)Y * W + X];
                        sum += vv * wx * wy; area += wx * wy;
                    }
                v = area > 0 ? sum / area : 0;
            }
            b[(size_t)y * ow + x] = v;
        }
    // 3) 굵게(원 안 최댓값) → 살짝 흐리게(가우스) — 게임 글자 두께·부드러움에 맞춤 (12단계 R2, 게임 화면과 화소 비교로 맞춘 값)
    auto dilate = [&](const std::vector<float> &src, float rr, std::vector<float> &dst) {
        dst.assign(src.size(), 0.f);
        int R = (int)ceilf(rr);
        for (int y = 0; y < oh; y++)
            for (int x = 0; x < ow; x++) {
                float m = 0;
                for (int dy = -R; dy <= R; dy++) {
                    int Y = y + dy; if (Y < 0 || Y >= oh) continue;
                    for (int dx = -R; dx <= R; dx++) {
                        int X = x + dx; if (X < 0 || X >= ow) continue;
                        float wgt = std::min(1.f, std::max(0.f, rr + 0.5f - sqrtf((float)(dx * dx + dy * dy))));
                        if (wgt > 0) m = std::max(m, src[(size_t)Y * ow + X] * wgt);
                    }
                }
                dst[(size_t)y * ow + x] = m;
            }
    };
    if (st.bold > 0) { std::vector<float> t2; dilate(b, st.bold, t2); b.swap(t2); }
    if (st.blur > 0.05f) {
        int R = (int)ceilf(st.blur * 3);
        std::vector<float> k(2 * R + 1); float ks = 0;
        for (int i = -R; i <= R; i++) { k[i + R] = expf(-(float)(i * i) / (2 * st.blur * st.blur)); ks += k[i + R]; }
        for (auto &v : k) v /= ks;
        std::vector<float> t2(b.size(), 0.f);
        for (int y = 0; y < oh; y++)
            for (int x = 0; x < ow; x++) { float v = 0; for (int i = -R; i <= R; i++) { int X = std::min(ow - 1, std::max(0, x + i)); v += b[(size_t)y * ow + X] * k[i + R]; } t2[(size_t)y * ow + x] = v; }
        for (int y = 0; y < oh; y++)
            for (int x = 0; x < ow; x++) { float v = 0; for (int i = -R; i <= R; i++) { int Y = std::min(oh - 1, std::max(0, y + i)); v += t2[(size_t)Y * ow + x] * k[i + R]; } b[(size_t)y * ow + x] = std::min(1.f, v); }
    }
    // 4) 테두리 (반지름 outR 원 안 최댓값, 끝은 부드럽게)
    std::vector<float> o;
    if (st.outA > 0 && st.outR > 0) dilate(b, st.outR, o);
    // 5) 합치기 (미리 곱한 BGRA)
    out.w = ow; out.h = oh; out.padL = pad + (int)lroundf(3 * scale); out.padT = pad; out.cellH = H * scale; out.penW = (pen - 3) * scale;
    out.px.assign((size_t)ow * oh, 0);
    float fr = ((st.fill >> 16) & 255) / 255.f, fg = ((st.fill >> 8) & 255) / 255.f, fb = (st.fill & 255) / 255.f;
    float orr = ((st.outline >> 16) & 255) / 255.f, og = ((st.outline >> 8) & 255) / 255.f, ob = (st.outline & 255) / 255.f;
    for (size_t i = 0; i < b.size(); i++) {
        float af = b[i] * st.alpha, ao = o.empty() ? 0.f : o[i] * st.outA * st.alpha;
        float A = af + ao * (1 - af);
        if (A <= 0.002f) continue;
        float R = fr * af + orr * ao * (1 - af), G = fg * af + og * ao * (1 - af), B = fb * af + ob * ao * (1 - af);
        auto q = [](float v) { int k = (int)lroundf(v * 255.f); return (uint32_t)std::min(255, std::max(0, k)); };
        out.px[i] = q(B) | (q(G) << 8) | (q(R) << 16) | (q(A) << 24);
    }
}

}  // namespace ga
