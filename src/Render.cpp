// Camera, viewport and field of view, the pathing map, skill data and the player's skillbar, and frame positions on
// screen: what the plugins that draw in the world (or over the UI) need.
#include "GWCA_All.h"
#include "Internal.h"
#include "Lookup.h"

#include <cmath>

namespace {
    using GWCAOpen::Step;

    // The camera is a static object, loaded right after the GmCam.cpp "fov" assertion: `fldz; mov ecx, camera`.
    uintptr_t CameraAfterAssertion(const uintptr_t assertion)
    {
        const auto load = GW::Scanner::FindInRange("\xD9\xEE\xB9", "xxx", 3, assertion, assertion + 0x20);
        return load ? GWCAOpen::ReadAbsolute(load) : 0;
    }
    GWCA_LOOKUP_REFINED(CameraObject, Data, CameraAfterAssertion, {.pattern = "GmCam.cpp", .message = "fov"});

    // The constant skill table: `push edi; mov [ebp-..], ecx; mov eax, skills; xor edx, edx; mov esi, skill count`
    // (the code that indexes it elsewhere changed when the entries grew from A0h to A4h). Only accepted if entry i is
    // skill i, which also checks that the headers' Skill layout matches the client: clients before 2025-12 don't.
    uintptr_t VerifiedSkillTable(const uintptr_t table)
    {
        const auto skills = reinterpret_cast<const GW::Skill*>(table);
        for (uint32_t i = 1; i < 16; ++i) {
            const auto bytes = GWCAOpen::FileBytes(reinterpret_cast<uintptr_t>(&skills[i]), sizeof(GW::Skill));
            if (!bytes || static_cast<uint32_t>(skills[i].skill_id) != i) {
                return 0;
            }
        }
        return table;
    }
    GWCA_LOOKUP_LAYOUT_CHECKED(SkillTable, Constant, VerifiedSkillTable,
                               {.pattern = "\x57\x89\x8D\x00\x00\x00\x00\xB8\x00\x00\x00\x00\x33\xD2\xBE", .mask = "xxx????x????xxx", .offset = 8, .step = Step::Deref});

    GW::Camera* Camera()
    {
        return reinterpret_cast<GW::Camera*>(CameraObject.Resolve());
    }

    // The client area of the game window: what the game renders into, so needs no pattern.
    RECT ClientArea()
    {
        RECT area{};
        if (const auto window = GW::MemoryMgr::GetGWWindowHandle()) {
            GetClientRect(window, &area);
        }
        return area;
    }

    GW::Vec2f ViewportScale(const GW::UI::FramePosition* self, const GW::UI::Frame* frame)
    {
        const auto& position = frame ? frame->position : *self;
        return {static_cast<float>(GW::Render::GetViewportWidth()) / position.viewport_width,
                static_cast<float>(GW::Render::GetViewportHeight()) / position.viewport_height};
    }

    float FrameViewportHeight(const GW::UI::FramePosition* self, const GW::UI::Frame* frame)
    {
        return frame ? frame->position.viewport_height : self->viewport_height;
    }
}

namespace GW::CameraMgr {
    extern "C" Camera* __cdecl GW_CameraMgr_GetCamera() noexcept { return ::Camera(); }

    extern "C" float __cdecl GW_CameraMgr_GetFieldOfView() noexcept
    {
        const auto camera = ::Camera();
        return camera ? camera->GetFieldOfView() : 0.f;
    }
}

namespace GW::Render {
    extern "C" uint32_t __cdecl GW_Render_GetViewportWidth() noexcept
    {
        const auto area = ClientArea();
        return static_cast<uint32_t>(area.right - area.left);
    }

    extern "C" uint32_t __cdecl GW_Render_GetViewportHeight() noexcept
    {
        const auto area = ClientArea();
        return static_cast<uint32_t>(area.bottom - area.top);
    }

    // The field of view the game renders with, from the camera's (formula from the original GWCA).
    extern "C" float __cdecl GW_Render_GetFieldOfView() noexcept
    {
        const auto camera = ::Camera();
        if (!camera) {
            return 0.f;
        }
        constexpr float dividend = 2.f / 3.f + 1.f;
        return std::atan2(1.0f, dividend / std::tan(camera->GetFieldOfView() * 0.5f)) * 2.0f;
    }
}

namespace GW::Map {
    extern "C" PathingMapArray* __cdecl GW_Map_GetPathingMap() noexcept
    {
        const auto map = GW::GetMapContext();
        if (!map || !map->path || !map->path->staticData) {
            return nullptr;
        }
        return &map->path->staticData->map;
    }
}

namespace GW::SkillbarMgr {
    extern "C" Skill* __cdecl GW_SkillbarMgr_GetSkillConstantData(Constants::SkillID skill_id) noexcept
    {
        const auto table = reinterpret_cast<Skill*>(SkillTable.Resolve());
        return table ? &table[static_cast<uint32_t>(skill_id)] : nullptr;
    }

    extern "C" SkillbarArray* __cdecl GW_SkillbarMgr_GetSkillbarArray() noexcept
    {
        const auto world = GW::GetWorldContext();
        return world && world->skillbar.valid() ? &world->skillbar : nullptr;
    }

    extern "C" Skillbar* __cdecl GW_SkillbarMgr_GetSkillbar(const uint32_t agent_id) noexcept
    {
        const auto bars = agent_id ? GW_SkillbarMgr_GetSkillbarArray() : nullptr;
        if (!bars) {
            return nullptr;
        }
        for (auto& bar : *bars) {
            if (bar.agent_id == agent_id) {
                return &bar;
            }
        }
        return nullptr;
    }

    extern "C" Skillbar* __cdecl GW_SkillbarMgr_GetPlayerSkillbar() noexcept
    {
        return GW_SkillbarMgr_GetSkillbar(GW::Agents::GetControlledCharacterId());
    }

    extern "C" int __cdecl GW_SkillbarMgr_GetSkillSlot(Constants::SkillID skill_id) noexcept
    {
        const auto bar = GW_SkillbarMgr_GetPlayerSkillbar();
        if (!bar || !bar->IsValid()) {
            return -1;
        }
        for (int i = 0; i < 8; ++i) {
            if (bar->skills[i].skill_id == skill_id) {
                return i;
            }
        }
        return -1;
    }
}

namespace GW {
    extern "C" SkillbarSkill* __cdecl GW_Skillbar_GetSkillById(Skillbar* self, Constants::SkillID skill_id, size_t* slot_out) noexcept
    {
        if (!self) {
            return nullptr;
        }
        for (size_t i = 0; i < 8; ++i) {
            if (self->skills[i].skill_id == skill_id) {
                if (slot_out) *slot_out = i;
                return &self->skills[i];
            }
        }
        return nullptr;
    }
}

namespace GW::UI {
    extern "C" void __cdecl GW_UI_FramePosition_GetViewportScaleNative(const FramePosition* self, GW::Vec2f* result, const Frame* frame) noexcept
    {
        if (self && result) *result = ViewportScale(self, frame);
    }

    extern "C" void __cdecl GW_UI_FramePosition_GetTopLeftOnScreenNative(const FramePosition* self, GW::Vec2f* result, const Frame* frame) noexcept
    {
        if (!self || !result) return;
        const auto scale = ViewportScale(self, frame);
        *result = {self->screen_left * scale.x, (FrameViewportHeight(self, frame) - self->screen_top) * scale.y};
    }

    extern "C" void __cdecl GW_UI_FramePosition_GetBottomRightOnScreenNative(const FramePosition* self, GW::Vec2f* result, const Frame* frame) noexcept
    {
        if (!self || !result) return;
        const auto scale = ViewportScale(self, frame);
        *result = {self->screen_right * scale.x, (FrameViewportHeight(self, frame) - self->screen_bottom) * scale.y};
    }

    extern "C" void __cdecl GW_UI_FramePosition_GetContentTopLeftNative(const FramePosition* self, GW::Vec2f* result, const Frame* frame) noexcept
    {
        if (!self || !result) return;
        const auto scale = ViewportScale(self, frame);
        *result = {self->content_left * scale.x, (FrameViewportHeight(self, frame) - self->content_top) * scale.y};
    }

    extern "C" void __cdecl GW_UI_FramePosition_GetContentBottomRightNative(const FramePosition* self, GW::Vec2f* result, const Frame* frame) noexcept
    {
        if (!self || !result) return;
        const auto scale = ViewportScale(self, frame);
        *result = {self->content_right * scale.x, (FrameViewportHeight(self, frame) - self->content_bottom) * scale.y};
    }

    extern "C" void __cdecl GW_UI_FramePosition_GetSizeOnScreenNative(const FramePosition* self, GW::Vec2f* result, const Frame* frame) noexcept
    {
        if (!self || !result) return;
        const auto scale = ViewportScale(self, frame);
        *result = {(self->screen_right - self->screen_left) * scale.x, (self->screen_top - self->screen_bottom) * scale.y};
    }
}
