# Media Suite

<img src="assets/media-suite.svg" width="96" height="96" alt="Media Suite icon">

A Windows desktop app that brings **YT Downloader**, **LocalFlix**, and
**MagnifyFactory** together in one window, with a shared geometric dark interface.
Download media, organize your offline library, watch videos, and convert or edit
files without switching applications. The interface and documentation are in English.

## Download and install

Get the Windows x64 installer or the Android app from the
[latest release](https://github.com/victorhmrod/MediaSuite/releases/latest):

- **MediaSuite-1.10.0-setup.exe** installs for your user account by default, adds a
  Start Menu shortcut, and supports uninstalling from Windows Settings.
- **MediaSuite-1.10.0-win64.zip** is portable: extract it and run `MediaSuite.exe`.
- **MediaSuite-1.10.0-android-arm64.apk** is for Android 8 or later on 64-bit ARM
  phones and tablets (see [Android version](#android-version)).
- **MediaSuite-Claude-1.10.0.mcpb** adds Media Suite to Claude Desktop (see below).
- **SHA256SUMS.txt** contains checksums for the downloads.

Python and Qt are bundled. FFmpeg and FFprobe are included in the published
package. Some websites need Node.js or Deno on PATH. PDF, document, archive, and
3D tools may require additional programs; see [the guide](suite/README.md).

## Features

- **Modern interface:** graphite surfaces, ice-blue accents, chamfered rectangular
  buttons, and animated hover, focus, and press states throughout the app.

- **Download videos:** YouTube, Google Drive, other yt-dlp-supported websites,
  direct media links, embedded videos, and non-DRM HLS/DASH streams. Preview
  available quality options, download playlists, extract MP3 audio, cancel or
  retry jobs, and run up to three downloads at once.
- **Optional authentication:** select a Netscape-format cookies file from an
  account with access. Support depends on the website and its access controls.
- **Library and playback:** shows, movies, collections, manual episode ordering,
  playback progress, Continue Watching, automatic next episodes, chapter skips,
  and picture in picture.
- **Convert and edit:** video, audio, images, PDFs, documents, archives, and 3D
  models, with presets, watch folders, and the MagnifyFactory editors.
- **Connected workflow:** add completed video downloads to your library
  automatically, send a download to the converter, or add a converted video to
  the library from its context menu.
- **Compress to size:** make a video fit in 8 MB, 10 MB, or any size you choose.
  Media Suite picks the resolution and quality, and the original is kept.
- **Download and convert:** choose a video, audio, or still-image output
  on the download page. Conversion starts after the download, uses the shared
  converter queue, and reports progress on the download card. The original is
  downloaded to a temporary folder and removed after conversion, so only the
  converted file is saved; audio outputs download just the audio stream, and a
  download that already has the chosen format is not converted again.
- **Chrome extension:** download the page you are on from the toolbar button or
  the right-click menu. Media Suite opens (or comes to the front) and starts the
  download at once in the chosen format. Load the `chrome-extension` folder from
  the install folder in `chrome://extensions` with **Load unpacked**.
- **Claude connector:** ask Claude Desktop or Claude Code to download a video,
  convert a file, or find and play something from your library. Media Suite does
  the work in its own window and opens when needed.
- **Background mode on Windows:** start hidden with Windows and close to an icon next
  to the clock, so Claude can use Media Suite at any time. Both are options in Settings.
- **Update discovery:** automatically check GitHub releases at startup, with no
  token needed for this public repository, download a SHA-256-verified installer,
  and choose when to install. A read-only token in Settings is optional and only
  needed if the repository becomes private; Windows Credential Manager stores it.

![Downloads](docs/screenshots/download.png)

![Conversion and editing](docs/screenshots/downloads.png)

The library is stored in `%APPDATA%\MediaSuite`. Media files remain in their
original locations. The legacy LocalFlix library is separate; see the guide for
using an existing data folder.

## Use with Claude

Install Media Suite 1.7.0 or later first, and open it once.

- **Claude Desktop:** download `MediaSuite-Claude-1.10.0.mcpb` from the release
  and install it on Claude's extensions page. If your Claude has no such page,
  add the connector to `claude_desktop_config.json` instead, with the folder
  where Media Suite is installed, then close Claude completely and reopen it:

  ```json
  "mcpServers": {
    "media-suite": {
      "command": "C:\\Program Files\\Media Suite\\MediaSuiteMcp.exe",
      "args": []
    }
  }
  ```

- **Claude Code:**

  ```powershell
  claude plugin marketplace add victorhmrod/MediaSuite
  claude plugin install media-suite@media-suite
  ```

Then ask, for example, "download this video as MP3: <link>", "convert
C:\Users\me\Videos\clip.mov to MP4" or "play the next episode of my show".
Claude sees only what the tools return: download and conversion status, file
paths, and the titles in your library. Downloads and conversions use the folders and settings
of Media Suite.

## Build from source

Requirements: Windows 10/11 x64, Visual Studio with Desktop development with C++,
Ninja, CMake 3.24+, Qt 6.7+ for MSVC, Python, and 7-Zip. Inno Setup 6 is required
for the installer.

```powershell
git clone https://github.com/victorhmrod/MediaSuite.git
cd MediaSuite
python -m pip install -U 'yt-dlp[default]' pyinstaller
.\scripts\fetch-suite-deps.ps1
$env:LOCALFLIX_QT_DIR = 'D:\Qt\6.7.3\msvc2019_64'
.\scripts\build-suite.cmd
```

Build the installer, portable ZIP, and checksums, then test the installer:

```powershell
.\build.cmd
```

Run the test suites:

```powershell
ctest --test-dir build/suite --output-on-failure
python -m unittest discover -s suite/tests -p test_worker.py -v
```

See [suite/README.md](suite/README.md) for configuration, optional dependencies,
data locations, packaging, and test details. The original Python downloader is
retained in `yt_downloader.py`; the integrated native application is built by
CMake. LocalFlix and MagnifyFactory sources are included under `suite/vendor`.

## Android version

`python scripts/build-android.py` builds `dist/MediaSuite-<version>-android-arm64.apk` from the same sources
(Android 8 or later, 64-bit ARM). It needs Qt 6.7.3 for `android_arm64_v8a`, JDK 17, the Android SDK and
NDK r27c; the script downloads the other parts at fixed versions. The APK is signed with
`media-suite.p12` and `password.txt` from `MediaSuite-signing` in the home folder, or from `MEDIA_SUITE_SIGNING`.
Keep a private backup of that folder: updates only install over an app signed with the same key.

It was tested on an Android 16 emulator; other versions and real devices were not tested. In that test YouTube often
asked for a sign-in ("confirm you're not a bot"), while other links downloaded normally. When it does, choose a cookies
file on the Downloads page.

The first start asks for access to all files, which the library, the converter and the downloads use. Share a
link from a browser to Media Suite to download it: this replaces the browser extension.

The functions of the Windows version are there, with these differences:

- Documents are converted by the LibreOffice engine inside the APK, and 3D models by a tool built
  on Assimp instead of Blender.
- Touch and hold an item for its menu, which also moves it up or down in the queue and in collections.
- Downloads and conversions go on with the app in the background, with a notification.
- Updates are downloaded and verified in the app, then Android asks before installing. An update must be signed with the
  same key as the installed version.
- The Claude connector (Settings) is off by default. When on, it answers on port 47810 of the local network to whoever has
  the access key. The traffic is not encrypted, so use it only on a network you trust.

## License

[AGPL-3.0](LICENSE). Upstream component licenses are preserved in `suite/vendor`.
See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
