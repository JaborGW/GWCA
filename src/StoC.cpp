// StoC packet callbacks. The client parses a server message into a buffer, then calls the handler from its entry in the
// game server's handler table. We hook that call site, not the table: the toolbox's closed GWCA swaps table entries per
// packet type and writes the game's handler back when it is done, which would silently drop any entry we swapped (see
// README). At the call site we run our callbacks around whatever the table holds, closed GWCA's handler included.
#include "GWCA_All.h"
#include "Internal.h"
#include "Lookup.h"

#include <algorithm>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace {
    using namespace GW::StoC;
    using GW::Packet::StoC::PacketBase;
    using GWCAOpen::Step;

    using Handler_pt = uint32_t(__cdecl*)(PacketBase* packet, void* arg);

    struct HandlerEntry {
        uint32_t* packet_template;
        uint32_t template_size;
        Handler_pt handler;
    };

    // In MsgConn.cpp, after a message is parsed, the client loads the handler entry ([esi+entry]), pushes an argument
    // ([ebp+arg]) and the message buffer (esi+buffer), and calls the entry's handler, then `add esp, 8`. The compiler
    // reorders those instructions between builds, so each shape is an anchor and ParseDispatch reads the values from
    // whatever order and registers it finds; a site it can't parse doesn't resolve.
    uintptr_t ParsableDispatch(uintptr_t site);
    GWCA_LOOKUP_REFINED(StoCDispatchCall, Code, ParsableDispatch,
                // 2025-12 on: mov eax, [esi+e]; push [ebp+a]; mov ecx, [eax+8]; lea eax, [esi+b]; push eax; call ecx
                {.pattern = "\x8B\x46\x00\xFF\x75\x00\x8B\x48\x08\x8D\x86\x00\x00\x00\x00\x50\xFF\xD1\x83\xC4\x08",
                 .mask = "xx?xx?xxxxx????xxxxxx", .variant = true},
                // until 2025-06: mov ecx, [esi+e]; lea eax, [esi+b]; push [ebp+a]; push eax; mov eax, [ecx+8]; call eax
                {.pattern = "\x8B\x4E\x00\x8D\x86\x00\x00\x00\x00\xFF\x75\x00\x50\x8B\x41\x08\xFF\xD0\x83\xC4\x08",
                 .mask = "xx?xx????xx?xxxxxxxxx", .variant = true});

    struct DispatchSite {
        uint8_t entry_offset = 0;   // [esi+entry]: the message's handler table entry
        uint8_t arg_offset = 0;     // [ebp+arg]: the handler's second argument
        uint32_t buffer_offset = 0; // esi+buffer: the parsed message
        size_t length = 0;          // bytes through the call
    };

    // Accepts the instructions of the sequence in any order and with any registers: mov r, [esi+d8] (the entry),
    // mov r, [r+8] (its handler), lea r, [esi+d32], push [ebp+d8], push r, then call r followed by add esp, 8.
    bool ParseDispatch(const uintptr_t site, DispatchSite& parsed)
    {
        const auto bytes = GWCAOpen::FileBytes(site, 32);
        if (!bytes) {
            return false;
        }
        bool entry = false, handler = false, buffer = false, arg = false;
        for (size_t at = 0; at < 28;) {
            const uint8_t op = bytes[at];
            const uint8_t modrm = bytes[at + 1];
            const uint8_t mod = modrm >> 6, rm = modrm & 7, reg = (modrm >> 3) & 7;
            if (op == 0x8B && mod == 1 && rm == 6) {
                parsed.entry_offset = bytes[at + 2];
                entry = true;
                at += 3;
            }
            else if (op == 0x8B && mod == 1 && rm != 4 && bytes[at + 2] == 0x08) {
                handler = true;
                at += 3;
            }
            else if (op == 0x8D && mod == 2 && rm == 6) {
                memcpy(&parsed.buffer_offset, bytes + at + 2, 4);
                buffer = true;
                at += 6;
            }
            else if (op == 0xFF && mod == 1 && reg == 6 && rm == 5) {
                parsed.arg_offset = bytes[at + 2];
                arg = true;
                at += 3;
            }
            else if (op >= 0x50 && op <= 0x57) {
                at += 1;
            }
            else if (op == 0xFF && mod == 3 && reg == 2) {
                parsed.length = at + 2;
                return entry && handler && buffer && arg && memcmp(bytes + at + 2, "\x83\xC4\x08", 3) == 0;
            }
            else {
                return false;
            }
        }
        return false;
    }

    uintptr_t ParsableDispatch(const uintptr_t site)
    {
        DispatchSite parsed;
        return ParseDispatch(site, parsed) ? site : 0;
    }

    // The game server object: `gs_codec` at +8, its handler table at +2Ch (layout from the original GWCA).
    GWCA_LOOKUP(GameServerPointer, Data,
                {.pattern = "\x75\x04\x33\xC0\x5D\xC3\x8B\x41\x08\xA8\x01\x75", .mask = "xxxxxxxxxxxx", .offset = -6, .step = Step::Deref});

    struct Codec {
        uint8_t h0000[12];
        void* ls_codec;
        uint8_t h0010[12];
        uint32_t client_codec[4];
        GW::Array<HandlerEntry> handlers;
    };
    static_assert(offsetof(Codec, handlers) == 0x2C);

    struct GameServer {
        uint8_t h0000[8];
        Codec* gs_codec;
    };

    struct Callback {
        int32_t altitude;
        GW::HookEntry* entry;
        NativePacketCallback callback;
        void* context;
    };

    std::recursive_mutex mutex;
    std::unordered_map<uint32_t, std::vector<Callback>> callbacks;

    // Called from the stub at the call site, with what the client would have passed the handler.
    uint32_t __cdecl Dispatch(const HandlerEntry* entry, PacketBase* packet, void* arg)
    {
        GW::Hook::EnterHook();
        std::vector<Callback> current;
        {
            std::lock_guard lock(mutex);
            if (const auto found = callbacks.find(packet->header); found != callbacks.end()) {
                current = found->second;
            }
        }
        GW::HookStatus status;
        auto it = current.begin();
        for (; it != current.end() && it->altitude <= 0; ++it) {
            it->callback(&status, packet, it->context);
            ++status.altitude;
        }
        uint32_t result = 1;
        if (!status.blocked && entry && entry->handler) {
            result = entry->handler(packet, arg);
        }
        for (; it != current.end(); ++it) {
            it->callback(&status, packet, it->context);
            ++status.altitude;
        }
        GW::Hook::LeaveHook();
        return result;
    }

    void Put(std::vector<uint8_t>& code, const void* bytes, const size_t size)
    {
        const auto begin = static_cast<const uint8_t*>(bytes);
        code.insert(code.end(), begin, begin + size);
    }

    void PutRelative(std::vector<uint8_t>& code, const uint8_t opcode, const uintptr_t stub, const uintptr_t target)
    {
        code.push_back(opcode);
        const auto relative = static_cast<int32_t>(target - (stub + code.size() + 4));
        Put(code, &relative, 4);
    }

    // Replays the sequence it replaces, with Dispatch instead of the handler call, and continues at the `add esp, 8`:
    //   push [ebp+arg]; lea eax, [esi+buffer]; push eax; push [esi+entry]; call Dispatch; add esp, 4; jmp back
    uintptr_t BuildStub(const uintptr_t site)
    {
        DispatchSite parsed;
        if (!ParseDispatch(site, parsed)) {
            return 0;
        }
        const auto [entry_offset, arg_offset, buffer_offset, length] = parsed;

        const auto stub = reinterpret_cast<uintptr_t>(VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
        if (!stub) {
            return 0;
        }
        std::vector<uint8_t> code;
        const uint8_t push_arg[] = {0xFF, 0x75, arg_offset};
        Put(code, push_arg, sizeof(push_arg));
        const uint8_t lea[] = {0x8D, 0x86};
        Put(code, lea, sizeof(lea));
        Put(code, &buffer_offset, 4);
        code.push_back(0x50);
        const uint8_t push_entry[] = {0xFF, 0x76, entry_offset};
        Put(code, push_entry, sizeof(push_entry));
        PutRelative(code, 0xE8, stub, reinterpret_cast<uintptr_t>(&Dispatch));
        const uint8_t pop_entry[] = {0x83, 0xC4, 0x04};
        Put(code, pop_entry, sizeof(pop_entry));
        PutRelative(code, 0xE9, stub, site + length);
        memcpy(reinterpret_cast<void*>(stub), code.data(), code.size());
        FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(stub), code.size());
        return stub;
    }

    bool EnsureHook()
    {
        static const bool installed = [] {
            const auto site = StoCDispatchCall.Resolve();
            const auto stub = site ? BuildStub(site) : 0;
            if (!stub) {
                return false;
            }
            // MinHook relocates the first instructions to a trampoline we never use (the stub resumes after the call)
            // and, unlike a plain write, suspends threads and moves any that are inside the bytes it patches.
            void* target = reinterpret_cast<void*>(site);
            void* unused_trampoline = nullptr;
            if (GW::Hook::CreateHook(&target, GW::Hook::HookTarget(stub), &unused_trampoline) != 0) {
                return false;
            }
            GW::Hook::EnableHooks(target);
            return true;
        }();
        return installed;
    }

    GW::Array<HandlerEntry>* Handlers()
    {
        const auto global = GameServerPointer.Resolve();
        const auto server = global ? *reinterpret_cast<GameServer**>(global) : nullptr;
        if (!server || !server->gs_codec) {
            return nullptr;
        }
        auto& handlers = server->gs_codec->handlers;
        return handlers.valid() ? &handlers : nullptr;
    }
}

namespace GW::StoC {
    extern "C" bool __cdecl GW_StoC_RegisterPacketCallback(HookEntry* entry, uint32_t header, NativePacketCallback callback, void* context, int32_t altitude) noexcept
    {
        if (!callback || !EnsureHook()) {
            return false;
        }
        std::lock_guard lock(mutex);
        auto& list = callbacks[header];
        std::erase_if(list, [entry](const Callback& c) { return c.entry == entry; });
        const auto at = std::ranges::find_if(list, [altitude](const Callback& c) { return c.altitude > altitude; });
        list.insert(at, {altitude, entry, callback, context});
        return true;
    }

    extern "C" bool __cdecl GW_StoC_RegisterPostPacketCallback(HookEntry* entry, uint32_t header, NativePacketCallback callback, void* context) noexcept
    {
        return GW_StoC_RegisterPacketCallback(entry, header, callback, context, 0x8000);
    }

    extern "C" size_t __cdecl GW_StoC_RemoveCallbackNative(uint32_t header, HookEntry* entry) noexcept
    {
        std::lock_guard lock(mutex);
        const auto found = callbacks.find(header);
        return found == callbacks.end() ? 0 : std::erase_if(found->second, [entry](const Callback& c) { return c.entry == entry; });
    }

    extern "C" size_t __cdecl GW_StoC_RemoveCallbacksNative(HookEntry* entry) noexcept
    {
        std::lock_guard lock(mutex);
        size_t removed = 0;
        for (auto& [header, list] : callbacks) {
            removed += std::erase_if(list, [entry](const Callback& c) { return c.entry == entry; });
        }
        return removed;
    }

    // As in the original GWCA: straight to the packet's table entry, skipping our callbacks, so a callback that blocks
    // a packet and re-emulates it later (Slowload) doesn't block it again. The entry may be closed GWCA's handler.
    extern "C" bool __cdecl GW_StoC_EmulatePacket(Packet::StoC::PacketBase* packet) noexcept
    {
        const auto handlers = packet ? Handlers() : nullptr;
        if (!handlers || packet->header >= handlers->size()) {
            return false;
        }
        const auto handler = (*handlers)[packet->header].handler;
        return handler && handler(packet, nullptr);
    }
}
