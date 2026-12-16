// Player actions: interact, move, drop a buff, item actions, heroes, quests, use skill.
#include "GWCA_All.h"
#include "Internal.h"
#include "Lookup.h"

#include <algorithm>
#include <cstring>

namespace {
    using GWCAOpen::Step;

    // DoWorldAction(action, agent_id, suppress_call_target) asserts the action in GmCoreAction.cpp at its start, with
    // the action in ebx (`push edi; cmp ebx, count; jl; push line`); a second site of the assertion is mid-function.
    GWCA_LOOKUP(DoWorldActionFunction, Function,
                {.pattern = "GmCoreAction.cpp", .step = Step::FunctionStart, .message = "action < WORLD_ACTIONS", .range = 0x40,
                 .context = "\x57\x83\xFB\x00\x7C\x14\x68", .context_mask = "xxx?xxx", .context_offset = -11});

    // MoveTo(float pos[4]): `call MoveTo; add esp, 0Ch; test edi, edi; jz; push esi; push 3`.
    GWCA_LOOKUP(MoveToFunction, Function,
                {.pattern = "\xE8\x00\x00\x00\x00\x83\xC4\x0C\x85\xFF\x74\x0B\x56\x6A\x03", .mask = "x????xxxxxxxxxx", .step = Step::NearCall});

    // DropBuff(buff_id): `test byte [eax+4], 1; jz; push [esi+..]; call DropBuff`.
    GWCA_LOOKUP(DropBuffFunction, Function,
                {.pattern = "\xF6\x40\x04\x01\x74\x10\xFF\x76\x00\xE8", .mask = "xxxxxxxx?x", .offset = 9, .step = Step::NearCall});

    // Item actions, each by an assertion only it has (gmitemhelpers.cpp), or by its one caller.
    GWCA_LOOKUP(EquipItemFunction, Function,
                {.pattern = "gmitemhelpers.cpp", .step = Step::FunctionStart, .message = "targetAgentId", .range = 0x100});
    GWCA_LOOKUP(MoveItemFunction, Function,
                {.pattern = "gmitemhelpers.cpp", .step = Step::FunctionStart, .message = "targetBag < ITEM_BAG_SLOTS", .range = 0x200},
                {.pattern = "gmitemhelpers.cpp", .step = Step::FunctionStart, .message = "quantity == sourceQuantityTotal", .range = 0x300});
    // The destroy confirmation's handler: `cmp [eax+8], msg; jnz; push [eax]; call; push eax; call DestroyItem` (its
    // ItCliApi.cpp assertion is shared by five item functions). The message compared went from 0Ah to 0Bh: masked.
    GWCA_LOOKUP(DestroyItemFunction, Function,
                {.pattern = "\x83\x78\x08\x00\x75\x00\xFF\x30\xE8\x00\x00\x00\x00\x50\xE8", .mask = "xxx?x?xxx????xx", .offset = 14, .step = Step::NearCall});

    // What the original GWCA called DropItem: a small wrapper, `call state; cmp eax, 1; jnz; push eax; push [ebp+8];
    // call drop`, which drops the item if the client is in the right state (the drop itself then gets (item, 1)).
    // Same function, same behaviour; its old caller pattern became ambiguous, its own body is unique.
    GWCA_LOOKUP(DropItemFunction, Function,
                {.pattern = "\x55\x8B\xEC\xE8\x00\x00\x00\x00\x83\xF8\x01\x75\x0C\x50\xFF\x75\x08\xE8", .mask = "xxxx????xxxxxxxxxx"});

    // The party search window's button handler, which adds and kicks heroes.
    GWCA_LOOKUP(PartySearchButtonFunction, Function,
                {.pattern = "PtSearch.cpp", .step = Step::FunctionStart, .message = "m_activeList == LIST_HEROES", .range = 0x400});

    // AbandonQuest and RequestQuestInfo are identical apart from the CtoS message they send, both asserting
    // "context->challengeSortArray.Find(challenge)" in chcliapi.cpp. Source order tells them apart: abandon's assertion
    // line is the lower one (103Bh/104Bh in 2024, 10C0h/10D0h now). Code order is less certain than source order.
    constexpr GWCAOpen::Anchor quest_assertion = {.pattern = "chcliapi.cpp", .message = "context->challengeSortArray.Find(challenge)", .count = 2};

    uintptr_t QuestFunction(const bool lower_line)
    {
        auto sites = GWCAOpen::AnchorSites(quest_assertion);
        if (sites.size() != 2) {
            return 0;
        }
        const auto line = [](const uintptr_t site) {
            const auto bytes = GWCAOpen::FileBytes(site - 5, 5);
            uint32_t value = 0;
            if (bytes && bytes[0] == 0x68) memcpy(&value, bytes + 1, 4);
            return value;
        };
        std::ranges::sort(sites, {}, line);
        return GW::Scanner::ToFunctionStart(lower_line ? sites[0] : sites[1], 0x40);
    }
    uintptr_t AbandonFromSites(uintptr_t) { return QuestFunction(true); }
    uintptr_t RequestInfoFromSites(uintptr_t) { return QuestFunction(false); }
    GWCA_LOOKUP_REFINED(AbandonQuestFunction, Function, AbandonFromSites, quest_assertion);
    GWCA_LOOKUP_REFINED(RequestQuestInfoFunction, Function, RequestInfoFromSites, quest_assertion);

    using DoWorldAction_pt = void(__cdecl*)(GW::WorldActionId action, uint32_t agent_id, bool suppress_call_target);
    using MoveTo_pt = void(__cdecl*)(float* position);
    using Id_pt = void(__cdecl*)(uint32_t id);
    using EquipItem_pt = void(__cdecl*)(uint32_t item_id, uint32_t agent_id);
    using MoveItem_pt = void(__cdecl*)(uint32_t item_id, uint32_t quantity, uint32_t bag_index, uint32_t slot);
    using PartyButton_pt = void(__fastcall*)(void* context, uint32_t edx, uint32_t* wparam);

    template <typename T>
    T Function(const GWCAOpen::Lookup& lookup)
    {
        return reinterpret_cast<T>(lookup.Resolve());
    }

    GW::HookEntry world_action_entry;

    // GWCA's internal kSendWorldAction: performed after everyone else's callbacks, unless one of them blocked it.
    void __cdecl OnSendWorldAction(GW::HookStatus* status, GW::UI::UIMessage, void* wParam, void*, void*)
    {
        const auto packet = static_cast<GW::UI::UIPacket::kSendWorldAction*>(wParam);
        const auto act = Function<DoWorldAction_pt>(DoWorldActionFunction);
        if (!status->blocked && packet && act) {
            act(packet->action_id, static_cast<uint32_t>(packet->agent_id), packet->suppress_call_target);
        }
    }

    GWCA_GAME_THREAD bool SendWorldAction(const GW::WorldActionId action, const uint32_t agent_id, const bool call_target)
    {
        static const bool handler = DoWorldActionFunction.Resolve() &&
                                    GWCAOpen::RegisterUIMessage(&world_action_entry, GW::UI::UIMessage::kSendWorldAction, OnSendWorldAction, nullptr, 0x1);
        if (!handler) {
            return false;
        }
        GW::UI::UIPacket::kSendWorldAction packet = {action, static_cast<GW::AgentID>(agent_id), !call_target};
        return GW::UI::SendUIMessage(GW::UI::UIMessage::kSendWorldAction, &packet);
    }

    // The original GWCA's way to press the party search window's hero buttons without the window: a fake context.
    bool PressPartyButton(const uint32_t action, const uint32_t hero_id)
    {
        const auto press = Function<PartyButton_pt>(PartySearchButtonFunction);
        if (!press) {
            return false;
        }
        uint32_t wparam[4] = {0, action, 0x6, 0};
        uint32_t context[13] = {};
        context[0xB] = 1;
        context[9] = hero_id;
        press(context, 2, wparam);
        return true;
    }
}

namespace GW::Agents {
    extern "C" GWCA_GAME_THREAD bool __cdecl GW_Agents_InteractAgent(const Agent* agent, bool call_target) noexcept
    {
        GWCAOpen::ExpectGameThread(__func__);
        if (!agent) {
            return false;
        }
        if (agent->GetIsItemType()) {
            return SendWorldAction(WorldActionId::InteractItem, agent->agent_id, call_target);
        }
        if (agent->GetIsGadgetType()) {
            return SendWorldAction(WorldActionId::InteractGadget, agent->agent_id, call_target);
        }
        const auto living = agent->GetAsAgentLiving();
        if (!living) {
            return false;
        }
        if (living->allegiance == Constants::Allegiance::Enemy) {
            return SendWorldAction(WorldActionId::InteractEnemy, agent->agent_id, call_target);
        }
        if (living->allegiance == Constants::Allegiance::Npc_Minipet) {
            return SendWorldAction(WorldActionId::InteractNPC, agent->agent_id, call_target);
        }
        return SendWorldAction(WorldActionId::InteractPlayerOrOther, agent->agent_id, call_target);
    }

    extern "C" GWCA_GAME_THREAD bool __cdecl GW_Agents_Move(GamePos pos) noexcept
    {
        GWCAOpen::ExpectGameThread(__func__);
        const auto move = Function<MoveTo_pt>(MoveToFunction);
        if (!move) {
            return false;
        }
        float position[4] = {pos.x, pos.y, static_cast<float>(pos.zplane), 0.f};
        move(position);
        return true;
    }
}

namespace GW::Effects {
    extern "C" bool __cdecl GW_Effects_DropBuff(uint32_t buff_id) noexcept
    {
        const auto drop = Function<Id_pt>(DropBuffFunction);
        return drop ? (drop(buff_id), true) : false;
    }
}

namespace GW::Items {
    extern "C" bool __cdecl GW_Items_DestroyItem(uint32_t item_id) noexcept
    {
        const auto destroy = Function<Id_pt>(DestroyItemFunction);
        return destroy && item_id ? (destroy(item_id), true) : false;
    }

    extern "C" bool __cdecl GW_Items_DropItem(const Item* item, uint32_t quantity) noexcept
    {
        const auto drop = reinterpret_cast<void(__cdecl*)(uint32_t, uint32_t)>(DropItemFunction.Resolve());
        return drop && item ? (drop(item->item_id, quantity), true) : false;
    }

    extern "C" bool __cdecl GW_Items_EquipItem(const Item* item, uint32_t agent_id) noexcept
    {
        const auto equip = Function<EquipItem_pt>(EquipItemFunction);
        if (!equip || !item) {
            return false;
        }
        if (!agent_id) {
            agent_id = GW::Agents::GetControlledCharacterId();
        }
        return agent_id ? (equip(item->item_id, agent_id), true) : false;
    }

    // Quantity 0 (or more than the stack) moves the whole stack.
    extern "C" GWCA_GAME_THREAD bool __cdecl GW_Items_MoveItem(const Item* item, const Bag* bag, uint32_t slot, uint32_t quantity) noexcept
    {
        GWCAOpen::ExpectGameThread(__func__);
        const auto move = Function<MoveItem_pt>(MoveItemFunction);
        if (!move || !item || !bag || bag->items.size() < slot) {
            return false;
        }
        if (!quantity || quantity > item->quantity) {
            quantity = item->quantity;
        }
        move(item->item_id, quantity, bag->index, slot);
        return true;
    }
}

namespace GW::PartyMgr {
    extern "C" bool __cdecl GW_PartyMgr_AddHero(GW::Constants::HeroID heroid) noexcept
    {
        return PressPartyButton(0x1, static_cast<uint32_t>(heroid));
    }

    extern "C" bool __cdecl GW_PartyMgr_KickHero(GW::Constants::HeroID heroid) noexcept
    {
        return PressPartyButton(0x6, static_cast<uint32_t>(heroid));
    }

    // Hero id 26h kicks every hero, as in the original GWCA.
    extern "C" bool __cdecl GW_PartyMgr_KickAllHeroes() noexcept
    {
        return GW_PartyMgr_KickHero(static_cast<GW::Constants::HeroID>(0x26));
    }
}

namespace GW::QuestMgr {
    extern "C" bool __cdecl GW_QuestMgr_AbandonQuestId(Constants::QuestID quest_id) noexcept
    {
        const auto abandon = Function<Id_pt>(AbandonQuestFunction);
        return abandon && GW::QuestMgr::GetQuest(quest_id) ? (abandon(static_cast<uint32_t>(quest_id)), true) : false;
    }

    extern "C" bool __cdecl GW_QuestMgr_AbandonQuest(Quest* quest) noexcept
    {
        return quest && GW_QuestMgr_AbandonQuestId(quest->quest_id);
    }

    // TODO: update_markers (the original GWCA also requested the quest's map markers) isn't ported; info only.
    extern "C" bool __cdecl GW_QuestMgr_RequestQuestInfoId(Constants::QuestID quest_id, bool update_markers) noexcept
    {
        const auto request = Function<Id_pt>(RequestQuestInfoFunction);
        return request && GW::QuestMgr::GetQuest(quest_id) ? (request(static_cast<uint32_t>(quest_id)), true) : false;
    }

    extern "C" bool __cdecl GW_QuestMgr_RequestQuestInfo(const Quest* quest, bool update_markers) noexcept
    {
        return quest && GW_QuestMgr_RequestQuestInfoId(quest->quest_id, update_markers);
    }
}

namespace GW::SkillbarMgr {
    // As in the original GWCA: target, then press the skill's key.
    extern "C" GWCA_GAME_THREAD bool __cdecl GW_SkillbarMgr_UseSkill(uint32_t slot, uint32_t target) noexcept
    {
        GWCAOpen::ExpectGameThread(__func__);
        if (slot >= 8) {
            return false;
        }
        if (target && target != GW::Agents::GetTargetId()) {
            GW::Agents::ChangeTarget(static_cast<AgentID>(target));
        }
        return GW::UI::Keypress(static_cast<GW::UI::ControlAction>(static_cast<uint32_t>(GW::UI::ControlAction_UseSkill1) + slot), nullptr);
    }

    extern "C" GWCA_GAME_THREAD bool __cdecl GW_SkillbarMgr_UseSkillByID(uint32_t skill_id, uint32_t target) noexcept
    {
        GWCAOpen::ExpectGameThread(__func__);
        const auto slot = GW::SkillbarMgr::GetSkillSlot(static_cast<Constants::SkillID>(skill_id));
        return slot >= 0 && GW_SkillbarMgr_UseSkill(static_cast<uint32_t>(slot), target);
    }
}
