const message = (key) => chrome.i18n.getMessage(key);

for (const element of document.querySelectorAll("[data-i18n]")) element.textContent = message(element.dataset.i18n);

const formatSelect = document.getElementById("format");
const downloadButton = document.getElementById("download");
const status = document.getElementById("status");

function addOption(parent, value, label) {
  const option = document.createElement("option");
  option.value = value;
  option.textContent = label;
  parent.append(option);
}

addOption(formatSelect, "", message("keepFormat"));
for (const [group, formats] of Object.entries(FORMATS)) {
  const optgroup = document.createElement("optgroup");
  optgroup.label = message(group === "video" ? "videoGroup" : "audioGroup");
  for (const format of formats) addOption(optgroup, format, format.toUpperCase());
  formatSelect.append(optgroup);
}

(async () => {
  formatSelect.value = await savedFormat();
  const [tab] = await chrome.tabs.query({ active: true, currentWindow: true });
  if (!tab?.id || !isWebAddress(tab.url)) {
    document.getElementById("title").textContent = message("notAWebPage");
    downloadButton.disabled = true;
    formatSelect.disabled = true;
    return;
  }
  document.getElementById("title").textContent = tab.title || tab.url;
  document.getElementById("host").textContent = new URL(tab.url).hostname;

  formatSelect.addEventListener("change", () => chrome.storage.sync.set({ format: formatSelect.value }));
  downloadButton.addEventListener("click", async () => {
    downloadButton.disabled = true;
    try {
      await sendToMediaSuite(tab.id, tab.url, tab.title, formatSelect.value);
      status.textContent = message("sent");
      setTimeout(() => window.close(), 2500);
    } catch {
      status.textContent = message("sendFailed");
      downloadButton.disabled = false;
    }
  });
})();
