"""Builds the Claude Desktop extension (.mcpb, a zip with manifest.json at the root).

usage: package_mcpb.py <deployed app folder> <dist folder> <version>

The extension carries MediaSuiteMcp.exe with the Qt and Visual C++ runtime DLLs it needs, so it runs
without depending on where Media Suite is installed; the tools themselves run in Media Suite.
"""
import glob
import os
import sys
import zipfile
from pathlib import Path

root = Path(__file__).resolve().parent.parent
app = Path(sys.argv[1])
target = Path(sys.argv[2])
version = sys.argv[3]

manifest = (root / "integrations" / "claude-desktop" / "manifest.json").read_text(encoding="utf-8").replace("@VERSION@", version)
server_files = [app / name for name in ("MediaSuiteMcp.exe", "Qt6Core.dll", "Qt6Network.dll")]

# The Visual C++ runtime of the newest installed Visual Studio, shipped app-local (Microsoft's redistributable DLLs).
pattern = os.path.join(os.environ.get("ProgramFiles", r"C:\Program Files"), "Microsoft Visual Studio", "*", "*", "VC", "Redist", "MSVC", "*", "x64", "Microsoft.VC14*.CRT")
crt_folders = sorted(glob.glob(pattern), key=lambda folder: [int(part) for part in Path(folder).parent.parent.name.split(".")])
if not crt_folders:
    sys.exit("The Visual C++ redistributable folder was not found.")
crt = Path(crt_folders[-1])
server_files += [crt / name for name in ("msvcp140.dll", "msvcp140_1.dll", "vcruntime140.dll", "vcruntime140_1.dll")]

missing = [str(path) for path in server_files if not path.is_file()]
if missing:
    sys.exit("Missing: " + ", ".join(missing))

target.mkdir(parents=True, exist_ok=True)
archive = target / f"MediaSuite-Claude-{version}.mcpb"
with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED) as bundle:
    bundle.writestr("manifest.json", manifest)
    bundle.write(root / "assets" / "media-suite.png", "icon.png")
    for path in server_files:
        bundle.write(path, f"server/{path.name}")
print(archive)
