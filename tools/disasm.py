"""Disassembles a client around an anchor, for working out pattern offsets.

    disasm.py <Gw.exe> assert <file> <message> [before] [after]
    disasm.py <Gw.exe> bytes "8B 0D ?? ?? ?? ?? 85 C9" [before] [after]
    disasm.py <Gw.exe> va 0x4A1B20 [before] [after]

Addresses are virtual addresses at the client's preferred base (what the file encodes), every match is shown.
"""
import os
import pathlib
import re
import struct
import subprocess
import sys

OBJDUMP = pathlib.Path(os.environ.get("LLVM_MINGW_ROOT", pathlib.Path(__file__).resolve().parents[2] / "GWToolboxpp/.toolchain/llvm-mingw-windows")) / "bin/llvm-objdump.exe"


def load_image(path):
    data = open(path, "rb").read()
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    count = struct.unpack_from("<H", data, pe + 6)[0]
    optional = struct.unpack_from("<H", data, pe + 20)[0]
    base, = struct.unpack_from("<I", data, pe + 24 + 28)
    size, = struct.unpack_from("<I", data, pe + 24 + 56)
    image = bytearray(size)
    sections = {}
    for i in range(count):
        name, vsize, va, raw_size, raw_ptr = struct.unpack_from("<8sIIII", data, pe + 24 + optional + i * 40)
        image[va:va + min(raw_size, vsize)] = data[raw_ptr:raw_ptr + min(raw_size, vsize)]
        sections[name.rstrip(b"\0").decode()] = (va, va + vsize)
    return bytes(image), base, sections


def assertion_sites(image, base, sections, file, message):
    rdata, text = sections[".rdata"], sections[".text"]
    messages = [m.start() for m in re.finditer(re.escape(message.encode() + b"\0"), image[rdata[0]:rdata[1]])]
    paths = set()
    for m in re.finditer(re.escape(file.encode()), image[rdata[0]:rdata[1]], re.I):
        at = m.start() + rdata[0]
        colon = image.rfind(b":", max(rdata[0], at - 128), at + 2)
        if colon > 0:
            paths.add(colon - 1)
    sites = []
    for message_at in messages:
        for path in paths:
            needle = b"\xBA" + struct.pack("<I", path + base) + b"\xB9" + struct.pack("<I", message_at + rdata[0] + base)
            sites += [m.start() + base for m in re.finditer(re.escape(needle), image[:text[1]]) if m.start() >= text[0]]
    return sites


def pattern_sites(image, base, sections, pattern):
    text = sections[".text"]
    regex = b"".join(b"." if b in ("?", "??") else re.escape(bytes([int(b, 16)])) for b in pattern.split())
    return [m.start() + base for m in re.compile(regex, re.S).finditer(image, text[0], text[1])]


def main():
    client, mode = sys.argv[1], sys.argv[2]
    image, base, sections = load_image(client)
    if mode == "assert":
        sites, rest = assertion_sites(image, base, sections, sys.argv[3], sys.argv[4]), sys.argv[5:]
    elif mode == "bytes":
        sites, rest = pattern_sites(image, base, sections, sys.argv[3]), sys.argv[4:]
    else:
        sites, rest = [int(sys.argv[3], 16)], sys.argv[4:]
    before = int(rest[0], 0) if rest else 0x40
    after = int(rest[1], 0) if len(rest) > 1 else 0x40
    print(f"{len(sites)} site(s)")
    for site in sites[:8]:
        print(f"==== {site:#x} (rva {site - base:#x})")
        out = subprocess.run([str(OBJDUMP), "-d", f"--start-address={site - before:#x}",
                              f"--stop-address={site + after:#x}", client], capture_output=True, text=True).stdout
        lines = [l for l in out.splitlines() if re.match(r"\s+[0-9a-f]+:", l)]
        print("\n".join(lines))


main()
