// Analyzer contract test (clang --analyze -verify): getters that can return null must be checked before use.
#include <GWCA/Context/WorldContext.h>
#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/PartyMgr.h>
#include <GWCA/GameEntities/Agent.h>
#include <GWCA/GameEntities/Map.h>
#include <GWCA/GameEntities/Party.h>

namespace {
    // 6ddf5d5d1: the world context is null on the login screen and while loading.
    uint32_t Experience()
    {
        return GW::GetWorldContext()->experience; // expected-warning {{Nullable pointer is dereferenced}}
    }

    uint32_t ExperienceChecked()
    {
        const auto world = GW::GetWorldContext();
        return world ? world->experience : 0;
    }

    // 74b441379: no party info while observing a match.
    uint32_t PartyId()
    {
        const auto party = GW::PartyMgr::GetPartyInfo();
        return party->party_id; // expected-warning {{Nullable pointer is dereferenced}}
    }

    // 647dc3746: the agent can despawn, and not every agent is living.
    float TargetHealth(GW::AgentID id)
    {
        return GW::Agents::GetAgentByID(id)->GetAsAgentLiving()->hp; // expected-warning {{Nullable pointer is dereferenced}}
    }

    float LivingHealth(const GW::Agent& agent)
    {
        return agent.GetAsAgentLiving()->hp; // expected-warning {{Nullable pointer is dereferenced}}
    }

    float TargetHealthChecked(GW::AgentID id)
    {
        const auto agent = GW::Agents::GetAgentByID(id);
        const auto living = agent ? agent->GetAsAgentLiving() : nullptr;
        return living ? living->hp : 0.f;
    }

    // 9e2abc8ad: no map info for some map ids.
    uint32_t Campaign(GW::Constants::MapID map_id)
    {
        return static_cast<uint32_t>(GW::Map::GetMapInfo(map_id)->campaign); // expected-warning {{Nullable pointer is dereferenced}}
    }
}

int main()
{
    return static_cast<int>(Experience() + ExperienceChecked() + PartyId() + TargetHealth(GW::AgentID{1}) +
                            TargetHealthChecked(GW::AgentID{1}) + Campaign(GW::Constants::MapID::None));
}
