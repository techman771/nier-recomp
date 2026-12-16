// Game window. Windows-specific; drawing belongs to the renderer backend.
#include <algorithm>
#include <windows.h>
#include <atomic>
#include <thread>
#include "guest.h"
#include "renderer.h"
#include "settings.h"
#include "input.h"

namespace
{
    HWND gWindow = nullptr;
    bool gFullscreen = false;
    WINDOWPLACEMENT gWindowedPlacement{ sizeof(WINDOWPLACEMENT) };

    constexpr UINT WM_SET_FULLSCREEN = WM_APP + 1;   // wParam: on
    constexpr UINT WM_SET_WINDOW_SIZE = WM_APP + 2;  // wParam: width, lParam: height of the inside (0: none asked for)
    int gWantedWidth = 0, gWantedHeight = 0;

    // Output Resolution with a window: the window's inside takes that size, as far as the
    // monitor's working area lets it (beyond that the picture is scaled down into what fits).
    void ApplyWindowSize()
    {
        if (gFullscreen || !gWindow || gWantedWidth <= 0 || gWantedHeight <= 0) return;
        MONITORINFO info{ sizeof(info) };
        GetMonitorInfoA(MonitorFromWindow(gWindow, MONITOR_DEFAULTTONEAREST), &info);
        RECT frame{ 0, 0, 0, 0 };
        AdjustWindowRect(&frame, WS_OVERLAPPEDWINDOW, FALSE);
        const int roomX = int(info.rcWork.right - info.rcWork.left) - int(frame.right - frame.left), roomY = int(info.rcWork.bottom - info.rcWork.top) - int(frame.bottom - frame.top);
        int width = gWantedWidth, height = gWantedHeight;
        if (width > roomX || height > roomY)
        {
            const double fit = (std::min)(double(roomX) / width, double(roomY) / height);
            width = (std::max)(int(width * fit), 320);
            height = (std::max)(int(height * fit), 180);
        }
        RECT inside{};
        GetClientRect(gWindow, &inside);
        if (inside.right == width && inside.bottom == height) return;
        RECT outer{ 0, 0, width, height };
        AdjustWindowRect(&outer, WS_OVERLAPPEDWINDOW, FALSE);
        RECT placed{};
        GetWindowRect(gWindow, &placed);
        // Kept on the monitor: grown from its top left corner, moved back in if that runs off the edge.
        int x = placed.left, y = placed.top;
        const int outerWidth = outer.right - outer.left, outerHeight = outer.bottom - outer.top;
        if (x + outerWidth > info.rcWork.right) x = (std::max)(int(info.rcWork.left), int(info.rcWork.right) - outerWidth);
        if (y + outerHeight > info.rcWork.bottom) y = (std::max)(int(info.rcWork.top), int(info.rcWork.bottom) - outerHeight);
        SetWindowPos(gWindow, nullptr, x, y, outerWidth, outerHeight, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    std::atomic<int> gMouseX{ 0 }, gMouseY{ 0 };

    // The mouse drives the camera while the game window is focused and Mouse Sensitivity isn't 0
    // (test runs never take focus): the cursor is hidden and kept inside the window.
    bool gSizeMove = false;   // the user is dragging or resizing the window: the cursor must stay free
    bool MouseCaptured() { return gWindow && !gSizeMove && GetForegroundWindow() == gWindow && Settings().mouseSensitivity > 0 && !InputPointerMode(); }
    std::atomic<int> gLeftClicks{ 0 }, gRightClicks{ 0 }, gWheel{ 0 };
    POINT gLastPointer{ -1, -1 };

    void UpdateMouseClip()
    {
        if (!MouseCaptured()) { ClipCursor(nullptr); return; }
        RECT client;
        GetClientRect(gWindow, &client);
        MapWindowPoints(gWindow, nullptr, reinterpret_cast<POINT*>(&client), 2);
        ClipCursor(&client);
    }

    // Borderless fullscreen on the monitor the window is on (no display mode change; the renderer
    // letterboxes to the game's aspect ratio). The PC Settings page's Display Mode chooses it (saved in
    // settings.ini; NIER_FULLSCREEN overrides); Alt+Enter or F11 toggles it and updates the setting.
    // `behind`: at the bottom of the window order and not activated (a run started with NIER_BACKGROUND=1).
    void SetFullscreen(bool on, bool behind = false)
    {
        if (on == gFullscreen) return;
        gFullscreen = on;
        if (on)
        {
            GetWindowPlacement(gWindow, &gWindowedPlacement);
            MONITORINFO info{ sizeof(info) };
            GetMonitorInfoA(MonitorFromWindow(gWindow, MONITOR_DEFAULTTOPRIMARY), &info);
            SetWindowLongA(gWindow, GWL_STYLE, WS_POPUP | WS_VISIBLE);
            SetWindowPos(gWindow, behind ? HWND_BOTTOM : HWND_TOP, info.rcMonitor.left, info.rcMonitor.top, info.rcMonitor.right - info.rcMonitor.left,
                info.rcMonitor.bottom - info.rcMonitor.top, SWP_FRAMECHANGED | SWP_NOOWNERZORDER | (behind ? SWP_NOACTIVATE : 0));
        }
        else
        {
            SetWindowLongA(gWindow, GWL_STYLE, WS_OVERLAPPEDWINDOW | WS_VISIBLE);
            SetWindowPlacement(gWindow, &gWindowedPlacement);
            SetWindowPos(gWindow, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
            ApplyWindowSize();
        }
    }

    LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM w, LPARAM l)
    {
        switch (message)
        {
        case WM_SIZE:
            if (w != SIZE_MINIMIZED) RendererResize(LOWORD(l), HIWORD(l));
            return 0;
        case WM_CHAR:
            OskChar(wchar_t(w));   // typing into the on-screen keyboard, when it is open
            return 0;
        case WM_KEYDOWN:
            if (w == VK_LEFT || w == VK_RIGHT || w == VK_UP || w == VK_DOWN) OskKey(int(w));
            if (w == VK_F8 && !(l & (1 << 30))) CoverRequest();   // function coverage for two seconds (a coverage build of the game's code)
            if (w == VK_F12) GpuRequestCapture();   // capture the next frame for debugging
            if (w == VK_F9 && !(l & (1 << 30))) GpuRequestRecording();   // record 10 seconds (not on key repeat)
            if (w == VK_F11) { SetFullscreen(!gFullscreen); Settings().borderless = gFullscreen; SettingsSave(); }
            return DefWindowProcA(window, message, w, l);
        case WM_SYSKEYDOWN:
            if (w == VK_RETURN && (l & (1 << 29)) && !(l & (1 << 30)))   // Alt+Enter
            {
                SetFullscreen(!gFullscreen);
                Settings().borderless = gFullscreen;
                SettingsSave();
                return 0;
            }
            return DefWindowProcA(window, message, w, l);
        case WM_SYSCHAR:
            if (w == VK_RETURN) return 0;   // no beep for Alt+Enter
            return DefWindowProcA(window, message, w, l);
        case WM_SETCURSOR:
            // No cursor over the game in fullscreen, or while the mouse drives the camera.
            // (A menu the mouse can point at shows it.)
            if (!InputPointerMode() && (gFullscreen || MouseCaptured()) && LOWORD(l) == HTCLIENT) { SetCursor(nullptr); return TRUE; }
            return DefWindowProcA(window, message, w, l);
        case WM_INPUT:
        {
            // Raw mouse movement (unaffected by pointer speed or the screen edge), for the camera.
            RAWINPUT input;
            UINT size = sizeof(input);
            if (MouseCaptured() && GetRawInputData(HRAWINPUT(l), RID_INPUT, &input, &size, sizeof(RAWINPUTHEADER)) != UINT(-1) &&
                input.header.dwType == RIM_TYPEMOUSE && !(input.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE))
            {
                gMouseX += input.data.mouse.lLastX;
                gMouseY += input.data.mouse.lLastY;
            }
            return DefWindowProcA(window, message, w, l);
        }
        case WM_LBUTTONDOWN:
            if (OskActive())
            {
                RECT client;
                GetClientRect(window, &client);
                OskClick(short(LOWORD(l)), short(HIWORD(l)), client.right, client.bottom);
                return 0;
            }
            gLeftClicks++;
            return 0;
        case WM_RBUTTONDOWN: gRightClicks++; return 0;
        case WM_MOUSEWHEEL: gWheel += GET_WHEEL_DELTA_WPARAM(w) / WHEEL_DELTA; return 0;
        case WM_TIMER:
        {
            // Switching between the camera mouse (hidden, confined to the window) and the menu
            // pointer (shown, free; it starts in the middle, since the hidden cursor drifts to an edge).
            static bool wasCaptured = false, wasPointer = false;
            const bool captured = MouseCaptured(), pointer = InputPointerMode() && GetForegroundWindow() == gWindow;
            if (captured != wasCaptured) UpdateMouseClip();
            if (pointer && !wasPointer)
            {
                RECT client;
                GetClientRect(gWindow, &client);
                POINT centre{ client.right / 2, client.bottom / 2 };
                ClientToScreen(gWindow, &centre);
                SetCursorPos(centre.x, centre.y);
                SetCursor(LoadCursor(nullptr, IDC_ARROW));
            }
            if (captured && !wasCaptured) SetCursor(nullptr);
            wasCaptured = captured;
            wasPointer = pointer;
            return 0;
        }
        case WM_ENTERSIZEMOVE: gSizeMove = true; ClipCursor(nullptr); return 0;
        case WM_EXITSIZEMOVE: gSizeMove = false; UpdateMouseClip(); return 0;
        case WM_NCLBUTTONDOWN: ClipCursor(nullptr); return DefWindowProcA(window, message, w, l);   // title bar and borders
        case WM_ACTIVATE:
        case WM_MOVE:
            UpdateMouseClip();
            return DefWindowProcA(window, message, w, l);
        case WM_SET_FULLSCREEN:
            SetFullscreen(w != 0);
            return 0;
        case WM_SET_WINDOW_SIZE:
            gWantedWidth = int(w);
            gWantedHeight = int(l);
            ApplyWindowSize();
            return 0;
        case WM_CLOSE:
            fflush(stdout);
            TerminateProcess(GetCurrentProcess(), 0);
            return 0;
        default:
            return DefWindowProcA(window, message, w, l);
        }
    }

    void WindowThread()
    {
        WNDCLASSA windowClass{};
        windowClass.lpfnWndProc = WindowProc;
        windowClass.hInstance = GetModuleHandleA(nullptr);
        windowClass.lpszClassName = "NierRecompWindow";
        windowClass.hCursor = LoadCursor(nullptr, IDC_ARROW);
        windowClass.hIcon = LoadIconA(windowClass.hInstance, MAKEINTRESOURCEA(1));   // the program's icon, when it was built with one (compile_ppc.ps1)
        windowClass.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
        RegisterClassA(&windowClass);

        RECT rect{ 0, 0, 1280, 720 };
        AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, FALSE);
        const int width = rect.right - rect.left, height = rect.bottom - rect.top;
        int x = CW_USEDEFAULT, y = CW_USEDEFAULT;
        // NIER_MONITOR centres the window on another monitor: "secondary" picks the first monitor that
        // isn't the primary one, a number picks the n-th in the system's enumeration order (1-based).
        // The test script sets "secondary" so runs stay off the main screen.
        // NIER_BEHIND_WINDOW=<title>: the window opens where the first visible window whose title begins with
        // that text is, centred on it and kept on its monitor, whichever monitor that is. With NIER_BACKGROUND=1
        // it is then hidden behind that window. Without such a window, NIER_MONITOR decides as before.
        struct Behind { char title[64]; HWND window = nullptr; } behind{};
        if (GetEnvironmentVariableA("NIER_BEHIND_WINDOW", behind.title, sizeof(behind.title)))
            EnumWindows([](HWND window, LPARAM data) -> BOOL {
                auto* b = reinterpret_cast<Behind*>(data);
                char title[128];
                if (!IsWindowVisible(window) || IsIconic(window) || !GetWindowTextA(window, title, sizeof(title))) return TRUE;
                if (_strnicmp(title, b->title, strlen(b->title)) != 0) return TRUE;
                b->window = window;
                return FALSE;
            }, LPARAM(&behind));
        RECT over{};
        MONITORINFO overMonitor{ sizeof(overMonitor) };
        if (behind.window && GetWindowRect(behind.window, &over) && GetMonitorInfoA(MonitorFromWindow(behind.window, MONITOR_DEFAULTTONEAREST), &overMonitor))
        {
            const RECT& area = overMonitor.rcWork;
            x = (over.left + over.right - width) / 2;
            y = (over.top + over.bottom - height) / 2;
            x = (std::max)(int(area.left), (std::min)(x, int(area.right) - width));
            y = (std::max)(int(area.top), (std::min)(y, int(area.bottom) - height));
            Log("[present] NIER_BEHIND_WINDOW: opening at %d,%d, behind \"%s\"\n", x, y, behind.title);
        }
        else if (behind.title[0]) Log("[present] NIER_BEHIND_WINDOW: no visible window titled \"%s...\"\n", behind.title);
        char monitorSetting[16];
        if (x == CW_USEDEFAULT && GetEnvironmentVariableA("NIER_MONITOR", monitorSetting, sizeof(monitorSetting)))
        {
            struct Search { int wanted, seen = 0; RECT area{}; bool found = false; } search{ _stricmp(monitorSetting, "secondary") == 0 ? 0 : atoi(monitorSetting) };
            EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR monitor, HDC, LPRECT, LPARAM data) -> BOOL {
                auto* s = reinterpret_cast<Search*>(data);
                MONITORINFO info{ sizeof(info) };
                GetMonitorInfoA(monitor, &info);
                ++s->seen;
                const bool match = s->wanted == 0 ? !(info.dwFlags & MONITORINFOF_PRIMARY) : s->seen == s->wanted;
                if (!match) return TRUE;
                s->area = info.rcWork;
                s->found = true;
                return FALSE;
            }, LPARAM(&search));
            if (search.found)
            {
                const int spareX = int(search.area.right - search.area.left) - width, spareY = int(search.area.bottom - search.area.top) - height;
                x = search.area.left + (spareX > 0 ? spareX / 2 : 0);
                y = search.area.top + (spareY > 0 ? spareY / 2 : 0);
            }
            else Log("[present] NIER_MONITOR=%s: only %d monitor(s); using the default position\n", monitorSetting, search.seen);
        }
        gWindow = CreateWindowA("NierRecompWindow", "NieR (recompiled)", WS_OVERLAPPEDWINDOW, x, y, width, height,
            nullptr, nullptr, windowClass.hInstance, nullptr);
        // The frame's thickness follows the scaling of the monitor the window landed on (the process
        // is DPI-aware): make the inside 1280x720 real pixels whatever it is.
        RECT inside{};
        if (GetClientRect(gWindow, &inside) && (inside.right != 1280 || inside.bottom != 720))
            SetWindowPos(gWindow, nullptr, 0, 0, width + 1280 - inside.right, height + 720 - inside.bottom, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        RendererInit(gWindow, 1280, 720);
        RAWINPUTDEVICE mouse{ 0x01, 0x02, 0, gWindow };   // generic desktop, mouse
        RegisterRawInputDevices(&mouse, 1, sizeof(mouse));
        SetTimer(gWindow, 1, 30, nullptr);   // mouse mode changes (WM_TIMER)
        char fullscreen[8];
        const bool testRun = GetEnvironmentVariableA("NIER_FULLSCREEN", fullscreen, sizeof(fullscreen)) && fullscreen[0] == '0';
        // Test runs (NIER_FULLSCREEN=0) don't take keyboard focus. With NIER_BACKGROUND=1 (set by run_boot.ps1) the
        // window opens behind every other window and without the focus, so it never covers what the user is
        // looking at. That goes for any run, with the display mode the settings ask for: borderless fullscreen
        // is then the size of the screen, but still behind.
        if (GetEnvironmentVariableA("NIER_BACKGROUND", nullptr, 0) > 0)
        {
            SetWindowPos(gWindow, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
            if (Settings().borderless) SetFullscreen(true, true);
        }
        else if (testRun) ShowWindow(gWindow, SW_SHOWNOACTIVATE);
        else
        {
            ShowWindow(gWindow, SW_SHOW);
            if (Settings().borderless) SetFullscreen(true);
            // A process started from the background may not take the foreground, and without focus
            // Mute in Background would keep it silent (a controller still works). Windows lets a
            // process that just received input take it, so press and release Alt first.
            INPUT alt[2] = {};
            alt[0].type = alt[1].type = INPUT_KEYBOARD;
            alt[0].ki.wVk = alt[1].ki.wVk = VK_MENU;
            alt[1].ki.dwFlags = KEYEVENTF_KEYUP;
            SendInput(2, alt, sizeof(INPUT));
            SetForegroundWindow(gWindow);
            if (GetForegroundWindow() != gWindow) Log("[present] couldn't take the foreground; click the window for keyboard and sound\n");
        }

        MSG message;
        while (GetMessageA(&message, nullptr, 0, 0) > 0)
        {
            TranslateMessage(&message);
            DispatchMessageA(&message);
        }
    }
}

void PresenterSetFullscreen(bool on)
{
    if (gWindow) PostMessageA(gWindow, WM_SET_FULLSCREEN, on ? 1 : 0, 0);
}

void PresenterSetWindowSize(int width, int height)
{
    if (gWindow) PostMessageA(gWindow, WM_SET_WINDOW_SIZE, WPARAM(width), LPARAM(height));
}

// NIER_FAKE_MOUSE=<frame>,<x>,<y>[,<click frame>] stands in for the pointer in test runs (game
// coordinates; one left click at the click frame).
bool PresenterTakeMenuMouse(MenuMouse& mouse)
{
    static const struct Fake { uint64_t frame = ~0ull, click = ~0ull; float x = 0, y = 0; bool moved = false, clicked = false; } *fake = [] {
        static Fake f;
        char value[64];
        if (GetEnvironmentVariableA("NIER_FAKE_MOUSE", value, sizeof(value)))
        {
            unsigned long long frame = 0, click = ~0ull;
            if (sscanf(value, "%llu,%f,%f,%llu", &frame, &f.x, &f.y, &click) >= 3) { f.frame = frame; f.click = click; }
        }
        return &f;
    }();
    if (GpuFrameCount() >= fake->frame)
    {
        Fake* f = const_cast<Fake*>(fake);
        mouse.x = f->x; mouse.y = f->y;
        mouse.moved = !f->moved; f->moved = true;
        if (GpuFrameCount() >= f->click && !f->clicked) { f->clicked = true; mouse.leftClicks = 1; }
        return true;
    }
    mouse.leftClicks = gLeftClicks.exchange(0);
    mouse.rightClicks = gRightClicks.exchange(0);
    mouse.wheel = gWheel.exchange(0);
    if (!gWindow || GetForegroundWindow() != gWindow) return false;
    POINT point;
    RECT client;
    if (!GetCursorPos(&point) || !ScreenToClient(gWindow, &point) || !GetClientRect(gWindow, &client) || client.right <= 0 || client.bottom <= 0) return false;
    mouse.moved = point.x != gLastPointer.x || point.y != gLastPointer.y;
    gLastPointer = point;
    // The picture is letterboxed to 16:9 inside the window.
    float width = float(client.right), height = float(client.bottom), w = width, h = height;
    if (width / height > 16.0f / 9.0f) w = h * 16.0f / 9.0f; else h = w * 9.0f / 16.0f;
    mouse.x = (float(point.x) - (width - w) * 0.5f) * 1280.0f / w;
    mouse.y = (float(point.y) - (height - h) * 0.5f) * 720.0f / h;
    return mouse.x >= 0 && mouse.x < 1280 && mouse.y >= 0 && mouse.y < 720;
}

// NIER_FAKE_MOUSE_MOVE=<frame>,<frames>,<x>,<y> stands in for a moving mouse in test runs (whose
// window is never focused, so the real mouse is not read): x and y counts for each of those frames,
// so the whole movement is frames times that at any frame rate.
void PresenterTakeMouseMotion(int& dx, int& dy)
{
    dx = gMouseX.exchange(0);
    dy = gMouseY.exchange(0);
    static const struct Fake { uint64_t frame = ~0ull, frames = 0; int x = 0, y = 0; } fake = [] {
        Fake f; char value[64];
        if (GetEnvironmentVariableA("NIER_FAKE_MOUSE_MOVE", value, sizeof(value))) sscanf(value, "%llu,%llu,%d,%d", &f.frame, &f.frames, &f.x, &f.y);
        return f;
    }();
    if (fake.frames)
    {
        static std::atomic<uint64_t> given{ 0 };   // frames of the movement already handed out
        const uint64_t frame = GpuFrameCount();
        const uint64_t due = frame < fake.frame ? 0 : (std::min)(frame - fake.frame + 1, fake.frames);
        const uint64_t before = given.exchange(due);
        if (due > before) { dx += int(due - before) * fake.x; dy += int(due - before) * fake.y; }
    }
}

bool PresenterHasFocus() { return gWindow && GetForegroundWindow() == gWindow; }
void PresenterDumpStats() { RendererDumpStats(); }
void PresenterInit() { std::thread(WindowThread).detach(); }
