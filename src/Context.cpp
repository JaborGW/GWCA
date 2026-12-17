#include "GWCA_All.h"
#include "Lookup.h"

namespace {
    // `push eax; push 0Fh; push 0; push [base]`: the operand is a global whose target holds the context table.
    GWCA_LOOKUP(BasePointer, Data,
                {.pattern = "\x50\x6A\x0F\x6A\x00\xFF\x35", .mask = "xxxxxxx", .offset = 7, .step = GWCAOpen::Step::Deref});

    // `cmp [s_context], 0; je; push line` right before the assertion that it isn't set yet. Searched for, not a fixed
    // offset: the push is 2 bytes while the assertion's line is below 80h, 5 bytes once it isn't.
    GWCA_LOOKUP(GameplayContextPointer, Data,
                {.pattern = "\\Code\\Gw\\Ui\\Game\\GmContext.cpp", .step = GWCAOpen::Step::GlobalCompareBefore, .message = "!s_context", .range = 0x20});

    // `cmp [s_scene], 0` right before the assertion, the same shape. (The old +0x34 to the store after it broke in
    // 2026-08, when the code between moved by two bytes.)
    GWCA_LOOKUP(PreGameContextPointer, Data,
                {.pattern = "UiPregame.cpp", .step = GWCAOpen::Step::GlobalCompareBefore, .message = "!s_scene", .range = 0x20});

    template <typename T>
    T* Global(const GWCAOpen::Lookup& lookup)
    {
        const auto address = lookup.Resolve();
        return address ? *reinterpret_cast<T**>(address) : nullptr;
    }

    GW::GameContext* Game()
    {
        const auto base = Global<uintptr_t*>(BasePointer);
        return base && *base ? reinterpret_cast<GW::GameContext*>((*base)[6]) : nullptr;
    }

    template <typename T>
    T* Part(T* GW::GameContext::*member)
    {
        const auto game = Game();
        return game ? game->*member : nullptr;
    }
}

namespace GW {
    extern "C" GameContext* __cdecl GW_GetGameContext() noexcept { return Game(); }
    extern "C" WorldContext* __cdecl GW_GetWorldContext() noexcept { return Part(&GameContext::world); }
    extern "C" PartyContext* __cdecl GW_GetPartyContext() noexcept { return Part(&GameContext::party); }
    extern "C" CharContext* __cdecl GW_GetCharContext() noexcept { return Part(&GameContext::character); }
    extern "C" GuildContext* __cdecl GW_GetGuildContext() noexcept { return Part(&GameContext::guild); }
    extern "C" ItemContext* __cdecl GW_GetItemContext() noexcept { return Part(&GameContext::items); }
    extern "C" AgentContext* __cdecl GW_GetAgentContext() noexcept { return Part(&GameContext::agent); }
    extern "C" MapContext* __cdecl GW_GetMapContext() noexcept { return Part(&GameContext::map); }
    extern "C" AccountContext* __cdecl GW_GetAccountContext() noexcept { return Part(&GameContext::account); }
    extern "C" TradeContext* __cdecl GW_GetTradeContext() noexcept { return Part(&GameContext::trade); }
    extern "C" GameplayContext* __cdecl GW_GetGameplayContext() noexcept { return Global<GameplayContext>(GameplayContextPointer); }
    extern "C" PreGameContext* __cdecl GW_GetPreGameContext() noexcept { return Global<PreGameContext>(PreGameContextPointer); }
}
