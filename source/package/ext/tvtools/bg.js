// TV Tools background worker: hardware-video flag from the launcher, the user agent, tab unloading, the tab
// limit and the screen saver setting.
"use strict";
importScripts("settings.js");

// run.sh writes hw.json next to this file: {"hardware": true} when the TV's hardware decoder is in use, plus
// "h264": true when it decodes only H.264 (webOS 4, NDL API 1), and
// "profile" / "why": the memory profile in use and the reason ("lowmem": true for Saver). "dovi": whether the TV says it
// supports Dolby Vision (left out while it hasn't answered).
fetch(chrome.runtime.getURL("hw.json"))
  .then(function (r) { return r.json(); })
  .then(function (j) {
    return chrome.storage.local.set({ hardware: j.hardware !== false, hwH264: j.h264 === true, lowMem: j.lowmem === true,
                                      profile: typeof j.profile === "string" ? j.profile : null,
                                      profileWhy: typeof j.why === "string" ? j.why : "",
                                      dovi: typeof j.dovi === "boolean" ? j.dovi : null });
  })
  .catch(function () {
    return chrome.storage.local.set({ hardware: true, hwH264: false, lowMem: false, profile: null,
                                      profileWhy: "", dovi: null });
  });

// USER AGENT: the browser gives the TV or custom one to every site (requests, navigator, workers) and leaves out the client
// hints, which would still say "Chromium on Linux". Open pages change at once, except navigator.userAgentData. Exceptions:
// sites set to "desktop version", Google search (with the TV user agent Google drops udm=14, its "Web" filter; "google.*"
// is google under any country domain) and Cloudflare's challenge frames.
function applyUserAgent(s) {
  var ua = tvUserAgent(s), where = chrome.privacy.network.siteUserAgent;
  if (!ua) return where.clear({});
  var except = ["challenges.cloudflare.com"].concat(s.desktopSites || []);
  if (s.googleDesktop !== false) except.push("google.*");
  return where.set({ value: { userAgent: ua, except: except } });
}

// PAGE SCRIPTS IN FRAMES. page.js runs in every frame (manifest), bridge.js only in the page itself: its own JavaScript
// world cost every frame (ads, embedded players) more than page.js. page.js starts with the default settings, and what
// differs from them is registered here as small files that run right after it. Saver and "Pause videos in background tabs"
// need bridge.js in the frames too.
var NOT_HERE = ["*://challenges.cloudflare.com/*"];
function sitePatterns(sites) {
  return (sites || []).filter(function (h) { return /^[^\s/*:]+$/.test(h); })
    .map(function (h) { return "*://*." + h + "/*"; });
}
function frameScripts(r) {
  var s = r.settings, e = tvEffective(s, r.hardware, "", r.hwH264, r.lowMem), list = [], cfg = [];
  function add(id, js, more) {
    list.push(Object.assign({ id: id, js: js, matches: ["<all_urls>"], excludeMatches: NOT_HERE, runAt: "document_start",
      allFrames: true, matchOriginAsFallback: true, persistAcrossSessions: false, world: "MAIN" }, more));
  }
  if (e.maxHeight !== 1080) cfg.push("cfg/h" + e.maxHeight + ".js");
  if (e.maxFps !== 60) cfg.push("cfg/f" + e.maxFps + ".js");
  if (e.h264Only) cfg.push("cfg/h264.js");
  if (!e.hardware) cfg.push("cfg/software.js");
  if (cfg.length) add("settings", cfg);
  if (sitePatterns(s.disabledSites).length) add("video-off", ["cfg/off.js"], { matches: sitePatterns(s.disabledSites) });
  if (e.lite || e.pauseHidden) add("bridge", ["settings.js", "bridge.js"], { world: "ISOLATED" });
  return list;
}
function sameScript(a, b) {
  return ["id", "matches", "js", "world"].every(function (k) { return JSON.stringify(a[k]) === JSON.stringify(b[k]); });
}
var scriptChain = Promise.resolve();
function applyScripts() {
  scriptChain = scriptChain.then(function () {
    return Promise.all([tvLoad(), chrome.scripting.getRegisteredContentScripts()]);
  }).then(function (res) {
    var want = frameScripts(res[0]), have = res[1];
    if (have.length === want.length && want.every(function (w) {
      return have.some(function (h) { return sameScript(h, w); });
    })) return;
    return (have.length ? chrome.scripting.unregisterContentScripts() : Promise.resolve())
      .then(function () { return want.length ? chrome.scripting.registerContentScripts(want) : null; })
      .then(function () { return chrome.tabs.query({}); })
      .then(function (tabs) {
        // frames that are open already: bridge.js hands them the settings, now and later
        return Promise.all(tabs.map(function (t) {
          if (t.discarded || !/^https?:/.test(t.url || "")) return null;
          return chrome.scripting.executeScript({ target: { tabId: t.id, allFrames: true }, injectImmediately: true,
            files: ["settings.js", "bridge.js"] }).catch(function () {});
        }));
      });
  }).catch(function (e) { console.warn("TV Tools: page scripts", e); });
  return scriptChain;
}

// The page behind the visible tab: a sign-in pop-up is a tab (patch 0111) and reports to the page that opened it. That
// page is not closed or unloaded meanwhile, or the sign-in would be lost.
function tvOpeners(tabs, newTabId) {
  var ids = {};
  tabs.forEach(function (t) {
    if ((t.active || t.id === newTabId) && t.openerTabId !== undefined) ids[t.openerTabId] = true;
  });
  return ids;
}

// TAB LIMIT: above the limit, close the tabs you used least recently. Never the visible tab, the new tab, a tab
// playing sound or a pinned tab.
function enforceTabLimit(s, newTabId) {
  var limit = Number(s.tabLimit) || 0;
  if (limit <= 0) return;
  chrome.tabs.query({}).then(function (tabs) {
    var extra = tabs.length - limit;
    if (extra <= 0) return;
    var openers = tvOpeners(tabs, newTabId);
    var victims = tabs.filter(function (t) {
      return !t.active && !t.pinned && !t.audible && t.id !== newTabId && !openers[t.id];
    }).sort(function (a, b) { return (a.lastAccessed || 0) - (b.lastAccessed || 0); }).slice(0, extra);
    if (victims.length) chrome.tabs.remove(victims.map(function (t) { return t.id; })).catch(function () {});
  });
}

// CLOUDFLARE CHALLENGE (bridge.js): a site that got the TV or custom user agent switches to the Desktop version and
// the tab reloads, once. Cloudflare's clearance only works with the user agent the challenge ran with. The reload waits
// for bridge.js, which first puts the page's address back.
chrome.runtime.onMessage.addListener(function (msg, sender, sendResponse) {
  if (!msg || !sender.tab || sender.frameId !== 0 || !sender.url) return;
  if (msg.cfReload === true) { chrome.tabs.reload(sender.tab.id).catch(function () {}); return; }
  if (msg.cfChallenge !== true) return;
  var host;
  try { host = new URL(sender.url).hostname; } catch (e) { return; }
  tvLoad().then(function (r) {
    var s = r.settings;
    if (!host || !tvEffective(s, r.hardware, host, r.hwH264).ua) return false;   // already Chromium's own user agent
    s.desktopSites = (s.desktopSites || []).concat([host]);
    return applyUserAgent(s).then(function () { return tvSave(s); }).then(function () { return true; });
  }).catch(function (e) {
    console.warn("TV Tools: Cloudflare challenge", e);
    return false;
  }).then(function (reload) { sendResponse({ reload: reload }); });
  return true;   // the answer comes later
});

// SCREEN SAVER: "Off" keeps the TV's screen saver away while the browser is in front. The launcher's screen saver guard
// reads keepscreen.json ({"keepScreenOn": true|false}); run.sh links it into this folder and sets it from the saved
// setting at each start. While the browser runs, TV Tools changes it through the launcher, its native messaging host.
// Checked when the worker starts, when the setting or the window focus changes and with every unload check (30 s); after a
// failed message, again after 5 minutes.
// On webOS 4 and 5 the browser keeps running behind another app (Live TV, ...), and its window then has no focus: "Off"
// must not apply there. At a start the window gets its focus late, so a missing focus counts only after 20 s. The checks
// run one after another, so that a later one sees what an earlier one has written.
var TV_HOST = "io.github.sarahahzub.tvtools", hostFailedAt = 0, TV_UNFOCUSED_MS = 20000;
var unfocusedSince = 0, syncChain = Promise.resolve(), recheck = 0;
function browserInFront() {
  return chrome.windows.getAll({}).then(function (ws) {
    if (ws.some(function (w) { return w.focused; })) { unfocusedSince = 0; return true; }
    if (!unfocusedSince) unfocusedSince = Date.now();
    if (Date.now() - unfocusedSince >= TV_UNFOCUSED_MS) return false;
    clearTimeout(recheck);   // look again when the 20 s are over (the 30 s alarm may come later)
    recheck = setTimeout(function () { tvLoad().then(function (r) { syncScreenSaver(r.settings); }); },
                         TV_UNFOCUSED_MS - (Date.now() - unfocusedSince) + 500);
    return true;
  }).catch(function () { return true; });
}
function syncScreenSaver(s) {
  syncChain = syncChain.then(function () {
    if (s.screenSaver !== "off") return syncKeepScreen(false);
    return browserInFront().then(syncKeepScreen);
  });
  return syncChain.then(updateAlarm);
}
function syncKeepScreen(want) {
  return fetch(chrome.runtime.getURL("keepscreen.json"), { cache: "no-store" })
    .then(function (r) { return r.json(); })
    .then(function (j) { return j.keepScreenOn === true; }, function () { return null; })
    .then(function (have) {
      if (have === want) { hostFailedAt = 0; return; }
      if (have === null && !want && !hostFailedAt) return;   // no file and no pending retry
      if (hostFailedAt && Date.now() - hostFailedAt < 300000) return;
      return chrome.runtime.sendNativeMessage(TV_HOST, { keepScreenOn: want }).then(function (r) {
        if (!r || r.keepScreenOn !== want) throw new Error(JSON.stringify(r));
        hostFailedAt = 0;
      });
    })
    .catch(function (e) { hostFailedAt = Date.now(); console.warn("TV Tools: screen saver setting", e); });
}

tvLoad().then(function (r) { applyUserAgent(r.settings); syncScreenSaver(r.settings); });
applyScripts();
chrome.runtime.onStartup.addListener(function () {
  tvLoad().then(function (r) { syncScreenSaver(r.settings); });
});
chrome.windows.onFocusChanged.addListener(function () {
  tvLoad().then(function (r) { syncScreenSaver(r.settings); });
});
chrome.storage.onChanged.addListener(function (c, area) {
  if (area !== "local") return;
  if (c.settings || c.hardware || c.hwH264 || c.lowMem) applyScripts();
  if (!c.settings) return;
  var s = Object.assign({}, TV_DEFAULTS, c.settings.newValue || {});
  applyUserAgent(s);
  enforceTabLimit(s, -1);
  hostFailedAt = 0;   // a change by the user is always tried
  syncScreenSaver(s);
});
chrome.tabs.onRemoved.addListener(function () { updateAlarm(); });
chrome.tabs.onCreated.addListener(function (tab) {
  updateAlarm();
  tvLoad().then(function (r) { enforceTabLimit(r.settings, tab.id); });
});

// TAB UNLOADING: tabs not used for the set minutes are unloaded. With "Auto": every tab unused for 30 minutes (10 with
// Saver), and below TV_LOW_MEMORY_MB available the least recently used background tab, one per check, before webOS closes
// the app or the memory guard ends a page. Never the visible tab, a tab playing sound, a pinned tab, or one already
// unloaded. MemAvailable comes from run.sh (mem.json, every 5 s): chrome.system.memory reports MemFree + Cached on Linux,
// about 1 GB on a 1.2 GB TV with 150 MB available.
function tvAvailableMB() {
  return fetch(chrome.runtime.getURL("mem.json"), { cache: "no-store" })
    .then(function (r) { return r.json(); })
    .then(function (j) { return typeof j.availMB === "number" && j.availMB > 0 ? j.availMB : null; })
    .catch(function () { return null; });
}

// Use a native memory check for Auto and a separate one-shot alarm for age.
// Never filter the screen saver heartbeat or a failed native host retry.
// Older browsers simply deliver every pressure tick to the worker.
var heartbeatName = "tvtools-discard", pressureName = "tvtools-pressure", dueName = "tvtools-due";
var alarmChain = Promise.resolve();
async function periodic(name, needed) {
  var current = await chrome.alarms.get(name);
  if (needed && !current) await chrome.alarms.create(name, { periodInMinutes: 0.5 });
  if (!needed && current) await chrome.alarms.clear(name);
}
async function reschedule() {
  var state = await tvLoad();
  var tabs = await chrome.tabs.query({});
  var policy = tvDiscard(state.settings, state.lowMem);
  var heartbeat = !!hostFailedAt || state.settings.screenSaver === "off";
  var multiple = tabs.length > 1;
  await periodic(heartbeatName, heartbeat);
  await periodic(pressureName, multiple && !heartbeat && policy.onLowMemory);
  var current = await chrome.alarms.get(dueName);
  if (heartbeat || !multiple || policy.minutes <= 0) {
    if (current) await chrome.alarms.clear(dueName);
    return;
  }
  // A tab can become inactive, unpinned or quiet without waking this worker.
  // Include it in the deadline calculation and check eligibility at dispatch.
  var now = Date.now(), earliest = Infinity;
  tabs.forEach(function (tab) {
    if (!tab.discarded) {
      earliest = Math.min(earliest, (tab.lastAccessed || now) + policy.minutes * 60000);
    }
  });
  if (earliest === Infinity) {
    if (current) await chrome.alarms.clear(dueName);
    return;
  }
  var when = Math.max(now + 30000, Math.ceil(earliest) + 1);
  // Do not postpone a pending check when more tab events arrive.
  if (!current || current.scheduledTime > when) await chrome.alarms.create(dueName, { when: when });
}
function updateAlarm() {
  alarmChain = alarmChain.then(reschedule).catch(async function (err) {
    console.warn("TV Tools: keeping periodic checks", err);
    try { await periodic(heartbeatName, true); }
    catch (e) { console.warn("TV Tools: cannot schedule check", e); }
  });
  return alarmChain;
}

chrome.alarms.onAlarm.addListener(function (alarm) {
  if (![heartbeatName, pressureName, dueName].includes(alarm.name)) return;
  tvLoad().then(function (r) {
    syncScreenSaver(r.settings);
    var d = tvDiscard(r.settings, r.lowMem);
    if (d.minutes <= 0 && !d.onLowMemory) return;
    // A due alarm can coincide with a pressure tick. Only the latter
    // unloads an extra tab for pressure. A heartbeat covers both jobs.
    var checkMemory = d.onLowMemory && alarm.name !== dueName;
    return Promise.all([chrome.tabs.query({}), checkMemory ? tvAvailableMB() : null]).then(function (res) {
      var openers = tvOpeners(res[0]);
      var tabs = res[0].filter(function (t) {
        return !t.active && !t.audible && !t.pinned && !t.discarded && t.lastAccessed && !openers[t.id];
      });
      var cutoff = Date.now() - d.minutes * 60000, done = {};
      if (d.minutes > 0) {
        tabs.forEach(function (t) {
          if (t.lastAccessed < cutoff) { done[t.id] = true; chrome.tabs.discard(t.id).catch(function () {}); }
        });
      }
      var mb = res[1];
      if (typeof mb === "number" && mb < TV_LOW_MEMORY_MB) {
        var oldest = tabs.filter(function (t) { return !done[t.id]; })
          .sort(function (a, b) { return a.lastAccessed - b.lastAccessed; })[0];
        if (oldest) {
          console.log("TV Tools: " + Math.round(mb) + " MB available, unloading tab " + oldest.id);
          chrome.tabs.discard(oldest.id).catch(function () {});
        }
      }
    });
  });
});
