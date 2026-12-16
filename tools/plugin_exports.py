"""Lists the GWCA C exports each speedrun plugin uses: writes docs/plugin_exports.json {export: [plugins]}.

Recompiles every plugin source from a configured GWToolboxpp release build (its compile_commands.json) with a Runtime.h
whose GWCA_CALL_C calls the export directly, so each export a plugin really uses becomes an undefined __imp_GW_* symbol.
Exact, unlike grepping: wrappers calling wrappers and unused inline functions are handled by the compiler.

usage: plugin_exports.py [GWToolboxpp checkout, default ../GWToolboxpp] [--targets A,B,...] [--out file.json]
                         [--build dir] [--work dir] [--check [--remove file]]
       (default: every speedrun plugin of build/Windows/release, into docs/plugin_exports.json)

--check writes nothing: it fails (exit 1) if a target uses an export gwca_open doesn't implement, and deletes the
--remove file (the plugin dll just built) so a plugin that would call a stub is never installed by mistake.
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
BUILD = (pathlib.Path(option("--build")) if option("--build") else REPO / "build/Windows/release").resolve()
NM = REPO / ".toolchain/llvm-mingw-windows/bin/llvm-nm.exe"
OUT = (pathlib.Path(option("--work")) if option("--work") else ROOT / "build/plugin_exports").resolve()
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
    if "--check" in sys.argv:
        sys.exit(check(result, failures))
    RESULT.write_text(json.dumps(result, indent=1))
    print(f"{len(jobs)} sources, {len(failures)} failed, {len(result)} exports used")


def implemented():
    out = subprocess.run([sys.executable, ROOT / "tools/gen_exports.py", ROOT / "include", ROOT / "src", OUT / "unused.cpp", "--list-implemented"],
                         capture_output=True, text=True, check=True).stdout
    return {line[2:].strip() for line in out.splitlines() if line.startswith("+ ")}


def check(usage, failures):
    stubbed = {name: plugins for name, plugins in usage.items() if name not in implemented()}
    for name, plugins in stubbed.items():
        print(f"error: {', '.join(plugins)} uses {name}, which gwca_open only stubs (it would return zero)", file=sys.stderr)
    if failures:
        print("error: sources that failed to compile weren't checked", file=sys.stderr)
    if not (stubbed or failures):
        return 0
    if option("--remove"):
        pathlib.Path(option("--remove")).unlink(missing_ok=True)
    return 1


main()
