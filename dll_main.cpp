#include <windows.h>
#include "imgui_shared.h"

int WINAPI NebulaWinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show);
DWORD WINAPI EspThread(LPVOID);
DWORD WINAPI D3D12OverlayThread(LPVOID);

namespace
{
struct GameWindowSearch
{
    DWORD pid;
    HWND best;
    long area;
};

BOOL CALLBACK FindReadyGameWindow(HWND hwnd, LPARAM lparam)
{
    auto *search = reinterpret_cast<GameWindowSearch *>(lparam);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != search->pid || !IsWindowVisible(hwnd) || IsIconic(hwnd))
        return TRUE;
    wchar_t cls[128] = {};
    GetClassNameW(hwnd, cls, 128);
    if (wcscmp(cls, L"NebulaMenu") == 0 ||
        wcscmp(cls, L"NebulaEspOverlay") == 0 ||
        wcscmp(cls, L"NebulaGpuOverlay") == 0)
        return TRUE;
    RECT rc = {};
    if (!GetClientRect(hwnd, &rc))
        return TRUE;
    long area = (rc.right - rc.left) * (rc.bottom - rc.top);
    if (area > search->area)
    {
        search->area = area;
        search->best = hwnd;
    }
    return TRUE;
}

bool GameWindowReady()
{
    GameWindowSearch search{ GetCurrentProcessId(), nullptr, 0 };
    EnumWindows(FindReadyGameWindow, reinterpret_cast<LPARAM>(&search));
    if (!search.best)
        return false;
    RECT rc = {};
    GetClientRect(search.best, &rc);
    return (rc.right - rc.left) >= 640 && (rc.bottom - rc.top) >= 360;
}

}

HWND GameWindowHandle()
{
    GameWindowSearch search{ GetCurrentProcessId(), nullptr, 0 };
    EnumWindows(FindReadyGameWindow, reinterpret_cast<LPARAM>(&search));
    return search.best;
}

static DWORD WINAPI MenuThread(LPVOID param) {
    (void)param;

    while (!GameWindowReady())
        Sleep(100);


    const DWORD started = GetTickCount();
    while (!D3D12OverlayIsActive() && GetTickCount() - started < 4000)
        Sleep(50);
    return (DWORD)NebulaWinMain(GetModuleHandleW(nullptr), nullptr, nullptr, 0);
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) {
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(instance);
        HANDLE thread = CreateThread(nullptr, 0, MenuThread, nullptr, 0, nullptr);
        if (thread) CloseHandle(thread);
        HANDLE esp = CreateThread(nullptr, 0, EspThread, nullptr, 0, nullptr);
        if (esp) CloseHandle(esp);
        HANDLE overlay = CreateThread(nullptr, 0, D3D12OverlayThread, nullptr, 0, nullptr);
        if (overlay) CloseHandle(overlay);
    }
    return TRUE;
}
