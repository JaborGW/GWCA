#pragma once

#include <GWCA/Utilities/Scanner.h>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace GWCAOpen {
    // Initialises the scanner on Gw.exe the first time anything needs it (a test initialises it on a mapped client first).
    bool EnsureScanner();

    // The module's bytes at an address as the file has them, before any hook patched them; null outside the sections.
    const uint8_t* FileBytes(uintptr_t module_address, size_t size);

    // How many times a pattern occurs in a section: the pattern tests require exactly one.
    size_t CountMatches(const char* pattern, const char* mask, GW::ScannerSection section);
}

namespace GWCAOpen {
    // Counts the client's assertion sites for a message and source file; *first gets the first, at its `mov edx, file`.
    size_t FindAssertions(const char* file, const char* message, uint32_t line, uintptr_t* first);
    // Every assertion site for a message and source file, at its `mov edx, file`, in address order.
    std::vector<uintptr_t> AssertionSites(const char* file, const char* message, uint32_t line);
    // Whether the file's bytes at a module address match a pattern.
    bool MatchesAt(uintptr_t module_address, const char* pattern, const char* mask);
    // An absolute address as the file encodes it (preferred image base), relocated to the loaded module.
    uintptr_t Relocate(uint32_t encoded);
    // Keeps gwca_open loaded for the rest of the process: called before the first hook.
    void PinModule() noexcept;

    // Registers a UI message callback without installing the hook behind an internal message (for those hooks).
    bool RegisterUIMessage(GW::HookEntry* entry, GW::UI::UIMessage message_id, GW::UI::NativeUIMessageCallback callback, void* context, int32_t altitude);
    // Hooks the client's UseItem, which raises kSendUseItem.
    bool EnsureUseItemHook();
    // Adds a UI message callback without touching the hook (for code that runs while the hook is being installed).
    bool AddUIMessageCallback(GW::HookEntry* entry, GW::UI::UIMessage message_id, GW::UI::NativeUIMessageCallback callback, void* context, int32_t altitude);
    // Starts tracking what the client announces in UI messages (Agents.cpp); called once the UI hook is in.
    void StartUIMessageTrackers();
    // Installs the SendUIMessage hook (and so the trackers) if nothing has yet.
    bool EnsureUIHook();

    // For exports the C++ API marks GWCA_GAME_THREAD: a call from another thread is noted once per export
    // (OutputDebugString, with both thread ids), for consumers built without -Wthread-safety. One thread id compare.
    void ExpectGameThread(const char* name) noexcept;
}
