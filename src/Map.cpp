#include "GWCA_All.h"
#include "Internal.h"
#include "Lookup.h"
#include "Stub.h"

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

    // QueryAltitude(pos, radius, &altitude, &normal) on the current map: `push esi; call; fld [esi]; lea eax, [ebp-..];
    // add esp, 10h`.
    GWCA_LOOKUP(QueryAltitudeFunction, Function,
                {.pattern = "\x56\xE8\x00\x00\x00\x00\xD9\x06\x8D\x45\x00\x83\xC4\x10", .mask = "xx????xxxx?xxx", .offset = 1, .step = Step::NearCall});

    // Below the terrain an altitude query trips the GrGeo.cpp tolerance assertion; the `je` that skips it is made a
    // `jmp`. Two near-identical query functions each check it after their query, as `je short; push line` right
    // before the assertion (their earlier checks use a long je). The original GWCA patched one, by line number; which
    // one the query reaches isn't visible statically (it's an indirect call), so both are patched.
    GWCA_LOOKUP(AltitudeToleranceJumps, Code,
                {.pattern = "GrGeo.cpp", .offset = -7, .message = "minDist <= *dist + TOLERANCE",
                 .context = "\x74\x00\x68", .context_mask = "x?x", .context_offset = -7, .count = 2});

    using QueryAltitude_pt = int(__cdecl*)(const GW::GamePos* pos, float radius, float* altitude, GW::Vec3f* normal);

    bool PatchJump(uint8_t* jump)
    {
        if (*jump == 0xEB) {
            return true;
        }
        if (*jump != 0x74) {
            return false;
        }
        DWORD protection;
        if (!VirtualProtect(jump, 1, PAGE_EXECUTE_READWRITE, &protection)) {
            return false;
        }
        *jump = 0xEB;
        VirtualProtect(jump, 1, protection, &protection);
        FlushInstructionCache(GetCurrentProcess(), jump, 1);
        return true;
    }

    // Re-checked before each query: another library (the toolbox's GWCA) may restore the bytes when it unloads.
    bool EnsureTolerancePatch()
    {
        static const auto jumps = GWCAOpen::AnchorSites(AltitudeToleranceJumps.anchors[0]);
        bool patched = !jumps.empty();
        for (const auto jump : jumps) {
            patched = PatchJump(reinterpret_cast<uint8_t*>(jump)) && patched;
        }
        return patched;
    }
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

    // Current map only; another map's context (from CreateMapContext) isn't ported yet and yields 0.
    extern "C" float __cdecl GW_Map_QueryAltitude(const GamePos* pos, float radius, GW::MapContext* context) noexcept
    {
        const auto query = reinterpret_cast<QueryAltitude_pt>(QueryAltitudeFunction.Resolve());
        if (!pos || !query || !EnsureTolerancePatch()) {
            return 0.f;
        }
        if (context) {
            GWCAOpen::ReportStub("GW_Map_QueryAltitude with a map context");
            return 0.f;
        }
        float altitude = 0.f;
        GW::Vec3f normal{};
        query(pos, radius, &altitude, &normal);
        return altitude;
    }
}
