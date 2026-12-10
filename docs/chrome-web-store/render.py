"""Renders the Chrome Web Store images from source/*.html with a headless Chromium browser.

Uses the DevTools protocol, which works in Chromium-based browsers whose --screenshot flag does not.
source/app-downloads.png is a capture of Media Suite after two downloads sent from the extension.

    python render.py [path to chrome.exe, msedge.exe or comet.exe]
"""
import base64
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
import urllib.request
from pathlib import Path

from websockets.sync.client import connect

HERE = Path(__file__).resolve().parent
IMAGES = {"screenshot-1": (1280, 800), "screenshot-2": (1280, 800), "promo-small": (440, 280)}
PORT = 9333
CANDIDATES = [
    Path(os.environ.get("ProgramFiles", ""), "Google/Chrome/Application/chrome.exe"),
    Path(os.environ.get("LOCALAPPDATA", ""), "Google/Chrome/Application/chrome.exe"),
    Path(os.environ.get("ProgramFiles(x86)", ""), "Microsoft/Edge/Application/msedge.exe"),
    Path(os.environ.get("LOCALAPPDATA", ""), "Perplexity/Comet/Application/comet.exe"),
]


def devtools(path, method="GET"):
    request = urllib.request.Request(f"http://127.0.0.1:{PORT}{path}", method=method)
    with urllib.request.urlopen(request, timeout=2) as response:
        return json.loads(response.read())


class Page:
    def __init__(self, url):
        self.socket = connect(url, max_size=None)
        self.next_id = 0

    def call(self, method, **params):
        self.next_id += 1
        self.socket.send(json.dumps({"id": self.next_id, "method": method, "params": params}))
        while True:
            message = json.loads(self.socket.recv(timeout=30))
            if message.get("id") == self.next_id:
                if "error" in message:
                    raise RuntimeError(f"{method}: {message['error']}")
                return message.get("result", {})

    def wait_for(self, event):
        while json.loads(self.socket.recv(timeout=30)).get("method") != event:
            pass


def main():
    browser = Path(sys.argv[1]) if len(sys.argv) > 1 else next((p for p in CANDIDATES if p.is_file()), None)
    if not browser:
        sys.exit("No Chromium browser found. Pass the path to chrome.exe.")
    profile = tempfile.mkdtemp(prefix="media-suite-store-render-")
    process = subprocess.Popen([str(browser), "--headless=new", "--disable-gpu", "--hide-scrollbars", "--no-first-run",
                                "--allow-file-access-from-files", f"--remote-debugging-port={PORT}",
                                f"--user-data-dir={profile}", "about:blank"])
    try:
        for _ in range(60):
            try:
                devtools("/json/version")
                break
            except OSError:
                time.sleep(0.5)
        target = devtools("/json/new?about:blank", method="PUT")
        page = Page(target["webSocketDebuggerUrl"])
        page.call("Page.enable")
        for name, (width, height) in IMAGES.items():
            page.call("Emulation.setDeviceMetricsOverride", width=width, height=height, deviceScaleFactor=1, mobile=False)
            page.call("Page.navigate", url=(HERE / "source" / f"{name}.html").as_uri())
            page.wait_for("Page.loadEventFired")
            time.sleep(1)
            image = page.call("Page.captureScreenshot", format="png")["data"]
            output = HERE / f"{name}.png"
            output.write_bytes(base64.b64decode(image))
            print(f"Rendered {output}")
    finally:
        process.kill()
        process.wait()
        shutil.rmtree(profile, ignore_errors=True)


if __name__ == "__main__":
    main()
