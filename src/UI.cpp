// UI messages: a hook on the client's SendUIMessage lets callbacks see (and block) every message, before and after the
// client handles it. Also string decoding, which runs through the client's text parser.
#include "GWCA_All.h"
#include "Internal.h"
#include "Lookup.h"

#include <algorithm>
#include <cwchar>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace {
    using namespace GW::UI;
    using GWCAOpen::Step;

    // The client's SendUIMessage checks the message id and tail-calls the dispatcher. Its FrApi.cpp assertion,
    // "msgId >= FRAME_MSG_EX", is shared by three functions; SendUIMessage's is the one followed by that tail call
    // (`call assert; pop ebp; ret; mov [ebp+8], eax; pop ebp; jmp`). The tail call alone isn't enough: builds
    // 38219-38291 have a second function ending that way, and the first match was the wrong one.
    GWCA_LOOKUP(SendUIMessageFunction, Function,
                {.pattern = "FrApi.cpp", .step = Step::FunctionStart, .message = "msgId >= FRAME_MSG_EX",
                 .context = "\xE8\x00\x00\x00\x00\x5D\xC3\x89\x45\x08\x5D\xE9", .context_mask = "x????xxxxxxx", .context_offset = 10});

    // Validates an encoded string and queues it for decoding; calls back with the decoded text.
    GWCA_LOOKUP(ValidateAsyncDecodeStrFunction, Function,
                {.pattern = "\x83\xC4\x10\x3B\xC6\x5E\x74\x14", .mask = "xxxxxxxx", .step = Step::FunctionStart});

    using SendUIMessage_pt = void(__cdecl*)(UIMessage, void*, void*);
    using ValidateAsyncDecodeStr_pt = void(__cdecl*)(const wchar_t*, DecodeStr_Callback, void*);

    SendUIMessage_pt send_ui_message_trampoline = nullptr;

    struct Callback {
        int32_t altitude;
        GW::HookEntry* entry;
        NativeUIMessageCallback callback;
        void* context;
    };

    std::recursive_mutex mutex;
    std::unordered_map<UIMessage, std::vector<Callback>> callbacks;

    // Messages with these bits are GWCA's own, sent only to its callbacks.
    bool IsInternalMessage(const UIMessage message) { return (static_cast<uint32_t>(message) & 0x30000000) == 0x30000000; }

    bool RawSend(const UIMessage message, void* wParam, void* lParam)
    {
        if (IsInternalMessage(message)) {
            return true;
        }
        const auto send = send_ui_message_trampoline ? send_ui_message_trampoline : reinterpret_cast<SendUIMessage_pt>(SendUIMessageFunction.Resolve());
        if (!send) {
            return false;
        }
        GW::Hook::EnterHook();
        send(message, wParam, lParam);
        GW::Hook::LeaveHook();
        return true;
    }

    // Callbacks at altitude <= 0 run before the client handles the message and can block it; the rest run after.
    bool Dispatch(const UIMessage message, void* wParam, void* lParam)
    {
        std::vector<Callback> current;
        {
            std::lock_guard lock(mutex);
            if (const auto found = callbacks.find(message); found != callbacks.end()) {
                current = found->second;
            }
        }
        GW::HookStatus status;
        auto it = current.begin();
        for (; it != current.end() && it->altitude <= 0; ++it) {
            it->callback(&status, message, wParam, lParam, it->context);
            ++status.altitude;
        }
        const bool result = !status.blocked && RawSend(message, wParam, lParam);
        for (; it != current.end(); ++it) {
            it->callback(&status, message, wParam, lParam, it->context);
            ++status.altitude;
        }
        return result;
    }

    void __cdecl OnSendUIMessage(const UIMessage message, void* wParam, void* lParam)
    {
        GW::Hook::EnterHook();
        Dispatch(message, wParam, lParam);
        GW::Hook::LeaveHook();
    }

    bool EnsureHook()
    {
        static const bool installed = [] {
            void* target = reinterpret_cast<void*>(SendUIMessageFunction.Resolve());
            if (!target || GW::Hook::CreateHook(&target, GW::Hook::HookTarget(reinterpret_cast<uintptr_t>(&OnSendUIMessage)), reinterpret_cast<void**>(&send_ui_message_trampoline)) != 0) {
                return false;
            }
            GW::Hook::EnableHooks(target);
            // State the client only announces in UI messages (dialog partner, target) is tracked from now on: every
            // plugin installs this hook when it loads, long before it asks for that state.
            GWCAOpen::StartUIMessageTrackers();
            return true;
        }();
        return installed;
    }

    struct BufferTarget {
        wchar_t* buffer;
        size_t size;
    };

    void __cdecl CopyToBuffer(void* param, const wchar_t* decoded)
    {
        const auto target = static_cast<BufferTarget*>(param);
        if (target->size) {
            wcsncpy(target->buffer, decoded ? decoded : L"", target->size - 1);
            target->buffer[target->size - 1] = 0;
        }
        delete target;
    }
}

namespace GWCAOpen {
    bool EnsureUIHook()
    {
        return EnsureHook();
    }

    bool RegisterUIMessage(GW::HookEntry* entry, UIMessage message_id, NativeUIMessageCallback callback, void* context, int32_t altitude)
    {
        return callback && EnsureHook() && AddUIMessageCallback(entry, message_id, callback, context, altitude);
    }

    bool AddUIMessageCallback(GW::HookEntry* entry, UIMessage message_id, NativeUIMessageCallback callback, void* context, int32_t altitude)
    {
        std::lock_guard lock(mutex);
        GW::UI::GW_UI_RemoveUIMessageCallbackNative(entry, message_id);
        auto& list = callbacks[message_id];
        const auto at = std::ranges::find_if(list, [altitude](const Callback& c) { return c.altitude > altitude; });
        list.insert(at, {altitude, entry, callback, context});
        return true;
    }
}

namespace GW::UI {
    extern "C" GWCA_GAME_THREAD bool __cdecl GW_UI_SendUIMessage(UIMessage msgid, void* wParam, void* lParam) noexcept
    {
        GWCAOpen::ExpectGameThread(__func__);
        // Through our callbacks only once the hook is in; before that nobody can have registered one.
        return EnsureHook() ? Dispatch(msgid, wParam, lParam) : RawSend(msgid, wParam, lParam);
    }

    extern "C" void __cdecl GW_UI_RemoveUIMessageCallbackNative(HookEntry* entry, UIMessage message_id) noexcept
    {
        std::lock_guard lock(mutex);
        const auto remove = [entry](std::vector<Callback>& list) { std::erase_if(list, [entry](const Callback& c) { return c.entry == entry; }); };
        if (message_id == UIMessage::kNone) {
            for (auto& [message, list] : callbacks) remove(list);
        }
        else if (const auto found = callbacks.find(message_id); found != callbacks.end()) {
            remove(found->second);
        }
    }

    // GWCA's internal messages (0x3xxxxxxx) are raised from hooks on the client functions they stand for, and the
    // closed GWCA only raises them for its own callbacks: install ours the first time someone listens for one.
    extern "C" bool __cdecl GW_UI_RegisterUIMessageCallback(HookEntry* entry, UIMessage message_id, NativeUIMessageCallback callback, void* context, int32_t altitude) noexcept
    {
        if (message_id == UIMessage::kSendUseItem && !GWCAOpen::EnsureUseItemHook()) {
            return false;
        }
        return GWCAOpen::RegisterUIMessage(entry, message_id, callback, context, altitude);
    }

    extern "C" void __cdecl GW_UI_AsyncDecodeStrWithCallback(const wchar_t* enc_str, DecodeStr_Callback callback, void* callback_param, GW::Constants::Language language_id) noexcept
    {
        if (!callback) {
            return;
        }
        const auto decode = reinterpret_cast<ValidateAsyncDecodeStr_pt>(ValidateAsyncDecodeStrFunction.Resolve());
        const auto game = GW::GetGameContext();
        if (!decode || !enc_str || !game || !game->text_parser) {
            callback(callback_param, L"");
            return;
        }
        if (!GW_UI_IsValidEncStr(enc_str)) {
            callback(callback_param, L"!!!"); // decoding it would crash the client
            return;
        }
        auto& language = game->text_parser->language_id;
        const auto previous = language;
        if (language_id != GW::Constants::Language::Unknown) {
            language = language_id;
        }
        decode(enc_str, callback, callback_param);
        language = previous;
    }

    extern "C" void __cdecl GW_UI_AsyncDecodeStrToBuffer(const wchar_t* enc_str, wchar_t* buffer, size_t size) noexcept
    {
        if (!buffer || !size) {
            return;
        }
        GW_UI_AsyncDecodeStrWithCallback(enc_str, CopyToBuffer, new BufferTarget{buffer, size}, GW::Constants::Language::Unknown);
    }
}
