#pragma once

// Every address gwca_open finds in the client is a Lookup: a name, what kind of address it must be, and one or more
// independent anchors that should all lead to it. The managers resolve them lazily; tests/PatternTests.cpp runs every
// registered Lookup against client binaries offline and checks each anchor is unique and that all anchors agree.
//
// Prefer two anchors from different parts of the client (e.g. an assertion inside the function plus a call site), so
// one breaking in a game update still leaves a working lookup and the test says which anchor to fix.

#include <array>
#include <atomic>
#include <cstdint>
#include <vector>

namespace GWCAOpen {
    enum class Kind {
        Function, // start of a function
        Data,     // pointer into .data (a global)
        Code,     // any address inside .text (e.g. an instruction to patch)
        Constant, // pointer into .rdata (a constant table, e.g. skill data)
    };

    enum class Step {
        None,          // the anchor's address (after its offset) is the result
        Deref,         // read the 32-bit absolute address stored at the anchor (e.g. `mov eax, [global]`'s operand)
        NearCall,      // follow the call/jmp at the anchor
        FunctionStart, // scan back from the anchor to the function's `push ebp; mov ebp, esp`
        GlobalLoadBefore, // the global of the nearest `mov eax, [global]; test eax, eax` within `range` bytes before
        GlobalCompareBefore, // the global of the nearest `cmp dword [global], 0` within `range` bytes before
        ObjectLoadBefore, // the object of the nearest `mov ecx, object; call` (a thiscall) within `range` bytes before
    };

    struct Anchor {
        const char* pattern = nullptr;   // byte pattern; or the assertion file when `message` is set
        const char* mask = nullptr;      // 'x' = must match, '?' = any byte; null = all bytes must match
        int offset = 0;                  // added to the match (for assertions: relative to the `mov edx, file`)
        Step step = Step::None;
        const char* message = nullptr;   // assertion message: makes this an assertion anchor
        uint32_t line = 0;               // assertion line, 0 = any
        uint32_t range = 0xFF;           // how far FunctionStart and the ...Before steps scan back
        bool variant = false;            // one of several code shapes across client builds: absent in some is expected
        // Assertions only: keep just the sites where these bytes are found at site + context_offset. Narrows an
        // assertion shared by several functions down to one by its local code shape.
        const char* context = nullptr;
        const char* context_mask = nullptr;
        int context_offset = 0;
        uint32_t count = 1;              // how many places the anchor must match (a patch may apply to several)
    };

    struct Lookup {
        const char* name;
        Kind kind;
        Anchor anchors[3];
        // Optional extra step on the resolved address (e.g. a pointer inside a function the anchors found).
        uintptr_t (*refine)(uintptr_t) = nullptr;
        // The refine step checks the client's data against the headers' layouts, so it fails on clients older than
        // the headers: the pattern tests report that as "older layout", not as a broken lookup.
        bool layout_checked = false;

        uintptr_t Resolve() const;               // first anchor that resolves, refined, or 0; cached after success
        mutable std::atomic<uintptr_t> cached{0};
    };

    // Resolves one anchor without the refine step.
    uintptr_t ResolveAnchor(const Anchor& anchor);
    // How many places in the client the anchor's pattern (or assertion) matches.
    size_t CountAnchor(const Anchor& anchor);
    // Every place an assertion anchor matches, with its offset applied (no step): for patches applied at each.
    std::vector<uintptr_t> AnchorSites(const Anchor& anchor);
    // Whether an address is plausibly the start of a function (prologue, or code that follows padding/a return).
    bool IsFunctionStart(uintptr_t address);
    // The 32-bit absolute address stored at a code address, relocated to the loaded module.
    uintptr_t ReadAbsolute(uintptr_t code_address);

    std::vector<const Lookup*>& Registry();

    struct Register {
        explicit Register(const Lookup& lookup) { Registry().push_back(&lookup); }
    };
}

// Defines and registers a lookup: GWCA_LOOKUP(MoveTo, Function, {anchor}, {anchor});
#define GWCA_LOOKUP(id, kind, ...) \
    const ::GWCAOpen::Lookup id{#id, ::GWCAOpen::Kind::kind, {__VA_ARGS__}}; \
    static const ::GWCAOpen::Register id##_registration{id}
#define GWCA_LOOKUP_REFINED(id, kind, refine, ...) \
    const ::GWCAOpen::Lookup id{#id, ::GWCAOpen::Kind::kind, {__VA_ARGS__}, refine}; \
    static const ::GWCAOpen::Register id##_registration{id}
#define GWCA_LOOKUP_LAYOUT_CHECKED(id, kind, refine, ...) \
    const ::GWCAOpen::Lookup id{#id, ::GWCAOpen::Kind::kind, {__VA_ARGS__}, refine, true}; \
    static const ::GWCAOpen::Register id##_registration{id}
