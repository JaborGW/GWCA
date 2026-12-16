"""Linker launcher for plugins built against gwca_open: links, then fails the link (and deletes the dll) if the plugin
uses an export gwca_open only stubs. See plugin_exports.py --check.

usage (set by the toolbox's cmake as the plugin's LINKER_LAUNCHER):
    check_plugin_link.py <toolbox checkout> <build dir> <plugin> <dll> <link command...>
"""
import pathlib
import subprocess
import sys

toolbox, build, plugin, dll, command = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4], sys.argv[5:]
linked = subprocess.run(command).returncode
if linked != 0:
    sys.exit(linked)
sys.exit(subprocess.run([sys.executable, pathlib.Path(__file__).with_name("plugin_exports.py"), toolbox,
                         "--build", build, "--work", pathlib.Path(build) / "gwca_open_check" / plugin,
                         "--targets", plugin, "--check", "--remove", dll]).returncode)
