// 프레임 생성 모드 설치기 — 어느 운영체제에서나 같은 부분 (판 목록·파일 목록·지문·설치 계획)
// 글자는 전부 UTF-8 std::string. 경로 구분은 '/' 로 받고, 윈도우 쪽에서 '\' 로 바꿈.
#pragma once
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include <map>
#include <memory>
#include <algorithm>
#include <functional>
#include <cstdarg>
#include <ctime>
#include <cctype>

namespace fg {

// ---------------------------------------------------------------- JSON (작은 것)
struct J {
    enum T { NUL, BOOL, NUM, STR, ARR, OBJ } t = NUL;
    bool b = false; double n = 0; std::string s;
    std::vector<J> a; std::vector<std::pair<std::string, J>> o;
    const J &operator[](const char *k) const { static J nul; for (auto &p : o) if (p.first == k) return p.second; return nul; }
    std::string str(const char *k, const char *d = "") const { const J &v = (*this)[k]; return v.t == STR ? v.s : std::string(d); }
    double num(const char *k, double d = 0) const { const J &v = (*this)[k]; return v.t == NUM ? v.n : d; }
};
struct JParse {
    const char *p, *e; bool ok = true;
    void ws() { while (p < e && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++; }
    static void put8(std::string &o, uint32_t c) {
        if (c < 0x80) o += (char)c;
        else if (c < 0x800) { o += (char)(0xC0 | (c >> 6)); o += (char)(0x80 | (c & 63)); }
        else if (c < 0x10000) { o += (char)(0xE0 | (c >> 12)); o += (char)(0x80 | ((c >> 6) & 63)); o += (char)(0x80 | (c & 63)); }
        else { o += (char)(0xF0 | (c >> 18)); o += (char)(0x80 | ((c >> 12) & 63)); o += (char)(0x80 | ((c >> 6) & 63)); o += (char)(0x80 | (c & 63)); }
    }
    bool hex4(uint32_t &v) { if (e - p < 4) return false; v = 0; for (int i = 0; i < 4; i++) { char c = *p++; v <<= 4; if (c >= '0' && c <= '9') v |= c - '0'; else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10; else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10; else return false; } return true; }
    bool string(std::string &o) {
        if (p >= e || *p != '"') return false; p++;
        while (p < e && *p != '"') {
            char c = *p++;
            if (c != '\\') { o += c; continue; }
            if (p >= e) return false;
            c = *p++;
            switch (c) {
            case 'n': o += '\n'; break; case 't': o += '\t'; break; case 'r': o += '\r'; break; case 'b': o += '\b'; break; case 'f': o += '\f'; break;
            case 'u': { uint32_t v; if (!hex4(v)) return false;
                if (v >= 0xD800 && v < 0xDC00 && e - p >= 6 && p[0] == '\\' && p[1] == 'u') { p += 2; uint32_t lo; if (!hex4(lo)) return false; v = 0x10000 + ((v - 0xD800) << 10) + (lo - 0xDC00); }
                put8(o, v); break; }
            default: o += c;
            }
        }
        if (p >= e) return false; p++; return true;
    }
    bool val(J &v, int depth = 0) {
        if (depth > 40) return false;
        ws(); if (p >= e) return false;
        if (*p == '{') { v.t = J::OBJ; p++; ws(); if (p < e && *p == '}') { p++; return true; }
            for (;;) { ws(); std::string k; if (!string(k)) return false; ws(); if (p >= e || *p != ':') return false; p++;
                J c; if (!val(c, depth + 1)) return false; v.o.emplace_back(k, std::move(c)); ws();
                if (p < e && *p == ',') { p++; continue; } if (p < e && *p == '}') { p++; return true; } return false; } }
        if (*p == '[') { v.t = J::ARR; p++; ws(); if (p < e && *p == ']') { p++; return true; }
            for (;;) { J c; if (!val(c, depth + 1)) return false; v.a.push_back(std::move(c)); ws();
                if (p < e && *p == ',') { p++; continue; } if (p < e && *p == ']') { p++; return true; } return false; } }
        if (*p == '"') { v.t = J::STR; return string(v.s); }
        if (e - p >= 4 && !memcmp(p, "true", 4)) { v.t = J::BOOL; v.b = true; p += 4; return true; }
        if (e - p >= 5 && !memcmp(p, "false", 5)) { v.t = J::BOOL; p += 5; return true; }
        if (e - p >= 4 && !memcmp(p, "null", 4)) { v.t = J::NUL; p += 4; return true; }
        char *end = nullptr; std::string tmp(p, std::min<size_t>(64, e - p)); double d = strtod(tmp.c_str(), &end);
        if (end == tmp.c_str()) return false; v.t = J::NUM; v.n = d; p += end - tmp.c_str(); return true;
    }
};
inline bool ParseJson(const std::string &s, J &out) {
    JParse jp{s.data(), s.data() + s.size()};
    if (s.size() >= 3 && (unsigned char)s[0] == 0xEF && (unsigned char)s[1] == 0xBB && (unsigned char)s[2] == 0xBF) jp.p += 3;
    if (!jp.val(out)) return false; jp.ws(); return jp.p == jp.e;
}
inline std::string JEsc(const std::string &s) {
    std::string o = "\"";
    for (unsigned char c : s) { if (c == '"') o += "\\\""; else if (c == '\\') o += "\\\\"; else if (c == '\n') o += "\\n"; else if (c == '\r') o += "\\r"; else if (c == '\t') o += "\\t"; else if (c < 0x20) { char b[8]; snprintf(b, 8, "\\u%04x", c); o += b; } else o += (char)c; }
    return o + "\"";
}

// ---------------------------------------------------------------- SHA-256
struct Sha256 {
    uint32_t h[8]; uint64_t len = 0; uint8_t buf[64]; size_t bl = 0;
    Sha256() { static const uint32_t i[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19}; memcpy(h, i, 32); }
    static uint32_t R(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
    void blk(const uint8_t *p) {
        static const uint32_t k[64] = {0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
            0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
            0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
            0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
        uint32_t w[64];
        for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[i * 4] << 24 | (uint32_t)p[i * 4 + 1] << 16 | (uint32_t)p[i * 4 + 2] << 8 | p[i * 4 + 3];
        for (int i = 16; i < 64; i++) { uint32_t s0 = R(w[i - 15], 7) ^ R(w[i - 15], 18) ^ (w[i - 15] >> 3), s1 = R(w[i - 2], 17) ^ R(w[i - 2], 19) ^ (w[i - 2] >> 10); w[i] = w[i - 16] + s0 + w[i - 7] + s1; }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; i++) { uint32_t S1 = R(e, 6) ^ R(e, 11) ^ R(e, 25), ch = (e & f) ^ (~e & g), t1 = hh + S1 + ch + k[i] + w[i];
            uint32_t S0 = R(a, 2) ^ R(a, 13) ^ R(a, 22), mj = (a & b) ^ (a & c) ^ (b & c), t2 = S0 + mj;
            hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2; }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }
    void add(const void *d, size_t n) { const uint8_t *p = (const uint8_t *)d; len += n; while (n) { size_t c = std::min(n, 64 - bl); memcpy(buf + bl, p, c); bl += c; p += c; n -= c; if (bl == 64) { blk(buf); bl = 0; } } }
    std::string hex() {
        uint64_t bits = len * 8; uint8_t pad = 0x80; add(&pad, 1); uint8_t z = 0; while (bl != 56) add(&z, 1);
        uint8_t L[8]; for (int i = 0; i < 8; i++) L[i] = (uint8_t)(bits >> (56 - 8 * i)); add(L, 8);
        char o[65]; for (int i = 0; i < 8; i++) snprintf(o + i * 8, 9, "%08x", h[i]); return std::string(o, 64);
    }
};
inline std::string ShaOf(const std::string &d) { Sha256 s; s.add(d.data(), d.size()); return s.hex(); }

// ---------------------------------------------------------------- 판 번호 비교 (v1.0 < v1.0a < v1.1 < v1.10)
inline int VerCmp(const std::string &a, const std::string &b) {
    size_t i = 0, j = 0;
    auto skip = [](const std::string &s, size_t &k) { while (k < s.size() && (s[k] == 'v' || s[k] == 'V' || s[k] == '.' || s[k] == '-' || s[k] == '_' || s[k] == ' ')) k++; };
    for (;;) {
        skip(a, i); skip(b, j);
        if (i >= a.size() || j >= b.size()) return (i >= a.size()) == (j >= b.size()) ? 0 : (i >= a.size() ? -1 : 1);
        bool da = isdigit((unsigned char)a[i]), db = isdigit((unsigned char)b[j]);
        if (da && db) { long x = 0, y = 0; while (i < a.size() && isdigit((unsigned char)a[i])) x = x * 10 + (a[i++] - '0'); while (j < b.size() && isdigit((unsigned char)b[j])) y = y * 10 + (b[j++] - '0'); if (x != y) return x < y ? -1 : 1; }
        else if (da != db) return da ? 1 : -1;   // 숫자 > 글자 (v1.0a < v1.1)
        else { if (a[i] != b[j]) return (unsigned char)a[i] < (unsigned char)b[j] ? -1 : 1; i++; j++; }
    }
}

// ---------------------------------------------------------------- 판 목록·파일 목록
struct FileEnt { std::string path, sha, url; uint64_t size = 0; };
struct Manifest { std::string tag, date; std::vector<FileEnt> files; std::vector<std::string> remove; };
struct Release { std::string tag, date, title, game, manifest; std::vector<std::string> notes; };
struct Index { int installer = 0; std::string instUrl, instSha; uint64_t instSize = 0; std::vector<Release> rels; };

inline bool SafeRel(const std::string &p) {   // 게임 폴더 밖으로 못 나가게
    if (p.empty() || p[0] == '/' || p[0] == '\\' || p.find(':') != std::string::npos) return false;
    size_t s = 0;
    while (s <= p.size()) { size_t e = p.find_first_of("/\\", s); if (e == std::string::npos) e = p.size(); std::string part = p.substr(s, e - s); if (part == ".." || part.empty()) return false; s = e + 1; }
    return true;
}
inline bool ParseManifest(const std::string &txt, Manifest &m, std::string &why) {
    J j; if (!ParseJson(txt, j) || j.t != J::OBJ) { why = "파일 목록(JSON)을 읽지 못함"; return false; }
    m = Manifest(); m.tag = j.str("tag"); m.date = j.str("date");
    for (auto &f : j["files"].a) { FileEnt e; e.path = f.str("path"); e.sha = f.str("sha256"); e.url = f.str("url"); e.size = (uint64_t)f.num("size");
        if (!SafeRel(e.path) || e.sha.size() != 64) { why = "파일 목록 칸이 이상함: " + e.path; return false; } m.files.push_back(e); }
    for (auto &r : j["remove"].a) if (r.t == J::STR && SafeRel(r.s)) m.remove.push_back(r.s);
    if (m.tag.empty() || m.files.empty()) { why = "파일 목록에 판 번호나 파일이 없음"; return false; }
    return true;
}
inline std::string ManifestJson(const Manifest &m) {
    std::string o = "{\n  \"tag\": " + JEsc(m.tag) + ",\n  \"date\": " + JEsc(m.date) + ",\n  \"files\": [\n";
    for (size_t i = 0; i < m.files.size(); i++) { auto &f = m.files[i];
        o += "    {\"path\": " + JEsc(f.path) + ", \"size\": " + std::to_string(f.size) + ", \"sha256\": " + JEsc(f.sha) + (f.url.empty() ? "" : ", \"url\": " + JEsc(f.url)) + "}" + (i + 1 < m.files.size() ? ",\n" : "\n"); }
    o += "  ]";
    if (!m.remove.empty()) { o += ",\n  \"remove\": ["; for (size_t i = 0; i < m.remove.size(); i++) o += (i ? ", " : "") + JEsc(m.remove[i]); o += "]"; }
    return o + "\n}\n";
}
inline bool ParseIndex(const std::string &txt, Index &x, std::string &why) {
    J j; if (!ParseJson(txt, j) || j.t != J::OBJ) { why = "판 목록(JSON)을 읽지 못함"; return false; }
    x = Index(); x.installer = (int)j.num("installer"); x.instUrl = j.str("installer_url"); x.instSha = j.str("installer_sha256"); x.instSize = (uint64_t)j.num("installer_size");
    for (auto &r : j["releases"].a) { Release e; e.tag = r.str("tag"); e.date = r.str("date"); e.title = r.str("title"); e.game = r.str("game"); e.manifest = r.str("manifest");
        for (auto &n : r["notes"].a) if (n.t == J::STR) e.notes.push_back(n.s);
        if (!e.tag.empty() && !e.manifest.empty()) x.rels.push_back(e); }
    std::sort(x.rels.begin(), x.rels.end(), [](const Release &a, const Release &b) { return VerCmp(a.tag, b.tag) > 0; });
    if (x.rels.empty()) { why = "판 목록에 판이 없음"; return false; }
    return true;
}

// ---------------------------------------------------------------- 글자 도움
inline std::string Fmt(const char *f, ...) {
    char b[2048]; va_list a; va_start(a, f); vsnprintf(b, sizeof b, f, a); va_end(a); return b;
}
inline std::string HumanSize(uint64_t n) {
    if (n >= 1024ull * 1024 * 1024) return Fmt("%.1fGB", n / 1073741824.0);
    if (n >= 1024ull * 1024) return Fmt("%.1fMB", n / 1048576.0);
    if (n >= 1024) return Fmt("%.0fKB", n / 1024.0);
    return Fmt("%lluB", (unsigned long long)n);
}
inline std::string ShortDate(const std::string &d) {   // 2026-11-29 → 11월 29일
    int y, m, dd; if (sscanf(d.c_str(), "%d-%d-%d", &y, &m, &dd) == 3) return Fmt("%d월 %d일", m, dd); return d;
}
}  // namespace fg
