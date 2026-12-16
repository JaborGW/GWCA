# What eleven years of crash fixes say about GWCA

A survey of the bugs actually fixed in GWCA and GWToolbox++, from July 2015 to December 2026. The question is which
classes of bugs recur, and which of them the compiler could catch.

## Summary

- **445 distinct bugs**, from 572 candidate commits. 131 commits turned out not to be fixes, 13 fixed more than one
  bug, and 10 bugs were fixed twice (a GWCA fix plus the toolbox's submodule bump, or a cherry-pick).
  **244 of the 445 sit at the game boundary**: they involve game memory, a game function or a GWCA hook. The other 201
  are toolbox-only (ImGui, settings, files, D3D resources, its own threads).
- **Wrong-thread calls are real but not the biggest class:** 23 bugs. Add 14 bugs of the same kind, "called from the
  wrong place": a game call from inside a game callback, or a queue changed while it was being run. Together that is
  37, or 15% of the game-boundary bugs. One compile-time mechanism covers both, and it works with the toolbox's
  compiler today (prototyped below).
- **The biggest class by far is unchecked game state: 90 bugs (37%).** In 59 of them a getter that can return null
  (`GetWorldContext()`, `GetPartyInfo()`, `GetMapInfo()`, `GetActiveQuest()`, `GetChatLog()`...) was dereferenced in a
  game state where it is null: login screen, character select, loading, observer mode, cinematics. The other 31 are
  unchecked ids and indexes into game arrays. This class appears in every era (27, 16, 20, 16 and 11 bugs per period)
  and has never trended to zero.
- Next come **encoded strings** (26), **hook and callback lifetime** (25) and **game preconditions** (22: calls the
  game rejects in the current state, such as offering a trade item with no trade open). Both of those have grown
  since 2021.
- **What users see most is different:** 58 of 269 crash issues on GitHub are startup crashes after a client update,
  where a scan or an id broke. The compiler can't help there. Fail-soft lookups and the offline pattern tests (both
  already in gwca_open) are the answer.

## Method and caveats

- Sources: GWCA `master` plus its fork branches (open-source history, 2015-10 to 2025-12), and GWToolboxpp
  `open-gwca` (2015-07 to 2026-12, which includes GWCA bumps and, in 2026, the vendored GWCA). The GitHub issue
  tracker (269 issues mentioning "crash") was used as a cross-check.
- Commits were selected by keywords in the full message (crash, freeze, hang, null, race, thread, enqueue, stale,
  overflow, out of range, use-after-free and others). **Fixes whose message mentions none of these are missed.**
- Each commit's diff was read and classified (by six parallel agents with one shared brief, then reviewed and
  re-bucketed by hand for the game-facing classes). Confidence: 187 high, 170 medium, 88 low. Terse "fixed potential
  crash" commits and GWCA binary-only bumps (2025 and later) are the low ones. GWCA fixes made inside the closed 4.x
  DLL are invisible: only the toolbox's description of them remains.
- The counts are approximate. The ranking is robust; ±3 on any single class is not significant.

## The numbers

Distinct bugs per class and period (2015-17 / 2018-20 / 2021-23 / 2024-25 / 2026):

| Class | Total | 15-17 | 18-20 | 21-23 | 24-25 | 2026 | Compile-time lever |
|---|---:|---:|---:|---:|---:|---:|---|
| **Game boundary** | **244** | | | | | | |
| Nullable game state dereferenced | 59 | 18 | 9 | 15 | 9 | 8 | `_Nullable` getters + analyzer (prototyped) |
| Unchecked index/id into game data | 31 | 9 | 7 | 5 | 7 | 3 | checked accessors, strong id types |
| Encoded-string misuse | 26 | 2 | 0 | 7 | 13 | 4 | an `EncString` type, a decode handle |
| Hook/callback/patch lifetime | 25 | 6 | 3 | 5 | 9 | 2 | RAII registrations |
| Called off the game thread | 23 | 3 | 6 | 3 | 11 | 0 | thread role (prototyped) |
| Game precondition violated | 22 | 1 | 2 | 3 | 10 | 6 | guards inside GWCA, `[[nodiscard]]` status |
| Called from inside a game callback / queue reentrancy | 14 | 1 | 6 | 2 | 5 | 0 | safe-point role (prototyped) |
| Stale game pointer | 13 | 1 | 2 | 2 | 3 | 5 | ids in deferred work, not pointers |
| Id/enum/layout drift after a client update | 11 | 3 | 2 | 0 | 6 | 0 | typed UI-message payloads |
| Scan broken by a client update | 8 | 1 | 0 | 1 | 5 | 1 | none (runtime: fail soft, pattern tests) |
| Wrong game type (frame/agent casts) | 7 | 0 | 3 | 0 | 2 | 2 | checked downcasts |
| DLL boundary / version mismatch | 5 | 0 | 0 | 2 | 1 | 2 | C ABI (done in 4.x) |
| **Toolbox only** | **201** | | | | | | |
| Toolbox logic | 87 | 10 | 13 | 17 | 19 | 28 | |
| Toolbox bounds | 26 | 2 | 7 | 8 | 4 | 5 | |
| Toolbox threads (races, threads outliving the DLL) | 19 | 3 | 2 | 2 | 6 | 6 | |
| Toolbox C strings, buffers, printf | 19 | 1 | 4 | 6 | 2 | 6 | |
| Toolbox init/shutdown order | 18 | 1 | 2 | 9 | 3 | 3 | |
| D3D resources released after the device | 10 | 1 | 2 | 2 | 0 | 5 | |
| Heavy work freezing the game/render thread | 4 | 0 | 1 | 0 | 0 | 3 | negative thread role (prototyped) |
| Cause not visible in the diff | 18 | 6 | 0 | 2 | 7 | 3 | |
| **All** | **445** | 69 | 71 | 91 | 122 | 92 | |

## Threading: what the code and the client say

**Gw.exe keeps its game context per thread.** The client's context getter (`0x47F6D0` in `test-data/Gw.exe`, with 1,101
direct callers) reads a TLS slot:

```
mov ecx, [0xC135C8]    ; TLS index
mov eax, fs:[2Ch]      ; this thread's TLS array
mov eax, [eax+ecx*4]
mov eax, [eax+8]       ; the current GameContext
```

The context constructor and destructor swap this slot in and out around their 24 sub-context constructors. GWCA's own
`GetGameContext()` instead reads a global pointer. That explains why wrong-thread bugs "don't always crash":

- **GWCA data reads work from any thread.** They are racy, but usually harmless.
- **Calls into game code don't.** A game function that reaches the context on a thread without that slot (any toolbox
  worker, websocket or std::thread) dereferences null: deterministically, whenever that code path is hit. For example,
  `SendAgentDialog` (`0x814680`) calls the getter first and reads `context->world->playerControlledChar`. The offsets
  `2Ch` and `680h` match GWCA's `GameContext` and `WorldContext` headers, which also confirms that the slot holds the
  GameContext itself.

**The D3D layer has one owner thread.** `Dx9Ddi.cpp` (and the GLES backend) records the first thread that calls into it
and asserts `s_threadId == threadId` on every later call.

**Open question: do GWCA's render callback (toolbox `Draw`) and its frame callback (toolbox `Update`) run on the same
OS thread?** I couldn't settle this statically. The plugin port found that dialog sends crash from `Draw` and work from
the game thread, but that is consistent with both answers. It is a five-minute test: log `GetCurrentThreadId()` once
from each callback. The answer decides the scope of the problem:

- **Same thread:** `Draw` is merely not a safe point, and its pervasive reads (the minimap reads agent arrays every
  frame) are fine.
- **Different threads:** every one of those reads is a data race, and the role below should cover reads too.

**`GameThread::Enqueue` has been used for two different jobs:**

- Moving a call **onto** the game thread: hotkeys from WndProc, buttons in `Draw`, worker threads.
- Deferring a call **out of** a game callback to the next frame. For example, cb902da4b, 26c34a5a1 and 3f01376b7:
  reloading the dialog inside the `kSendDialog` hook tore the window down while the game was still processing the
  click. Similarly, 67a969078 deferred `SetPreference` out of a chat-command handler. Chat commands run inside GWCA's
  `kSendChatMessage` UI-message callback: on the game thread when typed, on the caller's thread when a hotkey sends
  them through `GW::Chat::SendChat`.

So "is on the game thread" is not the right rule. **"Is at a safe point in the frame" is.** UI-message and StoC
callbacks run on the game thread but are not safe points.

**GWCA's own rule has flip-flopped:**

- 2017: internal `Enqueue` calls were removed from GWCA (c2e8bd5, 6a075f3). Enqueue was then re-added to
  `UseSkill` (8573b8d) and removed again the same day (f1f2a83).
- 2019: GameThread wrapping was reverted for `EmulatePacket` (b0f0c33) and removed from `SendChat` paths in the toolbox
  (55934f23f).
- 2023: enqueueing was added inside `SetPreference` (ee662e9).

In open-source GWCA's last state, only a handful of functions marshal themselves onto the game thread (`Keypress`, the
`SetPreference` family, `LoadSkillbar`, `ForceRedrawChatLog`). About 165 other call sites into game functions run on
whatever thread called them. gwca_open has two (key-up and skill-template loading).

The one runtime check in the toolbox's history went the same way. The minimap's
`ASSERT(GW::Render::GetIsInRenderLoop() || GW::GameThread::IsInGameThread())` fired from some third context and was
commented out ("we're doing the heavy stuff in a gamethread anyway", 9c6551805). Any rule needs to be precise and
checked mechanically, or it drifts again.

The fix itself has a failure mode too. Moving a call into `Enqueue` turns it into deferred work, and deferred work that
captures by reference or captures game pointers breaks a frame later. e98363a34 introduced a dangling by-reference
capture (fixed in 266d7df3a); 2d2f6c6d0, 5149108c5 and 35aa39fdc have the same shape.

## Compile-time levers, prototyped

The toolbox now builds with clang only (llvm-mingw). All prototypes below were compiled with its toolchain
(clang 22.1.8, `--target=i686-w64-mingw32`). The sources are in the scratchpad; the patterns are shown here.

### 1. Thread roles with clang's thread-safety analysis (`-Wthread-safety`)

Declare two capabilities and annotate the C++ inline wrappers in the GWCA headers. Callers' code doesn't change:

```cpp
namespace GW {
    struct __attribute__((capability("role"))) Role { const Role& operator!() const { return *this; } };
    extern Role game_thread;   // any code on the game thread, including UI/StoC hooks
    extern Role safe_point;    // frame callbacks and Enqueue tasks only
    namespace GameThread { void AssertOnGameThread() __attribute__((assert_capability(game_thread))); }
    namespace Agents     { bool ChangeTarget(AgentID) REQUIRES(game_thread); }
    namespace UI         { void SendDialog(uint32_t) REQUIRES(safe_point); }
}
```

What the compiler reported:

| Code | Result |
|---|---|
| `ChangeTarget` called in `Draw` or WndProc | **warning** |
| Unannotated lambda passed to `Enqueue` that calls `ChangeTarget` | **warning**: the lambda must say where it runs |
| `Enqueue([]() REQUIRES(GW::game_thread, GW::safe_point) { ... })` | ok |
| Toolbox helper `REQUIRES(game_thread)` called from WndProc | **warning**: propagates through toolbox code |
| `SendDialog` from inside a UI-message hook (`REQUIRES(game_thread)` only) | **warning**: this is the cb902da4b bug |
| Disk/network function `REQUIRES(!game_thread)` called from game-thread code | **warning** (`-Wthread-safety-negative`), covers the freeze class |

Notes:

- **Cost:** zero runtime cost and no ABI change.
- **Rollout:** start with warnings on, not `-Werror`, and annotate toolbox entry points (`Update`, UI/StoC callbacks)
  once. The warnings then walk outward, one call level at a time.
- **Limits:**
  - The analysis only tracks a role through declarations and annotated lambdas. Handing an annotated lambda to any
    `std::function` sink other than `Enqueue` (a worker queue, say) silently drops it.
  - Plugins built without the flag get nothing.
- **Pair it with a debug-only runtime check** in `AssertOnGameThread()` and at GWCA entry points. gwca_open already
  records the real game thread id, which the old global-bool `IsInGameThread()` didn't.

### 2. Nullable getters with clang's static analyzer

Mark every GWCA getter that can return null as `_Nullable`, then run `clang --analyze` with the `nullability` checkers
(as a separate analysis pass, not on every build):

| Code | Result |
|---|---|
| `return GW::GetWorldContext()->experience;` (6ddf5d5d1) | **"Nullable pointer is dereferenced"** |
| `auto info = GW::GetPartyInfo(); return info->party_id;` (74b441379) | **reported** |
| The same with `info ? info->party_id : 0` | ok |
| `g->party->player_party->party_id` through `_Nullable` **struct fields** | **not reported** |

The last row matters: the analyzer only treats getter results as nullable, not fields. Context chains need to go
through annotated getters (`GetPartyContext()`, `GetPlayerParty()`) rather than raw member walks. Many historic bugs
were exactly such walks (a135051f5, 3477db63a, 1e3caae, a1ace4d8d).

### 3. Not prototyped, but direct from the data

- **RAII registrations** for `HookEntry`, UI/StoC callbacks, frame hooks and memory patches. They unregister in the
  destructor, and GWCA refuses to unload while registrations from a module remain. 25 bugs, most of them "forgot to
  remove" or "removed in the wrong order".
- **GWCA-side precondition guards** returning a `[[nodiscard]]` status. This is what the actual fixes did:
  `CanAccessXunlaiChest`, trade-state checks in `OfferItem`, `SetReadyStatus` outside outposts. A type can't prove
  "a trade is open", because server packets change that between frames. So these stay runtime guards, owned by GWCA
  so that every caller gets them.
- **An `EncString` type** that can't be built from arbitrary `wchar_t*`: validated construction, a builder for
  appending, `UInt32ToEncStr` returning a value instead of filling a caller's buffer. Plus an async-decode **handle**
  that owns or cancels its callback (fe8a900b3, a336e4922, 4de0f1047 were callbacks outliving their owner).
- **Typed UI messages:** a trait from message to payload type (`SendUIMessage<kMoveItem>(MoveItemPayload{...})`), and
  no integer casts to `UIMessage` (0faa11868, 5fbea8d01). Also **typed frame lookups** that check the frame's class
  before casting (53cc09ee6, the majority of 8.29's crash dumps; 2b090047f).
- **Ids, not pointers, in deferred work.** `Enqueue` lambdas capturing `Agent*`, `Item*` or `Quest*` were behind most
  of the stale-pointer bugs (c5a4ef3a2, 647dc3746, d37f57048, 85704d3ed). The 4.x native `Enqueue` (function pointer
  plus `void*` context) already makes captures explicit. The lambda adapter in `GWCA/stdlib` brings implicit ones back.

## What I'd fix first

1. **Run the thread-id experiment.** It decides whether reads from `Draw` are in scope.
2. **Thread and safe-point roles in the GWCA headers.** The original idea; it covers 37 bugs plus the freezes. The
   prototype works on the real toolchain. Start with the ~30 mutating calls that appear in the history (`ChangeTarget`,
   `UseSkill`, `SendChat`, `SendUIMessage`, `SetPreference`, `SetActiveQuestId`, `Keypress`, `AsyncDecodeStr`,
   `SendDialog`, `MoveItem`...).
3. **`_Nullable` on every getter that can return null, plus an analyzer pass in CI.** This is the largest class, and
   it never went away.
4. **RAII registrations** (25 bugs, mostly mechanical).
5. **Precondition guards inside GWCA** (22 bugs, and rising).
6. **`EncString` and typed UI messages / frames** (26 + 11 + 7 bugs).

**Status (2026-12-16):** 2 and 3 are in GWCA's headers, with tests; see [contracts.md](contracts.md). Two findings
changed them on the way:
- `SetPreference`, `Keypress`'s key-up, `LoadSkillTemplate` and `WriteChat` move themselves onto the game thread
  (the closed GWCA too), so they stay unmarked.
- Negative roles (for the freezes) need an annotation on every lock, so they were dropped.

For 1, gwca_open's off-thread notes answer it once a plugin calls a marked export from `Draw`.

Scan breakage after client updates causes most user-visible crashes but can't be fixed at compile time. gwca_open's
fail-soft lookups and offline pattern tests already address it.

## Appendix B: GitHub crash issues by theme

269 issues on gwdevhub/GWToolboxpp mention "crash" (261 closed), most of them from 2024-2026. Rough keyword themes from
the titles (overlapping; 85 titles matched none):

| Theme | Issues |
|---|---:|
| Startup / right after a GW client update | 58 |
| Map change, travel, loading, cinematics | 35 |
| UI windows, minimap, markers | 34 |
| Hotkeys, chat commands | 33 |
| Merchant, trade, items, storage, armory | 28 |
| Builds, skills, heroes | 26 |
| Dialogs, NPCs, quests | 22 |
| Closing GW or the toolbox | 12 |

## Appendix A: every bug, by class

Format: date, repo (GWCA or TB = GWToolboxpp), commit, game API involved, what went wrong, and the fix. Entries not
marked are high confidence.

### Nullable game state dereferenced (context, frame or object absent in this game state) (59)

- 2015-08-22 TB `cba861df0` `GetAgentArray/GetPlayer/GetTarget`: Added exceptions and validity checks around agent/effect arrays that were empty/invalid while loading. **Fix:** Throw API_EXCEPTION on invalid arrays, check IsValid, catch in Pcons. *(medium confidence)*
- 2015-09-05 TB `11c51c294` `GetBagArray, bag->Items, GetPlayer()`: Bag array / item array null during zoning; player agent checked before id. **Fix:** Null/IsValid checks and loading check.
- 2015-09-13 TB `6c15ec807` `GetPlayer/GetTarget`: Crashes in agent array access hidden with __try/__except instead of fixing cause. **Fix:** Wrapped in SEH. *(low confidence)*
- 2015-09-13 TB `a135051f5` `GetPartySize ReadPtrChain`: Pointer chain to party sizes null during load. **Fix:** Null check on each chain read.
- 2015-09-17 TB `7549979c0` `API calls on char select`: Windows/pcons queried game state that doesn't exist on char select screen. **Fix:** Guarded updates; initial UI text empty. *(medium confidence)*
- 2015-09-29 TB `01dcd7a29` `Chat::SendChat`: Queued build messages sent during loading screen / no player. **Fix:** Check instance type != Loading and GetPlayer before sending.
- 2015-10-02 TB `c043de058` `Map->GetInstanceType, travel packet`: Pcon toggle handler ran game logic during loading; also travel packet unk param value 1 broke travel in group. **Fix:** Ignore click when Loading; unk back to 0.
- 2016-01-03 GWCA `7982e89` `GSObjectPtr / StoC handler array`: Duplicate of ea648ab. **Fix:** Same. (same bug as `ea648ab`) *(medium confidence)*
- 2016-01-03 GWCA `ea648ab` `GSObjectPtr / StoC handler array`: StoC handler array fetched via game-state-dependent ptr chain that doesn't exist on login screen; replaced with pattern-scanned static chain. **Fix:** Scan for the object chain from static memory instead. *(medium confidence)*
- 2016-01-18 TB `6c45dcba3` `GetPartyMemberArray`: GetPartyMemberArray returned a copy of the array read from a ptr chain that is null while loading, so dereferencing crashed. **Fix:** GWCA bump: GetPartyMemberArray returns pointer, callers null-check it.
- 2016-01-25 TB `1725d44fb` `GW::Agents().GetAgentArray, GetPlayer`: Per-frame code ran when instance type wasn't Loading but agent array/player did not exist (char select). **Fix:** Added GetAgentArray().valid() && GetPlayer()!=nullptr guard.
- 2016-01-25 GWCA `b2dc7b1` `ChatTemplate::template_name`: template_name null deref in opentemplate hook. **Fix:** Added null check.
- 2016-07-19 TB `ba35b9e40` `GetNPCByID, GetNPCArray, GetPathingMap`: NPC array and pathing map are invalid before map load; indexing npcs[PlayerNumber] unchecked. **Fix:** Check npcs.valid() and IsMapLoaded() before use.
- 2017-01-21 TB `b941bec61` `agent/map data`: Clicking minimap while no map loaded used game data that does not exist. **Fix:** Guarded ping handling by game state (message: fixed bug clicking minimap position during load and char select). *(low confidence)*
- 2017-03-11 GWCA `1e3caae` `GameContext->party->partyinfo->heroes`: Chain of context pointers dereferenced without null checks. **Fix:** Added null checks.
- 2017-03-15 TB `59dac8a2b` `UpdateSkillbarBonds, GetInstanceType`: Skillbar bonds updated every frame regardless of instance type, incl. loading. **Fix:** Gate UpdateSkillbarBonds by instance type and only once per explorable. *(medium confidence)*
- 2017-03-24 GWCA `e3141e8` `ChatTemplate*`: Hook dereferenced null info/template fields. **Fix:** Added null checks.
- 2017-09-14 GWCA `22f4fa2` `ChatBuffer*`: ChatBuffer pointer null (not yet created) deref. **Fix:** Added null checks.
- 2017-11-14 GWCA `c17ed47` `AgentContext GadgetData[].GadgetIds->NameString`: Gadget agents without GadgetIds/NameString (null) crashed in GetAgentName. **Fix:** Null-check GadgetIds, fallback to GadgetInfo name.
- 2018-05-22 GWCA `1ceb5db` `GetFriend(account, playing)`: wcsncmp called with NULL account or playing string. **Fix:** Null-check each argument before comparing.
- 2018-06-15 TB `3477db63a` `GameContext::instance()->party->playerparty`: party ctx / playerparty null (loading). **Fix:** Null-checked accessor lambda.
- 2018-09-26 TB `80d6e1790` `mod pointer (GW item modifier)`: Item modifier lookup returned null and was dereferenced. **Fix:** if (mod == nullptr) return 5. *(medium confidence)*
- 2019-07-09 TB `649e4b22f` `StoC SpeechBubble packet, current_party->players`: Packet message/agent_id null and party players array invalid were used. **Fix:** Added null/valid checks. *(medium confidence)*
- 2020-05-22 TB `dfab081b5` `GetAgentByID, GetAgentEncName, EmulatePacket AgentName`: Agent looked up by id then name dereferenced without checks; rewrite with validated lookups. **Fix:** Added SetAgentName with null/enc name checks. *(low confidence)*
- 2020-05-31 TB `456c66f6c` `objective list`: Objective pointer null when iterating. **Fix:** obj && !obj->IsStarted(). *(medium confidence)*
- 2020-06-21 TB `f15682ce8` `world->titles`: titles array smaller than index of alcohol title. **Fix:** size < 8 check.
- 2020-11-08 TB `8e112c910` `GW::Agents::GetTarget`: GetTarget returns null; ->GetIsLivingType() dereferenced. **Fix:** Added null check.
- 2020-12-18 TB `b5af1efa6` `GetCurrentObjectiveSet`: Current objective set null. **Fix:** Null check.
- 2021-05-07 GWCA `d3e2a86` `GetChatWindowContext / OnPrintChat`: Chat window context null during map load but passed to OnPrintChat. **Fix:** Skip if context null.
- 2021-05-10 TB `3af156c08` `StoC game_server_handler (gs_codec->handlers)`: Handler array was copied by value from gs_codec at init, but gs_codec isn't present at login screen; indexing used stale/empty array. Also FriendList status arrays too small (BOUNDS). **Fix:** Made it a pointer, null checks, lazy InitStoC, bounds via at(); status color array enlarged to 5.
- 2021-05-13 TB `3728959ec` `GetObservableAgentById / observer session`: Observer module used observable agent/party lookups without proper null check / session init (crash on caster check); also leaks. **Fix:** Always call InitializeObserverSession and null-check observable agent/party before use. *(low confidence)*
- 2021-10-28 GWCA `3031446` `Chat::GetChatLog()`: Chat log buffer null dereferenced. **Fix:** Null checks on log.
- 2021-11-07 TB `c70d1657f` `GW::Chat::GetChatLog()`: log pointer from GetChatLog dereferenced when null. **Fix:** Added null check on log.
- 2022-08-11 TB `6ee5893e2` `GWCA GameThread mutex (GWCA bump)`: GWCA GameThread functions accessed before mutex/hook initialised (out of game); gwca bump added initialised guards. **Fix:** GWCA bump "Don't access GameThread functions before mutex is initialised". *(medium confidence)*
- 2022-08-19 TB `7d09bb094` `item_info_ id; enc_string`: null enc_string passed to wcslen and null item deref for id; fixed. **Fix:** Null-check enc_string and drop item->item_id deref. *(medium confidence)*
- 2022-08-24 TB `9e31d04ca` `GW::Effects lookup`: Effect pointer lookup returned null (effect already removed) and was dereferenced. **Fix:** Added null check. *(medium confidence)*
- 2022-09-14 TB `04d469a7f` `GW::Render gwdx_ptr / viewport`: Modules calling GWCA render functions (viewport coords) before gwdx_ptr set, which only occurs after first render loop iteration. **Fix:** Delay Initialize until first render callback via StartGWToolbox.
- 2022-09-21 TB `6e3b05387` `GW::GameContext::instance()->character/party, CharContext, PartyConte…`: GameContext instance and ->character/->party dereferenced unchecked when context is null. **Fix:** Use CharContext::instance()/PartyContext::instance() with null checks.
- 2022-09-24 TB `eb85685a3` `GW::MemoryMgr::GetGWWindowHandle`: RegisterRawInputDevices used null hwnd target at initialise (also per-event new[] in WM_INPUT). **Fix:** CursorFixInitialise returns false if hwnd null and retried later.
- 2023-01-02 TB `5c602e11c` `friend status change event (old_state)`: ASSERT(old_state) fired when friend status event arrived with no previous state (friend just added). **Fix:** Replaced assert with early return. *(medium confidence)*
- 2023-01-13 TB `ec7f3f83d` `party member / agent name lookup`: Party member / agent name lookups returned null while game hadn't populated data and were dereferenced. **Fix:** Null checks returning early.
- 2023-08-10 TB `f04e0ee16` `GW::Agents::GetCharacter() / AgentUpdateState packet`: GetCharacter() null (not loaded) dereferenced in agent state packet handler. **Fix:** Early out on null packet/character and disabled options. *(medium confidence)*
- 2023-10-22 TB `a1ace4d8d` `GW::GetPartyContext()->player_party`: partyContext and player_party dereferenced unchecked. **Fix:** Use GW::PartyMgr::GetPartyInfo() with null check.
- 2024-04-26 TB `c02a36942` `GW::QuestMgr::GetActiveQuest/GetQuest`: GetActiveQuest() returned null and was dereferenced; GetQuest(id) result also dereferenced unchecked. **Fix:** Null-checked active_quest and quest pointer.
- 2024-08-17 TB `9e2abc8ad` `GW::Map::GetMapInfo()->campaign`: GetMapInfo() returned null and was dereferenced. **Fix:** Null check, return MapID::None.
- 2024-09-03 TB `e630cb014` `GW::AccountMgr::GetAvailableChars, GetAccountEmail`: RefreshAccountCharacters ran at settings load, possibly while HoM achievements still loading / before login-screen char list valid, deleting entries in use. **Fix:** Made refresh deferred to Update and only proceed when email available and no character is loading. *(low confidence)*
- 2024-09-21 TB `6337033a7` `GW::GetCharContext()->player_name`: InstanceLoadInfo callback dereferenced GetCharContext() without null check. **Fix:** Treat null char context as reason to StopObjectives. *(medium confidence)*
- 2025-03-30 TB `c448b1bd7` `GW::Agents::GetControlledCharacter`: Hotkey code assumed a controlled character existed even when isLoading() was false-ish (loading/transition), then dereferenced null. **Fix:** Add GetControlledCharacter() non-null check to CanUse. *(medium confidence)*
- 2025-06-28 TB `0f6572acc` `GW::GetGameplayContext()`: gameplay_context was dereferenced without null check when mission map frame existed. **Fix:** Added gameplay_context to the null/visibility guard.
- 2025-07-20 TB `c71b6cb24` `GW::UI compass frame IsVisible`: ASSERT(compass->IsVisible()) fired because the compass frame is hidden during cinematics. **Fix:** Removed the assertion. *(medium confidence)*
- 2025-10-17 TB `74b441379` `GW::PartyMgr::GetPartyInfo()->party_id`: GetPartyInfo() returns null in observer mode and was dereferenced. **Fix:** Fetch into local, break if null.
- 2025-12-21 TB `8cd14b965` `GW::Map::GetMapInfo, GetMapWorldMapBounds, GetMapContext()->path->sta…`: Map cache key used world-map bounds from GetMapInfo of a map not yet loaded; map context/path data null during transition. **Fix:** Check GetIsMapLoaded and mc->path->staticData, key by map_id/size. *(medium confidence)*
- 2026-04-18 TB `46812695d` `mission_map_context`: mission_map_context null. **Fix:** Added null check.
- 2026-05-04 TB `3bd9e3363` `GW::LoginMgr::SelectCharacterToPlay`: Select-character called before character select ready. **Fix:** Poll in Update with IsCharSelectReady check and timeout.
- 2026-05-20 TB `fa71f1fee` `mission_map_frame->position.GetContentTopLeft`: Mission map frame position not finite/ready and frame accessed in Draw (render thread) each frame; moved to Update with ready flag. **Fix:** mission_map_ready gate, isfinite check, frame hooking moved out of Draw. *(low confidence)*
- 2026-05-27 TB `ec4ac4d29` `compass frame context`: Frame context null. **Fix:** Null check.
- 2026-06-12 TB `42a90888b` `GW::UI frames (AgentCommander), kShowHeroPanel`: Post-hook ran before the AgentCommander frame existed; one-frame Enqueue deferral still too early so restore touched a missing frame. **Fix:** Record show time and retry restore from Update until frame exists, up to 200ms. *(medium confidence)*
- 2026-07-01 TB `e92c141a2` `client Gw.dat handle`: Texture request raced ahead of client opening dat; failure latched via call_once permanently. **Fix:** Always map client's handle and retry EnsureLoaded each call. *(medium confidence)*
- 2026-07-04 TB `6ddf5d5d1` `GW::GetWorldContext()->experience`: GetWorldContext() dereferenced without null check. **Fix:** Null check and return false.
- 2026-07-21 TB `08cb331f6` `GW::UI::GetFrameContext, CharSelectorContext->chars`: Selector frame/context/chars vector used without visibility/null/size validation; off-by-one target_idx>len and chars.size()-1 underflow. **Fix:** Added null/visible/size checks and fixed bounds comparisons.

### Unchecked index, id or nullable lookup into game data (31)

- 2015-09-13 TB `104e7c01d` `AgentArray element`: Agent array elements can be null and were dereferenced. **Fix:** Skip null agents.
- 2016-09-06 GWCA `6e8ec4b` `AgentArray operator[]`: AgentArray indexing with out-of-range or invalid array crashed. **Fix:** Wrapper AgentArray with bounds/valid check returning nullptr.
- 2017-01-21 TB `17de093bc` `GW::Cameramgr().SetFieldOfView`: Negative FOV passed straight to game camera function crashes the game. **Fix:** Reject non-positive values.
- 2017-01-21 TB `b941bec61` `GW::Cameramgr().SetMaxDist`: Negative zoom distance passed to game camera crashes game. **Fix:** Reject non-positive distance.
- 2017-03-24 TB `152f12faf` `GetPartyInfo, GetPlayerArray, loginnumber`: Resign handler indexed player arrays with unchecked loginnumber and unchecked null party/arrays. **Fix:** Add null/valid/size checks, return false. *(medium confidence)*
- 2017-07-14 GWCA `48d1053` `GetAgentByID / AgentArray`: id not checked against array size. **Fix:** Added id < agents.size().
- 2017-11-16 TB `1065e324b` `GetPlayerNameByLoginNumber`: Name lookup by login number returns null for invalid id; was dereferenced. **Fix:** Null check on sender.
- 2017-11-16 GWCA `b1436f1` `world->players[loginnumber]`: Unchecked index into players array. **Fix:** Added size check returning nullptr.
- 2017-11-16 TB `b96dd2992` `agents[packet->cause_id], argv`: Agent array indexed by unchecked cause_id; argv[2] read when only 2 args. **Fix:** Add cause_id < agents.size() check; fix arg index.
- 2018-02-18 TB `85698fd86` `Item*`: Item pointer for empty slot is null and was dereferenced. **Fix:** if (!item) return.
- 2018-05-08 TB `b7235adb7` `GW::Bag::Items[slot]`: Bag item slot can be null; deref'd. **Fix:** Null check on b_item.
- 2019-12-08 TB `6d2115464` `HeroIndexToID[hero_index]`: Hero index 0/invalid used to index HeroIndexToID table. **Fix:** Guard idx>0 && hero_index>0.
- 2020-03-27 TB `e9a516463` `agent array element`: Agent array contains null entries for despawned agents. **Fix:** if (agent == nullptr) continue.
- 2020-05-31 TB `194e40506` `skillbar->skills[slot], GetSkillConstantData`: Empty skill slot (id 0) looked up in skill data; argc check off by one; negative parse. **Fix:** Skip skill_id 0; argc<2; unsigned parse.
- 2020-05-31 TB `456c66f6c` `GW::Bag items[i], material storage`: Max material storage guess; `bag->items.valid()` inverted etc. iterating nullable slots. **Fix:** Add MaxMaterialStorage with null item checks. *(low confidence)*
- 2020-08-28 TB `d4504b311` `agents[packet->target_id]`: target_id used to index agent array without bound check. **Fix:** Add target_id >= size check.
- 2021-10-25 TB `96cdc942a` `GW::Chat chat log messages[]`: Loop relied on NULL terminator in fixed messages[] array; when full there is no terminator so it ran past the end. **Fix:** Added i < _countof(messages) bound.
- 2021-10-31 TB `903e2eb7e` `GW::Chat::GetChatLog() ChatBuffer, messages linked list`: Circular linked list head/next/prev self-references not updated when injecting into empty log; GetChatLog() result dereferenced unchecked; out_log->count not checked. **Fix:** Added null check on GetChatLog, fixed next/prev self links, and count check. *(medium confidence)*
- 2022-02-26 TB `013dd132f` `skill_id of player skillbar/stats`: Zero skill_id used as index (skill_names[0]) for empty slots. **Fix:** Skip entries with skill_id == 0. *(medium confidence)*
- 2022-06-17 TB `ccd456442` `sent log AddToSentLog_Func`: Empty sent message passed to game AddToSentLog creating invalid entry; log->prev access. **Fix:** Only add when msg.data() and length() non-zero. *(low confidence)*
- 2023-05-30 TB `e4f608372` `kSendSetActiveQuest UI message wparam`: GWCA_ASSERT(wparam) fired when game sends set-active-quest with null wparam (no active quest). **Fix:** Dropped the && wparam from the assert.
- 2024-04-13 TB `49b08af36` `GW chat sent-log linked list (GetSentLog, GWSentMessage prev/next)`: Walking the game's sent-message linked list with unvalidated/misaligned prev/next pointers and fixed count; also Init() ran from settings load thread rather than game thread. **Fix:** Added pointer validity and prev->next consistency checks, loop terminates at newest; Init enqueued onto game thread. *(medium confidence)*
- 2024-05-06 GWCA `6c1f536` `MoveItem hook / kSendMoveItem bag_id`: Hook converted bag_index to bag_id with +1 and passed it as UI message param, but UI message expects raw bag_index; wrong bag index. **Fix:** Pass bag_index unchanged. *(medium confidence)*
- 2024-05-24 TB `4e919abd8` `GW::Map::GetMapInfo(MapID::None)`: GetMapName looked up map info for MapID::None (no area info) and used the result. **Fix:** Special-case MapID::None with a fixed encoded string. *(low confidence)*
- 2024-10-15 TB `9b4916edf` `GW::SkillbarMgr::GetSkillConstantData`: ASSERT(skill && icon_file_id) crashed for skill ids without data. **Fix:** Return pointer to an empty texture instead.
- 2024-12-23 TB `fffce24f1` `GW::Map::GetMapTypeInstanceInfo(map_info->type)`: GetMapTypeInstanceInfo returned null for some map type and was dereferenced. **Fix:** Null check with default 0.
- 2025-01-08 TB `726b4f0c2` `drawn_pieces[slot], equipment slots`: Draw/undraw used unsupported equipment slots (weapons) to index armory piece arrays. **Fix:** Early-return if !IsEquipmentSlotSupportedByArmory(slot). *(medium confidence)*
- 2025-12-20 TB `2e5db3b76` `GW::Map::QueryAltitude (plane)`: Message only; GWCA dll binary bump with no source diff. Presumably plane index not validated. **Fix:** Added plane validation inside GWCA (not visible). *(low confidence)*
- 2026-01-29 TB `845463e04` `GW::Map::GetMapInfo(map_id)`: GetMapInfo can return null for a map id; this_map/map_info dereferenced. **Fix:** Null checks added. *(low confidence)*
- 2026-04-09 TB `a64c619f1` `highest_trackable_agent_id`: Loop `i <= len` over vector sized by id; id +1 overflow/exceeds array size. **Fix:** Clamp with min(size, id+1).
- 2026-04-10 TB `b27917d70` `highest_trackable_agent_id`: Remaining loops with same overflow pattern. **Fix:** Same clamp. (same bug as `a64c619`)
- 2026-05-11 TB `bbaea5a50` `GW::Effects::GetPlayerEffectsArray()->effects (Array m_buffer)`: Wrote past game-owned effects array capacity/UB without game allocator. **Fix:** Use GW::MemoryMgr MemRealloc/MemFree when growing/shrinking. *(medium confidence)*

### Encoded-string misuse (format, async decode lifetime, hook out-params) (26)

- 2015-12-17 GWCA `0efcc2c` `det_chatlog wsprintf buffer`: Heap wchar buffer was deleted while message pointer used it; replaced with fixed static buffer (size guessed 125), unbounded wsprintf. **Fix:** Made buffer static. *(medium confidence)*
- 2016-01-08 GWCA `d343b53` `det_chatlog message replacement`: Replacing chat message in hook still crashes; author reduced replacement frequency and uses a stack buffer; root cause not fixed. **Fix:** Replace message only when channel known, buffer on stack. *(low confidence)*
- 2021-11-27 TB `a336e4922` `GuiUtils::EncString async decode; dialog packets`: Dialog entries deleted while their encoded string was still being asynchronously decoded; the decode callback later wrote into freed object and ASSERT fired. **Fix:** ClearAvailableDialogs refuses to clear while any msg.IsDecoding().
- 2021-12-12 GWCA `9a0a708` `WriteChatEnc / kWriteToChatLog`: Freed message by comparing pointer to param.message which could be modified by hooks, causing bad delete. **Fix:** Use explicit delete_message bool. *(medium confidence)*
- 2022-10-13 TB `fb0907293` `CreateCodedTextLabel hook, encoded_string`: Casting string literal to wchar_t* (UB, writable?) and passing non-const encoded strings; hook prototype now const; skill modifier key bug fixed. **Fix:** Const-correct prototype and L"\x101" literal. *(low confidence)*
- 2022-10-14 TB `7d57f5660` `GetItemDescription hook description_out`: Blocked description left description_out pointing at uninitialised/garbage, game dereferenced it. **Fix:** Set *description_out = 0 when blocked. *(medium confidence)*
- 2022-12-24 TB `f0628454b` `encoded item name strings`: Encoded string constant had trailing space and entries misplaced/missing terminator list (missing comma), decoding bad data. **Fix:** Fixed encoded strings and commas. *(low confidence)*
- 2023-02-05 TB `888f729eb` `GW::FriendListMgr::AddFriend`: malloc(wcslen(name)+1) allocated bytes not wchar_t (heap overflow) and malloc/free mismatch. **Fix:** Use new wchar_t[wcslen+1]/delete[] in GWCA.
- 2023-10-06 TB `d40099d3d` `GW::Chat::SendChat hook (wcscpy into message buffer)`: wcscpy of longer redirected message into hook's fixed message buffer overflowed. **Fix:** Block original and call SendChat with new name recursively (is_redirecting_whisper flag).
- 2024-05-10 TB `86fa6e383` `GetItemDescription out_name/out_desc (encoded string ptrs)`: Writing an empty encoded string to the game's out_name/out_desc crashes GW; game expects nullptr for none. **Fix:** Set out pointer to nullptr when modified name/description is empty.
- 2024-05-11 TB `2256a6ea0` `encoded string append (GuiUtils::EncString_append)`: Naively concatenating encoded strings (with \x2 prefix) onto an empty encoded string produced invalid encoding that crashed GW. **Fix:** Added EncString_append helper and AppendLineIfNonEmpty; dropped leading \x2.
- 2024-05-13 TB `273986f1f` `GetItemDescription out_desc`: Blocking wrote a NUL into the game's existing description buffer (**out_desc = 0), corrupting/read-only game string; should null the pointer. **Fix:** Set *out_desc = nullptr instead. *(medium confidence)*
- 2024-05-26 TB `5780ed877` `GetItemDescription out_desc`: Blocking only nulled out_desc if *out_desc was non-null, leaving game with unexpected state and freezing trade; also removed CtoS packet logging callbacks. **Fix:** Null *out_desc whenever out_desc pointer is valid; remove CtoS logging callbacks. *(low confidence)*
- 2024-06-19 TB `e76ac13ca` `GW::Agents::GetAgentEncName, GuiUtils::EncString`: Decoded-string handling was dodgy (names passed by value / not persisted per agent, string decoded asynchronously) causing invalid use. **Fix:** Added per-agent persistent EncString cache and pass names by const ref. *(medium confidence)*
- 2024-07-11 TB `8bef2f5a0` `swprintf into encoded chat string`: swprintf was given count len-1 for a len buffer (truncating closing tags/NUL) and result ignored, yielding malformed encoded chat string. **Fix:** Pass full len and ASSERT swprintf result. *(medium confidence)*
- 2024-07-12 TB `4275562ad` `GetItemDescription out string`: OnGetItemDescription left out string null and it was returned into a std::wstring (null wchar_t*) causing crash. **Fix:** Return L"" when out is null.
- 2024-09-09 TB `4fcd86c08` `EncString wiki_name decode`: wiki_name.wstring() (which triggers async decode) was called for every item in PendingItem::set during bulk operations, causing decode conflicts/assertions; moved to lazy decode on draw. **Fix:** Trigger decode only when the wiki button is drawn. *(medium confidence)*
- 2024-11-20 TB `4de0f1047` `GuiUtils::EncString (party member names)`: Re-requesting name decode while a previous async decode was still in flight caused assertion crash. **Fix:** Return early (retry later) if any name IsDecoding().
- 2024-11-20 TB `c7c916cb0` `encoded item description (Common/Rare Materials)`: Appended a 'Common/Rare Materials:' encoded line even when the list was empty, producing a bad encoded string. **Fix:** Only append when items non-empty. *(medium confidence)*
- 2025-04-10 TB `fe8a900b3` `GuiUtils::EncString (async decode)`: QuestObjective destructor deleted its EncString while an async decode callback was still pending; should Release the refcounted string. **Fix:** Release() instead of delete; also null tb_exception_message after delete. *(medium confidence)*
- 2025-06-08 TB `dad69bde6` `encoded NPC speech text (ctre_regex_replace), GetApiKey`: Encoded message preprocessing regex didn't consume the 0x8101 parameter prefix, leaving malformed text; GetApiKey fell off switch/returned wrong provider key. **Fix:** Extended regex with \x8101? and added all providers plus empty_string fallback. *(low confidence)*
- 2025-08-16 TB `cb4b6d31a` `encoded string regex (TextUtils::ctre_regex_replace)`: Regex stripping number tokens from GW encoded strings only matched \x8101 + one char; large numbers span several wchars so the leftover broke later processing. **Fix:** Regex now consumes any [\x8100-\xffff]* run after the marker. *(medium confidence)*
- 2026-01-27 TB `6c7ce8606` `GW::UI::UInt32ToEncStr(map->name_id, buf, 8)`: Fixed 8-wchar buffer used for encoded name string (overflow) in error path and map pointer unchecked. **Fix:** Replaced with Resources::GetMapName(map_id). *(medium confidence)*
- 2026-05-29 TB `aa51860be` `WideCharToMultiByte on GW encoded strings`: GW encoded strings contain lone surrogates; strict conversion ASSERTs. **Fix:** Hex-encode keys; lossy fallback.
- 2026-08-07 TB `09600a909` `GW::Agents::GetAgentEncName, AgentName packet name_enc`: Unbounded wcscpy of encoded name into wchar_t[8] smashed the stack; source could also be nullptr. **Fix:** Size buffers to packet field, bounded copy, null-check.
- 2026-09-19 TB `348ae6947` `encoded currency string, GW::UI::IsValidEncStr`: (wchar_t)(0x100+value) sets WORD_BIT_MORE without continuation word for value>=0x7F00 producing invalid encoded string. **Fix:** Use GW::UI::UInt32ToEncStr and validate enc string before assigning.

### Hook, callback and patch lifetime (register/unregister, unload, init order) (25)

- 2015-08-19 TB `32bd9f9f8` `m_OrigLSHandler / m_OrigGSHandler`: Original handler arrays were uninitialised so restoring hooks at eject called garbage pointers. **Fix:** Zero-initialise the arrays. *(medium confidence)*
- 2015-09-13 TB `8591fd558` `manager destructors`: Module destruction order wrong; dependent managers deleted before others. **Fix:** Reordered deletes (Merchant/Guild first). *(low confidence)*
- 2015-09-26 TB `28105e549` `Hook Retour in destructors`: Large style rewrite; hooks now restored before object destruction to reduce access violations. **Fix:** Retour hooks prior to destruction. *(low confidence)*
- 2015-12-12 GWCA `a3d8bef` `GWCA::Destruct`: Example thread called FreeLibraryAndExitThread without destructing GWCA so hooks remained. **Fix:** Added GWCA::Destruct() before unload. *(medium confidence)*
- 2016-06-24 TB `bb2ef70a8`: DX hooker was a static object destroyed at wrong time and shutdown ran GUI teardown even if never initialized. **Fix:** Heap-allocate hooker, delete it explicitly in Terminate, guard teardown with HasBeenInitialized. *(medium confidence)*
- 2017-03-24 GWCA `eb48a19` `render_callback / reset_callback`: Hook was installed before callback std::function assigned, so the detour could call an empty callback. **Fix:** Assign callback before installing hook.
- 2018-02-14 TB `73e55fe43` `HookBase::Deinitialize`: Hooks memory freed before hooks disabled. **Fix:** Move Deinitialize after all hooks disabled.
- 2018-02-14 GWCA `fcfc9d5` `HookBase::DisableHooks`: Restoring (retouring) hooks while threads could be inside them crashed; now only disables hooks. **Fix:** RestoreHooks now disables hooks instead of removing detours. *(medium confidence)*
- 2019-10-20 GWCA `4b009e4` `GW::DisableHooks`: Hooks disabled while pending game-thread calls remained, so queued calls ran after teardown or never; DisableHooks now returns false until queue is drained. **Fix:** DisableHooks returns bool, polled per frame until pending calls processed. *(medium confidence)*
- 2022-08-11 GWCA `0579372` `critical section / initialised flag`: GameThread functions used before critical section initialised. **Fix:** Added initialised flag guard.
- 2022-09-21 GWCA `e2a812b` `GameContext::instance, GameThreadModule`: GameContext::instance dereferenced null base_ptr; GameThread module loaded last so other modules could not enqueue during init. **Fix:** Null-safe instance(); GameThread module initialised first. *(medium confidence)*
- 2023-01-28 TB `5351fab88` `skill_description_patch / skip_map_entry_message_patch (GW::MemoryPat…`: Memory patches not reset on Terminate, leaving patched code pointing into unloaded DLL. **Fix:** Call patch.Reset() in Terminate.
- 2023-02-06 TB `6e75f4b76` `GW::HookBase::GetInHookCount, GW::DisableHooks`: Plugin terminated (DLL unloaded) while a thread was still executing inside a GWCA hook callback from the plugin. **Fix:** Plugin SignalTerminate disables hooks and CanTerminate waits for in-hook count == 0.
- 2023-08-30 GWCA `5d2a735` `GW::Initialize/Terminate`: Calling Initialize or Terminate twice duplicated modules/hook teardown and crashed. **Fix:** Added _initialized guard.
- 2024-04-27 GWCA `b518702` `HookBase::EnterHook/LeaveHook`: Game thread hook did not count as in-flight hook so unload could free code while running callbacks. **Fix:** Wrap OnLeaveGameThread in EnterHook/LeaveHook. *(medium confidence)*
- 2024-05-01 TB `254e4fa77` `GW::GameThread::EnableHooks`: Game thread hook was not enabled when attaching game loop callback, so terminate path ran into a bad call (DEP violation at jump address); cause inferred. **Fix:** Call GW::GameThread::EnableHooks() in AttachGameLoopCallback (plus GWCA bump). *(low confidence)*
- 2024-05-09 TB `4a29cbf16` `GW::HookBase::RemoveHook(GetItemDescription_Func)`: Hook was only disabled, not removed, on Terminate, so reload left a stale hook pointing into the unloaded dll. **Fix:** Added RemoveHook after DisableHooks.
- 2024-05-16 TB `4264a2137` `GW::UI::RegisterUIMessageCallback(kMapChange)`: kMapChange callback was a lambda capturing module state and settings were registered inline; when module disabled the callback still ran Init/Inject/Save. Converted to free function and reworked enable/terminate (cause partly inf… **Fix:** Made OnMapChange a free function registered via UI::RegisterUIMessageCallback and restructured disable path. *(low confidence)*
- 2024-05-16 TB `583560b60` `GW::StoC callbacks, GW::UI::RemoveUIMessageCallback`: UI message callback registered by the module was not removed in Terminate, leaving a hook pointing at disabled module. **Fix:** Replaced per-id removes with RemoveCallbacks(entry) and RemoveUIMessageCallback(entry).
- 2024-12-10 TB `3aeb7d7a3` `Log::InitializeLog, LoadGWCADll`: Logger initialised in DllMain before GWCA/toolbox state was ready, crashing on launch. **Fix:** Moved InitializeLog into GWToolbox::Initialize after LoadGWCADll. *(medium confidence)*
- 2024-12-11 TB `e7c06996b` `GW::RegisterLogHandler, LoadGWCADll`: Log init registered a GWCA log handler before the GWCA dll was loaded; LoadGWCADll failures weren't handled. **Fix:** Split InitializeGWCALog, call it after LoadGWCADll; log load failure. *(medium confidence)*
- 2024-12-17 TB `5523bc40d` `GW::Initialize/Terminate/DisableHooks`: Plugin base class called GW::Initialize/GW::Terminate/DisableHooks itself on a separate GWCA instance, double-terminating shared hooks on unload. **Fix:** Removed GW::Initialize/Terminate/DisableHooks and CanTerminate from plugin. *(medium confidence)*
- 2025-10-17 TB `74b441379` `PlaySound_Func hook ptr`: PlaySound_Func pointer not cleared in Terminate (possible stale call after unload); minor part of same commit. **Fix:** Zeroed PlaySound_Func in Terminate. *(low confidence)*
- 2026-01-27 TB `d098764ad` `custom_agents, UI callbacks, hooks`: Destructor/Terminate order: custom_agents_map cleared after owners deleted and hooks removed in SignalTerminate while UI callbacks may still fire. **Fix:** Delete custom agents before clear, clear map first in Terminate, move hook removal to Terminate(). *(medium confidence)*
- 2026-08-22 TB `e07d15831` `MinHook on NPCInteract frame_callbacks[0], GW::UI HookDialogButtons`: Two modules hooked same frame callback; later CreateHook resolved through JMP to other detour and got MH_ERROR_ALREADY_CREATED, GWCA asserts fatally. **Fix:** Listen on kDestroyFrame frame message instead of patching callback.

### Game function or game UI message called off the game thread (23)

- 2017-03-15 TB `59dac8a2b` `GW::Skillbarmgr().UseSkill`: UseSkill called from render/chat command thread directly. **Fix:** Wrapped in GW::Gamethread().Enqueue.
- 2017-03-15 GWCA `8573b8d` `GW::Skillbar::UseSkill_`: UseSkill called game function directly from caller thread; crashed. **Fix:** Re-added GameThreadMgr::Enqueue wrapper.
- 2017-03-15 TB `bb5573ea7` `SkillbarMgr::UseSkill`: GWCA bump re-added Enqueue inside UseSkill (it had been removed in earlier internal-Enqueue cleanup). **Fix:** UseSkill enqueues itself on game thread. (same bug as `8573b8d`)
- 2017-03-18 TB `d2bc431f0` `GW::Items().OpenXunlaiWindow`: Game call made directly from ImGui render thread. **Fix:** Wrapped in Gamethread().Enqueue.
- 2019-11-20 TB `d1f34cc5f` `GW::Chat::WriteChat`: WriteChat called from arbitrary thread when logging errors. **Fix:** Wrap WriteChat in GameThread::Enqueue.
- 2019-11-26 GWCA `f4fb876` `StoC::EmulatePacket`: EmulatePacket called game handlers from arbitrary thread; commit ensures game thread (reverted in b0f0c33). **Fix:** Wrap emulate in game thread enqueue. *(low confidence)*
- 2020-02-23 TB `06018691c` `GameThread::RegisterGameThreadCallback`: Module Update ran on render thread and touched game state; moved to game-thread callback. **Fix:** Register Update as game thread hook. *(medium confidence)*
- 2020-02-23 TB `d81f31d4a` `GW::PlayerMgr::GetPlayerByName from worker`: Worker thread read game player data; after GWCA game-loop change this caused issues, so threading/mutexes removed and work done in game loop. **Fix:** Removed WorkerThread and mutexes. *(medium confidence)*
- 2020-05-16 TB `e74218dc8` `GW::SkillbarMgr::UseSkill`: UseSkill called from input/WndProc thread. **Fix:** Wrapped in GameThread::Enqueue.
- 2020-05-25 TB `30f3ae078` `hotkey Execute -> GW move/run`: Hotkey Execute from UI thread invoked game functions. **Fix:** Wrap Execute in Enqueue.
- 2022-06-11 GWCA `7a3eca8` `CtoS::SendPacket`: SendPacket called from any thread; now enqueued onto game thread (returns true if enqueued). **Fix:** SendPacket enqueues on game thread. *(medium confidence)*
- 2022-10-12 TB `414d6c450` `GuiUtils::OpenWiki, EncString name.wstring()`: Wiki open (which touches GW state/strings) executed from render thread; and EncString may be freed; moved to game thread with copied string. **Fix:** Copy string and run OpenWiki via GameThread::Enqueue. *(medium confidence)*
- 2023-01-02 TB `52cb2892a` `GW::UI::SetPreference/SetFlagPreference/SetStringPreference`: SetPreference triggers UI message 0x10000013f and calls game functions; called from a render/other thread it crashed. **Fix:** GWCA now enqueues SetPreference onto game thread if !IsInGameThread. (same bug as `ee662e9`)
- 2023-01-02 GWCA `ee662e9` `SetPreference(Enum/Number/String)`: Setting preferences sends UI message 0x10000013f which must run on game thread; callers on other threads crashed. **Fix:** Enqueue to game thread if not already on it.
- 2024-01-05 TB `f19331879` `TBHotkey::Toggle executing GW calls`: Hotkeys executed from window message (input) thread calling GWCA/game functions; now queued under mutex and run in main/game-thread update. **Fix:** Push to pending queue and process in Update on game thread.
- 2024-04-13 TB `d06f80f3d` `GW::UI::Keypress(ControlAction_OpenWorldMap); SendUIMessage`: Re-opening the world map via Keypress on a 500ms timer from Draw() (render thread) to refresh cartography; keypress toggling was unsafe in some continents. **Fix:** Replaced keypress hack with an Enqueued benign SendUIMessage that makes the world map refresh itself. *(medium confidence)*
- 2024-05-06 TB `5149108c5` `GW::UI::AsyncDecodeStr`: AsyncDecodeStr was called from whichever thread requested decoding, not the game thread; also lambda captures encoded_ws by reference. **Fix:** Wrapped AsyncDecodeStr call in GameThread::Enqueue.
- 2024-05-20 TB `f523a4b9d` `GW::GameThread::Enqueue; module hooks Enable/Disable`: ToggleModule (registers/removes hooks and touches GW) was called directly from ImGui draw on render thread. **Fix:** Wrapped ToggleModule in GameThread::Enqueue. *(medium confidence)*
- 2024-06-21 TB `1c42016f0` `GW::UI::SendUIMessage(kOpenWikiUrl)`: SendUIMessage was called off the game thread with a stack buffer pointer. **Fix:** Heap-allocate buffer and send UI message inside GameThread::Enqueue.
- 2024-07-30 TB `612b6aa0d` `GW::QuestMgr::GetQuest, Map altitude query (GenerateAABBGraph), Pathf…`: Quest lookups and GW altitude queries (map-specific data, AABB graph) ran from UI-message/other-thread contexts; quest pointer also fetched outside game thread. **Fix:** Wrapped RefreshQuestPath and pathing data generation in GameThread::Enqueue (worker thread started from there). *(medium confidence)*
- 2024-08-02 TB `e98363a34` `GW::UI::SendUIMessage(kClientActiveQuestChanged)`: SendUIMessage was invoked directly from a non-game thread. **Fix:** Wrapped in GameThread::Enqueue (introduced a dangling by-ref capture fixed in 266d7df3a).
- 2024-08-03 TB `85704d3ed` `GW::UI::SendUIMessage(kMoveItem), Item*->bag`: SendUIMessage(kMoveItem) with PreMoveItemStruct called outside the game thread; Item* captured into deferred lambda. **Fix:** Moved prompt construction and SendUIMessage into GameThread::Enqueue. *(medium confidence)*
- 2025-02-19 TB `378e69963` `GW::Agents::ChangeTarget(Agent*)`: ChangeTarget was called directly from the render thread with a raw Agent* (also unsafe across frames). **Fix:** SafeChangeTarget enqueues to game thread and re-fetches agent by id.
- 2025-02-25 TB `24294cbaf` `GW::QuestMgr::SetActiveQuestId`: SetActiveQuestId was called directly from a non-game thread. **Fix:** Wrapped in GameThread::Enqueue.
- 2025-02-28 TB `2d2f6c6d0` `GW::Chat::SendChat`: SendChat called directly from hotkey/input thread. **Fix:** Enqueue SendChat on game thread (by-reference capture used). *(medium confidence)*

### Game function called in a game state where the game rejects it (22)

- 2017-12-29 TB `a0f0ed2eb` `GW::PartyMgr::SetHardMode`: SetHardMode called at login, invalid game state; feature removed. **Fix:** Removed auto hard mode. *(low confidence)*
- 2019-02-11 TB `3f54008a1` `GameContext->party->playerparty->heroes, PartyMgr::FlagHero`: /flag command bypassed UI guard; ran in outpost or with no heroes, dereferencing party/hero data. **Fix:** Return unless instance type is Explorable; hero array validity checks. *(medium confidence)*
- 2020-10-17 TB `bea250363` `GW::Map travel`: Travel invoked during Loading state. **Fix:** Return false when instance type is Loading. *(medium confidence)*
- 2021-02-04 GWCA `bff44b2` `TradeWindow struct / Trade::OfferItem`: TradeWindow layout was wrong (is_disabled at wrong offset); now checks state field before calling game OfferTradeItem. **Fix:** Fixed struct layout and state check. *(medium confidence)*
- 2022-08-19 TB `7d09bb094` `GW::Agents::GetIsAgentTargettable, ChangeTarget`: Targeting non-targetable agents sent bad request to server/game; GWCA added safety checks (e9ba7bd). **Fix:** Added GetIsAgentTargettable checks in ChangeTarget and callers. *(medium confidence)*
- 2023-02-04 TB `388e59e78` `SetItem_Func(equip,..., interaction) with hardcoded 0x20110007`: Armor SetItem function called with hardcoded interaction flags not matching the real equipped piece, causing GW-side crash. **Fix:** Look up actual item interaction from equipped item for the slot. *(medium confidence)*
- 2024-05-06 TB `18f616805` `GW::Constants::Bag::Backpack in item move prompt details`: Placeholder move-prompt details used Bag::Backpack as destination; with locked bags this was invalid and crashed GW side. **Fix:** Use Bag::None as the placeholder bag id. *(low confidence)*
- 2024-06-28 TB `6110df089` `GW::Trade::OfferItem / AcceptTrade (TradeContext flags)`: Trade functions sent CtoS packets without checking trade state, which GW rejects with a crash/assert. **Fix:** Added GetTradeState() != TRADE_INITIATED early-return guard in GWCA TradeMgr.
- 2024-06-28 GWCA `d49487c` `Trade::OfferItem/RemoveItem`: Offering/removing trade item when trade was not initiated asserted in game. **Fix:** Return false unless TradeContext flags == TRADE_INITIATED.
- 2024-07-15 TB `b830b99e0` `GW::PartyMgr::SetReadyStatus`: SetReadyStatus sent ready packet in invalid states (explorable, no party info, already ticked), which GW rejects with a crash. **Fix:** Guard: require party info and Outpost instance type, skip if already in requested state.
- 2024-07-15 GWCA `f47bd1e` `SetReadyStatus_Func / Party::Tick`: SetReadyStatus called outside outpost or without party info. **Fix:** Require party info and outpost instance type; skip if unchanged.
- 2024-08-06 GWCA `dfe3df5` `QueryAltitude`: GW asserts when calculated altitude is negative. **Fix:** Memory patch to avoid the assertion. *(medium confidence)*
- 2024-10-16 TB `2f5e74d57` `GW assertion uictlweblink.cpp challengeId < CHALLENGES (F10 help / cu…`: Custom quest markers use ids beyond the count GW expects; GW's own assertion crashes. **Fix:** Patch the assertion branch (0xeb jmp) located via FindAssertion.
- 2025-01-19 TB `8405937ad` `UndrawAgentEquipment hook (equip->items[slot])`: Hook forwarded UndrawAgentEquipment for a slot with no model, which GW can't handle; also ImGui widget id collision between slots. **Fix:** Only call original when equip and model_file_id exist; PushID(slot). *(medium confidence)*
- 2025-11-09 TB `679df6a6e` `GWArmory EquipItem_Ret/ClearItem_Ret hooks, equip->items[slot]`: Original game EquipItem/ClearItem called for a slot whose model_file_id is 0 (empty), which crashes in GW. **Fix:** Only call original when equip->items[slot].model_file_id is set. *(medium confidence)*
- 2025-12-21 TB `b13a2a4ba` `GW::SkillbarMgr::LoadSkillTemplate`: Message only: loading skillbar template for a profession not matching the character crashed; fix is in GWCA binary (also AgentIDs constants update). **Fix:** Validated profession in GWCA (not visible). *(low confidence)*
- 2026-01-04 TB `2a4bd3db9` `GW::Chat::SendChat`: Message only; fix lives in GWCA binary. Sending chat while the chat input has focus put game in invalid state. **Fix:** GWCA-side guard (not visible). *(low confidence)*
- 2026-01-23 TB `41b555db2` `GW::PartyMgr::KickAllHeroes`: KickAllHeroes called at a point where party state invalid; call removed (GWCA PartyContext also reworked). **Fix:** Removed KickAllHeroes call. *(low confidence)*
- 2026-01-29 TB `845463e04` `GW::Items::CanAccessXunlaiChest (new), use/withdraw from chest`: Using/withdrawing from chest on an ironman char without access gets client disconnected. **Fix:** Added CanAccessXunlaiChest check in GWCA. *(medium confidence)*
- 2026-05-28 TB `4835d6787` `kVendorTransComplete, RequestQuote/Transact`: Next quote sent before server closed previous transaction after server packet-order change. **Fix:** Wait for kVendorTransComplete. *(medium confidence)*
- 2026-07-08 TB `bc76ad919` `GW::CameraMgr pitch/pitch_to_go, camera eye read hook (Gw.exe@0x004f7…`: Game's death-orbit to follow-cam transition leaves pitch NaN; NaN eye makes game's terrain ray-march loop forever, hanging render thread. **Fix:** Hook camera-eye read and clamp pitch to [-1,1], sanitise NaN.
- 2026-08-15 TB `de43fb2a1` `MemoryPatcher on ChCliApi.cpp blockMapDims assertion`: Base game tripped an assertion (blockMapDims vs missionRect) on some maps; toolbox patches the check out. **Fix:** New module patches the assert branches. *(medium confidence)*

### Called from inside a game callback, or queue/callback list mutated while iterating (14)

- 2016-07-17 GWCA `75a0d19` `GameThreadMgr::CallFunctions/Enqueue`: std::mutex held in CallFunctions would deadlock/block if Enqueue invoked from within a queued call or from game thread; CS is recursive and TryEnter avoids blocking the game loop. **Fix:** Switched to CRITICAL_SECTION with TryEnterCriticalSection. *(low confidence)*
- 2019-08-02 TB `cf847185f` `StoC SpeechBubble/MessageNPC/DisplayDialogue, message_buff, EmulatePa…`: Emulating a packet via Enqueue re-entered the same handlers; message buffer/sender could be null/cleared; flags captured by reference. **Fix:** Added pending flags, buffer validity and null checks, reordered buffer clear. *(medium confidence)*
- 2019-11-20 GWCA `03fac1b` `GameThread::Enqueue`: Enqueue from inside a running callback modified the queue while it was being iterated; now runs inline when in game thread. **Fix:** Added in_game_thread flag; Enqueue calls f() immediately if already on game thread.
- 2019-11-20 TB `9156c5c76` `GameThread::Enqueue`: GWCA bump: Enqueue from inside a queued call (recursive) added to queue/deadlocked; now executes inline when in game thread. **Fix:** in_game_thread flag runs f() immediately. (same bug as `03fac1b`) *(medium confidence)*
- 2019-12-16 TB `ddcf2cd6e` `GW::GameThread::Enqueue`: Build load logged messages via nested Enqueue calls; too many queued calls crashed. Logging already enqueues. **Fix:** Removed redundant Enqueue wrappers around Log calls. *(medium confidence)*
- 2019-12-17 TB `55934f23f` `GW::Chat::SendChat`: SendChat wrapped in Enqueue seemed to cause undefined behaviour (likely nested/recursive Enqueue); wrappers removed. **Fix:** Call SendChat directly. *(low confidence)*
- 2020-05-07 TB `af7997e34` `CancelSalvage`: CancelSalvage called synchronously from UI while server response pending; now deferred to next update with pending flag. **Fix:** Set pending_cancel_salvage and cancel in Update. *(low confidence)*
- 2020-06-13 TB `3fc371e2f` `GW::Map travel (UITravel)`: Travel recursed with itself while travelling in same outpost; infinite recursion to stack overflow. **Fix:** IsAlreadyInOutpost check and return bool from Travel. *(medium confidence)*
- 2021-07-10 TB `e13977d8c` `GW::UI::RegisterDecodeStringCallback / AsyncDecodeStr`: GWCA refactored async decode hook; post-decode callback sometimes crashes game-side so it was disabled; toolbox callback signature changed to DecodingString*. **Fix:** Bumped GWCA disabling decode post-handling; adapted callback signature. *(low confidence)*
- 2021-11-25 GWCA `d573095` `singleshot_callbacks`: Enqueue pushed into vector while it was being iterated by the game thread (iterator invalidation). **Fix:** Added in_gamethread flag to handle enqueue during iteration.
- 2024-11-20 GWCA `3b7d445` `OnCreateUIComponent_callbacks`: Iterators over callback vector invalidated when callbacks register more callbacks during iteration. **Fix:** Index-based iteration.
- 2024-12-10 TB `4a199952d` `GW::Chat::WriteChatEnc inside chat packet callback`: Calling WriteChatEnc directly inside a chat UI packet callback and pointing packet->message at a local string (dangling). **Fix:** Defer WriteChatEnc via GameThread::Enqueue with copied strings. *(medium confidence)*
- 2025-03-05 TB `cb902da4b` `UIMessage kSendDialog pre-hook, DialogModule::ReloadDialog`: Pre-UI-message hook for kSendDialog blocked the message and synchronously reloaded the dialog, destroying the dialog window while GW was still processing the click. **Fix:** Removed the kSendDialog hook/ReloadDialog (temporary).
- 2025-03-11 TB `3f01376b7` `DialogModule::ReloadDialog, kSendDialog`: Re-adding the prompt check with ReloadDialog now deferred via Enqueue so the dialog isn't killed during hook processing. **Fix:** Wrap ReloadDialog in GameThread::Enqueue. (same bug as `cb902da`)
- 2025-04-10 TB `26c34a5a1` `DialogModule::ReloadDialog`: ReloadDialog called inside the hook right after showing the confirm dialog, tearing down the GW dialog while processing. **Fix:** Removed the ReloadDialog call. (same bug as `cb902da`)
- 2025-05-04 TB `67a969078` `GW::UI::SetPreference`: SetPreference was called synchronously from a chat-command handler, i.e. inside GWCA's kSendChatMessage UI-message callback (game thread when typed; caller's thread when a hotkey sends it). GWCA already marshalled SetPreference s… **Fix:** Wrap SetPreference in GameThread::Enqueue. *(medium confidence)*
- 2025-12-05 TB `6ea4e6739` `GW::UI::RegisterCreateUIComponentCallback, Frame::frame_callbacks[0]`: GW::WaitForFrame registered a CreateUIComponent callback keyed by reinterpret_cast<HookEntry*>(callback fn) and looked up/hooked the frame inside the create callback; behaved differently under optimisation (function-pointer ident… **Fix:** Removed WaitForFrame; hook by polling in Update when frame exists; made packet handlers static functions. *(low confidence)*

### Game pointer kept across frames, despawns or reallocation (13)

- 2017-03-11 TB `e0d2454a6` `GameThreadMgr::Enqueue in packet handlers`: GWCA bump: handlers deferred VoidOriginalHandler(packet) through Enqueue so packet pointer used after the handler returned; internal Enqueue removed. **Fix:** Call original handler/game funcs directly instead of enqueue. *(low confidence)*
- 2019-10-17 TB `9f8a25ee3` `GW::Agents::GetAgentByID, NPCArray`: Pending add-to-party queued agent_id without validating agent still exists with same player_number; lambda captured by reference. **Fix:** IsValidAgent re-checks agent id, player number and NPC flags; capture this by value. *(low confidence)*
- 2020-05-05 TB `c5a4ef3a2` `GW::Item*, GW::Items::GetItemBySlot`: Raw Item* kept across frames/server responses; items can move/free. **Fix:** Store bag+slot+item_id and re-fetch via item() each use.
- 2021-12-12 TB `002783420` `GW::PartyMgr::GetPartyInfo(party_id); PartyRequestResponse`: Party info looked up after party gone/ invite packet; handler priority moved and party info validated; invites referencing vanished party. **Fix:** Re-fetch PartyInfo and validate players array inside the callback; callback altitude adjusted. *(low confidence)*
- 2023-02-03 TB `647dc3746` `GW::Agents::GetAgentByID(...)->GetAsAgentLiving()`: GetAgentByID result dereferenced unchecked in sort comparator and draw loop; agents vanish. Also raw living ptr captured into Enqueue lambda. **Fix:** Null-check agents; still captures pointer in lambda.
- 2023-02-04 TB `3fb34fd64` `GW::Agents::GetAgentByID / AgentLiving`: Further null deref of agent living in dupe window; consolidated GetAgentLivingByID helper. **Fix:** Added helper returning null safely and checks. (same bug as `647dc37`)
- 2024-05-20 TB `d37f57048` `GW::QuestMgr::GetQuest(quest->objectives), WorldContext mission_objec…`: Widget Update (already on game thread) captured quest->objectives / objective.enc_str pointers into deferred Enqueue lambdas where the game memory could be gone; also unchecked null quest, areaInfo and enc_str. **Fix:** Removed the redundant enqueues (decode directly), added null checks, moved StoC hooks to UI messages. *(medium confidence)*
- 2024-12-30 TB `fbce62c10` `targeted NPC agent`: Commit only updates the GWCA dll binary and version; message implies a stale target agent deref, details not visible. **Fix:** GWCA dll rebuild. *(low confidence)*
- 2025-02-15 TB `1cb1ff6f0` `GW::QuestMgr::GetQuest, questlog`: Path recalculation looked up quest by id after it was removed from the log and dereferenced null; duplicate-marker logic also iterated unsafely. **Fix:** Return false if GetQuest returns null; simplified dedupe loop. *(medium confidence)*
- 2026-03-23 TB `ce3a415e5` `party_names_by_index (party indices)`: Names looked up by party index at output time after party composition changed gave wrong/garbled names. **Fix:** Store name in damage struct when recorded. *(medium confidence)*
- 2026-06-08 TB `8702067f1` `LastCreatedTexture (IDirect3DTexture9*)`: Raw pointer to texture held until next CreateTexture; game freed it. **Fix:** AddRef/Release.
- 2026-07-21 TB `965cc98aa` `GW quest log array (RemoveQuest), m_buffer`: RemoveQuest freed buffers after memmove compaction so it freed last live quest's buffers (dangling) and leaked removed quest's, corrupting heap. **Fix:** Capture owned buffers before shifting and memset vacated slot.
- 2026-09-07 TB `10696d57d` `GW::RecObject handle CloseHandle hook`: Close hook forwarded freed/invalid handle (null vtable) to game CloseHandle, tripping assert. **Fix:** Check handle && handle->vtable. *(medium confidence)*
- 2026-09-07 TB `910f71b66` `GW::RecObject close, GW::UI::GetFrameByLabel(L"Effects")`: Stale RecObject handle still crashed so wrapped in SEH; BountyKillTracker cached Effects frame pointer across frame recreation. **Fix:** SEH-guard CloseHandle; re-fetch Effects frame each draw. *(medium confidence)*

### Ids, enums, packet headers or struct layouts wrong after a client update (11)

- 2016-09-08 GWCA `868abd9` `AgentMovement struct`: Mixed commit: AgentMovement struct layout field fix plus Enqueue API switch to std::function; struct pos fields were wrong. **Fix:** Fixed struct field definitions. *(low confidence)*
- 2017-03-23 GWCA `acb3cc9` `GetSkillConstantData skill array`: Pointer arithmetic on Skill** (+8 elements = 32 bytes) rather than +8 bytes after scanned pattern gave wrong address. **Fix:** Cast scanned address to BYTE* before offsetting. *(medium confidence)*
- 2017-03-23 TB `b8154bd4b` `GetSkillConstantData skill array scan`: Scanned address was cast to Skill** and deref'd with wrong pointer arithmetic. **Fix:** Treat scan result as BYTE*, deref at +8 as Skill*. *(medium confidence)*
- 2018-05-01 GWCA `457a78b` `SetAttributes packet buffer`: Removed hard-coded packet header write into the attributes buffer; header was apparently wrong/overwritten. Cause not fully shown. **Fix:** Removed header assignment. *(low confidence)*
- 2020-02-29 TB `3d4719fb3` `DropGold CtoS packet`: GWCA bump: DropGold sent GAME_CMSG_INTERACT_ITEM header instead of GAME_CMSG_DROP_GOLD. **Fix:** Use correct packet header.
- 2025-06-19 GWCA `4e31392` `UI message id 0x49 / UICallback_ChatLogLine hook`: Chat UI message id changed in game update (0x49 -> 0x4A) and ChatLogLine hook re-enabled. **Fix:** Updated message id. *(low confidence)*
- 2025-06-20 TB `0faa11868` `UIMessage 0x47/0x48, ChangeCursorIcon_Func scan`: Hard-coded UI message id shifted (0x47->0x48) and a pattern scan (ChangeCursorIcon) failed; a UI message sent via GameThread::Enqueue (0x51) threw an access violation inside GW. **Fix:** Fixed message id, disabled the 0x51 send and the scan ASSERT. *(medium confidence)*
- 2025-06-21 TB `5fbea8d01` `GW::UI::SendFrameUIMessage`: Frame UI messages were sent using magic-number casts ((UIMessage)0x4e/0x46) that dangled when ids changed. **Fix:** Replaced casts with named GW::UI::UIMessage::kFrameMessage_0x4e/0x46 enumerators. *(medium confidence)*
- 2025-12-11 TB `fc35fad72` `GW::UI::NumberPreference/FlagPreference enum (WaitForVSync, WhispersF…`: Preference enum values for WaitForVSync/Whispers were wrong (0x54 vs 0x41) so reads/writes hit the wrong game preference index. **Fix:** Corrected enum values and bumped GWCA. *(medium confidence)*
- 2025-12-20 TB `c11970d5b` `UIMessage::kTradeSessionStart/kTradeSessionUpdated, kSkillActivated p…`: UIMessage ids shifted after a game update (trade/settings messages renumbered); Minimap subscribed to stale ids and interpreted payloads with the wrong layout. **Fix:** Updated UIMessages.h ids, replaced stale messages, used UIPacket::kAgentSkillPacket with ASSERT on payload.
- 2025-12-23 TB `e70bb2e0f` `HintUIMessage struct (UI hint packet)`: HintUIMessage layout was missing fields (scaled/gamepad message and image ids) so game read garbage; destructor also deleted message_encoded 3 times (copy-paste). **Fix:** Extended struct to 0x24 with static_assert, null-checked deletes. *(medium confidence)*

### Pattern or assertion scan broken by a client update (8)

- 2015-10-08 GWCA `9a6b09a` `GSObjectPtr pattern scan`: Pattern offset for GSObjectPtr was 0 and deref used ptr-4; wrong offset gave bad StoC handler array. **Fix:** Changed scan offset to -4 and removed -4 at use site. *(medium confidence)*
- 2015-10-08 GWCA `ac51eb2` `GSObjectPtr pattern scan`: Duplicate of 9a6b09a (cherry-pick): pattern offset corrected. **Fix:** Changed scan offset to -4. (same bug as `9a6b09a`) *(medium confidence)*
- 2021-01-23 TB `90076701d` `SetFloatingWindowVisible_Func hook (OnToggleFloatingWindow)`: GWCA hook on SetFloatingWindowVisible crashed when merchant opened; fix was disabling the hook in GWCA bump. **Fix:** Submodule bump disabling the SetFloatingWindowVisible hook. *(medium confidence)*
- 2024-04-20 GWCA `222f462` `LeaveGameThread_Func scan`: Assertion-string-based scan for game thread hook broke; replaced with byte pattern. **Fix:** Updated signature. *(medium confidence)*
- 2024-11-30 TB `b2c1ae494` `SkillList UI callback (GmCtlSkList.cpp), tome_patch byte patch`: A raw byte patch (tome_patch) at a pattern-scanned address broke GW's skill list when that option was on; replaced by a UI callback hook that filters the specific message. **Fix:** Removed memory patch and hooked SkillList UI callback, blocking only the unlearned-skill add message. *(medium confidence)*
- 2024-12-01 TB `123401391` `GW::Scanner::FindAssertion frkey.cpp / QuestEntryGroup.cpp, key_mappi…`: Pattern/assertion-string scans no longer matched the game binary (old path string / byte pattern), so wrong or null addresses were patched/called. **Fix:** Updated assertion file names and use ToFunctionStart(FindAssertion(...)); added debug asserts for found addresses. *(medium confidence)*
- 2025-12-03 GWCA `85fe8db` `LeaveGameThread_Func scan`: Game thread hook pattern no longer matched after a client update. **Fix:** Updated byte pattern. *(medium confidence)*
- 2025-12-05 TB `c876b887d` `GW::Scanner::Find CreateMiniDump/WriteErrorDumpToFile`: GW inlined its crash-handler function in Reforged, so the old hook (found by "Crash.dmp" string) no longer matched; rewritten against two new patterns. **Fix:** Hook CreateMiniDump and WriteErrorDumpToFile via new byte patterns. *(medium confidence)*
- 2026-08-08 TB `d1d961d11` `Scanner::FindAssertion GmNpc.cpp msg.createParam`: Pinned assertion line 0x3fe no longer matched after GmNpc.cpp changed so frame hook never installed; dialog state went stale. **Fix:** Pass line 0 to match by file+message only.

### Game object treated as the wrong type (7)

- 2020-02-23 TB `c7854509b` `GW::Agent -> AgentLiving split, GetPlayer`: GWCA bump split Agent into AgentLiving/Item/Gadget; living-only fields were read via Agent* of other types (wrong struct layout). **Fix:** Use GetPlayerAsAgentLiving/GetTargetAsAgentLiving with null checks. *(medium confidence)*
- 2020-12-19 TB `f4c757bc9` `UI message 0x6 wParam`: Hook treated wParam as pointer with too-small threshold (0xffff), misreading UI message param; mis-assumed message layout. **Fix:** Raised pointer threshold to 0xffffff. *(low confidence)*
- 2020-12-19 TB `f5fa2b990` `GW::UI message type 0x6 wParam deref; GW::CtoS::SendPacket`: UI-message handler dereferenced wParam as pointer without verifying message type/lParam; trade and quest log messages also reached it and wParam was not a party-target struct. **Fix:** Filtered on type 0x6, !lParam, and validated first uint32 (target_type) before use; copied data. *(medium confidence)*
- 2024-05-21 TB `3bbb2d926` `GW::Agents::GetPlayerAsAgentLiving / GetPlayer vs GetCharacter`: GetPlayer returns the observed agent (an NPC) when observing, so equip/profession lookups used wrong/invalid agent. **Fix:** Use Agents::GetCharacter() which returns the actual player character. *(medium confidence)*
- 2024-06-20 TB `3c11e9220` `GW::Agents::GetPlayer -> GetControlledCharacter / GetObservingAgent`: GetPlayer returns observed agent / null in observer mode; code assumed it was own character. **Fix:** Switch to GetControlledCharacter/GetObservingAgent. *(medium confidence)*
- 2026-05-31 TB `2b090047f` `GW::ScrollableFrame vs ItemListFrame, SortHandler`: Frame was cast to wrong GW frame class (ScrollableFrame instead of ItemListFrame) leading to calling invalid methods; GWCA redefined types. **Fix:** Cast to ItemListFrame, use GetPage. *(medium confidence)*
- 2026-07-01 TB `53cc09ee6` `GW::UI child frame by index, TextLabelFrame::GetEncodedLabel`: Child frame read by hard-coded index and cast to TextLabelFrame; at skill trainers it is another frame type so the label pointer was garbage and wcslen crashed (majority of 8.29 dumps). **Fix:** Guard on trader/merchant-only BtnRequestQuote frame first.

### DLL boundary and version mismatch (5)

- 2022-10-03 TB `8bd441760` `GW::GameThread::Enqueue exported symbol`: Plugin resolved mangled export of Enqueue by hardcoded decorated name; signature changed from std::function&& to by-value so lookup/call mismatched (std::function across DLL boundary). **Fix:** Updated mangled name string.
- 2023-02-06 GWCA `b2b1b6f` `GameThread::Enqueue std::function`: std::function lambdas passed across DLL boundary break; removed export. **Fix:** Dropped GWCA_API from Enqueue (header-inline only).
- 2025-12-09 TB `b4132efb8` `GWCA exports (delay-load hook)`: A stale gwca.dll in the toolbox folder lacked/changed exports (struct layout in MapContext/MapMgr changed) causing random crashes; now delay-load failure asserts a clear message. **Fix:** Delay-load hook asserts when a gwca.dll proc is missing; crash handler hardened (TerminateProcess, SEH filter).
- 2026-05-07 TB `ae69fc7b9` `GetModuleHandleW("gwca.dll"), DisableHooks/Terminate`: Pre-existing gwca.dll of another version loaded; toolbox loaded second copy -> mismatch/crash. **Fix:** Terminate/unload old gwca before loading ours.
- 2026-06-09 TB `342b4b4ac` `gMod exports`: Two texture swappers corrupt hashing. **Fix:** Detect and refuse. *(low confidence)*

### Toolbox-only logic bugs (87)

- 2015-09-12 TB `4927e1c6c` `SendPacket static buffer`: Single static packet buffer was deleted/replaced while an earlier enqueued send still referenced it. **Fix:** Allocate per-call buffer freed in intermediary after send. *(medium confidence)*
- 2015-09-17 TB `afdf07ecc` `ShellExecute`: ShellExecute called without COM initialisation; fix not shown clearly in diff, mixed commit. **Fix:** Added proper initialisation. *(low confidence)*
- 2015-10-31 GWCA `37aa262` `calls_permanent_`: CallFunctions returned early when calls_ was empty so permanent calls never ran. **Fix:** Restructured to not early-return before permanent calls. *(medium confidence)*
- 2015-10-31 GWCA `b13483b` `calls_permanent_`: Duplicate of 37aa262: early return skipped permanent calls. **Fix:** Same restructure. *(medium confidence)*
- 2015-12-17 GWCA `3bbe5e5` `Channel struct`: Uninitialized Channel struct used. **Fix:** Value-initialize Channel.
- 2016-05-05 TB `302075d36` `SetWindowLong styles`: Changing window style while GW is in true fullscreen crashed. **Fix:** Detect fullscreen via style flags and refuse with a message. *(medium confidence)*
- 2017-03-11 TB `e0d2454a6` `pcon quantity`: Quantity initialized to -1 later used as unsigned/size. **Fix:** Init to 0. *(low confidence)*
- 2017-03-14 TB `58b87780d`: log.txt freopen/fopen fails when file already open by another copy; null FILE used. **Fix:** fopen_s with error check, null-guard logging.
- 2017-04-15 TB `2436766e2`: Stream released before use / empty download string parsed. **Fix:** Move Release, early-out on empty response. *(medium confidence)*
- 2017-11-18 TB `85db198b7`: WriteFile called with NULL lpNumberOfBytesWritten. **Fix:** Pass valid variable and log errors.
- 2018-03-07 TB `b2a87386d`: Wrong loop index (i instead of j) read alerts out of bounds. **Fix:** Use j.
- 2018-03-25 TB `7d3b33540`: JSON results parsed without handling empty result/query. **Fix:** Early-return on 0 results; clear lists. *(medium confidence)*
- 2018-05-21 TB `eb436b7a8`: Custom agent lookup null deref. **Fix:** if (!custom) continue. *(low confidence)*
- 2019-07-11 TB `1b1b91c8a`: Leaderboard vector grew each insert (emplace vs assign); speech bubble pending flag; not crash. **Fix:** assign instead of emplace. *(low confidence)*
- 2019-11-19 TB `fe7389ec1`: inifile deleted and set null in Save then used again; ownership moved to destructor. **Fix:** Delete inifile in destructor only. *(medium confidence)*
- 2020-03-01 TB `7ebf35030`: Mostly URL change; adds try/catch around JSON parse on websocket thread. **Fix:** Catch parse errors. *(low confidence)*
- 2020-03-27 TB `1b24c7830`: gmtime was passed pointer to a 32-bit system_time reinterpreted as 64-bit time_t. **Fix:** Copy to real time_t.
- 2020-03-27 TB `301c17cf3`: gmtime result null. **Fix:** skip if null. *(medium confidence)*
- 2020-05-05 TB `9071c0588`: CustomAgent members loaded from ini with hardcoded defaults rather than member init, leaving shape/size invalid for a new agent. **Fix:** Use member values as ini defaults. *(low confidence)*
- 2020-06-11 TB `9c3a8f72c`: Unsigned underflow of remaining time; null enc string. **Fix:** Use signed clock_t; null enc check. *(medium confidence)*
- 2020-08-24 TB `a40b6f603`: ImGui::DragInt used float format "%3.0f" triggering runtime assertion/format mismatch. **Fix:** Use %d format.
- 2020-09-16 TB `c27d8ef1d`: Polygon vertex buffer not invalidated on change; static color buffer init. **Fix:** Invalidate on changes. *(low confidence)*
- 2020-09-27 TB `585f19024`: Stale cached polygon buffers after erase; invalidated all polygons. **Fix:** Invalidate all polygons after removal. *(low confidence)*
- 2021-11-02 TB `4f11df004`: Log file creation failed (folder missing/permissions) and later writes crashed. **Fix:** Ensure folder exists, InitializeLog returns bool, abort loading with message box on failure. *(medium confidence)*
- 2022-05-01 TB `dd88a563a` `Resources::GetProfessionIcon (IDirect3DTexture9**)`: Texture pointer-to-pointer passed instead of dereferenced texture to ImGui button. **Fix:** Dereference pointer returned by GetProfessionIcon. *(medium confidence)*
- 2022-06-11 TB `31a9037d1` `agent->pos vs AgentLiving* living->pos`: Closest-agent search dereferenced living (null for non-living agents like items/gadgets) instead of agent; also render size defaults were zero. **Fix:** Use agent->pos; set member default sizes. *(medium confidence)*
- 2022-08-12 TB `960423f05`: vector resized without value init (elements uninitialised pointers deleted in destructor). **Fix:** resize(count,0). *(medium confidence)*
- 2022-08-21 TB `35aa39fdc` `GW::GameThread::Enqueue`: Lambda enqueued on game thread captured stack array (wchar_t message[len]) by reference; GameThread runs later so buffer dangling. **Fix:** Heap allocate message and delete in lambda.
- 2022-08-24 TB `11420285b`: custom_agents deleted in Invalidate() (called on device reset) but still referenced after; objects should live until destructor. **Fix:** Moved deletion into destructor. *(medium confidence)*
- 2022-09-04 TB `f28034e3e` `ImGui::IsKeyPressed`: Passed VK_* codes / GetKeyIndex to IsKeyPressed in newer ImGui requiring ImGuiKey enum, out-of-range assert/crash. **Fix:** Switched to ImGuiKey_* values. *(medium confidence)*
- 2022-09-26 TB `a60130796` `ini section iteration`: Null section name from ini enumeration passed to strncmp. **Fix:** Skip null section.
- 2022-12-10 TB `0f923ac67`: Modules without settings were drawn in settings UI (null/empty section). **Fix:** HasSettings override returns false. *(low confidence)*
- 2022-12-10 TB `7f621c0fb` `IDirect3DDevice9::CreateVertexBuffer`: Vertex buffer used after failed creation / lost device; initialized flag not reset. **Fix:** Reset initialized if buffer null and early return. *(medium confidence)*
- 2022-12-24 TB `b2f90c8c6` `CSimpleIni`: Returned null ini when file didn't exist, then dereferenced. **Fix:** Added LoadIni helper always returning valid ini.
- 2023-01-31 TB `d5fe57097`: Loop did not terminate when generated name empty (freeze). **Fix:** Break when tmp_name empty. *(medium confidence)*
- 2023-02-21 TB `6c2adea96` `GW::ItemModifier mod_struct, available_items`: Static vector of HotkeyEquipItemAttributes copies held malloc'd mod_struct pointers; shallow copies freed twice/dangling. **Fix:** Store heap-allocated attributes with explicit set() deep copy and free list. *(medium confidence)*
- 2023-04-21 TB `5d001ff38` `GW::StoC MessageGlobal handler, GetSettingBool`: Handler referenced removed/old setting and sender_name; whole guild-chat flash handler removed. **Fix:** Removed OnGlobalMessage handler. *(low confidence)*
- 2023-05-30 GWCA `c86980f` `SetActiveQuest UI message wparam`: Assertion required wparam non-null but clearing the quest passes 0, asserting/crashing. **Fix:** Removed the wrong wparam assertion.
- 2023-09-01 TB `cb78bb61a` `Twitch / chat message name replacement`: String replace loop on obfuscated/original maps broke (empty key handling, wrong direction) producing bad messages. **Fix:** Unified replace loop over proper map and added empty-key break. *(low confidence)*
- 2023-11-08 TB `4c322382b` `ImGui font stack`: Font stack popped multiple times on some path continuing after pop. **Fix:** Return immediately after pop.
- 2024-03-16 TB `0fa64d1e9` `UIMessage kLogChatMessage; GetLastLoggedMessage`: Handler ASSERTed that the last game-logged message equals the UI packet message, but GW does not log channel 7 so the assert fired; also read packet as raw wchar_t** instead of typed packet. **Fix:** Used typed kLogChatMessage packet and return silently on mismatch instead of ASSERT. *(medium confidence)*
- 2024-03-17 TB `a53859344`: Null-checked the wrong variable (extra_color vs _extra_color) then dereferenced _extra_color. **Fix:** Check _extra_color instead.
- 2024-03-17 TB `f56218703`: GetRemainingArgsWStr returned nullptr when input had no space and callers dereferenced it. **Fix:** Return empty string L"" instead of nullptr.
- 2024-05-24 TB `4e919abd8`: Recursive sub-url downloads could loop forever between wiki pages; &#39; in names broke matching. **Fix:** Added searched_urls cycle detection and html-entity decoding. *(low confidence)*
- 2024-05-24 TB `8d3cfdc81`: Corrupt on-disk texture repeatedly failed to load (D3D error) causing repeated failure/crash; no recovery. **Fix:** More retries and delete the file on unknown error so it is redownloaded. *(medium confidence)*
- 2024-06-29 TB `2abdbc508` `GW::UI::SendUIMessage(kUIPositionChanged), WindowID_Compass`: ResetWindowPosition returned true (meaning handled/blocked) when no reset was needed, which made callers swallow the message and freeze the compass; cause inferred. **Fix:** Return false when nothing was reset. *(low confidence)*
- 2024-07-26 TB `d89d1ca62`: waypoints was std::move'd then waypoints.size() was used (use-after-move). **Fix:** Copy instead of move.
- 2024-07-29 TB `6538dfcdc` `GW chat log ClearChatLog/InitChatLog funcs`: Single failed file load/save (disk error) hit an ASSERT and crashed. **Fix:** Retry load/save up to 10 times before asserting; added checked Clear/Init wrappers.
- 2024-08-02 TB `266d7df3a` `GW::GameThread::Enqueue; kClientActiveQuestChanged`: Enqueue lambda captured stack variable msg by reference; it dangled by the time the game thread ran (UB). **Fix:** Capture msg by value.
- 2024-10-30 TB `5c9b91dd8`: GetFriend(name) used null/empty name as map key lookup. **Fix:** Return nullptr for null/empty name.
- 2024-11-22 TB `21005a483` `ui_elements_enabled vector`: Range-for iterating ui_elements_enabled while a module draw toggled modules (modifying the vector), invalidating iterators. **Fix:** Iterate by index instead of iterator. *(medium confidence)*
- 2024-12-10 TB `4a199952d`: it = pending_messages.erase(it) followed by ++it in the for loop skipped/invalidated iterator. **Fix:** Restart scan with goto after erase.
- 2025-01-27 TB `bd51aab29` `queued_dialogs_to_send (map), GW::Agents::SendDialog`: Erased from the map via iterator and then kept using/incrementing the invalidated iterator. **Fix:** Range-for over structured bindings, erase by key then break/return. *(medium confidence)*
- 2025-02-19 TB `fd2ceef73`: Default font was only added when first_only; if disk font failed to load, atlas had no valid base font or null data was used. **Fix:** Always load default font; skip failed disk fonts; merge mode set correctly. *(medium confidence)*
- 2025-02-21 TB `db374708d`: ImGui table column count/ end calls mismatched when agent has no image; also &quot; in wiki text broke shout recognition. **Fix:** Compute has_image once and use consistently in table; replace &quot;. *(medium confidence)*
- 2025-05-08 TB `31c9defbe`: trim used find_last_not_of/find_first_not_of result without npos handling and strip_tags loop mis-parsed (precedence bug in while condition), looping forever and hanging worker thread. **Fix:** Handle npos in trim functions; rewrote strip_tags loop.
- 2025-12-06 GWCA `d60ffb1` `TemplateInfo.name`: name pointer uninitialised in template struct and read when not set by game. **Fix:** Default-initialise name to nullptr. *(medium confidence)*
- 2025-12-07 TB `d085555f3` `ctre regex over dialog text (std::string_view subject)`: The loop advanced the subject string_view with remove_prefix(std::distance(subject.begin(), m.end())) which invalidated/mis-advanced the range and looped/crashed; fix removes it. **Fix:** Removed the remove_prefix line. *(medium confidence)*
- 2025-12-21 TB `74941f109` `none`: Item erased from vector during ImGui draw then loop continued with invalid iterator / unbalanced PushID. **Fix:** PopID and break after removal. *(medium confidence)*
- 2026-01-09 TB `37d4907d6` `none`: Erase during ImGui draw followed by continued iteration. **Fix:** PopID and break after removal. *(medium confidence)*
- 2026-02-02 TB `09eadca97` `ctre regex over encoded text`: Same manual subject.remove_prefix(distance) bug as dialog module; invalidated range. **Fix:** Removed both lines. *(medium confidence)*
- 2026-02-04 TB `5db95491d` `std::filesystem::remove`: filesystem::remove/exists threw exception when gwca.dll locked. **Fix:** Use error_code overloads.
- 2026-02-20 TB `88b6f76de` `teambuilds vector`: Loop kept indexing teambuilds after element erased (cached size). **Fix:** Loop condition re-checks size.
- 2026-03-25 TB `6981a6b65` `GW::Agents npc IsSpirit/IsMinion`: Inverted filter (!npc || spirit) and state check logic wrong for stale tracking. **Fix:** Corrected conditions and unified buffer. *(low confidence)*
- 2026-03-29 TB `c4398748b` `agent array / compass range`: Enemies marked stale immediately when leaving radar rather than on re-entry. **Fix:** Stale only when in range of last-known pos. *(medium confidence)*
- 2026-04-05 TB `d7dc2b076` `GetControlledCharacter()->GetIsAlive`: Agents vanish during resurrection teleport, mis-marking stale. **Fix:** Skip stale detection while dead / first frame after respawn. *(medium confidence)*
- 2026-04-16 TB `a712d508b` `plugins_loaded vector, UnloadPlugin`: Iterating plugins_loaded while UnloadPlugin mutates it skipped plugins, later ASSERT(plugins_loaded.empty()). **Fix:** Snapshot vector before iterating.
- 2026-04-26 TB `22cc58ad0` `inventory.erase unique_ptr`: Used item pointer after erase freed it. **Fix:** Capture id before erase.
- 2026-04-27 TB `bddf97539` `GUID hashing`: reinterpret_cast<uint64_t*> on GUID (aliasing/misalignment) and missing Data4. **Fix:** std::bit_cast + hash_combine.
- 2026-05-02 TB `ddeece6ca` `kPartyAddHero UI message`: Count of expected heroes decremented by stale kPartyAddHero events for old heroes, completing stage early. **Fix:** Track pending hero ids. *(medium confidence)*
- 2026-05-11 TB `428486b94` `GW::Map::IsPreSearing`: Map list stale after pre-searing state changed. **Fix:** Build all, filter at runtime. *(medium confidence)*
- 2026-05-19 TB `01d6cf3a3` `ImGui window->DrawList`: ImGui window DrawList null/empty edge case. **Fix:** Added guards.
- 2026-05-19 TB `a8dbaf7d8` `std::filesystem directory iterator + remove`: Deleting while iterating directory invalidated iterator. **Fix:** restart iteration after removal. *(medium confidence)*
- 2026-05-29 TB `c41f9c9cb` `group_order vector`: Vector modified during iteration. **Fix:** vector_invalidated flag. *(medium confidence)*
- 2026-05-31 TB `8be0436f3` `OpenSettingsFile`: Nested OpenSettingsFile deleted ini being used by outer call (UAF). **Fix:** Reset flag after first open.
- 2026-06-02 TB `7df0a027f` `hotkey_groups map`: Empty labels collided in map, deleting groups. **Fix:** Skip registration for empty label.
- 2026-06-15 TB `c3017c612` `none`: Every touched map's full MilePath/visgraph kept until Terminate; unbounded growth could OOM the 32-bit DLL. **Fix:** Lazy visgraph build and LRU cache bounding per-map caches.
- 2026-06-22 TB `246f089c3` `Resources::GetPath`: Crash() resolved dump folder through GetPath which asserted again, re-entering Crash() recursively until secondary crash. **Fix:** Resolve crash folder defensively without asserts.
- 2026-06-24 TB `ab2a3f482` `none`: Particles persisted across zones with old-map positions/heights, causing visual banding. **Fix:** Reset particles when map id changes.
- 2026-08-08 TB `d44be8209` `OnNPCDialogUICallback, GW::Agents::GetAgentByID`: ResetDialog cleared dialog_info before last_agent_id was read so it stayed 0 and re-open became no-op. **Fix:** Capture agent inside ResetDialog and fall back to dialog_info.
- 2026-08-19 TB `1d40f48e6`: textwrap split comma-separated numbers mid-value, breaking build and corrupting data. **Fix:** Fixed 32 values per line with round-trip check.
- 2026-08-21 TB `47d550075` `GetNicholasSandfordItemInfo`: Used first matching table entry rather than soonest occurrence across 52-day cycle. **Fix:** Match by name across cycle and return soonest.
- 2026-08-22 TB `4b9fb5cb5` `abort / CRT handlers`: abort() raised SIGABRT routed back into Crash(); second entry reported bogus write failure. **Fix:** Track written dump path and remove CRT handlers before abort.
- 2026-08-31 TB `3cd5f4421` `GW quest paths, worker route results`: Async route results from worker applied to a quest path that had been recalculated/cleared; stale results overwrote state. **Fix:** Per-calculation id; discard results whose id mismatches. *(medium confidence)*
- 2026-09-22 TB `0501214ea` `D3D vertex buffer containers`: Copying markers shallow-copied D3D vertex buffer raw pointers leading to double release/UAF. **Fix:** Add move/copy ctors and std::move into vectors. *(medium confidence)*
- 2026-11-05 TB `74d062738` `NFD_OpenDialog`: Raw new std::string(filterList) crashes on null filterList/defaultPath and manual deletes; lambda copy handling. **Fix:** Capture std::strings by value with null-safe construction. *(low confidence)*
- 2026-11-24 TB `316fedb7a` `icon strings`: Pointer comparison of icon literals from different TUs tripped assert and crashed client. **Fix:** Compare with strcmp.

### Toolbox-only bounds bugs (26)

- 2015-12-25 TB `e743a40aa` `show[][] array`: Local show array sized MAX_PLAYERS but indexed up to 2*MAX_PLAYERS entries as the other arrays; moved to member sized *2. **Fix:** Made show a member sized MAX_PLAYERS*2. *(low confidence)*
- 2017-11-25 TB `052de7933`: argv[1] read when argc<=1 after argc semantics changed (argv[0]=command). **Fix:** Compare argc <= 1.
- 2018-06-13 TB `67d73e45e`: Empty vector back() access. **Fix:** Early return if empty. *(medium confidence)*
- 2019-03-15 TB `44b31137b` `map id loop`: Loop iterated map ids up to 730 beyond valid range of the table. **Fix:** Limit to 725. *(medium confidence)*
- 2019-10-04 TB `b437db0a2` `whisper recipient name`: Null name passed to handler. **Fix:** if (!name) return false.
- 2019-11-20 TB `4879093ca` `argv`: argv[1] read when absent; also %s with wchar string. **Fix:** Return early when no arg; %ls.
- 2019-11-26 GWCA `f4fb876` `GetPlayerArray()[player_id]`: Player array indexed without validity or range check. **Fix:** Added valid()/size check returning nullptr.
- 2020-02-06 TB `01c695adb` `searchable_map_names`: Loop relied on 0 sentinel in a static array that had none, running past the end. **Fix:** Iterate with explicit count.
- 2020-08-12 TB `022948c8e` `std::max_element on empty durations`: max_element on empty vector returns end(), dereferenced. **Fix:** Check it != end().
- 2021-03-13 TB `9734895cf` `GW::FriendListMgr::AddFriend; GW::Chat::SendChat`: Empty pending_whisper.charname passed to AddFriend; wcschr(message,' ')+1 etc unchecked. **Fix:** Guarded AddFriend with charname.size() check. *(low confidence)*
- 2021-03-14 TB `fba11769c` `whisper separator parsing`: separator_pos not found (null) was then used. **Fix:** Added if(!separator_pos) return. *(medium confidence)*
- 2021-09-21 TB `05f3e0251` `skill bitmask array length`: Zero-length skill data processed assuming at least one entry. **Fix:** Added if (len < 1) continue. *(medium confidence)*
- 2021-10-29 TB `9945f5823` `GameSrvTransfer packet; timers`: Timer values/instance_timer could overflow/underflow across map transitions with ad hoc tick arithmetic; refactored to chrono time_points and pre/post transfer handlers. **Fix:** Rewrote timer reset with steady_clock time points around GameSrvTransfer. *(low confidence)*
- 2021-11-22 TB `eb5aae180` `ispunct with out-of-range char`: ispunct called with char values outside -1..255 triggers CRT assert; safe_ispunct wrapper added. **Fix:** Added safe_ispunct and use it.
- 2021-12-05 TB `df46c4331` `GW::Chat::SendChat`: wcschr(message, ' ')+1 on NULL returns bad ptr. **Fix:** Check wcschr result before use.
- 2022-05-01 TB `dd88a563a` `sent log message data`: Sent-log entry with null msg data / empty used. **Fix:** Skip entries with null data (`if (!sent->msg.data()) continue`). *(medium confidence)*
- 2023-01-26 TB `e5b5493d7` `agent->hp_pips`: std::string(count,'>') with negative count from (int)ceil(hp_pips/0.001852) threw length_error. **Fix:** Only build string if hp_pips > 0.
- 2024-01-05 TB `965c8b06e` `argv`: argc < 1 check should be < 2 so argv[1] accessed out of range. **Fix:** Changed argc check to < 2.
- 2024-05-27 TB `f86e7637e` `GW::Items::CountItemByModelId`: Unsigned arithmetic (qty - stock/10 with size_t/uint) underflowed producing huge loop counts and a hang. **Fix:** Changed counts and loop indices to signed int.
- 2024-06-15 TB `d0482bd38`: Dereferenced begin() of empty unordered_map. **Fix:** Early return when container empty.
- 2025-06-03 TB `3d5fda777` `asset.FindChunk(FILENAMES_BBD), animations_chunk->filenames[0]`: FindChunk returned null and was dereferenced / filenames[0] used unchecked when reading model animations from the dat. **Fix:** Combined null check with readFromDat; also added Ventari/centaur.
- 2026-05-18 TB `0153d832c` `cost_so_far[vis.point_id]`: point_id out of range of cost vector. **Fix:** Range check.
- 2026-05-28 TB `61fcd76d1` `pt_portal_map, m_visGraph, portal maps`: Unchecked ids indexing vectors. **Fix:** Added range/null checks.
- 2026-06-08 TB `4261aaf79` `IDirect3DTexture9::LockRect, GetTexmodHash`: Row-copy sized from wrong bpp/format read past locked surface. **Fix:** Handle DXT formats, check pitch, SEH-guard.
- 2026-06-15 TB `5c92a7bbb` `GW::Vec2f / game coords projection`: Projecting other maps' game positions into the current map's game space overflows for distant maps. **Fix:** Route output in world-map coords; convert to game coords only where needed. *(medium confidence)*
- 2026-06-28 TB `374c25ec8` `IndexOf / nodes.data()`: IndexOf could return UINT32_MAX and AddNode would store through nodes.data()[0xFFFFFFFF] after bounds check was removed. **Fix:** Bail out when IndexOf is invalid.

### Toolbox threads: races and threads outliving the DLL (19)

- 2015-09-06 TB `86aa36b68` `TimerWindow::UpdateLabel, Map->GetInstanceTime`: GUI controls were updated from the main toolbox thread while rendered on render thread; update moved into endScene. **Fix:** Moved label update into render thread. *(low confidence)*
- 2015-09-13 TB `8d1c933d8` `Pcon UpdateUI`: Restructure; Pcons now update UI in render thread rather than main thread. **Fix:** Moved UI update into render thread. *(low confidence)*
- 2015-09-15 TB `8d0ce1973` `SetWindowLongPtr WndProc install`: Input handler (WndProc subclass) was installed from the render thread inside create_gui; moved to main thread init, plus self-destruct on missing files. **Fix:** Moved handler install into Exec. *(low confidence)*
- 2018-04-29 TB `075bdb7c3`: Worker thread/websockets destroyed late; destructor didn't terminate. **Fix:** Terminate joins worker, deletes websockets, called from destructor.
- 2020-10-15 TB `730ed0314` `async font thread`: Terminate/draw ran while font-loading thread still in flight. **Fix:** Return if !FontsLoaded; create DX9 device objects in loader. *(medium confidence)*
- 2022-10-28 TB `4f28bdf26` `std::thread vs CreateThread`: std::thread GWToolboxThread outlived/hung (zombie); reverted to CreateThread with volatile flags and exported Terminate to wait. **Fix:** Use CreateThread with thread_running flag and wait loop in Terminate. *(medium confidence)*
- 2022-10-28 TB `5f020ae5d` `std::thread`: Toolbox init thread not joinable/handled when GW closes; wrapped in std::thread joined on shutdown. **Fix:** Run init in std::thread member and manage join. *(medium confidence)*
- 2024-01-05 TB `01f23cda4` `pathing search data`: Concurrent pathing search access to shared data without mutex. **Fix:** Added std::mutex lock_guard. *(medium confidence)*
- 2024-08-15 TB `41bc2c03e`: decoded_ws was regex_replace'd in place while another thread could read it, producing torn string. **Fix:** Compute sanitised copy then move-assign. *(low confidence)*
- 2024-12-07 TB `fd6414b11` `detached worker thread`: Pathing worker thread outlived the DLL (stopProcessing didn't join); modules also toggled off per-category leaving some enabled; mile_paths not freed. **Fix:** Use shutdown() that joins worker, delete mile paths, toggle all remaining modules off. *(medium confidence)*
- 2024-12-14 TB `5c3bbfe14` `worker thread`: CanTerminate returned false while worker task pending even after terminate was signaled, so toolbox never finished terminating. **Fix:** Allow termination when pending_terminate is set.
- 2025-02-05 TB `3bfafd379` `worker thread pool, should_stop`: Terminating worker threads raced with their job loop (lock/unlock, detached std::thread*), leaving threads running on teardown. **Fix:** Replaced raw worker vector with WorkerThread class that owns/joins its thread. *(medium confidence)*
- 2025-11-09 TB `b5a600f91` `Resources::Download, GW::UI::GetFrameByLabel(L"btnExit")`: HoM achievements object destructor ASSERTs state != Loading while an async download callback still held it; also the exit-button hook matched any child_offset_id==3 frame, causing early assertion on exit. **Fix:** Download moved to worker task with distinct Fetching state; exit hook now verifies frame is btnExit. *(medium confidence)*
- 2026-01-30 TB `c595df7af` `worker thread join`: Worker destroyed while still running (unbounded/blocked wait then delete worker), crashing late after DLL unload. **Fix:** Signal should_stop and wait with bounded timeout before delete. *(medium confidence)*
- 2026-01-31 TB `eb1405812` `playing_audio_map / pending_audio`: playing_audio_map and pending_audio accessed from worker and main threads without lock; duplicate dialogue messages deleted playing objects. **Fix:** Added recursive mutex and duplicate suppression. *(medium confidence)*
- 2026-03-11 TB `638c81f9e` `none`: Raw-pointer audio objects guarded by nested mutexes produced deadlocks/UAF; refactored to shared_ptr. **Fix:** Rewrote module with shared_ptr. *(medium confidence)*
- 2026-04-09 TB `40037100d` `module Terminate, websocket thread`: Panic close ran module Terminate directly and destroyed websocket with thread joinable/assert; UB. **Fix:** Unified through UpdateTerminating(panicking), blocking Disconnect. *(medium confidence)*
- 2026-06-16 TB `0b244601f` `none (toolbox route caches)`: Per-quest workers concurrently wrote global route caches; a worker read a MilePath still being inserted (zeroed trapezoids) and crashed in TrapezoidPathfinder::Search. **Fix:** Added recursive route_mutex serializing builds; game-thread entry try-locks.
- 2026-07-06 TB `56ab4394b` `Resources::dx_jobs`: Terminate deleted GwImg while queued decode/upload tasks still held raw pointers; render thread wrote freed img->m_tex, heap corruption and game hang. **Fix:** Shared-own GwImg via shared_ptr and latch m_terminated before StopWorker.

### Toolbox-only C string, buffer and printf bugs (19)

- 2017-05-02 TB `81ee18f6c` `map type string`: Editable ImGui InputText on 11 byte buffer could overflow/ crash. **Fix:** Made it read-only. *(medium confidence)*
- 2019-09-30 TB `ae3159bb0` `std::string data() vs c_str()`: Passed std::string data() / %s with std::string, missing c_str() -> bad format arg. **Fix:** Used c_str() and const_cast.
- 2019-10-13 TB `5c1c46265` `swprintf %S/%s`: Narrow string passed to wide printf with wrong specifier. **Fix:** Convert via StringToWString with %s. *(medium confidence)*
- 2019-12-08 TB `6d2115464`: char buffer with snprintf for text later treated as wide; converted to wchar_t + StringToWString. **Fix:** Use wchar buffer and wnsprintfW. *(low confidence)*
- 2019-12-24 TB `1bf64d04c`: StringCchPrintf used %s with wide settings path when producing dump filename; travel window same-district logic also fixed. **Fix:** Use %ls; check Outpost instance for same-district test. *(low confidence)*
- 2021-01-21 TB `6709f24e3` `GW::Item encoded name/ info string`: Fixed 256-byte static info_string buffer overflowed by long encoded item strings; off-by-one check (> vs >=). **Fix:** Enlarged buffer to 1024 and changed check to offset >= _countof.
- 2021-09-21 TB `0592bb437` `Description() buffer / Item name`: Fixed char buffers (128/64) filled with snprintf of long descriptions/keynames overflowed or truncated unsafely; separate bufs concatenated into a header[128]. **Fix:** Rewrote to append into single header buffer with remaining-size tracking and ASSERT on snprintf failure. *(medium confidence)*
- 2022-03-25 TB `337d8977a` `narrow/wide string conversion`: Wide-to-narrow conversion of names containing diacritics threw/crashed; error strings mixed std::string and wstring. **Fix:** Added RemoveDiacritics, crash handling around conversions, switched error handling to wstring. *(medium confidence)*
- 2022-03-25 TB `d2f9c6294` `swprintf with va_list`: Passing va_list to swprintf instead of vswprintf corrupted formatted message. **Fix:** Use vswprintf with va_list.
- 2022-08-09 TB `886da2dac` `vsnprintf into char buf1[512]`: Fixed 512-byte buffer overflowed in conversion of long messages (also va_list reuse issue). **Fix:** Size via vsnprintf(NULL,0), malloc exact buffer. *(medium confidence)*
- 2022-09-18 TB `84288d3a0` `wcscpy/wcsncat into MAX_PATH buffers`: Fixed-size MAX_PATH buffers with wcsncpy/wcsncat (no NUL termination, overflow) replaced by std::filesystem/wstring. **Fix:** Use std::wstring/path instead of fixed buffers.
- 2024-05-19 TB `41a12e923`: Log::Error was passed a pre-formatted std::format string as printf format; response text containing % corrupted the format -> crash. **Fix:** Pass response via %s argument instead of pre-formatting.
- 2024-12-05 TB `f0323599e` `TextUtils::WStringToString(search->party_leader/message)`: strcpy into fixed char message[65]/sender[42] buffers overflowed with long names/messages. **Fix:** Replaced fixed char arrays with std::string.
- 2026-03-11 TB `54a621b53` `fopen(path.string()), std::filesystem`: path.string() narrowing then fopen with ANSI broke on non-ASCII paths; asserts/crash. **Fix:** Use std::ofstream(path) and wide-safe helpers.
- 2026-04-08 TB `596ad14a9` `GetModuleFileNameA`: ANSI GetModuleFileName into char[MAX_PATH] failed on non-ascii paths. **Fix:** Use GetModuleFileNameW.
- 2026-05-24 TB `6019f6f9b` `ImGui::InputText`: Passing capacity() and writing through data() past size is UB/off-by-one. **Fix:** Require max_length, resize before call.
- 2026-06-04 TB `48af0039b` `GuiUtils::ArrayToIni, EncString`: Persist encoded descriptions losslessly rather than narrowing decoded text. **Fix:** Store encoded string via ArrayToIni. *(low confidence)*
- 2026-08-15 TB `1a456ad2c` `api_key buffer`: 128-char buffer silently truncated long keys. **Fix:** Grow buffer to 512 and widen field.
- 2026-12-16 GWCA `985bd55` `SendChatChannelA swprintf`: %S in wide printf treated as wide string under MinGW so narrow message was read past its end. **Fix:** Use %hs.

### Toolbox-only init/shutdown ordering (ImGui context, logging, settings) (18)

- 2017-03-08 TB `cfa2b631a` `dx_hooker RemoveHook`: Message lists several hopeful crash fixes; diff shows DX hooks removed and settings saved/terminate before shutdown so hooks don't fire during teardown. **Fix:** Remove EndScene/Reset hooks before Sleep and terminate. *(low confidence)*
- 2020-05-27 TB `69124c393`: WSACleanup shut down Winsock refcount shared with GWLoginClient.dll, freezing GW packets. **Fix:** Removed WSACleanup calls. *(medium confidence)*
- 2020-07-30 TB `adb4522c0` `easywsclient dtor writing to stderr`: Websocket objects destroyed in destructor/static teardown wrote to stderr after CRT/console gone; large TradeWindow rewrite. **Fix:** Reworked websocket lifetime/termination. *(medium confidence)*
- 2021-05-10 TB `52e1645e3`: Logging within a destructor used logfile after it was closed; logfile not nulled. **Fix:** Set logfile = nullptr after closing (plus GWCA bump). *(medium confidence)*
- 2021-05-11 TB `aebd35844`: Log file handle left dangling / closed then used on exit. **Fix:** Reordered nulling of logfile after close. *(low confidence)*
- 2021-11-05 TB `af7c34d2c` `GW::PreGameContext, ImGui shutdown`: Self-destruct sequence ran/was gated incorrectly in WndProc when at char select (PreGameContext present) leading to OOM crash; moved destruction before the early-return gating. **Fix:** Restructured WndProc so destruction runs independent of pregame check, resetting WndProc hook. *(medium confidence)*
- 2021-11-07 TB `e3dc6020b` `ImGui context; hotkeys`: Hotkeys and window-manipulation chat commands used ImGui before context creation. **Fix:** Gate on imgui_initialized / ImGui::GetCurrentContext().
- 2022-03-24 TB `4db0fcaea` `sent/recv message linked lists`: Terminate iterated linked list while head non-null even when count was 0 (stale list after clear). **Fix:** Also require recv_count/sent_count nonzero. *(medium confidence)*
- 2022-08-21 TB `98d99bacf` `WM_CLOSE / SC_CLOSE, console ctrl`: Taskbar close sends WM_SYSCOMMAND/SC_CLOSE (not WM_CLOSE) and the console close event killed the process before toolbox could unhook in render loop. **Fix:** Handle SC_CLOSE too and install ConsoleCtrlHandler that sleeps to let WndProc self-destruct. *(medium confidence)*
- 2022-08-23 TB `d204d2011` `GW::UI::RemoveUIMessageCallback`: Destructor (running late, after GW state gone) called Invalidate and removed UI callbacks; moved into Invalidate override instead of destructor. **Fix:** Convert destructor into Invalidate() override and drop VBuffer virtual dtor calling Invalidate. *(medium confidence)*
- 2022-12-19 TB `0c699725e` `ImGui context`: Theme save used ImGui style before ImGui context created. **Fix:** Guard on ImGui::GetCurrentContext().
- 2022-12-27 TB `06c4b9999` `GW UI exit button interaction callback`: GW force-closed the process from the exit button bypassing toolbox shutdown, so hooks/threads torn down uncleanly; hook reroutes it to WM_CLOSE. **Fix:** Hook button interaction and send WM_CLOSE to run toolbox self-destruct. *(medium confidence)*
- 2024-04-27 TB `72fd3c9d1`: Plugin DLLs were never FreeLibrary'd on terminate, leaving toolbox dll resident. **Fix:** Call FreeLibrary(p->dll) before deleting plugin entry. *(medium confidence)*
- 2024-05-01 TB `64e30ace7`: FreeLibrary on a plugin was done without clearing plugin.dll, so a second unload freed the library/used a dangling handle again. **Fix:** Free library on unload and null plugin.dll. *(medium confidence)*
- 2024-08-22 TB `e59a8db57` `HallOfMonumentsAchievements, RefreshAccountCharacters, ParseCompletio…`: Completion data was parsed/refreshed in Initialize (before settings/characters ready) and objects could be deleted while still Loading. **Fix:** Moved parse/refresh into LoadSettings and added destructor ASSERT(state != Loading). *(medium confidence)*
- 2026-01-08 TB `5d75dfa4a` `module Terminate order`: Toolbox close hung because ForceTerminate ran module Terminate directly rather than through the terminating state machine. **Fix:** ForceTerminate goes through UpdateTerminating(0, panicking=true). *(medium confidence)*
- 2026-05-21 TB `fd087bc2a` `ImGui::FindWindowByName`: SaveSettings called after ImGui context destroyed. **Fix:** Check GetCurrentContext.
- 2026-08-04 TB `9f570ba24` `ImGui::GetIO()`: ImGui context lives on render thread lifecycle but UI callbacks/Update run on game thread; GImGui null so GetIO() faulted at 0x104. **Fix:** Guard with ImGui::GetCurrentContext().

### D3D resources released after the device is gone (10)

- 2015-08-19 TB `105faabc7` `OSHGui renderer, EndScene/Reset hooks`: Renderer was not kept so GUI could not be reset on device reset; zone loads crashed. Also fetched original func pointers once. **Fix:** Keep renderer pointer, reset OSHGui properly, cache orig funcs. *(low confidence)*
- 2020-05-27 TB `e00d4ed9c` `IDirect3D vertex buffers`: Vertex buffers released after D3D torn down. **Fix:** Invalidate all renderers in Minimap::Terminate.
- 2020-06-10 TB `f5e8dc97d`: Texture released in destructor after d3d9 closed; moved to Terminate. **Fix:** Release in Terminate, not destructor.
- 2023-01-28 TB `08cf3ee3e` `D3D vertex buffers`: VBuffer destructors released D3D resources after the device was torn down; moved to explicit Terminate(). **Fix:** Replace destructors with Terminate() override. *(medium confidence)*
- 2023-01-28 TB `f015238b0` `VBuffer::Terminate`: EffectRenderer constructor/LoadDefaults and missing Terminate order caused runtime crash; added VBuffer::Terminate. **Fix:** Removed ctor LoadDefaults and call VBuffer::Terminate. *(low confidence)*
- 2026-03-26 TB `7609805a7` `IDirect3DVertexBuffer9`: Vertex buffers destroyed after D3D device gone because owners forgot Invalidate/Terminate. **Fix:** Added destructor assert and Terminate loops. *(medium confidence)*
- 2026-03-27 TB `a603f9bb1` `D3DCircle buffers`: More static D3D buffers not terminated before device release. **Fix:** Register compass_circle, add ~Effect() Terminate. (same bug as `7609805`) *(medium confidence)*
- 2026-05-02 TB `e5d1ee6d8` `IDirect3DVertexBuffer9::Release`: Vertex buffer destructor released after D3D unload. **Fix:** Explicit Terminate in owners; destructor only asserts.
- 2026-05-28 TB `0510af021` `D3DVertexBuffer destructor`: Destruct with active D3D buffer triggers assert. **Fix:** Destructors call Terminate.
- 2026-06-29 TB `439abc327` `Minimap::Render, mission map overlay`: Mission map drew minimap overlay after the Minimap module was turned off and its render resources were gone. **Fix:** Added Minimap::IsEnabled and gated render/overlay/click-to-target.
- 2026-07-13 TB `3e6a67fc1` `d3d9.dll, hooked D3D device`: GW frees d3d9.dll during teardown while hooked device state triggers driver callbacks into unmapped memory. **Fix:** Pin d3d9.dll with GetModuleHandleExW PIN flag. *(medium confidence)*

### Heavy work blocking the game or render thread (freezes) (4)

- 2019-10-13 TB `5c1c46265` `ImGui font loading`: Loading 20MB CJK font blocked the game thread; moved to std::thread, plus %S/%s wide/narrow printf fixes. **Fix:** Async font loading with FontsLoaded() gate; StringToWString for formats. *(medium confidence)*
- 2026-06-07 TB `1a29d01f6` `gMod SetFiles`: Heavy gMod SetFiles ran inline on render/game thread causing hitches. **Fix:** Moved to worker thread with generation counter.
- 2026-06-12 TB `51220bd22` `GW map trapezoids / blockedPlanes`: Full BFS+rasterization ran synchronously on the render/draw thread, hanging it ~250ms. **Fix:** Snapshot trapezoids on game thread and run rasterization on a worker, swapping buffer back.
- 2026-07-07 TB `f19f02340` `Resources DX queue`: Dat mapping/MFT parse/decompress ran inside DX task drained synchronously on render thread, stalling the game. **Fix:** Move read/decode to worker pool; only GPU upload on DX thread.

### Real fixes whose cause the diff doesn't show (18)

- 2015-10-04 TB `4b298a4e6` `WndProc handler -> GWCA calls`: API crashes from inside the subclassed WndProc swallowed with SEH; cause not fixed. **Fix:** Wrapped WndProc in __try/__except. *(low confidence)*
- 2015-11-15 TB `0e8e3f839` `GetTarget/GetPlayer in UpdateUI`: Simplified update code to try to fix freezes; cause uncertain. **Fix:** Rewrote UpdateUI and bumped GWCA. *(low confidence)*
- 2016-01-07 TB `92e65b176`: Submodule bump claimed to stop crashes; diff only shows hash. **Fix:** Updated GWCA. *(low confidence)*
- 2016-09-06 TB `3ab9f4a7f` `GetAgentByID / agent array`: Packet callback fetched agents via GetAgentByID; change switched to direct array index; exact failing cause not visible (later commit adds bounds check). **Fix:** Reworked to use agent array lookup. *(low confidence)*
- 2017-03-13 TB `9698d4576` `StoC P084/P085 message_buff`: Message mentions fix for filtered guild/alliance messages; diff adds kill_next_msgdelivery handling in P084 handler; cause not clear. **Fix:** Handle msgdelivery kill flag in P084 as well. *(low confidence)*
- 2017-11-05 TB `1c8aa91dc` `message_buff, GetPlayerNameByLoginNumber`: Message claims crash on zoning fixed, diff adds ignore-by-sender infra; cause not evident. **Fix:** Restructured filter checks; added sender lookup. *(low confidence)*
- 2021-07-10 GWCA `7c6ae20` `DecodeStringCallback`: Refactored decode string hook; occasional GW-side crash so feature disabled. Cause unknown. **Fix:** Disabled post-handling of decoded strings. *(low confidence)*
- 2022-02-28 TB `f35b34e60` `GW::StoC MapLoaded; skill names EncString`: Refactor; "modified chat commands to avoid crashes" - replaced std::wstring concatenation with fixed-buffer swprintf and moved MapLoaded handler to post-callback so state ready; specific crash unclear. **Fix:** Large rewrite; MapLoaded now RegisterPostPacketCallback. *(low confidence)*
- 2024-12-01 TB `f0ef1889a` `GW::PartyMgr invite/decline, /reinvite`: Only a GWCA submodule bump; referenced commits are no longer in repo so cause is not determinable. **Fix:** GWCA bump. *(low confidence)*
- 2025-04-26 TB `53d28227f` `GW::UI::ButtonFrame::Create, Frame SetLabel`: Only a GWCA binary/header bump (adds ButtonFrame::Create, SetLabel); actual cause not visible in sources. **Fix:** GWCA rebuild. *(low confidence)*
- 2025-06-07 TB `7494e2ada` `GW::UI::SetPreference (vsync)`: Only GWCA binary/version bump in the diff; cause not visible. **Fix:** GWCA rebuild. *(low confidence)*
- 2025-06-09 TB `56b9c03ba` `speech bubble UI message, GW::Map::GetInstanceType, IsInParty`: Large rewrite adding per-instance-type speech settings and api key null checks; exact crash cause not isolable from diff. **Fix:** Added explorable/outpost speech-bubble options and GetApiKey checks. *(low confidence)*
- 2025-06-11 TB `d7a709377`: Message says a crash with whisper redirect was fixed, but the only logic diff is the WndProc guard changing from !GetPreGameContext() to CanRenderToolbox(); cause not shown (GWCA dll also bumped). **Fix:** WndProc now bails unless CanRenderToolbox() && initialized. *(low confidence)*
- 2025-12-07 GWCA `2d06971` `kOpenTemplate UI message callback`: Crash on opening template links not understood; handler registration commented out. **Fix:** Disabled the callback. *(low confidence)*
- 2025-12-27 TB `222b6fd6b` `MapContext::map_type`: GWCA bump only: MapContext first field named map_type, Scanner FindUseOfAddress removed; actual fixes in binary. **Fix:** Updated GWCA dll/headers. *(low confidence)*
- 2026-01-29 TB `845463e04` `SkillbarMgr save template`: Message only; GWCA binary change. **Fix:** not visible *(low confidence)*
- 2026-06-02 TB `7e4379a18`: Message-only fix, GWCA binary changed; diff shows only Deldrimor title mapping. **Fix:** not visible *(low confidence)*
- 2026-06-30 TB `8f4ee20ee` `GW::UI::TriggerFrameRedraw, frame->position`: Writing game frame->position and forcing redraw suspected of causing UI draw bugs/crashes; restore disabled as regression test. **Fix:** Commented out position restore. *(low confidence)*
