"""Configures and builds gwca_open with llvm-mingw and Ninja, then runs the tests.

    python build.py                      # release
    python build.py --preset debug
    python build.py --no-tests

llvm-mingw comes from LLVM_MINGW_ROOT, or a GWToolboxpp checkout next to this one (../GWToolboxpp/.toolchain).
"""
import argparse
import os
import pathlib
import shutil
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent


def find_llvm_mingw():
    candidates = [os.environ.get("LLVM_MINGW_ROOT"), ROOT.parent / "GWToolboxpp/.toolchain/llvm-mingw-windows"]
    for candidate in candidates:
        if candidate and (pathlib.Path(candidate) / "bin").exists():
            return pathlib.Path(candidate)
    sys.exit("llvm-mingw not found: set LLVM_MINGW_ROOT")


def find_ninja():
    if found := shutil.which("ninja"):
        return found
    vswhere = pathlib.Path(os.environ.get("ProgramFiles(x86)", "")) / "Microsoft Visual Studio/Installer/vswhere.exe"
    if vswhere.exists():
        for install in subprocess.run([vswhere, "-all", "-prerelease", "-property", "installationPath"], capture_output=True, text=True).stdout.splitlines():
            ninja = pathlib.Path(install) / "Common7/IDE/CommonExtensions/Microsoft/CMake/Ninja/ninja.exe"
            if ninja.exists():
                return str(ninja)
    sys.exit("ninja not found")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--preset", choices=["debug", "release"], default="release")
    parser.add_argument("--no-tests", action="store_true")
    args = parser.parse_args()
    build = ROOT / "build" / args.preset
    config = "Debug" if args.preset == "debug" else "Release"
    subprocess.run(["cmake", "-S", ROOT, "-B", build, "-G", "Ninja", f"-DCMAKE_BUILD_TYPE={config}",
                    f"-DCMAKE_MAKE_PROGRAM={find_ninja()}", f"-DCMAKE_TOOLCHAIN_FILE={ROOT / 'cmake/llvm-mingw.cmake'}",
                    f"-DLLVM_MINGW_ROOT={find_llvm_mingw()}"], check=True)
    subprocess.run(["cmake", "--build", build], check=True)
    if not args.no_tests:
        subprocess.run(["ctest", "--test-dir", build, "--output-on-failure"], check=True)


main()
