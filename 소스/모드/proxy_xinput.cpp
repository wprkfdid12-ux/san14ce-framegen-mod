// XINPUT1_3.dll 대리 — 게임이 시작할 때 실어 주는 빈 자리.
// 하는 일: (1) XInput 함수는 윈도우 진짜 xinput1_3(없으면 xinput1_4)로 그대로 넘김
//          (2) 삼국지14 본 실행 파일일 때만 SAN14_DLSS\SAN14_DLSS.dll 을 실음
#include <windows.h>
#include <xinput.h>

static HMODULE g_real = nullptr;
static INIT_ONCE g_once = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK LoadReal(PINIT_ONCE, PVOID, PVOID *) {
    wchar_t sys[MAX_PATH];
    UINT n = GetSystemDirectoryW(sys, MAX_PATH);
    if (n == 0 || n > MAX_PATH - 20) return TRUE;
    wchar_t p[MAX_PATH];
    lstrcpyW(p, sys); lstrcatW(p, L"\\xinput1_3.dll");
    g_real = LoadLibraryW(p);
    if (!g_real) { lstrcpyW(p, sys); lstrcatW(p, L"\\xinput1_4.dll"); g_real = LoadLibraryW(p); }
    if (!g_real) { lstrcpyW(p, sys); lstrcatW(p, L"\\xinput9_1_0.dll"); g_real = LoadLibraryW(p); }
    return TRUE;
}
static FARPROC Real(const char *name) {
    InitOnceExecuteOnce(&g_once, LoadReal, nullptr, nullptr);
    return g_real ? GetProcAddress(g_real, name) : nullptr;
}

static bool IsGameExe(const wchar_t *path);
// 진입 기록: 게임 폴더 SAN14_기록\DLSS_기록\진입.log (대리가 실렸는지, 본체를 실었는지)
__attribute__((used)) static const char kMark[] = "SAN14DLSS-PROXY-R4";
static wchar_t g_dir[MAX_PATH * 2];   // 게임 폴더 (끝에 \)
static HMODULE g_body = nullptr;
static bool g_armed = false;   // 시험 메뉴 2번이 SAN14_DLSS\\arm.txt 를 만들었을 때만 본체를 실음
static INIT_ONCE g_bodyOnce = INIT_ONCE_STATIC_INIT;

static void Flag(const char *msg, bool fresh) {
    if (!g_dir[0]) return;
    wchar_t p[MAX_PATH * 2 + 32];
    lstrcpyW(p, g_dir); lstrcatW(p, L"SAN14_DLSS\\entry.txt");
    HANDLE f = CreateFileW(p, fresh ? GENERIC_WRITE : FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           fresh ? CREATE_ALWAYS : OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    DWORD w; WriteFile(f, msg, lstrlenA(msg), &w, nullptr); WriteFile(f, "\r\n", 2, &w, nullptr); CloseHandle(f);
}
static void Trace(const char *msg, DWORD v = 0, bool hasV = false) {
    if (!g_dir[0]) return;
    wchar_t p[MAX_PATH * 2 + 64];
    lstrcpyW(p, g_dir); lstrcatW(p, L"SAN14_\uAE30\uB85D"); CreateDirectoryW(p, nullptr);
    lstrcatW(p, L"\\DLSS_\uAE30\uB85D"); CreateDirectoryW(p, nullptr);
    lstrcatW(p, L"\\\uC9C4\uC785.log");
    HANDLE f = CreateFileW(p, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    SYSTEMTIME st; GetLocalTime(&st);
    char line[512];
    int n = wsprintfA(line, "%02u:%02u:%02u.%03u pid %lu  ", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, GetCurrentProcessId());
    lstrcpynA(line + n, msg, 400); n = lstrlenA(line);
    if (hasV) n += wsprintfA(line + n, " (%lu)", v);
    line[n++] = '\r'; line[n++] = '\n';
    DWORD w; WriteFile(f, line, n, &w, nullptr); CloseHandle(f);
}
static bool LoadBody(const char *when) {
    wchar_t body[MAX_PATH * 2 + 32];
    lstrcpyW(body, g_dir); lstrcatW(body, L"SAN14_DLSS\\SAN14_DLSS.dll");
    if (GetFileAttributesW(body) == INVALID_FILE_ATTRIBUTES) { Trace("body file missing: SAN14_DLSS\\SAN14_DLSS.dll"); return false; }
    g_body = LoadLibraryW(body);
    char m[96]; lstrcpyA(m, when);
    if (g_body) { lstrcatA(m, ": body load OK"); Trace(m); Flag(m, false); return true; }
    DWORD e = GetLastError(); lstrcatA(m, ": body load FAILED, error"); Trace(m, e, true);
    char f[128]; wsprintfA(f, "%s %lu", m, e); Flag(f, false); return false;
}
static BOOL CALLBACK RetryBody(PINIT_ONCE, PVOID, PVOID *) {
    if (g_armed && !g_body && g_dir[0]) LoadBody("retry at first XInput call");
    return TRUE;
}
static void EnsureBody() { InitOnceExecuteOnce(&g_bodyOnce, RetryBody, nullptr, nullptr); }

extern "C" {
DWORD WINAPI P_XInputGetState(DWORD i, XINPUT_STATE *s) {
    EnsureBody();
    auto f = (DWORD(WINAPI *)(DWORD, XINPUT_STATE *))Real("XInputGetState");
    return f ? f(i, s) : ERROR_DEVICE_NOT_CONNECTED;
}
DWORD WINAPI P_XInputSetState(DWORD i, XINPUT_VIBRATION *v) {
    EnsureBody();
    auto f = (DWORD(WINAPI *)(DWORD, XINPUT_VIBRATION *))Real("XInputSetState");
    return f ? f(i, v) : ERROR_DEVICE_NOT_CONNECTED;
}
DWORD WINAPI P_XInputGetCapabilities(DWORD i, DWORD fl, XINPUT_CAPABILITIES *c) {
    EnsureBody();
    auto f = (DWORD(WINAPI *)(DWORD, DWORD, XINPUT_CAPABILITIES *))Real("XInputGetCapabilities");
    return f ? f(i, fl, c) : ERROR_DEVICE_NOT_CONNECTED;
}
void WINAPI P_XInputEnable(BOOL e) {
    auto f = (void(WINAPI *)(BOOL))Real("XInputEnable");
    if (f) f(e);
}
DWORD WINAPI P_XInputGetDSoundAudioDeviceGuids(DWORD i, GUID *a, GUID *b) {
    auto f = (DWORD(WINAPI *)(DWORD, GUID *, GUID *))Real("XInputGetDSoundAudioDeviceGuids");
    return f ? f(i, a, b) : ERROR_DEVICE_NOT_CONNECTED;
}
DWORD WINAPI P_XInputGetBatteryInformation(DWORD i, BYTE t, void *b) {
    auto f = (DWORD(WINAPI *)(DWORD, BYTE, void *))Real("XInputGetBatteryInformation");
    return f ? f(i, t, b) : ERROR_DEVICE_NOT_CONNECTED;
}
DWORD WINAPI P_XInputGetKeystroke(DWORD i, DWORD r, void *k) {
    auto f = (DWORD(WINAPI *)(DWORD, DWORD, void *))Real("XInputGetKeystroke");
    return f ? f(i, r, k) : ERROR_DEVICE_NOT_CONNECTED;
}
// 숨은 서수 100~103
DWORD WINAPI P_Ord100(DWORD i, void *s) {
    auto f = (DWORD(WINAPI *)(DWORD, void *))Real((const char *)(ULONG_PTR)100);
    return f ? f(i, s) : ERROR_DEVICE_NOT_CONNECTED;
}
DWORD WINAPI P_Ord101(DWORD i, DWORD a, void *b) {
    auto f = (DWORD(WINAPI *)(DWORD, DWORD, void *))Real((const char *)(ULONG_PTR)101);
    return f ? f(i, a, b) : ERROR_DEVICE_NOT_CONNECTED;
}
DWORD WINAPI P_Ord102(DWORD i) {
    auto f = (DWORD(WINAPI *)(DWORD))Real((const char *)(ULONG_PTR)102);
    return f ? f(i) : ERROR_DEVICE_NOT_CONNECTED;
}
DWORD WINAPI P_Ord103(DWORD i) {
    auto f = (DWORD(WINAPI *)(DWORD))Real((const char *)(ULONG_PTR)103);
    return f ? f(i) : ERROR_DEVICE_NOT_CONNECTED;
}
}

static bool IsGameExe(const wchar_t *path) {
    const wchar_t *name = path;
    for (const wchar_t *p = path; *p; ++p)
        if (*p == L'\\' || *p == L'/') name = p + 1;
    // 삼국지14 CE 실행 파일만 (런처·얼굴 도구 등은 제외)
    return lstrcmpiW(name, L"SAN14CE_KO.exe") == 0 || lstrcmpiW(name, L"SAN14CE_SC.exe") == 0 ||
           lstrcmpiW(name, L"SAN14CE_TC.exe") == 0;
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(h);
        wchar_t exe[MAX_PATH * 2];
        DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH * 2);
        if (n == 0 || n >= MAX_PATH * 2 || !IsGameExe(exe)) return TRUE;
        wchar_t *slash = nullptr;
        for (wchar_t *p = exe; *p; ++p)
            if (*p == L'\\') slash = p;
        if (!slash) return TRUE;
        slash[1] = 0;
        lstrcpyW(g_dir, exe);
        // 시험 메뉴로 켠 판에서만 기록기를 실음 — 평소 실행·다른 작업의 데모에는 아무것도 안 함
        wchar_t arm[MAX_PATH * 2 + 32];
        lstrcpyW(arm, g_dir); lstrcatW(arm, L"SAN14_DLSS\\arm.txt");
#ifndef SAN14_RELEASE
        if (GetFileAttributesW(arm) == INVALID_FILE_ATTRIBUTES) return TRUE;   // 시험판: 시험 메뉴로 켠 판에서만
#endif
        g_armed = true;   // 정식판(SAN14_RELEASE): 늘 실음 — 설치기가 넣고 빼는 것으로 켜고 끔
        Trace(kMark[0] ? "proxy xinput1_3 attached (R4, armed)" : "proxy attached");
        Flag("proxy attached (R4)", true);
        LoadBody("at process start");
    } else if (reason == DLL_PROCESS_DETACH) {
        if (g_armed) Trace("proxy detach (game closing)");
    }
    return TRUE;
}
