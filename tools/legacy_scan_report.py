"""Runs every Scanner::Find / FindAssertion call of the old open GWCA (master) against a client and reports how many
places each matches. A rough health check of the old patterns, not a test: offsets and follow-up steps aren't applied.

usage: legacy_scan_report.py <Gw.exe> [git ref, default master]   (run from the repo root)
"""
import re
import struct
import subprocess
import sys

CALL = re.compile(r'Scanner::(Find|FindAssertion)\s*\(\s*((?:"(?:[^"\\]|\\.)*"\s*)+)\s*,\s*((?:"(?:[^"\\]|\\.)*"\s*)+|nullptr|0|NULL)\s*(?:,\s*([^,)]+))?')


def c_string(literals):
    out = bytearray()
    for literal in re.findall(r'"((?:[^"\\]|\\.)*)"', literals):
        i = 0
        while i < len(literal):
            c = literal[i]
            if c != "\\":
                out += c.encode("latin-1")
                i += 1
                continue
            n = literal[i + 1]
            if n == "x":
                j = i + 2
                while j < len(literal) and literal[j] in "0123456789abcdefABCDEF":
                    j += 1
                out.append(int(literal[i + 2:j], 16) & 0xFF)
                i = j
            elif n in "01234567":
                j = i + 1
                while j < len(literal) and j < i + 4 and literal[j] in "01234567":
                    j += 1
                out.append(int(literal[i + 1:j], 8) & 0xFF)
                i = j
            else:
                out += {"n": b"\n", "t": b"\t", "\\": b"\\", '"': b'"', "'": b"'", "r": b"\r"}.get(n, n.encode("latin-1"))
                i += 2
    return bytes(out)


def load_image(path):
    data = open(path, "rb").read()
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    sections_count = struct.unpack_from("<H", data, pe + 6)[0]
    optional_size = struct.unpack_from("<H", data, pe + 20)[0]
    image_base, = struct.unpack_from("<I", data, pe + 24 + 28)
    image_size, = struct.unpack_from("<I", data, pe + 24 + 56)
    image = bytearray(image_size)
    sections = {}
    table = pe + 24 + optional_size
    for i in range(sections_count):
        name, vsize, va, raw_size, raw_ptr = struct.unpack_from("<8sIIII", data, table + i * 40)
        name = name.rstrip(b"\0").decode()
        image[va:va + min(raw_size, vsize)] = data[raw_ptr:raw_ptr + min(raw_size, vsize)]
        sections[name] = (va, va + vsize)
    return bytes(image), image_base, sections


def to_regex(pattern, mask):
    if mask is None:
        mask = "x" * len(pattern)
    parts = []
    for byte, m in zip(pattern, mask):
        parts.append(b"." if m == "?" else re.escape(bytes([byte])))
    return re.compile(b"".join(parts), re.S)


def count(image, section, regex):
    start, end = section
    return sum(1 for _ in regex.finditer(image, start, end))


def assertion_count(image, base, sections, file, message):
    rdata, text = sections[".rdata"], sections[".text"]
    hits = 0
    messages = [m.start() + rdata[0] for m in re.finditer(re.escape(message + b"\0"), image[rdata[0]:rdata[1]])]
    variants = {file, file.lower(), b" ".join(w.capitalize() for w in file.split(b" "))}
    files = set()
    for variant in variants:
        for m in re.finditer(re.escape(variant), image[rdata[0]:rdata[1]]):
            at = m.start() + rdata[0]
            colon = image.rfind(b":", max(rdata[0], at - 128), at + 2)
            if colon > 0:
                files.add(colon - 1)
    for message_at in messages:
        for file_at in files:
            needle = b"\xBA" + struct.pack("<I", file_at + base) + b"\xB9" + struct.pack("<I", message_at + base)
            hits += image.count(needle, text[0], text[1])
    return hits


def main():
    client = sys.argv[1]
    ref = sys.argv[2] if len(sys.argv) > 2 else "master"
    image, base, sections = load_image(client)
    files = subprocess.run(["git", "ls-tree", "-r", "--name-only", ref, "Source"], capture_output=True, text=True).stdout.split()
    totals = {}
    for path in files:
        if not path.endswith(".cpp"):
            continue
        source = subprocess.run(["git", "show", f"{ref}:{path}"], capture_output=True, text=True, encoding="latin-1").stdout
        for line_no, line in enumerate(source.splitlines(), 1):
            for match in CALL.finditer(line):
                kind, first, second = match.group(1), match.group(2), match.group(3)
                if kind == "Find":
                    pattern = c_string(first)
                    mask = None if second in ("nullptr", "0", "NULL") else c_string(second).decode("latin-1")
                    hits = count(image, sections[".text"], to_regex(pattern, mask))
                    what = pattern.hex(" ")
                else:
                    hits = assertion_count(image, base, sections, c_string(first), c_string(second))
                    what = f'{c_string(first).decode("latin-1")} / {c_string(second).decode("latin-1")}'
                status = "unique" if hits == 1 else ("missing" if hits == 0 else f"{hits} matches")
                totals[status if hits <= 1 else "ambiguous"] = totals.get(status if hits <= 1 else "ambiguous", 0) + 1
                print(f"{status:12} {path}:{line_no} {kind} {what}")
    print("totals:", totals)


main()
