"""Lists the GWCA C exports each speedrun plugin uses: writes docs/plugin_exports.json {export: [plugins]}.

Recompiles every plugin source from a configured GWToolboxpp release build (its compile_commands.json) with a Runtime.h
whose GWCA_CALL_C calls the export directly, so each export a plugin really uses becomes an undefined __imp_GW_* symbol.
Exact, unlike grepping: wrappers calling wrappers and unused inline functions are handled by the compiler.

usage: plugin_exports.py [GWToolboxpp checkout, default ../GWToolboxpp] [--targets A,B,...] [--out file.json]
       (default: every speedrun plugin, into docs/plugin_exports.json)
"""
import json
import pathlib
import re
import shlex
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

ROOT = pathlib.Path(__file__).resolve().parents[1]


def option(name):
    return sys.argv[sys.argv.index(name) + 1] if name in sys.argv else None


POSITIONAL = [a for i, a in enumerate(sys.argv[1:], 1) if not a.startswith("--") and not sys.argv[i - 1].startswith("--")]
REPO = pathlib.Path(POSITIONAL[0]) if POSITIONAL else ROOT.parent / "GWToolboxpp"
RESULT = pathlib.Path(option("--out")) if option("--out") else ROOT / "docs/plugin_exports.json"
BUILD = REPO / "build/Windows/release"
NM = REPO / ".toolchain/llvm-mingw-windows/bin/llvm-nm.exe"
OUT = ROOT / "build/plugin_exports"
HEADERS = OUT / "include"
OBJECTS = OUT / "obj"

PLUGINS = option("--targets").split(",") if option("--targets") else \
    [p.split("(")[1].rstrip(")") for p in re.findall(r"add_speedrun_plugin\(\w+\)", (REPO / "plugins/speedrun/CMakeLists.txt").read_text())]


def patch_headers():
    shutil.rmtree(HEADERS, ignore_errors=True)
    (HEADERS / "GWCA").mkdir(parents=True)
    runtime = HEADERS / "GWCA/Runtime.h"
    text = (REPO / "Dependencies/GWCA/include/GWCA/Runtime.h").read_text()
    patched = re.sub(r"#define GWCA_CALL_C\(name, \.\.\.\) ::GW::Runtime::Function.*", "#define GWCA_CALL_C(name, ...) name(__VA_ARGS__)", text)
    assert patched != text, "GWCA_CALL_C definition not found"
    runtime.write_text(patched)


def plugin_of(entry):
    output = entry.get("output", "")
    for plugin in PLUGINS:
        if f"/{plugin}.dir/" in output.replace("\\", "/"):
            return plugin
    return None


def compile_one(job):
    plugin, entry, index = job
    args = shlex.split(re.sub(r'\\(?!")', "/", entry["command"]), posix=True)
    gwca = str((REPO / "cmake/../Dependencies/GWCA/include")).replace("\\", "/")
    out = OBJECTS / plugin / f"{index}.o"
    out.parent.mkdir(parents=True, exist_ok=True)
    fixed = []
    skip = False
    for arg in args:
        if skip:
            skip = False
            continue
        if arg == "-o":
            skip = True
            continue
        if arg == "-DNDEBUG":
            continue
        fixed.append(arg)
    # A precompiled header was built with the real Runtime.h: compile its header from source instead.
    for i in range(len(fixed) - 3, -1, -1):
        if fixed[i] == "-Xclang" and fixed[i + 1] == "-include-pch":
            del fixed[i:i + 4]
    fixed.insert(1, "-I" + str(HEADERS).replace("\\", "/"))
    fixed += ["-o", str(out), "-O0", "-w"]
    result = subprocess.run(fixed, cwd=entry["directory"], capture_output=True, text=True)
    if result.returncode != 0:
        return plugin, entry["file"], None, result.stderr[-2000:]
    symbols = subprocess.run([str(NM), "-u", str(out)], capture_output=True, text=True).stdout
    used = set(re.findall(r"__imp__?(GW(?:CA)?_\w+)", symbols))
    return plugin, entry["file"], used, None


def main():
    patch_headers()
    entries = json.loads((BUILD / "compile_commands.json").read_text())
    jobs = [(plugin_of(e), e, i) for i, e in enumerate(entries) if plugin_of(e)]
    usage = {}
    failures = []
    with ThreadPoolExecutor(max_workers=8) as pool:
        for plugin, file, used, error in pool.map(compile_one, jobs):
            if used is None:
                failures.append((plugin, file, error))
                continue
            for name in used:
                usage.setdefault(name, set()).add(plugin)
    for plugin, file, error in failures:
        print(f"FAILED {plugin} {file}\n{error}", file=sys.stderr)
    result = {name: sorted(plugins) for name, plugins in sorted(usage.items())}
    RESULT.write_text(json.dumps(result, indent=1))
    print(f"{len(jobs)} sources, {len(failures)} failed, {len(result)} exports used")


main()
