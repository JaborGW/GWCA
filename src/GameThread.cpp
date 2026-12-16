// Runs queued tasks and per-frame callbacks on the game thread, from a hook on a function the client calls once a
// frame on that thread. The hook goes in the first time anything uses the game thread.
#include "GWCA_All.h"
#include "Internal.h"
#include "Lookup.h"

#include <algorithm>
#include <atomic>
#include <format>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace {
    using namespace GW::GameThread;
    using GWCAOpen::Step;

    // A frame function in Engine\Frame\FrApi.cpp. Its only "param" assertion is inside it; the byte anchor is the
    // x87 compare and the two argument loads near its start (it took one argument until 2026, two since).
    GWCA_LOOKUP(FrameCallback, Function,
                {.pattern = "frapi.cpp", .step = Step::FunctionStart, .message = "param", .range = 0x80},
                {.pattern = "\x8B\x75\x08\x57\x8B\x7D\x0C\xDD\xD9\xF6\xC4\x41", .mask = "xxxxxxxxxxxx", .step = Step::FunctionStart, .range = 0x40, .variant = true});

    struct Callback {
        int32_t altitude;
        GW::HookEntry* entry;
        NativeGameThreadCallback callback;
        void* context;
    };

    struct Task {
        NativeTaskCallback callback;
        void* context;
    };

    std::recursive_mutex mutex;
    std::vector<Task> tasks;
    std::vector<Callback> callbacks;
    // Written by the frame hook, read from any thread.
    std::atomic<DWORD> game_thread_id = 0;

    using Frame_pt = void(__cdecl*)(void*, void*, void*, void*);
    Frame_pt frame_trampoline = nullptr;

    void RunCallbacks()
    {
        std::lock_guard lock(mutex);
        game_thread_id = GetCurrentThreadId();
        // Tasks may enqueue more tasks: those run next frame.
        auto pending = std::move(tasks);
        tasks.clear();
        for (const auto& task : pending) {
            task.callback(task.context);
        }
        GW::HookStatus status;
        // A copy, so a callback can remove itself (or register another) while they run.
        const auto current = callbacks;
        for (const auto& callback : current) {
            callback.callback(&status, callback.context);
            ++status.altitude;
        }
    }

    // Forwards four stack arguments: the function is cdecl (the caller cleans up), so passing more than it takes is
    // harmless, and its argument count has changed before.
    void __cdecl OnFrame(void* a, void* b, void* c, void* d)
    {
        GW::Hook::EnterHook();
        RunCallbacks();
        frame_trampoline(a, b, c, d);
        GW::Hook::LeaveHook();
    }

    bool EnsureHook()
    {
        static const bool installed = [] {
            void* target = reinterpret_cast<void*>(FrameCallback.Resolve());
            if (!target || GW::Hook::CreateHook(&target, GW::Hook::HookTarget(reinterpret_cast<uintptr_t>(&OnFrame)), reinterpret_cast<void**>(&frame_trampoline)) != 0) {
                return false;
            }
            GW::Hook::EnableHooks(target);
            return true;
        }();
        return installed;
    }
}

namespace GW::GameThread {
    extern "C" void __cdecl GW_GameThread_EnableHooks() noexcept { EnsureHook(); }

    extern "C" void __cdecl GW_GameThread_ClearCallsNative() noexcept
    {
        std::lock_guard lock(mutex);
        tasks.clear();
        callbacks.clear();
    }

    extern "C" bool __cdecl GW_GameThread_IsInGameThread() noexcept
    {
        EnsureHook();
        const DWORD id = game_thread_id;
        return id && GetCurrentThreadId() == id;
    }

    extern "C" bool __cdecl GW_GameThread_Enqueue(NativeTaskCallback callback, void* context, uint32_t force_enqueue) noexcept
    {
        if (!callback || !EnsureHook()) {
            return false;
        }
        if (!force_enqueue && GW_GameThread_IsInGameThread()) {
            callback(context);
            return true;
        }
        std::lock_guard lock(mutex);
        tasks.push_back({callback, context});
        return true;
    }

    extern "C" bool __cdecl GW_GameThread_RemoveGameThreadCallbackNative(HookEntry* entry) noexcept
    {
        std::lock_guard lock(mutex);
        return std::erase_if(callbacks, [entry](const Callback& callback) { return callback.entry == entry; }) != 0;
    }

    extern "C" bool __cdecl GW_GameThread_RegisterGameThreadCallback(HookEntry* entry, NativeGameThreadCallback callback, void* context, int32_t altitude) noexcept
    {
        if (!callback || !EnsureHook()) {
            return false;
        }
        std::lock_guard lock(mutex);
        GW_GameThread_RemoveGameThreadCallbackNative(entry);
        const auto at = std::ranges::find_if(callbacks, [altitude](const Callback& existing) { return existing.altitude > altitude; });
        callbacks.insert(at, {altitude, entry, callback, context});
        return true;
    }
}

void GWCAOpen::ExpectGameThread(const char* name) noexcept
{
    EnsureHook();
    const DWORD game = game_thread_id;
    const DWORD current = GetCurrentThreadId();
    // Before the first frame nobody knows the game thread yet.
    if (!game || current == game) {
        return;
    }
    static std::mutex noted_mutex;
    static std::set<std::string> noted;
    {
        std::lock_guard lock(noted_mutex);
        if (!noted.insert(name).second) {
            return;
        }
    }
    OutputDebugStringA(std::format("[gwca_open] {} called off the game thread (thread {}, game thread {})\n", name, current, game).c_str());
}
