// 프레임 생성 모드 설치기 — 윈도우 창
#include "canvas_gdip.h"
#include "plat_win.h"
#include <shobjidl.h>
#include <shellapi.h>
#include <windowsx.h>
#include <thread>

using namespace fg;
#define ID_HERO 101
#define ID_TITLE 102

static HINSTANCE g_inst; static HWND g_wnd; static float g_K = 1;
static WinPlat g_plat; static App *g_app; static UI *g_ui; static GdipRes g_res;
static std::atomic<int> g_jobs{0};
static bool g_tracking = false;

static void *Res(int id, size_t &n) { HRSRC r = FindResourceW(g_inst, MAKEINTRESOURCEW(id), RT_RCDATA); if (!r) { n = 0; return nullptr; } HGLOBAL g = LoadResource(g_inst, r); n = SizeofResource(g_inst, r); return g ? LockResource(g) : nullptr; }

struct WinHost : Host {
    void run(std::function<void()> job) override {
        g_jobs++;
        std::thread([job] { try { job(); } catch (...) { ErrInfo e = g_app->Err("E-INTERNAL", "설치기 안에서 예상 못 한 문제가 생겼습니다", "설치기를 다시 열어 주세요. 이 내용을 알려 주시면 고치겠습니다."); g_app->LogErr(e); g_ui->ShowErr(e); }
                         g_jobs--; PostMessageW(g_wnd, WM_APP + 1, 0, 0); }).detach();
    }
    void copy(const std::string &s) override {
        std::wstring w = W8(s); if (!OpenClipboard(g_wnd)) return; EmptyClipboard();
        HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, (w.size() + 1) * sizeof(wchar_t)); if (h) { memcpy(GlobalLock(h), w.c_str(), (w.size() + 1) * sizeof(wchar_t)); GlobalUnlock(h); SetClipboardData(CF_UNICODETEXT, h); }
        CloseClipboard();
    }
    void open(const std::string &p) override { ShellExecuteW(g_wnd, L"open", WP(p).c_str(), nullptr, nullptr, SW_SHOWNORMAL); }
    std::string pickFolder() override {
        std::string out; IFileOpenDialog *d = nullptr;
        if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) {
            DWORD o; d->GetOptions(&o); d->SetOptions(o | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM); d->SetTitle(L"삼국지14 게임 폴더(Romance_of_the_Three_Kingdoms_14) 고르기");
            if (SUCCEEDED(d->Show(g_wnd))) { IShellItem *it = nullptr; if (SUCCEEDED(d->GetResult(&it))) { PWSTR p = nullptr; if (SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &p))) { out = U8(p); CoTaskMemFree(p); } it->Release(); } }
            d->Release();
        }
        if (!out.empty() && g_app->GameOk(out)) g_plat.saveGame(out);
        return out;
    }
    void replaceSelf(const std::string &data) override {   // 돌고 있는 설치기 이름을 바꿔 두고 새 설치기를 그 자리에 씀 → 새 설치기 켬
        std::string me = g_plat.exePath(), old = me + ".예전"; uint32_t e;
        g_plat.removeFile(old, e);
        if (!MoveFileExW(WP(me).c_str(), WP(old).c_str(), MOVEFILE_REPLACE_EXISTING)) { e = GetLastError(); ErrInfo er = g_app->Err("E-SELF-MOVE", "새 설치기로 바꾸지 못했습니다", "설치기를 바탕화면 같은 다른 폴더로 옮긴 뒤 다시 해 주세요."); g_app->ErrFile(er, me, e); g_app->LogErr(er); g_ui->ShowErr(er); return; }
        if (!g_plat.writeAll(me, data, e)) { MoveFileExW(WP(old).c_str(), WP(me).c_str(), MOVEFILE_REPLACE_EXISTING); ErrInfo er = g_app->Err("E-SELF-WRITE", "새 설치기를 쓰지 못했습니다", "설치기 폴더에 쓸 권한이 있는지 확인해 주세요. 지금 설치기는 그대로입니다."); g_app->ErrFile(er, me, e); g_app->LogErr(er); g_ui->ShowErr(er); return; }
        std::wstring args = L"/cleanup \"" + WP(old) + L"\"";
        if ((INT_PTR)ShellExecuteW(nullptr, L"open", WP(me).c_str(), args.c_str(), WP(DirOf(me)).c_str(), SW_SHOWNORMAL) <= 32) { ErrInfo er = g_app->Err("E-SELF-RUN", "새 설치기를 켜지 못했습니다", "설치기 파일을 직접 다시 켜 주세요."); g_app->LogErr(er); g_ui->ShowErr(er); return; }
        PostMessageW(g_wnd, WM_CLOSE, 1, 0);
    }
    void redraw() override { PostMessageW(g_wnd, WM_APP + 1, 0, 0); }
};
static WinHost g_host;

static void Paint(HWND h) {
    PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps);
    RECT rc; GetClientRect(h, &rc); int w = rc.right, hh = rc.bottom;
    HDC mem = CreateCompatibleDC(dc); BITMAPINFO bi = {}; bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = w; bi.bmiHeader.biHeight = -hh; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
    void *bits = nullptr; HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0); HGDIOBJ old = SelectObject(mem, bmp);
    { Gdiplus::Graphics g(mem); GdipCanvas c(g, g_res, g_K); g_ui->Draw(c); }
    BitBlt(dc, 0, 0, w, hh, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old); DeleteObject(bmp); DeleteDC(mem); EndPaint(h, &ps);
}

// 켤 때 한 번: 설치기 화면을 그림으로 게임 기록 폴더에 남김 (Claude 가 직접 읽어 화면이 제대로 나오는지 확인)
static void SaveShot() {
    if (g_app->game.empty()) return;
    int w = (int)(1240 * g_K), hh = (int)(940 * g_K);
    Gdiplus::Bitmap bmp(w, hh, PixelFormat32bppARGB);
    { Gdiplus::Graphics g(&bmp); GdipCanvas c(g, g_res, g_K); int hv = g_ui->hover; g_ui->hover = -1; g_ui->Draw(c); g_ui->hover = hv; }
    CLSID png = {0x557cf406, 0x1a04, 0x11d3, {0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e}};
    std::string p = Join(g_app->game, "SAN14_기록/프레임생성모드_설치기_화면.png");
    g_plat.mkdirs(DirOf(p));
    Gdiplus::Status st = bmp.Save(WP(p).c_str(), &png, nullptr);
    g_app->Log(Fmt("화면 그림 저장 %s (%dx%d, 배율 %.2f)", st == Gdiplus::Ok ? "됨" : "실패", w, hh, g_K));
}

static LRESULT CALLBACK Wnd(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_PAINT: Paint(h); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_MOUSEMOVE: {
        if (!g_tracking) { TRACKMOUSEEVENT t = {sizeof t, TME_LEAVE, h, 0}; TrackMouseEvent(&t); g_tracking = true; }
        if (g_ui->Move(GET_X_LPARAM(lp) / g_K, GET_Y_LPARAM(lp) / g_K)) InvalidateRect(h, nullptr, FALSE);
        return 0; }
    case WM_MOUSELEAVE: g_tracking = false; if (g_ui->Move(-1, -1)) InvalidateRect(h, nullptr, FALSE); return 0;
    case WM_SETCURSOR: if (LOWORD(lp) == HTCLIENT) { SetCursor(LoadCursor(nullptr, g_ui->hover >= 0 ? IDC_HAND : IDC_ARROW)); return TRUE; } break;
    case WM_LBUTTONUP: g_ui->Click(GET_X_LPARAM(lp) / g_K, GET_Y_LPARAM(lp) / g_K); g_ui->Move(GET_X_LPARAM(lp) / g_K, GET_Y_LPARAM(lp) / g_K); InvalidateRect(h, nullptr, FALSE); return 0;
    case WM_MOUSEWHEEL: { POINT p = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}; ScreenToClient(h, &p); g_ui->Wheel(p.x / g_K, p.y / g_K, GET_WHEEL_DELTA_WPARAM(wp) / 120.f); InvalidateRect(h, nullptr, FALSE); return 0; }
    case WM_KEYDOWN: if (wp == VK_ESCAPE && g_ui->ov != UI::OV_NONE && g_ui->ov != UI::OV_PROG) { g_ui->ov = UI::OV_NONE; InvalidateRect(h, nullptr, FALSE); } return 0;
    case WM_TIMER: {
        static int tick = 0; tick++;
        if (g_ui->ov == UI::OV_PROG) InvalidateRect(h, nullptr, FALSE);
        if (tick % 20 == 0 && g_jobs == 0) { std::string gname; bool on = g_plat.gameRunning(gname); std::string now = on ? gname : ""; if (now != g_app->gameOn) { std::lock_guard<std::recursive_mutex> lk(g_app->stateMu); g_app->gameOn = now; InvalidateRect(h, nullptr, FALSE); } }
        return 0; }
    case WM_APP + 1: InvalidateRect(h, nullptr, FALSE); return 0;
    case WM_APP + 2: SaveShot(); return 0;
    case WM_CLOSE:
        if (wp != 1 && g_jobs > 0) {
            int st; { std::lock_guard<std::mutex> g(g_app->prog.m); st = g_app->prog.stage; }
            if (st >= 3) { MessageBoxW(h, L"파일을 넣는 중입니다. 끝날 때까지 기다려 주세요.\n(중간에 닫으면 파일이 섞일 수 있습니다)", L"프레임 생성 모드 설치기", MB_ICONWARNING); return 0; }
            if (MessageBoxW(h, L"받는 중입니다. 멈추고 닫을까요?\n(아직 아무것도 바꾸지 않았습니다)", L"프레임 생성 모드 설치기", MB_YESNO | MB_ICONQUESTION) != IDYES) return 0;
            g_app->cancel = true; for (int i = 0; i < 50 && g_jobs > 0; i++) Sleep(100);
        }
        DestroyWindow(h); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

int WINAPI wWinMain(HINSTANCE hi, HINSTANCE, PWSTR, int show) {
    g_inst = hi;
    int argc = 0; LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv && argc >= 3 && !lstrcmpiW(argv[1], L"/cleanup")) { for (int i = 0; i < 40; i++) { if (DeleteFileW(argv[2]) || GetLastError() == ERROR_FILE_NOT_FOUND) break; Sleep(250); } }
    typedef BOOL(WINAPI * SDAC)(HANDLE); SDAC sdac = (SDAC)GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDpiAwarenessContext");
    if (!sdac || !sdac((HANDLE)-4)) SetProcessDPIAware();
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    Gdiplus::GdiplusStartupInput gsi; ULONG_PTR gtok; Gdiplus::GdiplusStartup(&gtok, &gsi, nullptr);
    size_t hn, tn; void *hd = Res(ID_HERO, hn), *td = Res(ID_TITLE, tn); g_res.Init(hd, hn, td, tn);
    // 화면 배율: 글자 크기 설정 따라, 작업 영역에 다 들어가게
    HDC sdc = GetDC(nullptr); float dpi = (float)GetDeviceCaps(sdc, LOGPIXELSX); ReleaseDC(nullptr, sdc);
    RECT wa; SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    g_K = std::max(0.6f, std::min(dpi / 96.f, std::min((wa.bottom - wa.top - 60) / 940.f, (wa.right - wa.left - 30) / 1240.f)));
    static App app(g_plat); g_app = &app; static UI ui(app, g_host); g_ui = &ui;
    app.Start();
    WNDCLASSW wc = {}; wc.lpfnWndProc = Wnd; wc.hInstance = hi; wc.lpszClassName = L"SAN14FrameGenSetup"; wc.hCursor = LoadCursor(nullptr, IDC_ARROW); wc.hIcon = LoadIconW(hi, MAKEINTRESOURCEW(1));
    RegisterClassW(&wc);
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT r = {0, 0, (LONG)(1240 * g_K), (LONG)(940 * g_K)}; AdjustWindowRect(&r, style, FALSE);
    int ww = r.right - r.left, wh = r.bottom - r.top;
    g_wnd = CreateWindowW(wc.lpszClassName, L"삼국지14 프레임 생성 모드 설치기", style, wa.left + (wa.right - wa.left - ww) / 2, wa.top + std::max(0L, (wa.bottom - wa.top - wh) / 2), ww, wh, nullptr, nullptr, hi, nullptr);
    ShowWindow(g_wnd, show); UpdateWindow(g_wnd);
    SetTimer(g_wnd, 1, 100, nullptr);
    g_host.run([] { g_app->FetchIndex(); PostMessageW(g_wnd, WM_APP + 2, 0, 0); });   // 깃허브 판 목록은 뒤에서 → 끝나면 화면 그림 한 장
    MSG msg; while (GetMessageW(&msg, nullptr, 0, 0)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    Gdiplus::GdiplusShutdown(gtok);
    return 0;
}
