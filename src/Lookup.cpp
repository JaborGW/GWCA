#include "GWCA_All.h"
#include "Internal.h"
#include "Lookup.h"

#include <cstring>

namespace GWCAOpen {
    std::vector<const Lookup*>& Registry()
    {
        static std::vector<const Lookup*> lookups;
        return lookups;
    }

    uintptr_t ReadAbsolute(const uintptr_t code_address)
    {
        const auto bytes = FileBytes(code_address, 4);
        if (!bytes) {
            return 0;
        }
        uint32_t encoded;
        memcpy(&encoded, bytes, 4);
        return Relocate(encoded);
    }

    bool IsFunctionStart(const uintptr_t address)
    {
        const auto bytes = FileBytes(address, 3);
        if (!bytes || !GW::Scanner::IsValidPtr(address, GW::Section_TEXT)) {
            return false;
        }
        if (bytes[0] == 0x55 && ((bytes[1] == 0x8B && bytes[2] == 0xEC) || (bytes[1] == 0x89 && bytes[2] == 0xE5))) {
            return true;
        }
        // Functions without a frame pointer: accept code that directly follows alignment padding or a return.
        const auto before = FileBytes(address - 1, 1);
        return before && (*before == 0xCC || *before == 0xC3 || *before == 0x90);
    }

    std::vector<uintptr_t> FilteredAssertionSites(const Anchor& anchor)
    {
        auto sites = AssertionSites(anchor.pattern, anchor.message, anchor.line);
        if (anchor.context) {
            std::erase_if(sites, [&anchor](const uintptr_t site) { return !MatchesAt(site + anchor.context_offset, anchor.context, anchor.context_mask); });
        }
        return sites;
    }

    uintptr_t ResolveAnchor(const Anchor& anchor)
    {
        if (!anchor.pattern) {
            return 0;
        }
        // An anchor that matches more (or fewer) places than declared resolves to nothing: taking the first match
        // hooked the wrong function when an update added a second one (SendUIMessage, builds 38219-38291).
        uintptr_t found = 0;
        if (anchor.message) {
            const auto sites = FilteredAssertionSites(anchor);
            found = sites.size() == anchor.count ? sites.front() : 0;
        }
        else if (CountMatches(anchor.pattern, anchor.mask, GW::Section_TEXT) == anchor.count) {
            found = GW::Scanner::Find(anchor.pattern, anchor.mask, 0, GW::Section_TEXT);
        }
        if (!found) {
            return 0;
        }
        found += anchor.offset;
        switch (anchor.step) {
            case Step::None:
                return found;
            case Step::Deref:
                return ReadAbsolute(found);
            case Step::NearCall:
                return GW::Scanner::FunctionFromNearCall(found, true);
            case Step::FunctionStart:
                return GW::Scanner::ToFunctionStart(found, anchor.range);
            case Step::GlobalLoadBefore: {
                const auto load = GW::Scanner::FindInRange("\xA1\x00\x00\x00\x00\x85\xC0", "x????xx", 0, found, found - anchor.range);
                return load ? ReadAbsolute(load + 1) : 0;
            }
            case Step::GlobalCompareBefore: {
                const auto compare = GW::Scanner::FindInRange("\x83\x3D\x00\x00\x00\x00\x00", "xx????x", 0, found, found - anchor.range);
                return compare ? ReadAbsolute(compare + 2) : 0;
            }
            case Step::ObjectLoadBefore: {
                const auto load = GW::Scanner::FindInRange("\xB9\x00\x00\x00\x00\xE8", "x????x", 0, found, found - anchor.range);
                return load ? ReadAbsolute(load + 1) : 0;
            }
        }
        return 0;
    }

    std::vector<uintptr_t> AnchorSites(const Anchor& anchor)
    {
        auto sites = anchor.pattern && anchor.message ? FilteredAssertionSites(anchor) : std::vector<uintptr_t>{};
        for (auto& site : sites) {
            site += anchor.offset;
        }
        return sites;
    }

    size_t CountAnchor(const Anchor& anchor)
    {
        if (!anchor.pattern) {
            return 0;
        }
        if (anchor.message) {
            return FilteredAssertionSites(anchor).size();
        }
        return CountMatches(anchor.pattern, anchor.mask, GW::Section_TEXT);
    }

    uintptr_t Lookup::Resolve() const
    {
        if (const auto known = cached.load(std::memory_order_acquire)) {
            return known;
        }
        for (const auto& anchor : anchors) {
            auto address = ResolveAnchor(anchor);
            if (address && refine) {
                address = refine(address);
            }
            if (address) {
                cached.store(address, std::memory_order_release);
                return address;
            }
        }
        return 0;
    }
}
