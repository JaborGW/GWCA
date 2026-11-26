// Agent reads: the agent array global, the controlled character from the world context, and the current target, which
// the client announces in a kChangeTarget UI message.
#include "GWCA_All.h"
#include "Lookup.h"

#include <atomic>

namespace {
    using GWCAOpen::Step;

    // `mov ecx, [agents]` before `mov ecx, [ecx + edx*4]; test ecx, ecx; jz`: indexing the agent array.
    GWCA_LOOKUP(AgentArrayPointer, Data,
                {.pattern = "\x8B\x0C\x90\x85\xC9\x74\x19", .mask = "xxxxxxx", .offset = -0x4, .step = Step::Deref});

    // The setter for the observed agent: `mov ecx, X; mov [X], eax; mov [Y], 0; pop ebp; jmp` (unchanged since 2024).
    GWCA_LOOKUP(ObservingIdPointer, Data,
                {.pattern = "\xB9\x00\x00\x00\x00\xA3\x00\x00\x00\x00\xC7\x05\x00\x00\x00\x00\x00\x00\x00\x00\x5D\xE9",
                 .mask = "x????x????xx????xxxxxx", .offset = 6, .step = Step::Deref});

    std::atomic<uint32_t> target_id = 0;
    GW::HookEntry change_target_entry;

    void __cdecl OnChangeTarget(GW::HookStatus*, GW::UI::UIMessage, void* wParam, void*, void*)
    {
        if (const auto packet = static_cast<GW::UI::UIPacket::kChangeTarget*>(wParam)) {
            target_id = packet->manual_target_id;
        }
    }

    // The target is only known from the next change after this runs: the client has no simple global for it.
    void TrackTarget()
    {
        static const bool registered = GW::UI::RegisterUIMessageCallback(&change_target_entry, GW::UI::UIMessage::kChangeTarget, OnChangeTarget, nullptr, 0x1);
        (void)registered;
    }
}

namespace GW::Agents {
    extern "C" AgentArray* __cdecl GW_Agents_GetAgentArray() noexcept
    {
        const auto address = AgentArrayPointer.Resolve();
        const auto agents = reinterpret_cast<AgentArray*>(address);
        return agents && agents->valid() ? agents : nullptr;
    }

    extern "C" Agent* __cdecl GW_Agents_GetAgentByID(uint32_t id) noexcept
    {
        const auto agents = id ? GW_Agents_GetAgentArray() : nullptr;
        return agents && id < agents->size() ? agents->at(id) : nullptr;
    }

    extern "C" uint32_t __cdecl GW_Agents_GetControlledCharacterId() noexcept
    {
        const auto world = GW::GetWorldContext();
        return world && world->playerControlledChar ? world->playerControlledChar->agent_id : 0;
    }

    extern "C" AgentLiving* __cdecl GW_Agents_GetControlledCharacter() noexcept
    {
        const auto agent = GW_Agents_GetAgentByID(GW_Agents_GetControlledCharacterId());
        return agent ? agent->GetAsAgentLiving() : nullptr;
    }

    extern "C" uint32_t __cdecl GW_Agents_GetObservingId() noexcept
    {
        const auto address = ObservingIdPointer.Resolve();
        return address ? *reinterpret_cast<uint32_t*>(address) : 0;
    }

    extern "C" bool __cdecl GW_Agents_IsObserving() noexcept
    {
        return !GW::Map::GetIsObserving() && GW_Agents_GetControlledCharacterId() != GW_Agents_GetObservingId();
    }

    extern "C" uint32_t __cdecl GW_Agents_GetTargetId() noexcept
    {
        TrackTarget();
        return target_id;
    }

    extern "C" AgentLiving* __cdecl GW_Agents_GetTargetAsAgentLiving() noexcept
    {
        const auto agent = GW_Agents_GetAgentByID(GW_Agents_GetTargetId());
        return agent ? agent->GetAsAgentLiving() : nullptr;
    }

    extern "C" MapAgentArray* __cdecl GW_Agents_GetMapAgentArray() noexcept
    {
        const auto world = GW::GetWorldContext();
        return world ? &world->map_agents : nullptr;
    }

    extern "C" MapAgent* __cdecl GW_Agents_GetMapAgentByID(uint32_t agent_id) noexcept
    {
        const auto agents = agent_id ? GW_Agents_GetMapAgentArray() : nullptr;
        return agents && agent_id < agents->size() ? &agents->at(agent_id) : nullptr;
    }

    extern "C" NPCArray* __cdecl GW_Agents_GetNPCArray() noexcept
    {
        const auto world = GW::GetWorldContext();
        return world && world->npcs.valid() ? &world->npcs : nullptr;
    }

    extern "C" NPC* __cdecl GW_Agents_GetNPCByID(uint32_t npc_id) noexcept
    {
        const auto npcs = GW_Agents_GetNPCArray();
        return npcs && npc_id < npcs->size() ? &npcs->at(npc_id) : nullptr;
    }

    extern "C" uint32_t __cdecl GW_Agents_GetAmountOfPlayersInInstance() noexcept
    {
        const auto world = GW::GetWorldContext();
        return world && world->players.valid() ? world->players.size() - 1 : 0; // element 0 is unused
    }
}
