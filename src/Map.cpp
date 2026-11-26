#include "GWCA_All.h"
#include "Lookup.h"

namespace {
    using GWCAOpen::Step;

    // The client's current instance info: { terrain, instance type, area info, ... }. Found where it is reset:
    // `push 2Ch; push eax; call free; add esp, 8; mov [info], 0; mov [info + 4], 2 (Loading)`.
    GWCA_LOOKUP(InstanceInfoPointer, Data,
                {.pattern = "\x6A\x2C\x50\xE8\x00\x00\x00\x00\x83\xC4\x08\xC7", .mask = "xxxx????xxxx", .offset = 0xD, .step = Step::Deref});

    struct InstanceInfo {
        void* terrain_info1;
        GW::Constants::InstanceType instance_type;
        GW::AreaInfo* current_map_info;
        uint32_t terrain_count;
        void* terrain_info2;
    };
}

namespace GW::Map {
    extern "C" uint32_t __cdecl GW_Map_GetInstanceTime() noexcept
    {
        const auto agents = GW::GetAgentContext();
        return agents ? agents->instance_timer : 0;
    }

    extern "C" Constants::MapID __cdecl GW_Map_GetMapID() noexcept
    {
        const auto character = GW::GetCharContext();
        return character ? character->current_map_id : Constants::MapID::None;
    }

    extern "C" bool __cdecl GW_Map_GetIsObserving() noexcept
    {
        const auto character = GW::GetCharContext();
        return character && character->current_map_id != character->observe_map_id;
    }

    extern "C" Constants::InstanceType __cdecl GW_Map_GetInstanceType() noexcept
    {
        const auto info = reinterpret_cast<InstanceInfo*>(InstanceInfoPointer.Resolve());
        return info ? info->instance_type : Constants::InstanceType::Loading;
    }
}
