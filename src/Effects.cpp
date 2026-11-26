// Effects and buffs, and the party, read from the world and party contexts.
#include "GWCA_All.h"

namespace GW::Effects {
    extern "C" AgentEffectsArray* __cdecl GW_Effects_GetPartyEffectsArray() noexcept
    {
        const auto world = GW::GetWorldContext();
        return world && world->party_effects.valid() ? &world->party_effects : nullptr;
    }

    extern "C" AgentEffects* __cdecl GW_Effects_GetAgentEffectsArray(uint32_t agent_id) noexcept
    {
        const auto all = GW_Effects_GetPartyEffectsArray();
        if (!all) {
            return nullptr;
        }
        for (auto& agent : *all) {
            if (agent.agent_id == agent_id) {
                return &agent;
            }
        }
        return nullptr;
    }

    extern "C" AgentEffects* __cdecl GW_Effects_GetPlayerEffectsArray() noexcept
    {
        return GW_Effects_GetAgentEffectsArray(GW::Agents::GetControlledCharacterId());
    }

    extern "C" EffectArray* __cdecl GW_Effects_GetAgentEffects(uint32_t agent_id) noexcept
    {
        const auto agent = GW_Effects_GetAgentEffectsArray(agent_id);
        return agent && agent->effects.valid() ? &agent->effects : nullptr;
    }

    extern "C" BuffArray* __cdecl GW_Effects_GetAgentBuffs(uint32_t agent_id) noexcept
    {
        const auto agent = GW_Effects_GetAgentEffectsArray(agent_id);
        return agent && agent->buffs.valid() ? &agent->buffs : nullptr;
    }

    extern "C" EffectArray* __cdecl GW_Effects_GetPlayerEffects() noexcept
    {
        return GW_Effects_GetAgentEffects(GW::Agents::GetControlledCharacterId());
    }

    extern "C" BuffArray* __cdecl GW_Effects_GetPlayerBuffs() noexcept
    {
        return GW_Effects_GetAgentBuffs(GW::Agents::GetControlledCharacterId());
    }

    extern "C" Effect* __cdecl GW_Effects_GetPlayerEffectBySkillId(Constants::SkillID skill_id) noexcept
    {
        const auto effects = GW_Effects_GetPlayerEffects();
        if (!effects) {
            return nullptr;
        }
        for (auto& effect : *effects) {
            if (effect.skill_id == skill_id) {
                return &effect;
            }
        }
        return nullptr;
    }

    extern "C" Buff* __cdecl GW_Effects_GetPlayerBuffBySkillId(Constants::SkillID skill_id) noexcept
    {
        const auto buffs = GW_Effects_GetPlayerBuffs();
        if (!buffs) {
            return nullptr;
        }
        for (auto& buff : *buffs) {
            if (buff.skill_id == skill_id) {
                return &buff;
            }
        }
        return nullptr;
    }
}

namespace GW::PartyMgr {
    extern "C" PartyInfo* __cdecl GW_PartyMgr_GetPartyInfo(uint32_t party_id) noexcept
    {
        const auto party = GW::GetPartyContext();
        if (!party || !party->parties.size()) {
            return nullptr;
        }
        if (!party_id) {
            return party->player_party;
        }
        return party_id < party->parties.size() ? party->parties[party_id] : nullptr;
    }

    extern "C" uint32_t __cdecl GW_PartyMgr_GetPartyPlayerCount() noexcept
    {
        const auto info = GW_PartyMgr_GetPartyInfo(0);
        return info ? info->players.size() : 0;
    }

    extern "C" uint32_t __cdecl GW_PartyMgr_GetPartyHeroCount() noexcept
    {
        const auto info = GW_PartyMgr_GetPartyInfo(0);
        return info ? info->heroes.size() : 0;
    }

    extern "C" uint32_t __cdecl GW_PartyMgr_GetPartyHenchmanCount() noexcept
    {
        const auto info = GW_PartyMgr_GetPartyInfo(0);
        return info ? info->henchmen.size() : 0;
    }

    extern "C" uint32_t __cdecl GW_PartyMgr_GetPartySize() noexcept
    {
        const auto info = GW_PartyMgr_GetPartyInfo(0);
        return info ? info->players.size() + info->heroes.size() + info->henchmen.size() : 0;
    }
}
