"""Checks that our headers keep GWCA's C ABI, so anything built against include/ still binds to the closed gwca.dll.

Must match upstream exactly: every extern "C" export declaration, Utilities/Version.h (the ABI version) and
RuntimeLayout.h (export names, order and schema). Everything else may differ, and is listed: headers that differ only by
our contracts (GWCA_GAME_THREAD, GWCA_SAFE_POINT, GWCA_NULLABLE, GWCA_CLANG_ATTRIBUTE) and headers with other changes.

usage: check_abi.py <our include dir> <upstream include dir> [--diff]   (--diff: show the other changes)
"""
import difflib
import pathlib
import re
import sys

EXACT = ["GWCA/Utilities/Version.h", "GWCA/RuntimeLayout.h"]
EXPORT = re.compile(r'extern\s+"C"\s+GWCA_API\s+[^;{]*?__cdecl\s+GW\w+\s*\([^;{]*?\)\s*noexcept\s*;', re.S)
CONTRACT = re.compile(r"\s*\bGWCA_(?:GAME_THREAD|SAFE_POINT|NULLABLE)\b|\s*\bGWCA_CLANG_ATTRIBUTE\((?:[^()]|\([^()]*\))*\)")


def read(path):
    return path.read_bytes().decode("utf-8", errors="replace").replace("\r\n", "\n")


def strip_comments(text):
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S)
    return re.sub(r"//[^\n]*", " ", text)


def normalize(text):
    return " ".join(text.split())


def normalize_tokens(text):
    """Whitespace only matters between two words: `Agent *Get` and `Agent * Get` are the same declaration."""
    return re.sub(r"\s*([^\w\s])\s*", r"\1", normalize(text))


def exports(text):
    return {normalize(match) for match in EXPORT.findall(strip_comments(text))}


def main():
    ours_root, upstream_root = (pathlib.Path(arg) for arg in sys.argv[1:3])
    show_diff = "--diff" in sys.argv[3:]
    diffs = []
    errors = []
    contracts_only, other_changes, ours_only = [], [], []
    our_exports, upstream_exports = set(), set()

    for upstream in sorted(upstream_root.rglob("*.h")):
        rel = upstream.relative_to(upstream_root).as_posix()
        ours = ours_root / rel
        if not ours.exists():
            errors.append(f"{rel}: missing from our headers")
            continue
        theirs_text, our_text = read(upstream), read(ours)
        upstream_exports |= exports(theirs_text)
        our_exports |= exports(our_text)
        if rel in EXACT:
            if our_text != theirs_text:
                errors.append(f"{rel}: must match upstream exactly")
            continue
        if our_text == theirs_text:
            continue
        if normalize_tokens(CONTRACT.sub("", our_text)) == normalize_tokens(theirs_text):
            contracts_only.append(rel)
        else:
            other_changes.append(rel)
            if show_diff:
                diff = difflib.unified_diff(theirs_text.splitlines(), CONTRACT.sub("", our_text).splitlines(),
                                            f"upstream/{rel}", f"ours/{rel} (contracts stripped)", lineterm="", n=1)
                diffs.append("\n".join(diff))

    for ours in sorted(ours_root.rglob("*.h")):
        rel = ours.relative_to(ours_root).as_posix()
        if not (upstream_root / rel).exists():
            ours_only.append(rel)
            our_exports |= exports(read(ours))

    for missing in sorted(upstream_exports - our_exports):
        errors.append(f"export changed or removed: {missing}")
    for added in sorted(our_exports - upstream_exports):
        errors.append(f"export added (the closed gwca.dll doesn't have it): {added}")

    print(f"{len(upstream_exports)} exports match upstream" if not errors else "C ABI differs from upstream:")
    for error in errors:
        print(f"  ERROR {error}")
    for title, files in (("only our contracts", contracts_only), ("other changes", other_changes), ("our own headers", ours_only)):
        if files:
            print(f"{title} ({len(files)}): {', '.join(files)}")
    for diff in diffs:
        print(diff)
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
