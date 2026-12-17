// Item reads, and the client's UseItem behind GWCA's internal kSendUseItem UI message: the closed GWCA raises that
// message from its own hook and only to its own callbacks, so gwca_open hooks UseItem itself for its callbacks.
#include "GWCA_All.h"
#include "Internal.h"
#include "Lookup.h"

namespace {
    using GWCAOpen::Step;

    // UseItem asserts its argument in ItCliApi.cpp ("itemId"; the item table check after it is shared by five item
    // functions). Second anchor, from its caller: UseItem is the first case of a switch on the item's type:
    // `movzx eax, byte [eax+4]; add eax, -8; cmp eax, N; ja; movzx eax, [table]; jmp [table]; push reg; call UseItem`.
    GWCA_LOOKUP(UseItemFunction, Function,
                {.pattern = "ItCliApi.cpp", .step = Step::FunctionStart, .message = "itemId", .range = 0x40},
                {.pattern = "\x0F\xB6\x40\x04\x83\xC0\xF8\x83\xF8\x00\x0F\x87\x00\x00\x00\x00\x0F\xB6\x80\x00\x00\x00\x00\xFF\x24\x85\x00\x00\x00\x00\x00\xE8",
                 .mask = "xxxxxxxxx?xx????xxx????xxx?????x", .offset = 0x1F, .step = Step::NearCall});

    using UseItem_pt = void(__cdecl*)(uint32_t item_id);
    UseItem_pt use_item_trampoline = nullptr;
    GW::HookEntry use_item_entry;

    // Runs after the other kSendUseItem callbacks: uses the item unless one of them blocked it.
    void __cdecl OnUseItemMessage(GW::HookStatus* status, GW::UI::UIMessage, void* wParam, void*, void*)
    {
        if (!status->blocked && use_item_trampoline) {
            use_item_trampoline(static_cast<uint32_t>(reinterpret_cast<uintptr_t>(wParam)));
        }
    }

    GWCA_GAME_THREAD void __cdecl OnUseItem(const uint32_t item_id)
    {
        GW::Hook::EnterHook();
        GW::UI::SendUIMessage(GW::UI::UIMessage::kSendUseItem, reinterpret_cast<void*>(static_cast<uintptr_t>(item_id)));
        GW::Hook::LeaveHook();
    }
}

namespace GWCAOpen {
    bool EnsureUseItemHook()
    {
        static const bool installed = [] {
            void* target = reinterpret_cast<void*>(UseItemFunction.Resolve());
            if (!target || GW::Hook::CreateHook(&target, GW::Hook::HookTarget(reinterpret_cast<uintptr_t>(&OnUseItem)), reinterpret_cast<void**>(&use_item_trampoline)) != 0) {
                return false;
            }
            if (!GWCAOpen::RegisterUIMessage(&use_item_entry, GW::UI::UIMessage::kSendUseItem, OnUseItemMessage, nullptr, 0x1)) {
                return false;
            }
            GW::Hook::EnableHooks(target);
            return true;
        }();
        return installed;
    }
}

namespace GW::Items {
    extern "C" ItemArray* __cdecl GW_Items_GetItemArray() noexcept
    {
        const auto items = GW::GetItemContext();
        return items && items->item_array.valid() ? &items->item_array : nullptr;
    }

    extern "C" Inventory* __cdecl GW_Items_GetInventory() noexcept
    {
        const auto items = GW::GetItemContext();
        return items ? items->inventory : nullptr;
    }

    extern "C" Bag** __cdecl GW_Items_GetBagArray() noexcept
    {
        const auto inventory = GW_Items_GetInventory();
        return inventory ? inventory->bags : nullptr;
    }

    extern "C" Bag* __cdecl GW_Items_GetBag(Constants::Bag bag_id) noexcept
    {
        if (!(bag_id > Constants::Bag::None && bag_id < Constants::Bag::Max)) {
            return nullptr;
        }
        const auto bags = GW_Items_GetBagArray();
        return bags ? bags[static_cast<unsigned>(bag_id)] : nullptr;
    }

    extern "C" Item* __cdecl GW_Items_GetItemById(uint32_t item_id) noexcept
    {
        const auto items = item_id ? GW_Items_GetItemArray() : nullptr;
        return items && item_id < items->size() ? items->at(item_id) : nullptr;
    }

    // Through the client's UseItem, so with our hook in, kSendUseItem callbacks see it like a click.
    extern "C" bool __cdecl GW_Items_UseItem(const Item* item) noexcept
    {
        const auto use = reinterpret_cast<UseItem_pt>(UseItemFunction.Resolve());
        return use && item ? (use(item->item_id), true) : false;
    }
}
