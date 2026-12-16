#pragma once

// Contracts clang checks at compile time: which thread a function needs (-Wthread-safety) and which pointers can be
// null (the static analyzer's nullability checkers). They are attributes on the C++ wrappers only, never on the
// extern "C" exports, so the ABI is unchanged. Other compilers see nothing. See docs/contracts.md.

#if defined(__clang__)
# define GWCA_CLANG_ATTRIBUTE(x) __attribute__((x))
# define GWCA_NULLABLE _Nullable
// One nullable pointer in a header makes clang want a specifier on every other pointer in that header.
# pragma clang diagnostic ignored "-Wnullability-completeness"
#else
# define GWCA_CLANG_ATTRIBUTE(x)
# define GWCA_NULLABLE
#endif

namespace GW {
    // Roles for -Wthread-safety. Never defined: they only appear inside attributes.
    struct GWCA_CLANG_ATTRIBUTE(capability("role")) ThreadRole {};
    // Held by code on the game thread: game-thread callbacks, Enqueue tasks, UI message and packet callbacks.
    extern ThreadRole game_thread;
    // Held only at the top of a frame (game-thread callbacks, Enqueue tasks), not inside the game's own dispatch.
    extern ThreadRole safe_point;
}

// Call on the game thread: from a game-thread callback, an Enqueue task, or a UI message or packet callback.
#define GWCA_GAME_THREAD GWCA_CLANG_ATTRIBUTE(requires_capability(::GW::game_thread))
// Call at a safe point only: a game-thread callback or an Enqueue task, not from inside a UI message or packet callback.
#define GWCA_SAFE_POINT GWCA_CLANG_ATTRIBUTE(requires_capability(::GW::game_thread, ::GW::safe_point))
