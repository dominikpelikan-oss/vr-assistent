// Attrappe des iRacing-Hauptmenüs (iRacingUI.exe): ein Fenster mit erkennbarem Inhalt und
// einem großen grünen Mauszeiger, damit der Gesamttest ihn in der Brille wiederfindet.
#include <windows.h>

#include <cstdio>
#include <string>
#include <vector>

constexpr int kCursorSize = 32;
constexpr UINT_PTR kQuitTimer = 1, kMouseTimer = 2;

static HCURSOR greenCursor() {
    const std::vector<DWORD> pixels(kCursorSize * kCursorSize, 0xFF00FF00);
    const std::vector<BYTE> mask(kCursorSize * kCursorSize / 8, 0);
    ICONINFO info{FALSE, kCursorSize / 2, kCursorSize / 2};
    info.hbmColor = CreateBitmap(kCursorSize, kCursorSize, 1, 32, pixels.data());
    info.hbmMask = CreateBitmap(kCursorSize, kCursorSize, 1, 1, mask.data());
    const HCURSOR cursor = CreateIconIndirect(&info);
    DeleteObject(info.hbmColor);
    DeleteObject(info.hbmMask);
    return cursor;
}

// Testrechner ohne Maus zeigen keinen Zeiger. Mit eingeschalteter Tastaturmaus tut Windows es doch.
static void showCursorWithoutMouse() {
    MOUSEKEYS keys{sizeof(keys)};
    SystemParametersInfoW(SPI_GETMOUSEKEYS, sizeof(keys), &keys, 0);
    keys.dwFlags |= MKF_MOUSEKEYSON | MKF_AVAILABLE;
    SystemParametersInfoW(SPI_SETMOUSEKEYS, sizeof(keys), &keys, 0);
}

// Hält für den Gesamttest fest, ob Windows den Zeiger gerade wirklich anzeigt.
static void logCursor(HWND window) {
    wchar_t folder[MAX_PATH]{};
    if (!GetEnvironmentVariableW(L"MOCK_OUT", folder, MAX_PATH)) return;
    CURSORINFO info{sizeof(info)};
    GetCursorInfo(&info);
    const bool ours = info.hCursor == reinterpret_cast<HCURSOR>(GetClassLongPtrW(window, GCLP_HCURSOR));
    FILE* f = nullptr;
    if (_wfopen_s(&f, (std::wstring(folder) + L"\\zeiger.txt").c_str(), L"w") == 0) {
        std::fprintf(f, "%s, Zeiger %s, Position %ld/%ld, Maus angeschlossen: %d\n",
                     info.flags == CURSOR_SHOWING ? "sichtbar" : info.flags == 0 ? "versteckt" : "unterdrueckt",
                     ours ? "gruen" : "fremd", info.ptScreenPos.x, info.ptScreenPos.y, GetSystemMetrics(SM_MOUSEPRESENT));
        std::fclose(f);
    }
}

static LRESULT CALLBACK proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_PAINT) {
        PAINTSTRUCT ps;
        const HDC dc = BeginPaint(window, &ps);
        RECT r;
        GetClientRect(window, &r);
        const HBRUSH back = CreateSolidBrush(RGB(20, 40, 90)), button = CreateSolidBrush(RGB(230, 60, 40));
        FillRect(dc, &r, back);
        const RECT b{40, 300, 340, 380};
        FillRect(dc, &b, button);
        DeleteObject(back);
        DeleteObject(button);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(255, 255, 255));
        const HFONT font = CreateFontW(64, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Arial");
        const HGDIOBJ old = SelectObject(dc, font);
        TextOutW(dc, 40, 60, L"iRacing Hauptmen\u00fc", 17);
        TextOutW(dc, 80, 306, L"Test Drive", 10);
        SelectObject(dc, old);
        DeleteObject(font);
        EndPaint(window, &ps);
        return 0;
    }
    if (message == WM_TIMER && wparam == kMouseTimer) {
        static int step = 0;
        POINT p{600 + step++ % 2, 340};
        ClientToScreen(window, &p);
        SetCursorPos(p.x, p.y);
        INPUT move{INPUT_MOUSE};
        move.mi.dx = 1;
        move.mi.dwFlags = MOUSEEVENTF_MOVE;
        SendInput(1, &move, sizeof(move));
        logCursor(window);
        return 0;
    }
    if (message == WM_TIMER) DestroyWindow(window);
    if (message == WM_DESTROY) PostQuitMessage(0);
    return DefWindowProcW(window, message, wparam, lparam);
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    showCursorWithoutMouse();
    WNDCLASSW wc{};
    wc.lpfnWndProc = proc;
    wc.hInstance = instance;
    wc.hCursor = greenCursor();
    wc.lpszClassName = L"FakeIRacingUI";
    RegisterClassW(&wc);
    const HWND window = CreateWindowW(wc.lpszClassName, L"iRacing", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 60, 60, 900, 560,
                                      nullptr, nullptr, instance, nullptr);
    SetWindowPos(window, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
    SetTimer(window, kQuitTimer, 400'000, nullptr);  // beendet sich zur Sicherheit selbst, aber erst lange nach dem Gesamttest
    SetTimer(window, kMouseTimer, 200, nullptr);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}
