// Chat: slash commands, writing to the chat log, sending chat. Typed messages go through a hook on the client's
// SendChat, which turns them into GWCA's internal kSendChatMessage UI message. Commands registered here run there, and
// anything not handled continues to the trampoline: into the toolbox's own GWCA hook if it has one, then the client.
#include "GWCA_All.h"
#include "Internal.h"
#include "Lookup.h"

#include <cwchar>
#include <cwctype>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <shellapi.h>

namespace {
    using namespace GW::Chat;
    using GWCAOpen::Step;

    // Builds the outgoing message (11Ch bytes) on the stack and sends it: `lea eax, [ebp-..]; push eax; push 11Ch; call`.
    // The stack offset is masked: it moves whenever the function's locals change.
    GWCA_LOOKUP(SendChatFunction, Function,
                {.pattern = "\x8D\x85\x00\x00\xFF\xFF\x50\x68\x1C\x01\x00\x00\xE8", .mask = "xx??xxxxxxxxx", .step = Step::FunctionStart});

    // The id of the edit control that has focus (0 = not typing). Compared right after the CtlEdit.cpp assertion:
    // `mov [esi+50h], edi; cmp reg, [focused]`. Masked: the struct offset (44h until 2026, then 50h) and the register
    // (ecx in 2024-11, eax since).
    uintptr_t FocusedEditFromAssertion(const uintptr_t assertion)
    {
        const auto compare = GW::Scanner::FindInRange("\x89\x7E\x00\x3B\x00", "xx?x?", 5, assertion, assertion + 0x60);
        return compare ? GWCAOpen::ReadAbsolute(compare) : 0;
    }
    GWCA_LOOKUP_REFINED(FocusedEditPointer, Data, FocusedEditFromAssertion,
                        {.pattern = "CtlEdit.cpp", .message = "charCount >= 1"});

    // The edit control's message handler, which holds that assertion 0x1C9 bytes in (2026-12).
    GWCA_LOOKUP(EditControlHandler, Function,
                {.pattern = "CtlEdit.cpp", .step = Step::FunctionStart, .message = "charCount >= 1", .range = 0x400});

    using EditControlHandler_pt = void(__cdecl*)(GW::UI::InteractionMessage* message, void* wParam, void* lParam);
    EditControlHandler_pt edit_control_trampoline = nullptr;

    // Destroying the focused edit control leaves its id as the focused one (the handler's kDestroyFrame case never
    // writes it), so GetIsTyping would stay true until another control takes focus.
    void __cdecl OnEditControlMessage(GW::UI::InteractionMessage* message, void* wParam, void* lParam)
    {
        GW::Hook::EnterHook();
        if (message && message->message_id == GW::UI::UIMessage::kDestroyFrame) {
            const auto focused = reinterpret_cast<uint32_t*>(FocusedEditPointer.Resolve());
            if (focused && *focused == message->frame_id) {
                *focused = 0;
            }
        }
        edit_control_trampoline(message, wParam, lParam);
        GW::Hook::LeaveHook();
    }

    bool EnsureEditControlHook()
    {
        static const bool installed = [] {
            void* target = reinterpret_cast<void*>(EditControlHandler.Resolve());
            if (!target || GW::Hook::CreateHook(&target, GW::Hook::HookTarget(reinterpret_cast<uintptr_t>(&OnEditControlMessage)), reinterpret_cast<void**>(&edit_control_trampoline)) != 0) {
                return false;
            }
            GW::Hook::EnableHooks(target);
            return true;
        }();
        return installed;
    }

    using SendChat_pt = void(__cdecl*)(wchar_t* message, uint32_t agent_id);
    SendChat_pt send_chat_trampoline = nullptr;

    struct Command {
        GW::HookEntry* entry;
        ChatCommandCallback callback;
    };
    std::recursive_mutex mutex;
    std::map<std::wstring, std::vector<Command>> commands;
    GW::HookEntry send_chat_entry;

    std::wstring Lower(std::wstring text)
    {
        for (auto& c : text) c = static_cast<wchar_t>(std::towlower(c));
        return text;
    }

    SendChat_pt Sender() { return send_chat_trampoline ? send_chat_trampoline : reinterpret_cast<SendChat_pt>(SendChatFunction.Resolve()); }

    // Runs after other kSendChatMessage callbacks: a command handles the message, otherwise it is sent on.
    void __cdecl OnSendChatMessage(GW::HookStatus* status, GW::UI::UIMessage, void* wParam, void*, void*)
    {
        const auto packet = static_cast<GW::UI::UIPacket::kSendChatMessage*>(wParam);
        if (status->blocked || !packet || !packet->message) {
            return;
        }
        if (packet->message[0] == L'/') {
            int argc = 0;
            if (const auto argv = CommandLineToArgvW(packet->message + 1, &argc)) {
                if (argc > 0) {
                    std::vector<Command> handlers;
                    {
                        std::lock_guard lock(mutex);
                        if (const auto found = commands.find(Lower(argv[0])); found != commands.end()) {
                            handlers = found->second;
                        }
                    }
                    // Each plugin registers its own handler for a shared command (/restore <plugin>), and a handler that
                    // isn't addressed unblocks: the command is handled if any handler kept it blocked.
                    bool handled = false;
                    for (const auto& handler : handlers) {
                        status->blocked = true;
                        handler.callback(status, packet->message, argc, argv);
                        handled = handled || status->blocked;
                    }
                    status->blocked = handled;
                }
                LocalFree(argv);
            }
        }
        if (!status->blocked) {
            if (const auto send = Sender()) {
                send(packet->message, packet->agent_id);
            }
        }
    }

    GWCA_GAME_THREAD void __cdecl OnSendChat(wchar_t* message, uint32_t agent_id)
    {
        GW::Hook::EnterHook();
        GW::UI::UIPacket::kSendChatMessage packet = {message, agent_id};
        GW::UI::SendUIMessage(GW::UI::UIMessage::kSendChatMessage, &packet);
        GW::Hook::LeaveHook();
    }

    bool EnsureHook()
    {
        static const bool installed = [] {
            EnsureEditControlHook();
            if (!GW::UI::RegisterUIMessageCallback(&send_chat_entry, GW::UI::UIMessage::kSendChatMessage, OnSendChatMessage, nullptr, 0x1)) {
                return false;
            }
            void* target = reinterpret_cast<void*>(SendChatFunction.Resolve());
            if (!target || GW::Hook::CreateHook(&target, GW::Hook::HookTarget(reinterpret_cast<uintptr_t>(&OnSendChat)), reinterpret_cast<void**>(&send_chat_trampoline)) != 0) {
                return false;
            }
            GW::Hook::EnableHooks(target);
            return true;
        }();
        return installed;
    }

    // Plain text becomes an encoded literal: "\x108\x107" text "\x1".
    std::wstring EncodeLiteral(const wchar_t* text)
    {
        return std::wstring(L"\x108\x107") + (text ? text : L"") + L"\x1";
    }

    GWCA_GAME_THREAD void WriteToChatLog(GW::Chat::Channel channel, std::wstring& message)
    {
        GW::UI::UIChatMessage param;
        param.channel = param.channel2 = channel;
        param.message = message.data();
        GW::UI::SendUIMessage(GW::UI::UIMessage::kWriteToChatLog, &param);
    }

    struct PendingChatMessage {
        GW::Chat::Channel channel;
        std::wstring message;
    };

    GWCA_GAME_THREAD void __cdecl WritePendingChatMessage(void* context)
    {
        const std::unique_ptr<PendingChatMessage> pending(static_cast<PendingChatMessage*>(context));
        WriteToChatLog(pending->channel, pending->message);
    }
}

namespace GW::Chat {
    extern "C" void __cdecl GW_Chat_CreateCommand(GW::HookEntry* entry, const wchar_t* cmd, ChatCommandCallback callback) noexcept
    {
        if (!cmd || !callback || !EnsureHook()) {
            return;
        }
        std::lock_guard lock(mutex);
        auto& handlers = commands[Lower(cmd)];
        std::erase_if(handlers, [entry](const Command& c) { return c.entry == entry; });
        handlers.push_back({entry, callback});
    }

    extern "C" void __cdecl GW_Chat_DeleteCommand(GW::HookEntry* entry, const wchar_t* cmd) noexcept
    {
        if (!cmd) {
            return;
        }
        std::lock_guard lock(mutex);
        if (const auto found = commands.find(Lower(cmd)); found != commands.end()) {
            std::erase_if(found->second, [entry](const Command& c) { return c.entry == entry; });
            if (found->second.empty()) {
                commands.erase(found);
            }
        }
    }

    extern "C" Channel __cdecl GW_Chat_GetChannel(char opcode) noexcept
    {
        switch (opcode) {
            case '!': return CHANNEL_ALL;
            case '@': return CHANNEL_GUILD;
            case '#': return CHANNEL_GROUP;
            case '$': return CHANNEL_TRADE;
            case '%': return CHANNEL_ALLIANCE;
            case '"': return CHANNEL_WHISPER;
            case '/': return CHANNEL_COMMAND;
            default: return CHANNEL_UNKNOW;
        }
    }

    extern "C" bool __cdecl GW_Chat_GetIsTyping() noexcept
    {
        EnsureEditControlHook();
        const auto focused = FocusedEditPointer.Resolve();
        return focused && *reinterpret_cast<uint32_t*>(focused) != 0;
    }

    extern "C" GWCA_GAME_THREAD bool __cdecl GW_Chat_SendChatChannelW(char channel, const wchar_t* msg) noexcept
    {
        GWCAOpen::ExpectGameThread(__func__);
        const auto send = Sender();
        if (!send || !msg || !*msg || GW_Chat_GetChannel(channel) == CHANNEL_UNKNOW) {
            return false;
        }
        wchar_t buffer[140];
        const size_t length = std::min<size_t>(wcslen(msg), 120); // the client allows 120 characters
        buffer[0] = static_cast<wchar_t>(channel);
        wcsncpy(buffer + 1, msg, length);
        buffer[length + 1] = 0;
        send(buffer, 0);
        return true;
    }

    extern "C" GWCA_GAME_THREAD bool __cdecl GW_Chat_SendChatChannelA(char channel, const char* msg) noexcept
    {
        GWCAOpen::ExpectGameThread(__func__);
        wchar_t buffer[140];
        // %hs: a narrow string under both MSVC and MinGW (%S is narrow only in MSVC's wide printf).
        const int written = msg ? swprintf(buffer, 140, L"%hs", msg) : -1;
        return written > 0 && written < 140 && GW_Chat_SendChatChannelW(channel, buffer);
    }

    extern "C" void __cdecl GW_Chat_WriteChatEnc(Channel channel, const wchar_t* message_encoded, const wchar_t* sender_encoded, bool transient) noexcept
    {
        if (!message_encoded) {
            return;
        }
        std::wstring message = message_encoded;
        if (sender_encoded) {
            // Markup in the message (links, colours) only renders with the sender built in as a link.
            const bool link = wcsstr(message_encoded, L"<a=1>") != nullptr;
            if (link || wcsstr(message_encoded, L"<c=") != nullptr) {
                message = std::wstring(L"\x108\x107") + (link ? L"<a=2>" : L"<a=1>") + L"\x1\x2" + sender_encoded +
                          L"\x2\x108\x107</a>\x1\x2\x108\x107: \x1\x2" + message_encoded;
            }
            else {
                message = std::wstring(L"\x76b\x10a") + sender_encoded + L"\x1\x10b" + message_encoded + L"\x1";
            }
        }
        // TODO: transient messages (shown but not kept in the chat log) need the chat log hook; logged for now.
        // Like the closed GWCA, callable from any thread: off the game thread the message is copied and queued.
        if (GW::GameThread::IsInGameThread()) {
            GW::GameThread::AssertOnGameThread();
            WriteToChatLog(channel, message);
            return;
        }
        auto pending = std::make_unique<PendingChatMessage>(channel, std::move(message));
        if (GW::GameThread::Enqueue(WritePendingChatMessage, pending.get(), 0)) {
            pending.release();
        }
    }

    extern "C" void __cdecl GW_Chat_WriteChat(Channel channel, const wchar_t* message, const wchar_t* sender, bool transient) noexcept
    {
        const auto encoded_message = EncodeLiteral(message);
        const auto encoded_sender = sender ? EncodeLiteral(sender) : std::wstring();
        GW_Chat_WriteChatEnc(channel, encoded_message.c_str(), sender ? encoded_sender.c_str() : nullptr, transient);
    }
}
