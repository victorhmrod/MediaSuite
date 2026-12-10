importScripts("launch.js");

const CONTEXTS = ["page", "frame", "link", "video", "audio"];

chrome.runtime.onInstalled.addListener(() => {
  chrome.contextMenus.removeAll(() => {
    chrome.contextMenus.create({ id: "download", title: chrome.i18n.getMessage("menuDownload"), contexts: CONTEXTS });
    chrome.contextMenus.create({ id: "download-audio", title: chrome.i18n.getMessage("menuDownloadAudio"), contexts: CONTEXTS });
  });
});

// The most specific address under the cursor. Streaming players expose blob: sources, which only
// exist inside the page, so those fall back to the frame or page address.
function targetOf(info, tab) {
  if (info.linkUrl && isWebAddress(info.linkUrl)) return { url: info.linkUrl, title: "" };
  if (info.srcUrl && isWebAddress(info.srcUrl)) return { url: info.srcUrl, title: tab?.title || "" };
  if (info.frameUrl && isWebAddress(info.frameUrl)) return { url: info.frameUrl, title: "" };
  return { url: info.pageUrl, title: tab?.title || "" };
}

chrome.contextMenus.onClicked.addListener(async (info, tab) => {
  if (!tab?.id) return;
  const { url, title } = targetOf(info, tab);
  if (!isWebAddress(url)) return;
  const format = info.menuItemId === "download-audio" ? "mp3" : await savedFormat();
  await sendToMediaSuite(tab.id, url, title, format);
});
