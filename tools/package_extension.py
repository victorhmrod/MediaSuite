"""Zips extension/ for the Chrome Web Store: manifest.json at the root, forward-slash paths."""
import json
import sys
import zipfile
from pathlib import Path

root = Path(__file__).resolve().parent.parent
source = root / "extension"
version = json.loads((source / "manifest.json").read_text(encoding="utf-8"))["version"]
target = Path(sys.argv[1]) if len(sys.argv) > 1 else root / "dist"
target.mkdir(parents=True, exist_ok=True)
archive = target / f"MediaSuite-Chrome-extension-{version}.zip"
with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED) as zip_file:
    for path in sorted(source.rglob("*")):
        if path.is_file():
            zip_file.write(path, path.relative_to(source).as_posix())
print(archive)
