// Inline hooks on MinHook. Another library (the toolbox's own GWCA) may already have hooked the same function: MinHook
// copes with a function that starts with that hook's jmp and chains onto it.
#include "GWCA_All.h"
#include "Internal.h"

#include <MinHook.h>

#include <atomic>
#include <mutex>

namespace {
    std::atomic<int> in_hook_count;
    std::once_flag minhook_initialized;

    void InitializeMinHook()
    {
        std::call_once(minhook_initialized, [] { MH_Initialize(); });
    }

    void* Target(const GW::Hook::HookTarget target)
    {
        return target ? reinterpret_cast<void*>(target.value) : MH_ALL_HOOKS;
    }
}

namespace GW::Hook {
    extern "C" void __cdecl GW_Hook_Initialize() noexcept { InitializeMinHook(); }

    // Hooks stay installed until the process exits (gwca_open pins itself once it hooks anything), so there is nothing
    // to tear down: uninitialising MinHook would restore bytes another library may since have hooked over.
    extern "C" void __cdecl GW_Hook_Deinitialize() noexcept {}

    extern "C" void __cdecl GW_Hook_EnterHook() noexcept { ++in_hook_count; }
    extern "C" void __cdecl GW_Hook_LeaveHook() noexcept { --in_hook_count; }
    extern "C" int __cdecl GW_Hook_GetInHookCount() noexcept { return in_hook_count; }

    extern "C" void __cdecl GW_Hook_EnableHooks(HookTarget target) noexcept
    {
        InitializeMinHook();
        MH_EnableHook(Target(target));
    }

    extern "C" void __cdecl GW_Hook_DisableHooks(HookTarget target) noexcept
    {
        MH_DisableHook(Target(target));
    }

    extern "C" int __cdecl GW_Hook_CreateHook(void** target, HookTarget detour, void** trampoline) noexcept
    {
        if (!(target && *target)) {
            return -1;
        }
        InitializeMinHook();
        GWCAOpen::PinModule();
        // Hook through thunks to the real function. The file's bytes decide what is a thunk, so a jmp another
        // library's hook wrote over the start isn't followed into that library.
        if (const auto nested = Scanner::FunctionFromNearCall(reinterpret_cast<uintptr_t>(*target), false)) {
            *target = reinterpret_cast<void*>(nested);
        }
        return MH_CreateHook(*target, reinterpret_cast<void*>(detour.value), trampoline);
    }

    extern "C" void __cdecl GW_Hook_RemoveHook(HookTarget target) noexcept
    {
        if (target) {
            MH_RemoveHook(reinterpret_cast<void*>(target.value));
        }
    }
}
