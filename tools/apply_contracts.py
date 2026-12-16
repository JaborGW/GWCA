"""Applies the contract markers to the GWCA headers (docs/contracts.md); idempotent. Run it after taking new upstream
headers, then tools/check_abi.py.

  GWCA_NULLABLE      every pointer-returning getter (Get*) of the C++ API and Agent::GetAs*: every one can be null in
                     some game state (login screen, loading, an id that isn't there).
  GWCA_GAME_THREAD   the functions in GAME_THREAD: they call into the game and neither the closed GWCA nor gwca_open
                     moves them onto the game thread. Declarations and the inline overloads next to them are marked.

usage: apply_contracts.py <include dir> [--check]   (--check: change nothing, exit 1 if anything is unmarked)
"""
import pathlib
import re
import sys

# By header: the C++ API functions that must be called on the game thread. The crash history (docs/crash-history.md)
# has each of them, or a sibling doing the same thing, crashing when called from elsewhere. Functions that enqueue
# themselves are deliberately absent: the SetPreference family, Keypress's key-up, LoadSkillTemplate, WriteChat(Enc).
GAME_THREAD = {
    "Managers/AgentMgr.h": ["SendDialog", "ChangeTarget", "Move", "InteractAgent"],
    "Managers/SkillbarMgr.h": ["UseSkill", "UseSkillByID"],
    "Managers/ItemMgr.h": ["MoveItem"],
    "Managers/MapMgr.h": ["TravelByRegion", "TravelByDistrict", "Travel"],
    "Managers/QuestMgr.h": ["SetActiveQuestId"],
    "Managers/UIMgr.h": ["SendFrameUIMessage", "SendUIMessage", "Keydown", "Keyup", "Keypress", "AsyncDecodeStrToBuffer",
                         "AsyncDecodeStrWithCallback", "AsyncDecodeStr"],
    "Managers/ChatMgr.h": ["SendChatCurrentA", "SendChatCurrentW", "SendChatChannelA", "SendChatChannelW", "SendWhisper",
                           "SendChat"],
}

# `[inline] [const] Type[<...>] *[*]` then the getter's name: the declaration of a pointer-returning getter.
RETURN = r"(?:inline\s+)?(?:const\s+)?[\w:]+(?:\s*<[^;(){}]*>)?\s*\*+"
FREE_GETTER = re.compile(rf"^(\s*{RETURN})\s*(Get\w+\s*\()")
MEMBER_GETTER = re.compile(rf"^(\s*{RETURN})\s*((?:Agent::)?GetAs\w+\s*\()")


def mark_nullable(rel, lines):
    pattern = MEMBER_GETTER if rel == "GameEntities/Agent.h" else FREE_GETTER
    changed = 0
    for i, line in enumerate(lines):
        if 'extern "C"' in line or "GWCA_NULLABLE" in line:
            continue
        match = pattern.match(line)
        if match:
            lines[i] = f"{match.group(1)} GWCA_NULLABLE {match.group(2)}" + line[match.end():]
            changed += 1
    return changed


def mark_game_thread(rel, lines):
    names = GAME_THREAD.get(rel, [])
    # Only the declarations at the top; the inline definitions below `#if !defined(GWCA_BUILD_EXPORTS)` inherit them.
    end = next((i for i, line in enumerate(lines) if line.startswith("#if !defined(GWCA_BUILD_EXPORTS)")), len(lines))
    # A declaration, not a statement calling the function (`return MoveItem(...);` inside an overload's body).
    declaration = re.compile(rf"^\s*(?!(?:return|else|case)\b)(?:inline\s+)?[\w:<>]+[\s*&]+(?:{'|'.join(names)})\s*\(") if names else None
    changed = 0
    for i in range(end):
        line = lines[i]
        if not declaration or not declaration.match(line) or 'extern "C"' in line or "GWCA_GAME_THREAD" in line:
            continue
        stripped = line.rstrip()
        if stripped.endswith(");"):
            lines[i] = stripped[:-2] + ") GWCA_GAME_THREAD;" + line[len(stripped):]
        elif ") {" in line:
            at = line.index(") {")
            lines[i] = line[:at] + ") GWCA_GAME_THREAD {" + line[at + 3:]
        elif stripped.endswith(")"):
            lines[i] = stripped + " GWCA_GAME_THREAD" + line[len(stripped):]
        else:
            raise SystemExit(f"{rel}:{i + 1}: can't place GWCA_GAME_THREAD: {line.strip()}")
        changed += 1
    return changed


def main():
    root = pathlib.Path(sys.argv[1]) / "GWCA"
    check = "--check" in sys.argv[2:]
    total = 0
    for path in sorted(root.glob("*/*.h")):
        rel = path.relative_to(root).as_posix()
        if path.parent.name not in ("Managers", "Context") and rel != "GameEntities/Agent.h":
            continue
        raw = path.read_bytes()
        eol = "\r\n" if b"\r\n" in raw else "\n"
        lines = raw.decode("utf-8").split(eol)
        changed = mark_nullable(rel, lines) + mark_game_thread(rel, lines)
        if changed:
            total += changed
            print(f"{rel}: {changed} {'unmarked' if check else 'marked'}")
            if not check:
                path.write_bytes(eol.join(lines).encode("utf-8"))
    print(f"{total} declarations {'unmarked' if check else 'marked'}" if total else "all contracts in place")
    return 1 if check and total else 0


if __name__ == "__main__":
    sys.exit(main())
