// Shared by the popup and the service worker. The extension never downloads anything itself:
// it hands the page address to the Media Suite desktop app through a mediasuite:// link.

const FORMATS = {
  video: ["mp4", "mkv", "webm", "mov"],
  audio: ["mp3", "m4a", "flac", "wav", "ogg"],
};
const DEFAULT_FORMAT = "";  // keep the format the site provides

function isWebAddress(value) {
  try {
    const url = new URL(value);
    return url.protocol === "https:" || url.protocol === "http:";
  } catch {
    return false;
  }
}

function mediaSuiteLink(url, title, format) {
  const query = new URLSearchParams({ url, format: format || "" });
  if (title) query.set("title", title.slice(0, 200));
  return `mediasuite://download?${query.toString()}`;
}

async function savedFormat() {
  const { format } = await chrome.storage.sync.get({ format: DEFAULT_FORMAT });
  return [...FORMATS.video, ...FORMATS.audio].includes(format) ? format : DEFAULT_FORMAT;
}

// Chrome asks the user to confirm before it opens the desktop app; the page itself stays where it is.
async function sendToMediaSuite(tabId, url, title, format) {
  if (!isWebAddress(url)) throw new Error("not a web address");
  await chrome.tabs.update(tabId, { url: mediaSuiteLink(url, title, format) });
}
