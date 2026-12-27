"""Stand-ins for the desktop command-line tools that have no Android program.

HostProcess starts `python android_tools.py <tool> <arguments>` for soffice and pdftoppm. Only the invocations
made by DocumentEngine, PdfEngine, ConvertDialog and DocumentEditorDialog are understood.
"""
import json
import os
import shutil
import socket
import sys
import tempfile
import time
from pathlib import Path


def soffice(args):
    # LibreOffice runs in OfficeService.java, which HostProcess starts before this.
    target = args[args.index("--convert-to") + 1]
    folder = Path(args[args.index("--outdir") + 1])
    source = Path(args[-1])
    with tempfile.TemporaryDirectory() as temporary:
        # The service finishes a conversion even when it was cancelled, so it writes where nobody looks.
        partial = Path(temporary) / f"result.{target}"
        with socket.socket(socket.AF_UNIX) as service:
            for attempt in range(100):
                try:
                    service.connect("\0" + os.environ["MEDIA_SUITE_PACKAGE"] + ".office")
                    break
                except ConnectionError:
                    time.sleep(0.2)
            else:
                raise RuntimeError("LibreOffice did not start.")
            service.sendall(json.dumps({"input": str(source.absolute()), "output": str(partial), "format": target}).encode() + b"\n")
            answer = service.makefile(encoding="utf-8").readline()
        if not answer:
            raise RuntimeError("LibreOffice stopped while it converted this document.")
        if error := json.loads(answer)["error"]:
            raise RuntimeError(error)
        shutil.move(partial, folder / f"{source.stem}.{target}")


def pdftoppm(args):
    # The renderer is Java code in the APK. It must not see the libraries bundled for Python and FFmpeg.
    environment = {k: v for k, v in os.environ.items() if k not in ("LD_LIBRARY_PATH", "PYTHONHOME", "PYTHONPATH")}
    environment["CLASSPATH"] = os.environ["MEDIA_SUITE_APK"]
    sys.stdout.flush()
    os.execve("/system/bin/app_process", ["app_process", "/system/bin", "io.github.victorhmrod.mediasuite.PdfToImage", *args], environment)


if __name__ == "__main__":
    try:
        {"soffice": soffice, "pdftoppm": pdftoppm}[sys.argv[1]](sys.argv[2:])
    except Exception as error:
        print(error, file=sys.stderr)
        sys.exit(2)
