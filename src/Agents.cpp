// Agent reads: the agent array global, the controlled character from the world context, and the current target, which
// the client announces in a kChangeTarget UI message.
#include "GWCA_All.h"
#include "Internal.h"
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

    // The dialog senders are the two cases of a switch on the dialog's kind: `mov [ebx+..], ecx; mov ecx, [ebx+..];
    // sub ecx, 0; jz gadget; sub ecx, 1; jnz; push eax; call SendAgentDialog; ...; push eax; call SendGadgetDialog`.
    constexpr const char* dialog_switch =
        "\x89\x4B\x00\x8B\x4B\x00\x83\xE9\x00\x74\x00\x83\xE9\x01\x0F\x85\x00\x00\x00\x00\x50\xE8\x00\x00\x00\x00\x83\xC4\x04\x5B\x8B\xE5\x5D\xC2\x04\x00\x50\xE8";
    constexpr const char* dialog_switch_mask = "xx?xx?xxxx?xxxxx????xx????xxxxxxxxxxxx";
    GWCA_LOOKUP(SendAgentDialogFunction, Function, {.pattern = dialog_switch, .mask = dialog_switch_mask, .offset = 0x15, .step = Step::NearCall});
    GWCA_LOOKUP(SendGadgetDialogFunction, Function, {.pattern = dialog_switch, .mask = dialog_switch_mask, .offset = 0x25, .step = Step::NearCall});

    // ChangeTarget(target_id, auto_target_id), which asserts in AvSelect.cpp.
    GWCA_LOOKUP(ChangeTargetFunction, Function,
                {.pattern = "AvSelect.cpp", .step = Step::FunctionStart, .message = "!(autoAgentId && !ManagerFindAgent(autoAgentId))"});

    using SendDialog_pt = void(__cdecl*)(uint32_t dialog_id);
    using ChangeTarget_pt = void(__cdecl*)(uint32_t target_id, uint32_t auto_target_id);

    std::atomic<uint32_t> target_id = 0;
    std::atomic<uint32_t> dialog_agent_id = 0;
    GW::HookEntry tracker_entry;

    void __cdecl OnChangeTarget(GW::HookStatus*, GW::UI::UIMessage, void* wParam, void*, void*)
    {
        if (const auto packet = static_cast<GW::UI::UIPacket::kChangeTarget*>(wParam)) {
            target_id = packet->manual_target_id;
        }
    }

    void __cdecl OnDialogBody(GW::HookStatus*, GW::UI::UIMessage, void* wParam, void*, void*)
    {
        if (const auto info = static_cast<GW::UI::DialogBodyInfo*>(wParam)) {
            dialog_agent_id = info->agent_id;
        }
    }

    // GWCA's internal requests, handled after everyone else's callbacks unless one of them blocked it.
    void __cdecl OnSendDialog(GW::HookStatus* status, GW::UI::UIMessage, void* wParam, void*, void*)
    {
        const auto agent = GW::Agents::GetAgentByID(dialog_agent_id);
        if (status->blocked || !agent) {
            return;
        }
        const auto& lookup = agent->GetIsGadgetType() ? SendGadgetDialogFunction : SendAgentDialogFunction;
        if (const auto send = reinterpret_cast<SendDialog_pt>(lookup.Resolve())) {
            send(static_cast<uint32_t>(reinterpret_cast<uintptr_t>(wParam)));
        }
    }

    void __cdecl OnSendChangeTarget(GW::HookStatus* status, GW::UI::UIMessage, void* wParam, void*, void*)
    {
        const auto packet = static_cast<GW::UI::UIPacket::kSendChangeTarget*>(wParam);
        const auto change = reinterpret_cast<ChangeTarget_pt>(ChangeTargetFunction.Resolve());
        if (!status->blocked && packet && change) {
            change(packet->target_id, packet->auto_target_id);
        }
    }
}

namespace GWCAOpen {
    void StartUIMessageTrackers()
    {
        AddUIMessageCallback(&tracker_entry, GW::UI::UIMessage::kChangeTarget, OnChangeTarget, nullptr, 0x1);
        AddUIMessageCallback(&tracker_entry, GW::UI::UIMessage::kDialogBody, OnDialogBody, nullptr, 0x1);
        AddUIMessageCallback(&tracker_entry, GW::UI::UIMessage::kSendDialog, OnSendDialog, nullptr, 0x1);
        AddUIMessageCallback(&tracker_entry, GW::UI::UIMessage::kSendChangeTarget, OnSendChangeTarget, nullptr, 0x1);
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

    // Known from the first target change after the UI hook went in (the client keeps no simple global for it).
    extern "C" uint32_t __cdecl GW_Agents_GetTargetId() noexcept
    {
        GWCAOpen::EnsureUIHook();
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

    extern "C" PlayerArray* __cdecl GW_Agents_GetPlayerArray() noexcept
    {
        const auto world = GW::GetWorldContext();
        return world && world->players.valid() ? &world->players : nullptr;
    }

    // Sent as GWCA's internal kSendDialog, so callbacks can see or block it; to the agent or gadget the dialog is with.
    extern "C" GWCA_GAME_THREAD bool __cdecl GW_Agents_SendDialog(uint32_t dialog_id) noexcept
    {
        GWCAOpen::ExpectGameThread(__func__);
        if (!GW_Agents_GetAgentByID(dialog_agent_id)) {
            return false;
        }
        return GW::UI::SendUIMessage(GW::UI::UIMessage::kSendDialog, reinterpret_cast<void*>(static_cast<uintptr_t>(dialog_id)));
    }

    extern "C" GWCA_GAME_THREAD bool __cdecl GW_Agents_ChangeTarget(AgentID agent_id) noexcept
    {
        GWCAOpen::ExpectGameThread(__func__);
        GW::UI::UIPacket::kSendChangeTarget packet = {static_cast<uint32_t>(agent_id), 0};
        return ChangeTargetFunction.Resolve() && GW::UI::SendUIMessage(GW::UI::UIMessage::kSendChangeTarget, &packet);
    }

    // As the client does: players by login number; other living agents from the per-agent infos, falling back to the
    // NPC array (agents can share an NPC entry, e.g. on the Isle of the Nameless); gadgets from their summary or the
    // gadget table; items by their item.
    extern "C" wchar_t* __cdecl GW_Agents_GetAgentEncNameByAgent(const Agent* agent) noexcept
    {
        if (!agent) {
            return nullptr;
        }
        if (const auto living = agent->GetAsAgentLiving()) {
            if (living->login_number) {
                const auto players = GW_Agents_GetPlayerArray();
                return players && living->login_number < players->size() ? players->at(living->login_number).name_enc : nullptr;
            }
            const auto world = GW::GetWorldContext();
            if (!world || living->agent_id >= world->agent_infos.size()) {
                return nullptr;
            }
            if (const auto name = world->agent_infos[living->agent_id].name_enc) {
                return name;
            }
            const auto npc = GW_Agents_GetNPCByID(living->player_number);
            return npc ? npc->name_enc : nullptr;
        }
        if (agent->GetIsGadgetType()) {
            const auto agents = GW::GetAgentContext();
            const auto game = GW::GetGameContext();
            if (!agents || !game || !game->gadget || agent->agent_id >= agents->agent_summary_info.size()) {
                return nullptr;
            }
            const auto summary = agents->agent_summary_info[agent->agent_id].extra_info_sub;
            if (!summary) {
                return nullptr;
            }
            if (summary->gadget_name_enc) {
                return summary->gadget_name_enc;
            }
            auto& gadgets = game->gadget->GadgetInfo;
            return summary->gadget_id < gadgets.size() ? gadgets[summary->gadget_id].name_enc : nullptr;
        }
        if (const auto item_agent = agent->GetAsAgentItem()) {
            const auto item = GW::Items::GetItemById(item_agent->item_id);
            return item ? item->name_enc : nullptr;
        }
        return nullptr;
    }

    extern "C" wchar_t* __cdecl GW_Agents_GetAgentEncNameById(uint32_t agent_id) noexcept
    {
        return GW_Agents_GetAgentEncNameByAgent(GW_Agents_GetAgentByID(agent_id));
    }
}
