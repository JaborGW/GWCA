// Game state reads: players and heroes, the quest log, party attributes, foes, map info, and the skill timer that
// skill recharges and effect durations count against.
#include "GWCA_All.h"
#include "Internal.h"
#include "Lookup.h"

#include <mmsystem.h>


namespace {
    using GWCAOpen::Step;

    // Map info is a constant table indexed by map id: `imul eax, esi, 7Ch; pop esi; add eax, table`. Only accepted if
    // its first entries hold plausible campaigns and continents, which also checks the headers' AreaInfo size.
    uintptr_t VerifiedAreaInfo(const uintptr_t table)
    {
        const auto areas = reinterpret_cast<const GW::AreaInfo*>(table);
        for (uint32_t i = 1; i < 32; ++i) {
            if (!GWCAOpen::FileBytes(reinterpret_cast<uintptr_t>(&areas[i]), sizeof(GW::AreaInfo)) ||
                static_cast<uint32_t>(areas[i].campaign) > 5 || static_cast<uint32_t>(areas[i].continent) > 8) {
                return 0;
            }
        }
        return table;
    }
    GWCA_LOOKUP_LAYOUT_CHECKED(AreaInfoTable, Constant, VerifiedAreaInfo,
                               {.pattern = "\x6B\xC6\x7C\x5E\x05", .mask = "xxxxx", .offset = 5, .step = Step::Deref});

    // The skill timer offset: a global compared at the start of the function called right after the DnArchive.cpp
    // "dlg" assertion (`cmp [offset], 0`). Skill times are timeGetTime() + offset.
    uintptr_t SkillTimerFromAssertion(const uintptr_t assertion)
    {
        // Past `mov edx, file; mov ecx, message; call assert` (15 bytes): the next call.
        const auto call = GW::Scanner::FindInRange("\xE8", "x", 0, assertion + 15, assertion + 0x30);
        const auto function = call ? GW::Scanner::FunctionFromNearCall(call, true) : 0;
        const auto bytes = function ? GWCAOpen::FileBytes(function, 7) : nullptr;
        return bytes && bytes[0] == 0x83 && bytes[1] == 0x3D && bytes[6] == 0x00 ? GWCAOpen::ReadAbsolute(function + 2) : 0;
    }
    GWCA_LOOKUP_REFINED(SkillTimerOffset, Data, SkillTimerFromAssertion,
                        {.pattern = "DnArchive.cpp", .message = "dlg"});
}

namespace GW::PlayerMgr {
    extern "C" PlayerArray* __cdecl GW_PlayerMgr_GetPlayerArray() noexcept
    {
        const auto world = GW::GetWorldContext();
        return world && world->players.valid() ? &world->players : nullptr;
    }

    extern "C" PlayerNumber __cdecl GW_PlayerMgr_GetPlayerNumber() noexcept
    {
        const auto character = GW::GetCharContext();
        return character ? character->player_number : 0;
    }

    // Player 0 means the player's own.
    extern "C" Player* __cdecl GW_PlayerMgr_GetPlayerByID(uint32_t player_id) noexcept
    {
        if (!player_id) {
            player_id = GW_PlayerMgr_GetPlayerNumber();
        }
        const auto players = GW_PlayerMgr_GetPlayerArray();
        return players && player_id < players->size() ? &players->at(player_id) : nullptr;
    }

    extern "C" uint32_t __cdecl GW_PlayerMgr_GetPlayerAgentId(uint32_t player_id) noexcept
    {
        const auto player = GW_PlayerMgr_GetPlayerByID(player_id);
        return player ? player->agent_id : 0;
    }
}

namespace GW::PartyMgr {
    // Hero 0 is the player; heroes count from 1.
    extern "C" uint32_t __cdecl GW_PartyMgr_GetHeroAgentID(uint32_t hero_index) noexcept
    {
        if (hero_index == 0) {
            return GW::Agents::GetControlledCharacterId();
        }
        const auto party = GW::PartyMgr::GetPartyInfo(0);
        if (!party || !party->heroes.valid()) {
            return 0;
        }
        return hero_index - 1 < party->heroes.size() ? party->heroes[hero_index - 1].agent_id : 0;
    }

    extern "C" Attribute* __cdecl GW_PartyMgr_GetAgentAttributes(uint32_t agent_id) noexcept
    {
        const auto world = GW::GetWorldContext();
        if (!world || !world->attributes.valid()) {
            return nullptr;
        }
        for (auto& party_attribute : world->attributes) {
            if (party_attribute.agent_id == agent_id) {
                return party_attribute.attribute;
            }
        }
        return nullptr;
    }
}

namespace GW::Agents {
    extern "C" uint32_t __cdecl GW_Agents_GetAgentIdByLoginNumber(uint32_t login_number) noexcept
    {
        return GW::PlayerMgr::GetPlayerAgentId(login_number);
    }

    extern "C" AgentID __cdecl GW_Agents_GetHeroAgentID(uint32_t hero_index) noexcept
    {
        return static_cast<AgentID>(GW::PartyMgr::GetHeroAgentID(hero_index));
    }
}

namespace GW::QuestMgr {
    extern "C" QuestLog* __cdecl GW_QuestMgr_GetQuestLog() noexcept
    {
        const auto world = GW::GetWorldContext();
        return world && world->quest_log.valid() ? &world->quest_log : nullptr;
    }

    extern "C" Quest* __cdecl GW_QuestMgr_GetQuest(GW::Constants::QuestID quest_id) noexcept
    {
        const auto log = quest_id != static_cast<GW::Constants::QuestID>(0) ? GW_QuestMgr_GetQuestLog() : nullptr;
        if (!log) {
            return nullptr;
        }
        for (auto& quest : *log) {
            if (quest.quest_id == quest_id) {
                return &quest;
            }
        }
        return nullptr;
    }

    extern "C" GW::Constants::QuestID __cdecl GW_QuestMgr_GetActiveQuestId() noexcept
    {
        const auto world = GW::GetWorldContext();
        return world ? world->active_quest_id : static_cast<GW::Constants::QuestID>(0);
    }
}

namespace GW::Map {
    extern "C" uint32_t __cdecl GW_Map_GetFoesToKill() noexcept
    {
        const auto world = GW::GetWorldContext();
        return world ? world->foes_to_kill : 0;
    }

    extern "C" uint32_t __cdecl GW_Map_GetFoesKilled() noexcept
    {
        const auto world = GW::GetWorldContext();
        return world ? world->foes_killed : 0;
    }

    // Map None means the current map.
    extern "C" AreaInfo* __cdecl GW_Map_GetMapInfo(Constants::MapID map_id) noexcept
    {
        if (map_id == Constants::MapID::None) {
            map_id = GW::Map::GetMapID();
        }
        const auto table = reinterpret_cast<AreaInfo*>(AreaInfoTable.Resolve());
        return table && map_id > Constants::MapID::None && map_id < Constants::MapID::Count ? &table[static_cast<uint32_t>(map_id)] : nullptr;
    }
}

namespace GW::MemoryMgr {
    extern "C" DWORD __cdecl GW_MemoryMgr_GetSkillTimer() noexcept
    {
        const auto offset = SkillTimerOffset.Resolve();
        return timeGetTime() + (offset ? *reinterpret_cast<DWORD*>(offset) : 0);
    }
}

namespace GW {
    extern "C" uint32_t __cdecl GW_SkillbarSkill_GetRecharge(const SkillbarSkill* self) noexcept
    {
        return self && self->recharge ? self->recharge - GW::MemoryMgr::GetSkillTimer() : 0;
    }

    extern "C" DWORD __cdecl GW_Effect_GetTimeElapsed(const Effect* self) noexcept
    {
        return self ? GW::MemoryMgr::GetSkillTimer() - self->timestamp : 0;
    }

    extern "C" DWORD __cdecl GW_Effect_GetTimeRemaining(const Effect* self) noexcept
    {
        return self ? static_cast<DWORD>(self->duration * 1000.f) - GW_Effect_GetTimeElapsed(self) : 0;
    }
}
