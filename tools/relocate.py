"""Re-finds a function of an old client in a newer one, through the assertions inside it.

    relocate.py <old Gw.exe> <new Gw.exe> <hex pattern with ??> <offset> <call|start>

Resolves the pattern in the old client (`call`: follow the call at match+offset; `start`: scan back from match+offset
to the function's prologue), lists every assertion (file, message) inside that function, and for each one shows the
functions in the new client that contain it, with how many sites it has there. An assertion with one site in the
new client is a candidate anchor.
"""
import re
import struct
import sys

sys.argv, ARGS = sys.argv[:1], sys.argv[1:]
exec(open(__file__.replace("relocate.py", "disasm.py")).read().split("def main")[0])


def string_at(image, base, va):
    offset = va - base
    if not 0 <= offset < len(image):
        return None
    end = image.find(b"\0", offset, offset + 300)
    return image[offset:end].decode("latin-1") if end > 0 else None


def function_start(image, base, va):
    at = va - base
    for _ in range(0x2000):
        if image[at] == 0x55 and image[at + 1] == 0x8B and image[at + 2] == 0xEC and image[at - 1] in (0xCC, 0xC3, 0x90):
            return at + base
        at -= 1
    return None


def function_end(image, base, start):
    at = start - base
    while not (image[at] == 0xCC and image[at + 1] == 0xCC):
        at += 1
    return at + base


def assertions_in(image, base, start, end):
    found = []
    for at in range(start - base, end - base - 10):
        if image[at] == 0xBA and image[at + 5] == 0xB9:
            file = string_at(image, base, struct.unpack_from("<I", image, at + 1)[0])
            message = string_at(image, base, struct.unpack_from("<I", image, at + 6)[0])
            if file and message and file[1:2] == ":":
                found.append((file.split("\\")[-1], message))
    return found


def main():
    old, new, pattern, offset, mode = ARGS[0], ARGS[1], ARGS[2], int(ARGS[3], 0), ARGS[4]
    image, base, sections = load_image(old)
    sites = pattern_sites(image, base, sections, pattern)
    if len(sites) != 1:
        sys.exit(f"pattern has {len(sites)} sites in the old client")
    at = sites[0] + offset
    if mode == "call":
        target = at + 5 + struct.unpack_from("<i", image, at - base + 1)[0]
    else:
        target = function_start(image, base, at)
    end = function_end(image, base, target)
    print(f"old function {target:#x}..{end:#x}")
    new_image, new_base, new_sections = load_image(new)
    for file, message in dict.fromkeys(assertions_in(image, base, target, end)):
        new_sites = assertion_sites(new_image, new_base, new_sections, file, message)
        starts = sorted({function_start(new_image, new_base, s) for s in new_sites})
        print(f"  {len(new_sites)} site(s) in {len(starts)} function(s): {file} / {message!r} -> {[hex(s) for s in starts][:4]}")


main()
