// 윈도우 Plat — 파일·인터넷(WinHTTP)·게임 켜짐·PC 정보(DXGI)·Steam 게임 폴더 찾기
#pragma once
#include "app.h"
#include <windows.h>
#include <winhttp.h>
#include <tlhelp32.h>
#include <shlobj.h>
#include <dxgi1_6.h>

namespace fg {
inline std::wstring WP(const std::string &s) {   // UTF-8 → 넓은 글자, '/' → '\'
    if (s.empty()) return L""; int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0); std::wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n); for (auto &c : w) if (c == L'/') c = L'\\'; return w;
}
inline std::string U8(const std::wstring &w) {
    if (w.empty()) return ""; int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr); std::string s(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &s[0], n, nullptr, nullptr); return s;
}
template <class T> struct Rel { T *p = nullptr; ~Rel() { if (p) p->Release(); } T **operator&() { return &p; } T *operator->() { return p; } };

struct WinPlat : Plat {
    bool exists(const std::string &p) override { return GetFileAttributesW(WP(p).c_str()) != INVALID_FILE_ATTRIBUTES; }
    bool readAll(const std::string &p, std::string &out, uint32_t &err) override {
        HANDLE h = CreateFileW(WP(p).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) { err = GetLastError(); return false; }
        LARGE_INTEGER sz; GetFileSizeEx(h, &sz); out.resize((size_t)sz.QuadPart); size_t got = 0;
        while (got < out.size()) { DWORD r = 0, want = (DWORD)std::min<size_t>(out.size() - got, 1 << 24); if (!ReadFile(h, &out[got], want, &r, nullptr) || !r) break; got += r; }
        out.resize(got); CloseHandle(h); return true;
    }
    bool writeAll(const std::string &p, const std::string &d, uint32_t &err) override {
        HANDLE h = CreateFileW(WP(p).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) { err = GetLastError(); return false; }
        size_t put = 0; bool ok = true;
        while (put < d.size()) { DWORD w = 0, want = (DWORD)std::min<size_t>(d.size() - put, 1 << 24); if (!WriteFile(h, d.data() + put, want, &w, nullptr) || !w) { err = GetLastError(); ok = false; break; } put += w; }
        if (ok && !FlushFileBuffers(h)) { /* 그래도 씀 */ }
        CloseHandle(h); if (!ok) DeleteFileW(WP(p).c_str()); return ok;
    }
    bool moveReplace(const std::string &a, const std::string &b, uint32_t &err) override { if (MoveFileExW(WP(a).c_str(), WP(b).c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true; err = GetLastError(); return false; }
    bool removeFile(const std::string &p, uint32_t &err) override { std::wstring w = WP(p); SetFileAttributesW(w.c_str(), FILE_ATTRIBUTE_NORMAL); if (DeleteFileW(w.c_str())) return true; err = GetLastError(); return err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND; }
    void mkdirs(const std::string &p) override { std::wstring w = WP(p); if (!w.empty()) SHCreateDirectoryExW(nullptr, w.c_str(), nullptr); }
    std::vector<std::string> list(const std::string &d) override {
        std::vector<std::string> v; WIN32_FIND_DATAW fd; HANDLE h = FindFirstFileW((WP(d) + L"\\*").c_str(), &fd); if (h == INVALID_HANDLE_VALUE) return v;
        do { std::wstring n = fd.cFileName; if (n == L"." || n == L"..") continue; v.push_back(U8(n) + ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? "/" : "")); } while (FindNextFileW(h, &fd));
        FindClose(h); return v;
    }
    int64_t mtime(const std::string &p) override {
        WIN32_FILE_ATTRIBUTE_DATA a; if (!GetFileAttributesExW(WP(p).c_str(), GetFileExInfoStandard, &a)) return 0;
        ULARGE_INTEGER u; u.LowPart = a.ftLastWriteTime.dwLowDateTime; u.HighPart = a.ftLastWriteTime.dwHighDateTime; return (int64_t)(u.QuadPart / 10000000ULL) - 11644473600LL;
    }
    uint64_t freeSpace(const std::string &d) override { ULARGE_INTEGER f; return GetDiskFreeSpaceExW(WP(d).c_str(), &f, nullptr, nullptr) ? f.QuadPart : 0; }
    std::string errText(uint32_t e) override {
        wchar_t *buf = nullptr; DWORD n;
        if (e >= 12000 && e <= 12200) n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_HMODULE | FORMAT_MESSAGE_IGNORE_INSERTS, GetModuleHandleW(L"winhttp.dll"), e, 0, (LPWSTR)&buf, 0, nullptr);
        else n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, e, 0, (LPWSTR)&buf, 0, nullptr);
        std::wstring w = n && buf ? std::wstring(buf, n) : L"(설명 없음)"; if (buf) LocalFree(buf);
        while (!w.empty() && (w.back() == L'\n' || w.back() == L'\r' || w.back() == L' ')) w.pop_back(); return U8(w);
    }
    bool http(const std::string &url, std::string &out, HttpRes &r, std::function<void(uint64_t, uint64_t)> prog, std::atomic<bool> *cancel) override {
        out.clear(); std::wstring wu = WP(url); for (auto &c : wu) if (c == L'\\') c = L'/';
        URL_COMPONENTS uc = {}; uc.dwStructSize = sizeof uc; wchar_t host[256] = {}, path[2048] = {};
        uc.lpszHostName = host; uc.dwHostNameLength = 255; uc.lpszUrlPath = path; uc.dwUrlPathLength = 2047;
        if (!WinHttpCrackUrl(wu.c_str(), 0, 0, &uc)) { r.err = GetLastError(); r.where = "주소 풀기"; return false; }
        HINTERNET s = WinHttpOpen(L"SAN14-FrameGen-Setup/1", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (!s) s = WinHttpOpen(L"SAN14-FrameGen-Setup/1", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (!s) { r.err = GetLastError(); r.where = "시작"; return false; }
        WinHttpSetTimeouts(s, 15000, 15000, 30000, 60000);
        DWORD proto = 0x00000800 | 0x00002000;   // TLS 1.2 | TLS 1.3
        WinHttpSetOption(s, WINHTTP_OPTION_SECURE_PROTOCOLS, &proto, sizeof proto);
        bool ok = false; HINTERNET c = nullptr, q = nullptr;
        do {
            c = WinHttpConnect(s, host, uc.nPort, 0); if (!c) { r.err = GetLastError(); r.where = "연결"; break; }
            q = WinHttpOpenRequest(c, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0);
            if (!q) { r.err = GetLastError(); r.where = "요청 만들기"; break; }
            if (!WinHttpSendRequest(q, L"Cache-Control: no-cache\r\nPragma: no-cache\r\n", (DWORD)-1, WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) { r.err = GetLastError(); r.where = "보내기"; break; }
            if (!WinHttpReceiveResponse(q, nullptr)) { r.err = GetLastError(); r.where = "응답 받기"; break; }
            DWORD st = 0, sl = sizeof st; WinHttpQueryHeaders(q, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &st, &sl, WINHTTP_NO_HEADER_INDEX); r.status = (int)st;
            if (st != 200) { ok = true; break; }
            wchar_t lenb[32] = {}; DWORD ll = sizeof lenb; uint64_t total = 0;
            if (WinHttpQueryHeaders(q, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, lenb, &ll, WINHTTP_NO_HEADER_INDEX)) total = _wcstoui64(lenb, nullptr, 10);
            if (total) out.reserve((size_t)total);
            std::vector<char> buf(1 << 16); bool fail = false;
            for (;;) {
                if (cancel && *cancel) { fail = true; r.where = "멈춤"; break; }
                DWORD got = 0; if (!WinHttpReadData(q, buf.data(), (DWORD)buf.size(), &got)) { r.err = GetLastError(); r.where = "받는 중"; fail = true; break; }
                if (!got) break; out.append(buf.data(), got); r.got = out.size(); if (prog) prog(out.size(), total);
            }
            ok = !fail;
        } while (0);
        if (q) WinHttpCloseHandle(q); if (c) WinHttpCloseHandle(c); WinHttpCloseHandle(s);
        return ok;
    }
    bool gameRunning(std::string &which) override {
        HANDLE sn = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0); if (sn == INVALID_HANDLE_VALUE) return false;
        PROCESSENTRY32W pe; pe.dwSize = sizeof pe; bool on = false;
        if (Process32FirstW(sn, &pe)) do {
            std::wstring n = pe.szExeFile; for (auto &ch : n) ch = towupper(ch);
            if (n.rfind(L"SAN14", 0) == 0 && n.size() > 4 && n.substr(n.size() - 4) == L".EXE" && n.find(L"LAUNCHER") == std::wstring::npos && n.find(L"TOOL") == std::wstring::npos) { which = U8(pe.szExeFile); on = true; break; }
        } while (Process32NextW(sn, &pe));
        CloseHandle(sn); return on;
    }
    SysInfo sysInfo() override {
        SysInfo si;
        typedef HRESULT(WINAPI * PFN)(REFIID, void **);
        HMODULE dx = LoadLibraryW(L"dxgi.dll"); PFN cf = dx ? (PFN)GetProcAddress(dx, "CreateDXGIFactory1") : nullptr;
        Rel<IDXGIFactory1> fac;
        if (!cf || FAILED(cf(__uuidof(IDXGIFactory1), (void **)&fac))) { si.gpuWhy = "(DXGI 를 열지 못함)"; return si; }
        Rel<IDXGIAdapter1> best; SIZE_T bestMem = 0;
        for (UINT i = 0;; i++) {
            IDXGIAdapter1 *a = nullptr; if (fac->EnumAdapters1(i, &a) == DXGI_ERROR_NOT_FOUND) break; if (!a) break;
            DXGI_ADAPTER_DESC1 d; a->GetDesc1(&d);
            if ((d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) || d.VendorId == 0x1414 || d.DedicatedVideoMemory < bestMem) { a->Release(); continue; }
            if (best.p) best.p->Release(); best.p = a; bestMem = d.DedicatedVideoMemory;
        }
        if (!best.p) { si.gpuWhy = "(그래픽카드를 찾지 못함)"; return si; }
        DXGI_ADAPTER_DESC1 d; best->GetDesc1(&d); si.gpu = U8(d.Description); si.vendor = d.VendorId;
        while (!si.gpu.empty() && si.gpu.back() == ' ') si.gpu.pop_back();
        LARGE_INTEGER v; if (SUCCEEDED(best->CheckInterfaceSupport(__uuidof(IDXGIDevice), &v))) {
            unsigned a = HIWORD(v.HighPart), b = LOWORD(v.HighPart), c = HIWORD(v.LowPart), e = LOWORD(v.LowPart);
            if (si.vendor == 0x10DE) { unsigned n = (c % 10) * 10000 + e; si.driver = Fmt("%u.%02u", n / 100, n % 100); } else si.driver = Fmt("%u.%u.%u.%u", a, b, c, e);
        }
        size_t k = si.gpu.find("RTX "); if (si.vendor == 0x10DE && k != std::string::npos) { int num = atoi(si.gpu.c_str() + k + 4); if (num >= 2000 && num < 10000) si.rtxGen = num / 1000 * 10; }
        si.hdr = 0;
        for (UINT o = 0;; o++) {
            IDXGIOutput *out = nullptr; if (best->EnumOutputs(o, &out) == DXGI_ERROR_NOT_FOUND || !out) break;
            IDXGIOutput6 *o6 = nullptr; if (SUCCEEDED(out->QueryInterface(__uuidof(IDXGIOutput6), (void **)&o6)) && o6) { DXGI_OUTPUT_DESC1 od; if (SUCCEEDED(o6->GetDesc1(&od)) && od.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020) si.hdr = 1; o6->Release(); }
            out->Release();
        }
        DEVMODEW dm = {}; dm.dmSize = sizeof dm;
        if (EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm)) {
            int w = dm.dmPelsWidth, h = dm.dmPelsHeight; std::string res = (w == 3840 && h == 2160) ? "4K" : (w == 2560 && h == 1440) ? "1440p" : (w == 1920 && h == 1080) ? "1080p" : Fmt("%dx%d", w, h);
            si.display = res + Fmt(" %dHz", (int)dm.dmDisplayFrequency);
        }
        DWORD hw = 0, sz = sizeof hw;
        if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\GraphicsDrivers", L"HwSchMode", RRF_RT_REG_DWORD, nullptr, &hw, &sz) == ERROR_SUCCESS) si.hags = hw == 2 ? 1 : 0;
        return si;
    }
    static std::string RegStr(HKEY root, const wchar_t *key, const wchar_t *val) {
        wchar_t b[1024]; DWORD sz = sizeof b; if (RegGetValueW(root, key, val, RRF_RT_REG_SZ, nullptr, b, &sz) == ERROR_SUCCESS) return U8(b); return "";
    }
    std::string savedFile() { wchar_t b[MAX_PATH]; if (FAILED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, b))) return ""; return Join(U8(b), "SAN14_FrameGen/game.txt"); }
    std::string findGame() override {
        auto ok = [&](const std::string &g) { static const char *ex[] = {"SAN14CE_KO.exe", "SAN14CE.exe", "SAN14_KO.exe", "SAN14.exe"}; for (auto x : ex) if (exists(Join(g, x))) return true; return false; };
        auto trim = [](std::string s) { while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' ' || s.back() == '"')) s.pop_back(); while (!s.empty() && (s[0] == '"' || s[0] == ' ' || (unsigned char)s[0] == 0xEF || (unsigned char)s[0] == 0xBB || (unsigned char)s[0] == 0xBF)) s.erase(0, 1); return s; };
        std::string t; uint32_t e;
        if (readAll(Join(DirOf(exePath()), "게임폴더.txt"), t, e)) { std::string g = trim(t); if (ok(g)) return g; }
        if (readAll(savedFile(), t, e)) { std::string g = trim(t); if (ok(g)) return g; }
        std::vector<std::string> libs;
        std::string sp = RegStr(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath");
        if (sp.empty()) sp = RegStr(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Valve\\Steam", L"InstallPath");
        if (!sp.empty()) {
            for (auto &c : sp) if (c == '/') c = '\\';
            libs.push_back(sp);
            if (readAll(Join(sp, "steamapps\\libraryfolders.vdf"), t, e)) {
                size_t p = 0; while ((p = t.find("\"path\"", p)) != std::string::npos) { size_t a = t.find('"', p + 6), b = a == std::string::npos ? a : t.find('"', a + 1); if (b == std::string::npos) break;
                    std::string lp = t.substr(a + 1, b - a - 1), o; for (size_t i = 0; i < lp.size(); i++) { if (lp[i] == '\\' && i + 1 < lp.size() && lp[i + 1] == '\\') { o += '\\'; i++; } else o += lp[i]; } libs.push_back(o); p = b; }
            }
        }
        libs.push_back("C:\\Program Files (x86)\\Steam"); libs.push_back("C:\\Program Files\\Steam"); libs.push_back("D:\\SteamLibrary"); libs.push_back("E:\\SteamLibrary");
        for (auto &l : libs) { std::string g = Join(l, "steamapps\\common\\Romance_of_the_Three_Kingdoms_14"); if (ok(g)) { for (auto &c : g) if (c == '/') c = '\\'; if (g.size() > 1 && g[1] == ':') g[0] = (char)toupper((unsigned char)g[0]); return g; } }
        return "";
    }
    void saveGame(const std::string &g) { std::string f = savedFile(); if (f.empty()) return; mkdirs(DirOf(f)); uint32_t e; writeAll(f, g, e); }
    std::string now() override { SYSTEMTIME s; GetLocalTime(&s); return Fmt("%04u-%02u-%02u %02u:%02u:%02u", s.wYear, s.wMonth, s.wDay, s.wHour, s.wMinute, s.wSecond); }
    std::string exePath() override { wchar_t b[MAX_PATH * 2]; DWORD n = GetModuleFileNameW(nullptr, b, MAX_PATH * 2); return U8(std::wstring(b, n)); }
    std::string winVer() override {
        typedef LONG(WINAPI * RGV)(PRTL_OSVERSIONINFOW); RGV f = (RGV)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion");
        RTL_OSVERSIONINFOW v = {}; v.dwOSVersionInfoSize = sizeof v; if (!f || f(&v) != 0) return "알 수 없음";
        return Fmt("Windows %s (빌드 %lu)", v.dwBuildNumber >= 22000 ? "11" : v.dwMajorVersion == 10 ? "10" : Fmt("%lu.%lu", v.dwMajorVersion, v.dwMinorVersion).c_str(), v.dwBuildNumber);
    }
};
}  // namespace fg
