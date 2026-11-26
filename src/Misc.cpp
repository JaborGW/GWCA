#include "GWCA_All.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace {
    BOOL CALLBACK FindGameWindow(HWND window, LPARAM result)
    {
        DWORD process = 0;
        GetWindowThreadProcessId(window, &process);
        char name[64];
        if (process == GetCurrentProcessId() && GetClassNameA(window, name, sizeof(name)) && strcmp(name, "ArenaNet_Dx_Window_Class") == 0) {
            *reinterpret_cast<HWND*>(result) = window;
            return FALSE;
        }
        return TRUE;
    }
}

namespace GW {
    extern "C" float __cdecl GW_GetDistance2D(const Vec2f& p1, const Vec2f& p2) noexcept
    {
        return std::sqrt((p1.x - p2.x) * (p1.x - p2.x) + (p1.y - p2.y) * (p1.y - p2.y));
    }

    extern "C" float __cdecl GW_GetNorm2D(Vec2f p) noexcept
    {
        return std::sqrt(p.x * p.x + p.y * p.y);
    }

    extern "C" void __cdecl GW_FatalAssert(const char* expr, const char* file, unsigned int line, const char* function) noexcept
    {
        char message[1024];
        std::snprintf(message, sizeof(message), "[gwca_open] assertion failed: %s (%s:%u, %s)\n", expr ? expr : "?", file ? file : "?", line, function ? function : "?");
        OutputDebugStringA(message);
        if (IsDebuggerPresent()) {
            __debugbreak();
        }
        std::abort();
    }
}

namespace GW::MemoryMgr {
    // The game's top-level window, by its window class: needs no pattern, so a client update can't break it.
    extern "C" HWND __cdecl GW_MemoryMgr_GetGWWindowHandle() noexcept
    {
        static HWND window = nullptr;
        if (!window || !IsWindow(window)) {
            window = nullptr;
            EnumWindows(FindGameWindow, reinterpret_cast<LPARAM>(&window));
        }
        return window;
    }
}
