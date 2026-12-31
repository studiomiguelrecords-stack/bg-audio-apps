// The button in the page. The page itself can't see into it or press it.
(() => {
  if (globalThis.docPostPanel) return;
  globalThis.docPostPanel = true;

  const box = document.createElement("div");
  const root = box.attachShadow({ mode: "closed" });
  root.innerHTML = `
    <style>
      :host { all: initial; position: fixed; right: 20px; bottom: 20px; z-index: 2147483647; }
      * { box-sizing: border-box; font: 14px/1.4 "Segoe UI", sans-serif; }
      [hidden] { display: none !important; }
      button { border: 0; border-radius: 4px; padding: 9px 14px; background: #46505c; color: #fff; cursor: pointer; }
      button:hover { filter: brightness(1.15); }
      button:focus-visible { outline: 2px solid #fff; outline-offset: 2px; }
      button:disabled { opacity: .5; cursor: default; }
      .main { background: #e8b04a; color: #1e232a; font-weight: 600; }
      #open { box-shadow: 0 2px 10px #0006; }
      #panel { width: 300px; padding: 14px; background: #2f3740; color: #eef1f4; border-radius: 6px; box-shadow: 0 4px 20px #0008; }
      .row { display: flex; gap: 8px; margin-bottom: 10px; }
      .row button { flex: 1; }
      #get { width: 100%; }
      #close { float: right; padding: 0 8px; background: none; font-size: 18px; }
      p { margin: 0 0 10px; }
      #bar { height: 6px; background: #46505c; margin-top: 10px; }
      #bar i { display: block; height: 100%; width: 0; background: #7cc68a; }
      #said { margin: 10px 0 0; }
    </style>
    <button id="open" class="main">Sound to REAPER</button>
    <div id="panel" hidden>
      <button id="close" aria-label="Close">×</button>
      <p id="what"></p>
      <div class="row" id="times"><button id="from"></button><button id="to"></button></div>
      <button id="get" class="main">Download for REAPER</button>
      <div id="bar" hidden><i></i></div>
      <p id="said" role="status"></p>
    </div>`;
  const $ = (id) => root.getElementById(id);
  let start = null, end = null, address = location.href, port = null;

  const player = () => [...document.querySelectorAll("video, audio")].find((m) => m.currentTime > 0) || document.querySelector("video, audio");
  const clock = (s) => `${Math.floor(s / 60)}:${(s % 60).toFixed(1).padStart(4, "0")}`;

  function show() {
    const m = player();
    $("times").hidden = !m || !location.hostname.endsWith("youtube.com") && !(m.duration > 0);
    $("from").textContent = start === null ? "Start here" : `Start ${clock(start)}`;
    $("to").textContent = end === null ? "End here" : `End ${clock(end)}`;
    $("what").textContent = start === null && end === null ? "The whole sound"
      : `From ${start === null ? "the start" : clock(start)} to ${end === null ? "the end" : clock(end)}`;
  }

  function open(yes) {
    $("panel").hidden = !yes;
    $("open").hidden = yes;
    if (yes) show();
  }

  // Only a real person's click counts.
  const press = (id, action) => $(id).addEventListener("click", (e) => { if (e.isTrusted) action(); });
  press("open", () => open(true));
  press("close", () => open(false));
  press("from", () => { start = start === null ? Math.round(player().currentTime * 100) / 100 : null; show(); });
  press("to", () => { end = end === null ? Math.round(player().currentTime * 100) / 100 : null; show(); });
  press("get", () => {
    if (port) return;
    $("get").disabled = true;
    $("bar").hidden = false;
    $("bar").firstElementChild.style.width = "2%";
    $("said").textContent = "Starting";
    const finish = (text) => {
      $("said").textContent = text;
      $("get").disabled = false;
      $("bar").hidden = true;
      port?.disconnect();
      port = null;
    };
    try {
      port = chrome.runtime.connect({ name: "sound" });
    } catch {
      return finish("The extension was updated. Reload this page.");
    }
    port.onDisconnect.addListener(() => port && finish("The browser stopped the download. Try again."));
    port.onMessage.addListener((m) => {
      if (m.state === "working") {
        $("bar").firstElementChild.style.width = `${m.share * 100}%`;
        $("said").textContent = m.text;
      } else if (m.state === "done") {
        const may = { free: "Free to use.", credit: "Free to use if the film's credits name the author.",
                      limited: `Careful: ${m.licence}.`, no: "Not cleared: no free licence was found. Don't leave it in a finished film without permission." };
        finish(`Ready: ${m.title}, ${m.seconds.toFixed(1)} s. ${may[m.use]}`);
      } else {
        finish(m.text);
      }
    });
    port.postMessage({ url: location.href, start, end });
  });

  // YouTube changes the video without loading a new page.
  setInterval(() => {
    if (location.href !== address) {
      address = location.href;
      start = end = null;
      if (!port) $("said").textContent = "";
      if (!$("panel").hidden) show();
    }
  }, 700);
  chrome.runtime.onMessage.addListener((m) => { if (m === "open") open(true); });
  document.documentElement.append(box);
})();
