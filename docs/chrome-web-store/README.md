# Chrome Web Store submission: Media Suite Downloader

Upload `dist/MediaSuite-Chrome-extension-<version>.zip`, which `scripts/package-suite.ps1`
builds from `extension/` (or run `python tools/package_extension.py`).

## Steps

1. Publish the Media Suite release the extension needs (1.6.0 or newer); the
   listing and the popup link to the latest release.
2. Sign in to the [Chrome Web Store developer dashboard](https://chrome.google.com/webstore/devconsole)
   with the account that will own the listing (one-time US$5 registration).
3. **Add new item** → upload the zip.
4. **Store listing:** paste the texts below and upload the images from this folder.
5. **Privacy practices:** fill in the answers below.
6. **Distribution:** Public, all regions (or Unlisted to share by link only).
7. **Submit for review.**

## Before submitting

Read the [Chrome Web Store program policies](https://developer.chrome.com/docs/webstore/program-policies/policies).
Extensions that download from YouTube are commonly rejected, because downloading
is against YouTube's terms of service. Even though this extension only passes the
page address to a desktop app, a reviewer may treat it as a YouTube downloader.
If it is rejected, distribute it with the app instead: every Media Suite package
contains a `chrome-extension` folder for **Load unpacked**.

## Listing

**Name:** Media Suite Downloader

**Summary (132 characters max):**
Send the video or audio on the current page to the Media Suite desktop app to download and convert it.

**Description:**

Media Suite Downloader connects Chrome to Media Suite, a free Windows app that
downloads, converts and plays your media.

- Click the toolbar button, choose a format (original, MP4, MKV, WebM, MOV, MP3,
  M4A, FLAC, WAV or OGG) and select Download.
- Or right-click a page, link, video or audio and choose Download with Media Suite,
  or Download audio with Media Suite (MP3).
- Media Suite starts the download immediately in the best quality, saves it to
  your download folder, converts it if you chose a format, and can add videos to
  its library.

The extension does not download anything itself and sends nothing over the
internet. It opens the Media Suite app on your computer with the page address.
Chrome asks you to confirm the first time.

Requires Media Suite 1.6 or newer for Windows:
https://github.com/victorhmrod/MediaSuite/releases/latest

**Category:** Tools
**Language:** English (Portuguese (Brazil) included)

## Privacy practices tab

**Single purpose:** Send the address of the current page, link or media to the
Media Suite desktop app so it can download it.

**Permission justifications:**

- `contextMenus`: adds "Download with Media Suite" to the right-click menu on
  pages, links, video and audio.
- `activeTab`: reads the address and title of the tab only when you click the
  toolbar button or a menu item, to send them to the app.
- `storage`: remembers the output format you chose (Chrome sync storage).

**Remote code:** No, all code is included in the package.

**Data usage:** The extension does not collect or transmit user data. The
current page address and title are passed only to the Media Suite app on the
same computer, when you ask for a download. Tick none of the data categories and
certify the three disclosures.

**Privacy policy URL:** https://github.com/victorhmrod/MediaSuite/blob/main/docs/privacy-chrome-extension.md

## Images

| File | Use |
| --- | --- |
| `../../extension/icons/icon-128.png` | Store icon (128×128) |
| `screenshot-1.png` | Screenshot: the popup on a video page (1280×800) |
| `screenshot-2.png` | Screenshot: the downloads Media Suite started (1280×800) |
| `promo-small.png` | Small promo tile (440×280) |

`python render.py` rebuilds them from `source/` with a headless Chromium browser.
`source/app-downloads.png` is a real capture of Media Suite 1.6.0 after two
downloads sent from the extension.
