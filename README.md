# gwca_open

An open-source reimplementation of GWCA 4.13.2's C interface, built from the original open GWCA (branch `master`,
also at https://github.com/JaborGW/GWCA) and the current GWCA headers. It doesn't have to match the closed `gwca.dll`
byte for byte: it exports the same C functions with the same headers, so anything built against GWCA 4.13.2 binds to
`gwca_open.dll` unchanged.

The first goal is everything the speedrun plugins use, running alongside the toolbox's own closed GWCA: the toolbox
keeps `gwca.dll`, the plugins bind `gwca_open.dll`. [docs/coverage.md](docs/coverage.md) shows how far along that is.

### Credits

ACB, Harboe: the original GWCA project, where most agent array and CtoS functions come from.
ACB, \_rusty, miracle444: GWLP:R work on StoC packets; the StoC handler derives from the GWLP Dumper.
Miracle444, TheArkanaProject: the GWA2 project.

## Layout

```
include/GWCA/        the API: GWCA 4.13.2's headers plus compile-time contracts; the C ABI is upstream's, unchanged
upstream/            the release's own headers and pin (gwca.json), unchanged: what include/ is checked against
src/                 the implementation, one file per area (Agents, Chat, UI, ...)
src/Lookup.h         every address found in the client is a registered Lookup (see below)
tools/gen_exports.py generates a stub for every export src/ doesn't implement (run by the build)
tools/apply_contracts.py  marks game-thread functions and nullable getters in the headers (after an upstream update)
tools/check_abi.py   checks the headers still bind to the closed gwca.dll: exports, ABI version, runtime layout
tests/BindTest.cpp   loads gwca_open.dll like a consumer and binds all 550 exports
tests/PatternTests   runs every Lookup against client binaries offline
tests/contracts/     what -Wthread-safety and the nullability analyzer must flag, and must accept
docs/coverage.md     which plugin needs what, and what's done (tools/coverage_report.py)
docs/contracts.md    the contracts: game-thread functions, nullable getters, how to check your code
docs/crash-history.md  the bugs fixed in GWCA and GWToolbox++ since 2015, by cause
test-data/Gw.exe     (git-ignored) the client the tests run against; never commit a client
```

## Building

```
python build.py                 # release: bin/Release/gwca_open.dll, then the tests
python build.py --preset debug
```

llvm-mingw comes from `LLVM_MINGW_ROOT` or a GWToolboxpp checkout next to this one; Ninja from the PATH or Visual Studio.

## How it works

- **Exports.** Every native export of `RuntimeLayout.h` exists. Unported ones are generated stubs: they log their name
  once (OutputDebugString) and return zero, so a consumer binds and fails softly instead of refusing to load.
- **Inside the dll** code calls the headers' own inline wrappers (`GW::Agents::GetAgentArray()`), which go through the
  same call table consumers use: `DllMain` binds the dll to itself.
- **Scanning** reads a fresh image mapping of `Gw.exe` from disk, not the module in memory, so another library's hooks
  (the toolbox's GWCA) can't hide or alter the bytes a pattern looks for. Results are translated to module addresses.
- **Hooks** use MinHook, which chains onto a function another library has already hooked. Thunks are followed using the
  file's bytes, so we never follow a jmp into the other library's detour. The dll pins itself before its first hook and
  never unhooks: unhooking out of order would restore bytes another library has since hooked over.
- **Lazy start.** Nothing is scanned or hooked until something needs it.
- **Contracts.** The headers mark which functions need the game thread (`GWCA_GAME_THREAD`, checked by clang's
  `-Wthread-safety`) and which getters can return null (`GWCA_NULLABLE`, checked by the static analyzer): the two
  commonest causes of crashes in GWCA's history. Attributes only, so the ABI is unchanged. gwca_open's own sources build
  with them, with libc++ hardening and stack canaries, and its game-thread exports note calls from other threads once
  (OutputDebugString). See [docs/contracts.md](docs/contracts.md).
- **StoC packets** must be intercepted by hooking the function that dispatches into the game server's handler table,
  not by swapping table entries as the original GWCA did. Measured in-game (2026-11-26, closed GWCA 4.13.1): the
  closed GWCA swaps one entry when the toolbox first registers a callback for that packet type and writes the game's
  handler back when the last one goes. It saves the game's handler, never what is in the table, so the two libraries
  can't loop, but each of those writes silently drops another library's swapped entry.

## Lookups and their tests

Every client address is a `GWCA_LOOKUP(name, kind, anchors...)` in the file that uses it. The kind is what the
address must be (function start, `.data` global, `.text` address); each anchor is a byte pattern or an assertion
(source file + message) plus a step (deref an operand, follow a call, scan back to the function start, find the
global loaded just before). `gwca_pattern_tests <Gw.exe or folder>` maps each client without running it and checks
every lookup: it resolves, it's the right kind, and every anchor matches exactly once and agrees.

**Every lookup you add or change gets this coverage automatically, and must pass on every client in the backups**
(`gwca_pattern_tests <folder>` finds `Gw.exe` and `GwNNNNN.exe` in it), not just the current one: how a pattern survived past updates is the
best evidence of how it will survive the next. What that history has shown so far:

- **An anchor resolves only where it matches as often as declared** (once, by default). A short pattern that an
  update makes ambiguous then fails cleanly instead of resolving to whichever match comes first: SendUIMessage's
  tail-call pattern matched a second function in builds 38219-38291, and the first match was the wrong one.
- **Anchor on assertions where you can.** File paths change case between builds (`frapi.cpp` became `FrApi.cpp`),
  so assertion files are matched case-insensitively; messages are stable. Line numbers aren't: leave them out, and if
  a message is shared by several functions it can't be an anchor.
- **Scan back to the function start** rather than using a fixed offset from an anchor to a function.
- **Keep offsets short** and close to the anchor: a fixed offset across unrelated code breaks when that code changes
  (PreGameContext's `+0x34` held for two years, then moved by two bytes).
- **Mask what the compiler is free to change** inside patterns: struct offsets (`89 7E ??`) grow with the client's
  structs, and register choices change (`cmp ecx, [X]` in 2024 became `cmp eax, [X]`).
- **A second anchor** from a different part of the client is worth adding when it is genuinely independent.
- **Offsets only inside the matched bytes.** To reach something further away, search for its shape from the anchor
  (a `refine` step with `FindInRange`: "the call after `push 8; push reg`", "the global in the next `cmp reg, [X]`").
- **Don't count bytes across an assertion's `push line`:** it is 2 bytes while the line is below 80h and 5 bytes after
  that, so an offset over it breaks when code is added above the assertion in its source file. Search for the shape
  instead (`GlobalCompareBefore`, `ObjectLoadBefore`, `GlobalLoadBefore`).
- **Shared assertions:** narrow them with `context` (bytes that must be at a fixed offset from the site, e.g. the
  `cmp ebx, ??; jae` before it) instead of the line number; `count` declares an anchor that must match N places.
- **Constants beat code:** seed constants (the label hash), sizes and counts (the skill count after the skill table)
  survive recompiles that reshuffle the code around them.
- **Tables are verified, not trusted:** a `Constant` (.rdata) lookup checks its first entries against the headers'
  layout (`GWCA_LOOKUP_LAYOUT_CHECKED`); clients older than that layout report "older layout", not a failure.
- **`variant`** marks one of several code shapes across builds, absent in some clients by design; prefer an anchor
  that works for all shapes where there is one.

Game client backups (e.g. `D:\Spiele\gwclientbackup`) are only ever read in place: never start, modify or overwrite them.
The tests map them with `DONT_RESOLVE_DLL_REFERENCES`, which runs none of their code.

Tools for finding patterns: `tools/disasm.py` (disassemble around an assertion, a byte pattern or an address in any
client), `tools/relocate.py` (re-find a function of an old client in a newer one through the assertions inside it),
and `tools/legacy_scan_report.py` (how the original GWCA's patterns fare on a client).

Plugins built against gwca_open (the toolbox's `GWTOOLBOX_PLUGINS_OPEN_GWCA`, branch `open-gwca`) are checked as they
link: `tools/check_plugin_link.py` runs `plugin_exports.py --check` on the plugin's sources, and a plugin that uses an
export gwca_open only stubs fails its build, with its dll deleted.
