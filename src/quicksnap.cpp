// QuickSnap: a tiny resident region-screenshot tool.
// Ctrl+Alt+S freezes and dims the screens, drag to select, release to copy. Esc or right click cancels.
#define WIN32_LEAN_AND_MEAN
#define SECURITY_WIN32
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <dwmapi.h>
#include <objidl.h>
#include <algorithm>
using std::max;  // gdiplus.h expects these
using std::min;
#include <gdiplus.h>
#include <security.h>
#include <stdlib.h>
#include <stdio.h>
#include <wchar.h>
#include "resource.h"

namespace {

const wchar_t kName[] = L"QuickSnap";
const wchar_t kVeilClass[] = L"QuickSnapVeil";
const wchar_t kWatermark[] = L"made by Remey";
const COLORREF kBorderColor = RGB(0, 174, 255);
const int kBorderPx = 2;
const int kMinSelection = 3;  // smaller than this in both directions is a stray click
const int kMaxScreens = 16;
const BYTE kVeilAlpha = 112;  // black at this opacity matches the darkened copy made in GrabScreen
const BYTE kFirstAlpha = 30;  // the dimming is on screen at once at this opacity...
const int kFadeMs = 100;      // ...and eases the rest of the way over this long

const int kHotkeySnip = 1;
const int kHotkeyEscape = 2;

const UINT WM_TRAY = WM_APP + 1;
const UINT WM_ALREADY_RUNNING = WM_APP + 2;
const UINT WM_QUIT_REQUEST = WM_APP + 3;

enum { MENU_SNIP = 1, MENU_AUTOSTART, MENU_EXIT };

struct Screen {
    HMONITOR monitor;
    RECT rc;    // monitor, in overlay client coordinates
    RECT work;  // work area (without taskbar), same coordinates
    HDC shotDc, dimDc;
    HBITMAP shotBmp, dimBmp;
    HGDIOBJ shotOld, dimOld;
    DWORD *shot, *dim;  // top-down 32-bit pixels
    POINT source;       // monitor origin in desktop coordinates
    bool ok;
};

HINSTANCE g_instance;
HWND g_window;  // overlay: the frozen screens and the selection
HWND g_veil;    // instant dimming while the screens are being captured; null if unsupported
HWND g_previousForeground;
HBRUSH g_borderBrush;
HCURSOR g_cross;
UINT g_taskbarCreated;

Screen g_screens[kMaxScreens];
int g_screenCount;
int g_width, g_height;  // size of the whole virtual desktop

bool g_active;    // overlay is on screen
bool g_dragging;  // mouse button held
POINT g_anchor;
RECT g_selection;

// ---------------------------------------------------------------- capture

BOOL CALLBACK AddScreen(HMONITOR monitor, HDC, LPRECT, LPARAM) {
    MONITORINFO info = {sizeof info};
    if (g_screenCount < kMaxScreens && GetMonitorInfoW(monitor, &info)) {
        Screen &s = g_screens[g_screenCount++];
        s = {};
        s.monitor = monitor;
        s.rc = info.rcMonitor;
        s.work = info.rcWork;
        s.source = {info.rcMonitor.left, info.rcMonitor.top};
    }
    return TRUE;
}

HBITMAP NewBitmap(int width, int height, DWORD **pixels) {
    BITMAPINFO info = {};
    info.bmiHeader.biSize = sizeof info.bmiHeader;
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    return CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, reinterpret_cast<void **>(pixels), nullptr, 0);
}

void Blit(Screen &s) {
    HDC desktop = GetDC(nullptr);
    // No CAPTUREBLT: the compositor includes layered windows anyway, and the flag makes the cursor blink.
    s.ok = desktop && BitBlt(s.shotDc, 0, 0, s.rc.right - s.rc.left, s.rc.bottom - s.rc.top, desktop, s.source.x,
                             s.source.y, SRCCOPY);
    if (desktop) ReleaseDC(nullptr, desktop);
    GdiFlush();
}

// Darkened copy: 1/2 + 1/16 of each channel.
void Darken(Screen &s) {
    if (!s.ok) return;
    const size_t count = static_cast<size_t>(s.rc.right - s.rc.left) * (s.rc.bottom - s.rc.top);
    for (size_t i = 0; i < count; i++) {
        const DWORD p = s.shot[i];
        s.dim[i] = ((p >> 1) & 0x7F7F7F) + ((p >> 4) & 0x0F0F0F);
    }
}

// One thread per further monitor, so their blits and darkening do not wait for each other.
DWORD WINAPI GrabScreen(void *param) {
    Screen &s = *static_cast<Screen *>(param);
    Blit(s);
    Darken(s);
    return 0;
}

// The veil either lets the mouse through to the programs below, or keeps a button press for the overlay.
void SetVeilClickThrough(bool through) {
    if (!g_veil) return;
    const LONG_PTR style = GetWindowLongPtrW(g_veil, GWL_EXSTYLE);
    SetWindowLongPtrW(g_veil, GWL_EXSTYLE, through ? style | WS_EX_TRANSPARENT : style & ~WS_EX_TRANSPARENT);
}

void FreeScreens() {
    for (int i = 0; i < g_screenCount; i++) {
        Screen &s = g_screens[i];
        if (s.shotOld) SelectObject(s.shotDc, s.shotOld);
        if (s.dimOld) SelectObject(s.dimDc, s.dimOld);
        if (s.shotBmp) DeleteObject(s.shotBmp);
        if (s.dimBmp) DeleteObject(s.dimBmp);
        if (s.shotDc) DeleteDC(s.shotDc);
        if (s.dimDc) DeleteDC(s.dimDc);
        s = {};
    }
    g_screenCount = 0;
}

bool CaptureScreens(POINT origin, POINT pointer) {
    g_screenCount = 0;
    EnumDisplayMonitors(nullptr, nullptr, AddScreen, 0);

    for (int i = 0; i < g_screenCount; i++) {
        Screen &s = g_screens[i];
        OffsetRect(&s.rc, -origin.x, -origin.y);
        OffsetRect(&s.work, -origin.x, -origin.y);
        const int width = s.rc.right - s.rc.left;
        const int height = s.rc.bottom - s.rc.top;
        s.shotDc = CreateCompatibleDC(nullptr);
        s.dimDc = CreateCompatibleDC(nullptr);
        s.shotBmp = NewBitmap(width, height, &s.shot);
        s.dimBmp = NewBitmap(width, height, &s.dim);
        if (!s.shotDc || !s.dimDc || !s.shotBmp || !s.dimBmp) return false;
        s.shotOld = SelectObject(s.shotDc, s.shotBmp);
        s.dimOld = SelectObject(s.dimDc, s.dimBmp);
    }

    // The monitor under the pointer goes first, while the mouse still passes through the veil: its tooltip
    // or hover highlight is part of the picture. From then on a button press stays with us, and the overlay
    // receives it as soon as it is up.
    const HMONITOR underPointer = MonitorFromPoint(pointer, MONITOR_DEFAULTTONEAREST);
    int first = 0;
    for (int i = 0; i < g_screenCount; i++)
        if (g_screens[i].monitor == underPointer) first = i;
    if (g_screenCount > 0) Blit(g_screens[first]);
    SetVeilClickThrough(false);

    HANDLE threads[kMaxScreens];
    int threadCount = 0;
    for (int i = 0; i < g_screenCount; i++) {
        if (i == first) continue;
        HANDLE thread = CreateThread(nullptr, 0, GrabScreen, &g_screens[i], 0, nullptr);
        if (thread)
            threads[threadCount++] = thread;
        else
            GrabScreen(&g_screens[i]);
    }
    if (g_screenCount > 0) Darken(g_screens[first]);
    if (threadCount > 0) {
        WaitForMultipleObjects(threadCount, threads, TRUE, INFINITE);
        for (int i = 0; i < threadCount; i++) CloseHandle(threads[i]);
    }

    bool any = false;
    for (int i = 0; i < g_screenCount; i++) any = any || g_screens[i].ok;
    return any;
}

// Drawn only on the darkened copy, so it can never end up in the copied image.
void DrawWatermark(Screen &s) {
    UINT dpiX = 96, dpiY = 96;
    GetDpiForMonitor(s.monitor, MDT_EFFECTIVE_DPI, &dpiX, &dpiY);

    // GDI+ rather than GDI text: it antialiases without snapping letters to the pixel grid.
    Gdiplus::Graphics graphics(s.dimDc);
    graphics.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAlias);
    const Gdiplus::Font font(L"Segoe UI Semilight", static_cast<Gdiplus::REAL>(MulDiv(16, dpiY, 96)),
                             Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    const Gdiplus::SolidBrush brush(Gdiplus::Color(140, 255, 255, 255));  // see-through white
    Gdiplus::StringFormat format;
    format.SetAlignment(Gdiplus::StringAlignmentFar);
    format.SetLineAlignment(Gdiplus::StringAlignmentFar);

    const int margin = MulDiv(12, dpiX, 96);
    const Gdiplus::PointF corner(static_cast<Gdiplus::REAL>(s.work.right - s.rc.left - margin),
                                 static_cast<Gdiplus::REAL>(s.work.bottom - s.rc.top - margin));
    graphics.DrawString(kWatermark, -1, &font, corner, &format, &brush);
}

// ---------------------------------------------------------------- overlay

// Hides the overlay but keeps the captured pixels; callers free them afterwards.
void HideOverlay() {
    g_active = false;  // first: hiding sends messages that would otherwise re-enter
    g_dragging = false;
    UnregisterHotKey(g_window, kHotkeyEscape);
    if (GetCapture() == g_window) ReleaseCapture();
    // Hand the keyboard back so Ctrl+V works right away. This has to happen before hiding:
    // afterwards we no longer own the foreground and Windows refuses the request.
    if (GetForegroundWindow() == g_window && g_previousForeground && IsWindowVisible(g_previousForeground))
        SetForegroundWindow(g_previousForeground);
    ShowWindow(g_window, SW_HIDE);
}

void CancelSnip() {
    if (!g_active) return;
    HideOverlay();
    FreeScreens();
}

// Repaints only what differs between the old and the new selection.
void SetSelection(const RECT &next) {
    RECT oldFrame = g_selection, newFrame = next;
    if (!IsRectEmpty(&oldFrame)) InflateRect(&oldFrame, kBorderPx, kBorderPx);
    if (!IsRectEmpty(&newFrame)) InflateRect(&newFrame, kBorderPx, kBorderPx);
    RECT unchanged;
    IntersectRect(&unchanged, &g_selection, &next);
    g_selection = next;

    HRGN dirty = CreateRectRgnIndirect(&oldFrame);
    HRGN other = CreateRectRgnIndirect(&newFrame);
    CombineRgn(dirty, dirty, other, RGN_OR);
    SetRectRgn(other, unchanged.left, unchanged.top, unchanged.right, unchanged.bottom);
    CombineRgn(dirty, dirty, other, RGN_DIFF);
    InvalidateRgn(g_window, dirty, FALSE);
    DeleteObject(other);
    DeleteObject(dirty);
}

POINT ClampedPoint(LPARAM lParam) {
    POINT p = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
    p.x = p.x < 0 ? 0 : (p.x >= g_width ? g_width - 1 : p.x);
    p.y = p.y < 0 ? 0 : (p.y >= g_height ? g_height - 1 : p.y);
    return p;
}

// Both end pixels are included, so dragging corner to corner takes the whole screen.
RECT RectBetween(POINT a, POINT b) {
    RECT r;
    r.left = a.x < b.x ? a.x : b.x;
    r.top = a.y < b.y ? a.y : b.y;
    r.right = (a.x < b.x ? b.x : a.x) + 1;
    r.bottom = (a.y < b.y ? b.y : a.y) + 1;
    return r;
}

// Started after the capture: reading the screen back stalls the compositor, so a fade alongside it would jump.
// Its own thread, so that the overlay is drawn meanwhile.
DWORD WINAPI FadeVeil(void *) {
    LARGE_INTEGER frequency, start, now;
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&start);
    for (;;) {
        DwmFlush();  // one step per frame on screen
        QueryPerformanceCounter(&now);
        const float t = (now.QuadPart - start.QuadPart) * 1000.0f / frequency.QuadPart / kFadeMs;
        if (t >= 1) break;
        const float alpha = kFirstAlpha + (kVeilAlpha - kFirstAlpha) * t * (2 - t);
        SetLayeredWindowAttributes(g_veil, 0, static_cast<BYTE>(alpha), LWA_ALPHA);
    }
    SetLayeredWindowAttributes(g_veil, 0, kVeilAlpha, LWA_ALPHA);
    return 0;
}

void StartSnip() {
    if (g_active) return;
    g_previousForeground = GetForegroundWindow();
    POINT pointer = {};
    GetCursorPos(&pointer);

    const POINT origin = {GetSystemMetrics(SM_XVIRTUALSCREEN), GetSystemMetrics(SM_YVIRTUALSCREEN)};
    g_width = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    g_height = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    // Esc works from the first moment, even if Windows refuses to give us keyboard focus.
    RegisterHotKey(g_window, kHotkeyEscape, MOD_NOREPEAT, VK_ESCAPE);

    // Dim at once, then capture underneath: the veil is invisible to screen capture and never takes focus.
    if (g_veil) {
        SetVeilClickThrough(true);
        SetLayeredWindowAttributes(g_veil, 0, kFirstAlpha, LWA_ALPHA);
        SetWindowPos(g_veil, HWND_TOPMOST, origin.x, origin.y, g_width, g_height, SWP_SHOWWINDOW | SWP_NOACTIVATE);
        UpdateWindow(g_veil);
        GdiFlush();
    }
    if (!CaptureScreens(origin, pointer)) {
        if (g_veil) ShowWindow(g_veil, SW_HIDE);
        UnregisterHotKey(g_window, kHotkeyEscape);
        FreeScreens();
        MessageBeep(MB_ICONWARNING);
        return;
    }
    const HANDLE fade = g_veil ? CreateThread(nullptr, 0, FadeVeil, nullptr, 0, nullptr) : nullptr;
    if (g_veil && !fade) SetLayeredWindowAttributes(g_veil, 0, kVeilAlpha, LWA_ALPHA);
    for (int i = 0; i < g_screenCount; i++) DrawWatermark(g_screens[i]);

    SetRectEmpty(&g_selection);
    g_dragging = false;
    g_active = true;

    // Stay cloaked until the first frame is painted, so no blank window flashes.
    BOOL cloak = TRUE;
    DwmSetWindowAttribute(g_window, DWMWA_CLOAK, &cloak, sizeof cloak);
    SetWindowPos(g_window, HWND_TOPMOST, origin.x, origin.y, g_width, g_height, SWP_SHOWWINDOW);
    SetForegroundWindow(g_window);
    InvalidateRect(g_window, nullptr, FALSE);
    UpdateWindow(g_window);
    GdiFlush();
    if (fade) {  // the overlay takes over at the same darkness
        WaitForSingleObject(fade, INFINITE);
        CloseHandle(fade);
    }
    cloak = FALSE;
    DwmSetWindowAttribute(g_window, DWMWA_CLOAK, &cloak, sizeof cloak);
    if (g_veil) {
        DwmFlush();  // the overlay is on screen before the veil leaves, so there is no bright flash
        ShowWindow(g_veil, SW_HIDE);
    }
}

// Draws the highlighted selection and its border first and clips them out,
// so no pixel is painted twice and dragging does not flicker.
void Paint(HDC dc) {
    const int saved = SaveDC(dc);
    if (!IsRectEmpty(&g_selection)) {
        for (int i = 0; i < g_screenCount; i++) {
            const Screen &s = g_screens[i];
            RECT r;
            if (IntersectRect(&r, &g_selection, &s.rc))
                BitBlt(dc, r.left, r.top, r.right - r.left, r.bottom - r.top, s.shotDc, r.left - s.rc.left,
                       r.top - s.rc.top, SRCCOPY);
        }
        ExcludeClipRect(dc, g_selection.left, g_selection.top, g_selection.right, g_selection.bottom);

        RECT frame = g_selection;
        InflateRect(&frame, kBorderPx, kBorderPx);
        FillRect(dc, &frame, g_borderBrush);
        ExcludeClipRect(dc, frame.left, frame.top, frame.right, frame.bottom);
    }
    for (int i = 0; i < g_screenCount; i++) {
        const Screen &s = g_screens[i];
        BitBlt(dc, s.rc.left, s.rc.top, s.rc.right - s.rc.left, s.rc.bottom - s.rc.top, s.dimDc, 0, 0, SRCCOPY);
    }
    RestoreDC(dc, saved);
}

// ---------------------------------------------------------------- clipboard

HGLOBAL BuildDib(const RECT &sel) {
    const int width = sel.right - sel.left;
    const int height = sel.bottom - sel.top;
    const size_t count = static_cast<size_t>(width) * height;

    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, sizeof(BITMAPINFOHEADER) + count * 4);
    if (!memory) return nullptr;
    auto *header = static_cast<BITMAPINFOHEADER *>(GlobalLock(memory));
    if (!header) {
        GlobalFree(memory);
        return nullptr;
    }
    *header = {};
    header->biSize = sizeof *header;
    header->biWidth = width;
    header->biHeight = height;  // bottom-up, which every paste target understands
    header->biPlanes = 1;
    header->biBitCount = 32;
    header->biCompression = BI_RGB;
    header->biSizeImage = static_cast<DWORD>(count * 4);

    DWORD *out = reinterpret_cast<DWORD *>(header + 1);
    for (size_t i = 0; i < count; i++) out[i] = 0xFF000000;  // gaps between monitors stay black

    for (int i = 0; i < g_screenCount; i++) {
        const Screen &s = g_screens[i];
        RECT r;
        if (!IntersectRect(&r, &sel, &s.rc)) continue;
        const int stride = s.rc.right - s.rc.left;
        for (int y = r.top; y < r.bottom; y++) {
            const DWORD *src = s.shot + static_cast<size_t>(y - s.rc.top) * stride + (r.left - s.rc.left);
            DWORD *dst = out + static_cast<size_t>(sel.bottom - 1 - y) * width + (r.left - sel.left);
            for (int x = 0; x < r.right - r.left; x++) dst[x] = src[x] | 0xFF000000;
        }
    }
    GlobalUnlock(memory);
    return memory;
}

bool PutOnClipboard(HGLOBAL dib) {
    // Another program (clipboard history, remote desktop) may hold it for a moment.
    for (int attempt = 0; attempt < 20; attempt++) {
        if (OpenClipboard(g_window)) {
            const bool ok = EmptyClipboard() && SetClipboardData(CF_DIB, dib);
            CloseClipboard();
            return ok;
        }
        Sleep(10);
    }
    return false;
}

void FinishSnip() {
    const RECT sel = g_selection;
    HideOverlay();
    HGLOBAL dib = BuildDib(sel);
    if (!dib || !PutOnClipboard(dib)) {
        if (dib) GlobalFree(dib);
        MessageBeep(MB_ICONWARNING);
    }
    FreeScreens();
}

// ---------------------------------------------------------------- start with Windows (Task Scheduler)

// A logon task starts earlier than a "Run" registry entry, which Explorer delays.
DWORD RunSchtasks(const wchar_t *arguments) {
    wchar_t system[MAX_PATH];
    if (!GetSystemDirectoryW(system, MAX_PATH)) return static_cast<DWORD>(-1);
    wchar_t command[2 * MAX_PATH + 128];
    if (_snwprintf_s(command, _TRUNCATE, L"\"%s\\schtasks.exe\" %s", system, arguments) < 0)
        return static_cast<DWORD>(-1);

    STARTUPINFOW startup = {sizeof startup};
    PROCESS_INFORMATION process = {};
    // High priority so the tray menu, which waits for this, is not held up by a busy machine.
    if (!CreateProcessW(nullptr, command, nullptr, nullptr, FALSE, CREATE_NO_WINDOW | HIGH_PRIORITY_CLASS, nullptr,
                        nullptr, &startup, &process))
        return static_cast<DWORD>(-1);
    DWORD code = static_cast<DWORD>(-1);
    if (WaitForSingleObject(process.hProcess, 15000) == WAIT_OBJECT_0) GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return code;
}

bool IsAutostartEnabled() { return RunSchtasks(L"/query /tn QuickSnap") == 0; }

bool DisableAutostart() { return RunSchtasks(L"/delete /tn QuickSnap /f") == 0; }

void XmlEscape(const wchar_t *in, wchar_t *out, size_t capacity) {
    size_t used = 0;
    for (; *in && used + 6 < capacity; in++) {
        const wchar_t *entity = *in == L'&' ? L"&amp;" : *in == L'<' ? L"&lt;" : *in == L'>' ? L"&gt;" : nullptr;
        if (entity) {
            while (*entity) out[used++] = *entity++;
        } else {
            out[used++] = *in;
        }
    }
    out[used] = 0;
}

bool EnableAutostart() {
    wchar_t exe[MAX_PATH], user[512], exeXml[2 * MAX_PATH], userXml[1024];
    ULONG userLength = 512;
    const DWORD exeLength = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (!exeLength || exeLength >= MAX_PATH || !GetUserNameExW(NameSamCompatible, user, &userLength)) return false;
    XmlEscape(exe, exeXml, 2 * MAX_PATH);
    XmlEscape(user, userXml, 1024);

    // Priority 4 is "normal": the scheduler's default of 7 would also page our memory out first.
    wchar_t xml[6000];
    const int length = _snwprintf_s(
        xml, _TRUNCATE,
        L"<?xml version=\"1.0\" encoding=\"UTF-16\"?>\r\n"
        L"<Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\r\n"
        L"<RegistrationInfo><Description>QuickSnap (Ctrl+Alt+S)</Description></RegistrationInfo>\r\n"
        L"<Triggers><LogonTrigger><Enabled>true</Enabled><UserId>%s</UserId></LogonTrigger></Triggers>\r\n"
        L"<Principals><Principal id=\"Author\"><UserId>%s</UserId><LogonType>InteractiveToken</LogonType>"
        L"<RunLevel>LeastPrivilege</RunLevel></Principal></Principals>\r\n"
        L"<Settings><MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy>"
        L"<DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>"
        L"<StopIfGoingOnBatteries>false</StopIfGoingOnBatteries>"
        L"<ExecutionTimeLimit>PT0S</ExecutionTimeLimit><Priority>4</Priority></Settings>\r\n"
        L"<Actions Context=\"Author\"><Exec><Command>%s</Command><Arguments>--startup</Arguments></Exec></Actions>\r\n"
        L"</Task>\r\n",
        userXml, userXml, exeXml);
    if (length < 0) return false;

    wchar_t temp[MAX_PATH], path[MAX_PATH];
    if (!GetTempPathW(MAX_PATH, temp) || !GetTempFileNameW(temp, L"rsn", 0, path)) return false;
    HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    const WORD bom = 0xFEFF;
    DWORD written;
    const bool saved = WriteFile(file, &bom, sizeof bom, &written, nullptr) &&
                       WriteFile(file, xml, length * sizeof(wchar_t), &written, nullptr);
    CloseHandle(file);

    bool ok = false;
    if (saved) {
        wchar_t arguments[MAX_PATH + 64];
        _snwprintf_s(arguments, _TRUNCATE, L"/create /tn QuickSnap /xml \"%s\" /f", path);
        ok = RunSchtasks(arguments) == 0;
    }
    DeleteFileW(path);
    return ok;
}

// ---------------------------------------------------------------- tray

NOTIFYICONDATAW TrayData() {
    NOTIFYICONDATAW data = {};
    data.cbSize = sizeof data;
    data.hWnd = g_window;
    data.uID = 1;
    return data;
}

void AddTrayIcon() {
    NOTIFYICONDATAW data = TrayData();
    data.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    data.uCallbackMessage = WM_TRAY;
    data.hIcon = static_cast<HICON>(LoadImageW(g_instance, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON,
                                               GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON),
                                               LR_SHARED));
    wcscpy_s(data.szTip, L"QuickSnap (Ctrl+Alt+S)");
    Shell_NotifyIconW(NIM_ADD, &data);
}

void RemoveTrayIcon() {
    NOTIFYICONDATAW data = TrayData();
    Shell_NotifyIconW(NIM_DELETE, &data);
}

void Notify(const wchar_t *text) {
    NOTIFYICONDATAW data = TrayData();
    data.uFlags = NIF_INFO;
    data.dwInfoFlags = NIIF_USER;
    wcscpy_s(data.szInfoTitle, kName);
    wcscpy_s(data.szInfo, text);
    Shell_NotifyIconW(NIM_MODIFY, &data);
}

void ShowTrayMenu() {
    POINT cursor;
    GetCursorPos(&cursor);  // where the click was; asking the scheduler below takes a moment
    const bool autostart = IsAutostartEnabled();
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    AppendMenuW(menu, MF_STRING, MENU_SNIP, L"Captură\tCtrl+Alt+S");
    AppendMenuW(menu, MF_STRING | (autostart ? MF_CHECKED : 0), MENU_AUTOSTART, L"Pornește cu Windows");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, MENU_EXIT, L"Ieșire");

    SetForegroundWindow(g_window);  // otherwise the menu does not close on an outside click
    const int choice = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, cursor.x, cursor.y, 0,
                                      g_window, nullptr);
    PostMessageW(g_window, WM_NULL, 0, 0);
    DestroyMenu(menu);

    if (choice == MENU_SNIP) {
        Sleep(150);  // let the menu fade before freezing the screen
        StartSnip();
    } else if (choice == MENU_AUTOSTART) {
        if (!(autostart ? DisableAutostart() : EnableAutostart()))
            Notify(L"Nu am putut schimba pornirea automată.");
    } else if (choice == MENU_EXIT) {
        DestroyWindow(g_window);
    }
}

// ---------------------------------------------------------------- window

bool RegisterSnipHotkey() {
    return RegisterHotKey(g_window, kHotkeySnip, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'S') != FALSE;
}

LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == g_taskbarCreated && g_taskbarCreated) {  // Explorer (re)started
        AddTrayIcon();
        return 0;
    }
    switch (message) {
    case WM_HOTKEY:
        if (wParam == kHotkeyEscape)
            CancelSnip();
        else if (g_active)
            CancelSnip();
        else
            StartSnip();
        return 0;

    case WM_PAINT: {
        PAINTSTRUCT paint;
        HDC dc = BeginPaint(window, &paint);
        if (g_active) Paint(dc);
        EndPaint(window, &paint);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;

    case WM_LBUTTONDOWN:
        if (g_active) {
            g_anchor = ClampedPoint(lParam);
            g_dragging = true;
            SetCapture(window);
        }
        return 0;

    case WM_MOUSEMOVE:
        if (g_dragging) {
            SetSelection(RectBetween(g_anchor, ClampedPoint(lParam)));
            UpdateWindow(window);
        }
        return 0;

    case WM_LBUTTONUP:
        if (g_dragging) {
            const RECT sel = RectBetween(g_anchor, ClampedPoint(lParam));
            g_dragging = false;
            ReleaseCapture();
            if (sel.right - sel.left < kMinSelection && sel.bottom - sel.top < kMinSelection) {
                const RECT none = {};
                SetSelection(none);
            } else {
                g_selection = sel;
                FinishSnip();
            }
        }
        return 0;

    case WM_RBUTTONUP:
        CancelSnip();
        return 0;

    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) CancelSnip();
        return 0;

    case WM_ACTIVATE:
        if (LOWORD(wParam) == WA_INACTIVE) CancelSnip();  // Alt+Tab, Win key and so on
        return 0;

    case WM_DISPLAYCHANGE:
        CancelSnip();
        return 0;

    case WM_SYSCOMMAND:
        if ((wParam & 0xFFF0) == SC_KEYMENU) return 0;  // releasing Alt must not open a menu
        break;

    case WM_CLOSE:  // Alt+F4 closes the overlay, not the program
        CancelSnip();
        return 0;

    case WM_TRAY:
        if (lParam == WM_LBUTTONUP)
            StartSnip();
        else if (lParam == WM_RBUTTONUP && !g_active)
            ShowTrayMenu();
        return 0;

    case WM_ALREADY_RUNNING: {
        // Launching the exe again also retries whatever may have failed at logon.
        AddTrayIcon();  // fails harmlessly when the icon is already there
        UnregisterHotKey(window, kHotkeySnip);
        Notify(RegisterSnipHotkey() ? L"Rulează deja. Apasă Ctrl+Alt+S." : L"Ctrl+Alt+S e folosit de alt program.");
        return 0;
    }

    case WM_QUIT_REQUEST:
        DestroyWindow(window);
        return 0;

    case WM_DESTROY:
        CancelSnip();
        RemoveTrayIcon();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

void CreateVeil() {
    WNDCLASSEXW cls = {sizeof cls};
    cls.lpfnWndProc = DefWindowProcW;
    cls.hInstance = g_instance;
    cls.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    cls.hCursor = g_cross;
    cls.lpszClassName = kVeilClass;
    if (!RegisterClassExW(&cls)) return;
    g_veil = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE,
                             kVeilClass, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, g_instance, nullptr);
    if (!g_veil) return;
    // Without capture exclusion the veil would darken the screenshot itself, so then do without it.
    if (!SetLayeredWindowAttributes(g_veil, 0, kVeilAlpha, LWA_ALPHA) ||
        !SetWindowDisplayAffinity(g_veil, WDA_EXCLUDEFROMCAPTURE)) {
        DestroyWindow(g_veil);
        g_veil = nullptr;
        return;
    }
    BOOL noAnimation = TRUE;
    DwmSetWindowAttribute(g_veil, DWMWA_TRANSITIONS_FORCEDISABLED, &noAnimation, sizeof noAnimation);
}

// The first capture would otherwise pay for loading the font, the driver's copy path and the window
// surfaces, so go through all of it once at startup, cloaked: nothing shows and nothing takes focus.
void WarmUp() {
    const POINT origin = {GetSystemMetrics(SM_XVIRTUALSCREEN), GetSystemMetrics(SM_YVIRTUALSCREEN)};
    g_width = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    g_height = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (CaptureScreens(origin, origin)) {
        for (int i = 0; i < g_screenCount; i++) DrawWatermark(g_screens[i]);
        SetVeilClickThrough(true);
        const HWND windows[] = {g_veil, g_window};
        for (HWND window : windows) {
            if (!window) continue;
            BOOL cloak = TRUE;
            DwmSetWindowAttribute(window, DWMWA_CLOAK, &cloak, sizeof cloak);
            g_active = window == g_window;
            SetWindowPos(window, HWND_TOPMOST, origin.x, origin.y, g_width, g_height,
                         SWP_SHOWWINDOW | SWP_NOACTIVATE);
            InvalidateRect(window, nullptr, TRUE);
            UpdateWindow(window);
            GdiFlush();
            g_active = false;
            ShowWindow(window, SW_HIDE);
            cloak = FALSE;
            DwmSetWindowAttribute(window, DWMWA_CLOAK, &cloak, sizeof cloak);
        }
    }
    FreeScreens();
}

// Keep Windows from parking a windowless background process on slow cores or behind a busy CPU.
void PreferResponsiveness() {
    SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);
    PROCESS_POWER_THROTTLING_STATE throttling = {};
    throttling.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    throttling.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
    throttling.StateMask = 0;  // never throttle
    SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &throttling, sizeof throttling);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    g_instance = instance;
    // The parsed argument, not the raw command line: some launchers leave a trailing space on that.
    const wchar_t *argument = __argc > 1 ? __wargv[1] : L"";

    if (wcscmp(argument, L"--install") == 0) return EnableAutostart() ? 0 : 1;
    if (wcscmp(argument, L"--uninstall") == 0) return DisableAutostart() ? 0 : 1;

    const bool quit = wcscmp(argument, L"--quit") == 0;
    HANDLE single = CreateMutexW(nullptr, FALSE, L"Local\\QuickSnap.single");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND running = FindWindowW(kName, nullptr);
        if (running) PostMessageW(running, quit ? WM_QUIT_REQUEST : WM_ALREADY_RUNNING, 0, 0);
        return 0;
    }
    if (quit) return 0;

    PreferResponsiveness();
    const Gdiplus::GdiplusStartupInput gdiplusInput;
    ULONG_PTR gdiplusToken;  // lives as long as the process
    Gdiplus::GdiplusStartup(&gdiplusToken, &gdiplusInput, nullptr);
    g_borderBrush = CreateSolidBrush(kBorderColor);
    g_cross = LoadCursorW(nullptr, IDC_CROSS);
    g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

    WNDCLASSEXW cls = {sizeof cls};
    cls.lpfnWndProc = WindowProc;
    cls.hInstance = instance;
    cls.hCursor = g_cross;
    cls.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_APP));
    cls.lpszClassName = kName;
    if (!RegisterClassExW(&cls)) return 1;

    // Created once and kept hidden, so showing it later is immediate.
    g_window = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, kName, kName, WS_POPUP, 0, 0, 0, 0, nullptr,
                               nullptr, instance, nullptr);
    if (!g_window) return 1;
    BOOL noAnimation = TRUE;
    DwmSetWindowAttribute(g_window, DWMWA_TRANSITIONS_FORCEDISABLED, &noAnimation, sizeof noAnimation);
    CreateVeil();

    // The hotkey first: the tray call can stall while Explorer is still busy after logon.
    const bool hotkey = RegisterSnipHotkey();
    const bool manual = wcscmp(argument, L"--startup") != 0;
    AddTrayIcon();
    if (!hotkey)
        Notify(L"Ctrl+Alt+S e folosit de alt program.");
    else if (manual)
        Notify(L"Pornit. Apasă Ctrl+Alt+S pentru captură.");
    // A moved or renamed exe leaves the logon task pointing nowhere; starting it by hand repairs that.
    if (manual && IsAutostartEnabled()) EnableAutostart();
    WarmUp();

    MSG message;
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    if (single) CloseHandle(single);
    return 0;
}
