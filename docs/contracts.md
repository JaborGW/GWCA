# Contracts

GWCA's headers say two things the compiler can check, so the commonest crashes in GWCA's history
([crash-history.md](crash-history.md)) are caught when the code is written instead of in a crash dump:

- **Which thread a function needs.** Calling into the game from a render callback, WndProc or a worker thread crashes
  (Gw.exe keeps its game context per thread), or races with the game. Checked by clang's `-Wthread-safety`.
- **Which pointers can be null.** Every getter returns null in some game state: the login screen, loading, observer
  mode, an id that isn't there. Checked by the clang static analyzer.

Both are attributes on the C++ wrappers in `include/` (macros in `GWCA/Utilities/Contracts.h`, which every header gets
through `Export.h`). They compile to nothing on other compilers and change neither the ABI nor any mangled name.

## Threads

| Marker | Means | Who holds it |
|---|---|---|
| `GWCA_GAME_THREAD` | call on the game thread | game-thread callbacks, Enqueue tasks, UI message and packet callbacks |
| `GWCA_SAFE_POINT` | call at the top of a frame only | game-thread callbacks and Enqueue tasks, not the game's own dispatch |

Functions marked `GWCA_GAME_THREAD` are the ones that crashed when called from elsewhere, plus their overloads and
siblings: `ChangeTarget`, `SendDialog`, `Move`, `InteractAgent`, `UseSkill(ByID)`, `MoveItem`, `Travel*`,
`SetActiveQuestId`, `SendUIMessage`, `SendFrameUIMessage`, `Keydown`/`Keyup`/`Keypress`, `AsyncDecodeStr*`, and the
`SendChat*`/`SendWhisper` family (the list lives in `tools/apply_contracts.py`). Functions that move themselves onto
the game thread are deliberately unmarked, in the closed GWCA and gwca_open alike: the `SetPreference` family, `Keypress`'s
key-up, `LoadSkillTemplate`, `WriteChat`/`WriteChatEnc`.

GWCA marks no function `GWCA_SAFE_POINT`: whether a UI message is safe inside another one depends on the message, not on
`SendUIMessage`. It is for your own functions, such as one that rebuilds a dialog (toolbox commit cb902da4b sent
`kDialogBody` from inside the `kSendDialog` hook and tore down the window the game was still processing).

Mark where your code runs, once per entry point:

```cpp
void Module::Update(float) GWCA_SAFE_POINT { ... }                 // a game-thread callback
void OnUIMessage(GW::HookStatus*, GW::UI::UIMessage, void*, void*) GWCA_GAME_THREAD { ... }
GW::GameThread::Enqueue([id]() GWCA_SAFE_POINT { GW::Agents::ChangeTarget(id); });
```

- Overrides don't inherit the marker from the base declaration: each one carries it.
- A lambda's body is checked on its own, so a lambda that calls a marked function carries the marker too (or starts with
  `GW::GameThread::AssertOnGameThread()`). That is what flags the classic bug, a game call in a render callback.
- `AssertOnGameThread()` is for code the analysis can't follow onto the game thread, such as a function pointer
  callback. Define `GWCA_CHECK_GAME_THREAD` to also check it at runtime.
- Capture ids, not game pointers, in deferred work: the agent or item can be gone by the next frame.
- What the analysis can't see: a marked lambda stored in some other `std::function` and called elsewhere.

Turn it on with `-Wthread-safety`; libc++'s `std::mutex` is annotated too, so lock mistakes show up as well. Not
`-Wthread-safety-negative`: it wants an annotation on every function that takes a lock.

## Null

`GWCA_NULLABLE` (clang's `_Nullable`) is on every pointer-returning getter of the C++ API and on `Agent::GetAs*`. The
analyzer then reports any dereference not preceded by a check:

```cpp
GW::GetWorldContext()->experience;                  // reported
if (const auto world = GW::GetWorldContext()) ...   // fine
```

Run it as its own pass (it's slow), with inlining off so each call is checked against its declared contract rather
than the header's inlined body (`ipa=none`); with inlining on, most GWCA getters go unchecked. For one file:

```
clang++ <the file's compile flags> --analyze -Xclang -analyzer-checker=nullability -Xclang -analyzer-config -Xclang ipa=none
```

For a whole build, with the compilation database (not yet run on GWToolboxpp):

```
python <llvm-mingw>/bin/analyze-build --cdb compile_commands.json --output <report dir> \
    --enable-checker nullability --analyzer-config ipa=none
```

The analyzer only knows nullability from function return types, not struct fields: `g->party->player_party->x` isn't
reported past `g`. Reach nested parts through getters (`GetPartyContext()`, `GetPartyInfo()`) rather than field walks.

## Our headers

`include/` is ours: GWCA 4.13.2's headers (MIT) plus the contracts. Everything a consumer binds against stays exactly
upstream's, so code built against `include/` runs on the closed `gwca.dll` as well as on gwca_open: the `extern "C"`
export declarations, `GWCA/Utilities/Version.h` and `GWCA/RuntimeLayout.h`. Anything else may change.

`upstream/` keeps the release's own headers, unchanged, and its pin (`gwca.json`: tag, ABI, asset hashes). It is what the
ABI check compares `include/` with, and the base the next release's changes are merged from.

Taking a new release (its headers are in the release's `GWCA-headers.zip`, or vendored in GWToolboxpp's
`Dependencies/GWCA/include` once it has taken the release):

1. Replace `upstream/include` with the new headers, and `upstream/gwca.json` with the new pin.
2. Apply the same change to `include/`, merged around the contracts:
   `git diff --full-index --relative=upstream/ -- upstream/include | git apply -3`. Resolve any conflict by keeping
   upstream's change plus our marker.
3. `python tools/apply_contracts.py include`: marks new getters and game-thread functions. Read what it prints.
4. `python tools/check_abi.py include upstream/include --diff` should list only the contracts and our three other
   changes (the include in `Export.h`, `AssertOnGameThread` in `GameThreadMgr.h`, the format attribute in `Debug.h`).
   Then build and run the tests: gwca_open's sources may use structs the release changed.

## Tests

| Test | Checks |
|---|---|
| `gwca_header_check` (build target) | every public header compiles with `-Wall -Wextra -Wthread-safety -Werror` |
| `contracts_threads` | `tests/contracts/ThreadRoles.cpp`: the calls `-Wthread-safety` must flag and those it must accept (clang `-verify`) |
| `contracts_nullability` | `tests/contracts/Nullability.cpp`: the same for the analyzer, with crashes from the history |
| `contracts_applied` | `apply_contracts.py --check`: nothing unmarked |
| `abi` | `check_abi.py` against `upstream/include` (`GWCA_UPSTREAM_INCLUDE` to compare with another copy) |

## gwca_open at runtime

- Its own sources build with the contracts and `-Wall -Wextra -Wformat`, libc++'s fast hardening (bounds of `std`
  containers, empty `optional`s), stack canaries and zeroed locals; debug builds trap on null dereferences and
  out-of-bounds array indexing. A broken invariant stops at the bug instead of corrupting memory.
- Each export the API marks `GWCA_GAME_THREAD` notes, once, a call from another thread (OutputDebugString, with both
  thread ids, visible in DebugView): consumers built without `-Wthread-safety` still show up.
- `WriteChatEnc` moves itself onto the game thread, as the closed GWCA does; it used to send the UI message from the
  caller's thread.

## Open questions

- Do the toolbox's `Draw` (the render callback) and `Update` (the game-thread callback) run on the same OS thread?
  If not, even reads from `Draw` race with the game and the reading getters want `GWCA_GAME_THREAD` too. gwca_open's
  off-thread notes answer it the first time a plugin calls a marked export from `Draw`.
- `QueryAltitude` with an invalid plane asserts inside the game (toolbox 2e5db3b76, fixed in the closed DLL). Guarding it
  needs to know what `GamePos::zplane` indexes; `PathingMap::zplane` is `UINT_MAX` for the ground plane.
- Precondition guards (trade state, outpost-only calls, Xunlai access) belong in the exports gwca_open still stubs
  (`Trade::OfferItem`, `PartyMgr::Tick`, `Map::Travel*`), when they are ported.
