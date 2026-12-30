#include "imgui_shared.h"

#include <windows.h>

std::recursive_mutex g_imguiMutex;

void EspOverlayLog(const std::wstring &text)
{
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&EspOverlayLog), &module) ||
        !module)
        return;
    wchar_t path[MAX_PATH] = {};
    if (!GetModuleFileNameW(module, path, MAX_PATH))
        return;
    std::wstring logPath = path;
    size_t slash = logPath.find_last_of(L"\\/");
    if (slash == std::wstring::npos)
        return;
    logPath.resize(slash + 1);
    logPath += L"intro_skip.log";
    HANDLE file = CreateFileW(logPath.c_str(), FILE_APPEND_DATA,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                              OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return;
    std::wstring line = text + L"\r\n";
    DWORD written = 0;
    WriteFile(file, line.data(), static_cast<DWORD>(line.size() * sizeof(wchar_t)),
              &written, nullptr);
    CloseHandle(file);
}
