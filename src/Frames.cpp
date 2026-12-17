// UI frames: the client's global frame array, lookup by label (the client's own string hash) and by child slot,
// frame messages, and key presses (frame messages to the frame that handles the player's control actions).
#include "GWCA_All.h"
#include "Internal.h"
#include "Lookup.h"

#include <cstring>

namespace {
    using namespace GW::UI;
    using GWCAOpen::Step;

    // `mov ecx, frames; call` shortly before the FrMsg.cpp "frame" assertion: the frame array is the call's `this`.
    GWCA_LOOKUP(FrameArrayPointer, Data,
                {.pattern = "FrMsg.cpp", .step = Step::ObjectLoadBefore, .message = "frame", .range = 0x30});

    // The client's string hash, which frame labels are stored as. It comes in four variants sharing seed constants
    // (narrow/wide, case-sensitive or not); labels use the wide case-insensitive one: read a wchar, upper-case a-z.
    GWCA_LOOKUP(HashLabelFunction, Function,
                {.pattern = "\x0F\xB7\x0B\x4E\x8B\xC1\x66\x85\xC9\x74\x00\x8D\x48\x9F\x83\xF9\x19\x77\x03\x83\xE8\x20",
                 .mask = "xxxxxxxxxx?xxxxxxxxxxx", .step = Step::FunctionStart, .range = 0x40});

    // Returns the id of a frame's child in a given slot: called twice right after the CtlView.cpp "pageId" assertion,
    // `push 0; push 0; push [reg+4]; call`. Searched for: a fixed +19h broke in 2025-12, when an instruction went.
    uintptr_t ChildFrameIdCall(const uintptr_t assertion)
    {
        const auto call = GW::Scanner::FindInRange("\x6A\x00\x6A\x00\xFF\x00\x04\xE8", "xxxxx?xx", 7, assertion, assertion + 0x40);
        return call ? GW::Scanner::FunctionFromNearCall(call, true) : 0;
    }
    GWCA_LOOKUP_REFINED(GetChildFrameIdFunction, Function, ChildFrameIdCall,
                        {.pattern = "CtlView.cpp", .message = "pageId"});

    // SendFrameUIMessageById(frame_id, message, wParam, lParam) accepts only the extended frame messages: it asserts
    // the message is at least the first extended one (FRAME_MSG_EX, 56h now). Basic messages such as key presses (20h)
    // have to go to a frame's callbacks directly, through the function it calls after its checks:
    // `lea ecx, [frame + callbacks]; ...; call SendFrameUIMessage` (thiscall), where the lea also says where a frame
    // keeps its callbacks. The assertion is shared by three functions; this one compares the message in ebx.
    struct FrameSender {
        uintptr_t function = 0;
        uint32_t callbacks_offset = 0;
    };

    FrameSender ReadFrameSender(const uintptr_t by_id)
    {
        const auto lea = by_id ? GW::Scanner::FindInRange("\x8D\x88", "xx", 0, by_id, by_id + 0x80) : 0;
        const auto lea_bytes = lea ? GWCAOpen::FileBytes(lea, 6) : nullptr;
        if (!lea_bytes) {
            return {};
        }
        const auto call = GW::Scanner::FindInRange("\xE8", "x", 0, lea + 6, lea + 6 + 0x10);
        FrameSender sender;
        sender.function = call ? GW::Scanner::FunctionFromNearCall(call, true) : 0;
        memcpy(&sender.callbacks_offset, lea_bytes + 2, 4);
        return sender;
    }

    uintptr_t SenderFromById(const uintptr_t by_id) { return ReadFrameSender(by_id).function; }

    constexpr GWCAOpen::Anchor by_id_assertion = {.pattern = "FrApi.cpp", .step = Step::FunctionStart, .message = "msgId >= FRAME_MSG_EX", .range = 0x60,
                                                  .context = "\x83\xFB\x00\x73\x14\x68", .context_mask = "xx?xxx", .context_offset = -10};
    GWCA_LOOKUP(SendFrameUIMessageByIdFunction, Function, by_id_assertion);
    GWCA_LOOKUP_REFINED(SendFrameUIMessageFunction, Function, SenderFromById, by_id_assertion);

    using HashLabel_pt = uint32_t(__cdecl*)(const wchar_t* text, int length);
    using GetChildFrameId_pt = uint32_t(__cdecl*)(uint32_t parent_id, uint32_t child_offset);
    using SendFrameUIMessage_pt = void(__fastcall*)(void* callbacks, void* edx, UIMessage message, void* wParam, void* lParam);

    bool IsValid(const Frame* frame) { return frame && reinterpret_cast<uintptr_t>(frame) != static_cast<uintptr_t>(-1); }

    GW::Array<Frame*>* Frames()
    {
        const auto address = FrameArrayPointer.Resolve();
        const auto frames = reinterpret_cast<GW::Array<Frame*>*>(address);
        return frames && frames->valid() ? frames : nullptr;
    }

    // The frame that receives the player's control actions (move, cancel, target...): child 6 of "Game".
    Frame* ControlActionFrame()
    {
        return GW::UI::GetChildFrame(GW::UI::GetFrameByLabel(L"Game"), 6);
    }

    GWCA_GAME_THREAD bool SendKey(const UIMessage message, const ControlAction key, Frame* target)
    {
        UIPacket::kKeyAction action{};
        action.gw_key = key;
        return GW::UI::SendFrameUIMessage(target ? target : ControlActionFrame(), message, &action, nullptr);
    }

    struct Key {
        ControlAction key;
        Frame* target;
    };

    GWCA_GAME_THREAD void __cdecl ReleaseKey(void* context)
    {
        const auto key = static_cast<Key*>(context);
        SendKey(UIMessage::kKeyUp, key->key, key->target);
        delete key;
    }
}

namespace GW::UI {
    extern "C" Frame* __cdecl GW_UI_GetFrameById(uint32_t frame_id) noexcept
    {
        const auto frames = Frames();
        if (!frames || frame_id >= frames->size()) {
            return nullptr;
        }
        const auto frame = (*frames)[frame_id];
        return IsValid(frame) ? frame : nullptr;
    }

    extern "C" Frame* __cdecl GW_UI_GetFrameByLabel(const wchar_t* frame_label) noexcept
    {
        const auto hash_label = reinterpret_cast<HashLabel_pt>(HashLabelFunction.Resolve());
        const auto frames = Frames();
        if (!hash_label || !frames || !frame_label) {
            return nullptr;
        }
        const auto hash = hash_label(frame_label, -1);
        for (const auto frame : *frames) {
            if (IsValid(frame) && frame->relation.frame_hash_id == hash) {
                return frame;
            }
        }
        return nullptr;
    }

    extern "C" Frame* __cdecl GW_UI_GetChildFrame(Frame* parent, uint32_t child_offset) noexcept
    {
        const auto child_id = reinterpret_cast<GetChildFrameId_pt>(GetChildFrameIdFunction.Resolve());
        return child_id && IsValid(parent) ? GW_UI_GetFrameById(child_id(parent->frame_id, child_offset)) : nullptr;
    }

    extern "C" Frame* __cdecl GW_UI_GetParentFrame(Frame* frame) noexcept
    {
        return IsValid(frame) ? frame->relation.GetParent() : nullptr;
    }

    // To the frame's callbacks, like the original GWCA, so basic messages (keys) work as well as extended ones.
    // TODO: frame message callbacks (RegisterFrameUIMessageCallback) need a hook here; nothing uses them yet.
    extern "C" GWCA_GAME_THREAD bool __cdecl GW_UI_SendFrameUIMessage(UI::Frame* frame, UI::UIMessage message_id, void* wParam, void* lParam) noexcept
    {
        GWCAOpen::ExpectGameThread(__func__);
        static const auto sender = ReadFrameSender(SendFrameUIMessageByIdFunction.Resolve());
        if (!sender.function || !IsValid(frame)) {
            return false;
        }
        auto& callbacks = *reinterpret_cast<GW::Array<void*>*>(reinterpret_cast<uintptr_t>(frame) + sender.callbacks_offset);
        if (!callbacks.size()) {
            return false;
        }
        GW::Hook::EnterHook();
        reinterpret_cast<SendFrameUIMessage_pt>(sender.function)(&callbacks, nullptr, message_id, wParam, lParam);
        GW::Hook::LeaveHook();
        return true;
    }

    extern "C" GWCA_GAME_THREAD bool __cdecl GW_UI_Keydown(ControlAction key, Frame* target) noexcept
    {
        GWCAOpen::ExpectGameThread(__func__);
        return SendKey(UIMessage::kKeyDown, key, target);
    }

    extern "C" GWCA_GAME_THREAD bool __cdecl GW_UI_Keyup(ControlAction key, Frame* target) noexcept
    {
        GWCAOpen::ExpectGameThread(__func__);
        return SendKey(UIMessage::kKeyUp, key, target);
    }

    // As in the original GWCA: key down now, key up through the game thread (immediately when already on it).
    extern "C" GWCA_GAME_THREAD bool __cdecl GW_UI_Keypress(ControlAction key, Frame* target) noexcept
    {
        GWCAOpen::ExpectGameThread(__func__);
        if (!GW_UI_Keydown(key, target)) {
            return false;
        }
        return GW::GameThread::Enqueue(ReleaseKey, new Key{key, target}, 0);
    }
}
