// Passes one request from the panel in the page to Doc Post on this computer, and its answers back.
const HOST = "com.docpost.sounds";

chrome.runtime.onConnect.addListener((page) => {
  if (page.name !== "sound" || page.sender.id !== chrome.runtime.id || !page.sender.tab) return;
  let finished = false;
  const say = (message) => { try { page.postMessage(message); } catch { /* the page was closed */ } };
  page.onMessage.addListener((ask) => {
    const host = chrome.runtime.connectNative(HOST);
    host.onMessage.addListener((answer) => {
      finished = answer.state !== "working";
      say(answer);
    });
    host.onDisconnect.addListener(() => {
      const why = chrome.runtime.lastError?.message || "";
      if (finished) return;
      say({ state: "error", text: /not found|forbidden/i.test(why) ? "Doc Post is not installed on this computer. Run its installer, then restart the browser."
                                                                  : "Doc Post stopped before the sound was ready." });
    });
    host.postMessage({ url: ask.url, start: ask.start, end: ask.end });
  });
});

// The button on the toolbar opens the panel on any other page.
chrome.action.onClicked.addListener(async (tab) => {
  try {
    await chrome.scripting.executeScript({ target: { tabId: tab.id }, files: ["panel.js"] });
    await chrome.tabs.sendMessage(tab.id, "open");
  } catch { /* the browser's own pages can't be opened */ }
});
