// TV Tools: settings shared by the background worker, the content bridge, the popup and the options page.
"use strict";

// The user agent of LG's own webOS TV web runtime, with this browser's Chromium version. Sites such as YouTube
// recognise "Web0S" / "SmartTV" and serve their TV layout, which is made for the remote.
var TV_UA = "Mozilla/5.0 (Web0S; Linux/SmartTV) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/159.0.0.0 " +
  "Safari/537.36 WebAppManager";

var TV_DEFAULTS = {
  maxRes: "auto",       // "auto" | 2160 | 1080 | 720 | 480 | 360 (2160 = 4K, opt-in: may stutter at start)
  maxFps: "auto",       // "auto" | 60 | 30
  codec: "auto",        // "auto" | "h264"
  disabledSites: [],    // host names where the video limits are off
  uaMode: "tv",         // "tv" | "desktop" | "custom": which version of websites to ask for
  customUA: "",
  desktopSites: [],     // host names that always get the normal (desktop) user agent
  googleDesktop: true,  // Google search gets the desktop user agent (with the TV one it drops udm=14, the "Web" filter)
  memProfile: "auto",   // "auto" | "full" | "medium" | "saver"; run.sh applies it when the browser starts
  discardMinutes: "auto", // unload background tabs after this many minutes; 0 = never. "auto": after 30 minutes (10 with
                        // Saver), and the oldest one when the TV runs low on memory
  tabLimit: 0,          // close the least recently used tab above this many tabs; 0 = no limit
  pauseHidden: false,   // pause videos when their tab goes to the background
  dolbyVision: "off",   // "off" | "on" (experimental): play Dolby Vision as such on TVs that support it; read at the start
  screenSaver: "auto",  // "auto": the TV's own, except while a video or sound plays (the launcher); "off": none while the
                        // browser is in front
  settingsVersion: 3    // 2: discardMinutes may be "auto"; 3: memProfile replaces lite
};

// Tab unloading for "auto": minutes (Saver / other profiles), and the available memory in MB below which the oldest
// background tab goes. webOS closes the whole app at about 60-75 MB available, and Chrome's own urgent discarding (patch
// 0064) starts only below 20 MB (run.sh). Chrome's Memory Saver waits 2 hours even at its "aggressive" level.
var TV_LITE_DISCARD_MINUTES = 10, TV_DISCARD_MINUTES = 30, TV_LOW_MEMORY_MB = 100;

// true when `host` is `site` or one of its subdomains
function tvHostIn(host, list) {
  return !!host && (list || []).some(function (s) { return host === s || host.slice(-s.length - 1) === "." + s; });
}

// Google's own sites on any country domain (google.com, www.google.de, google.co.uk), not YouTube.
var TV_GOOGLE_RE = /^([^./]+\.)*google\.[a-z]{2,3}(\.[a-z]{2})?$/i;
function tvIsGoogle(host) { return !!host && TV_GOOGLE_RE.test(host); }

// The user agent to send, or null for Chromium's own (desktop) one.
function tvUserAgent(s) {
  if (s.uaMode === "tv") return TV_UA;
  if (s.uaMode === "custom" && s.customUA && s.customUA.trim()) return s.customUA.trim();
  return null;
}

// Memory profile setting. Older settings have "lite" instead: on becomes Saver, off becomes Full, the rest Auto.
function tvProfileSetting(s) {
  if (["auto", "full", "medium", "saver"].indexOf(s.memProfile) >= 0) return s.memProfile;
  if (s.lite === true || s.lite === "on") return "saver";
  return s.lite === "off" ? "full" : "auto";
}

// What "Auto" means. With the TV's hardware decoder: any codec up to 1080p60. With one for H.264 only (webOS 4): H.264 up
// to 1080p30. Without one: H.264 up to 720p30, which is what the CPU can decode smoothly.
function tvEffective(s, hardware, host, hwH264, lowMem) {
  var hw = hardware !== false, h264hw = hw && hwH264 === true;
  return {
    enabled: !tvHostIn(host, s.disabledSites),
    hardware: hw,
    maxHeight: s.maxRes === "auto" ? (hw ? 1080 : 720) : Number(s.maxRes),
    maxFps: s.maxFps === "auto" ? (hw && !h264hw ? 60 : 30) : Number(s.maxFps),
    h264Only: s.codec === "h264" || (s.codec === "auto" && (!hw || h264hw)),
    ua: tvHostIn(host, s.desktopSites) || (s.googleDesktop !== false && tvIsGoogle(host)) ? null : tvUserAgent(s),
    lite: tvLiteOn(s, lowMem),
    pauseHidden: !!s.pauseHidden
  };
}

// Saver's page tweaks and shorter tab unloading: the Saver profile, or Auto when run.sh chose Saver at start
// ("lowmem" in hw.json). A change applies to pages at once; the rest of the profile at the next start.
function tvLiteOn(s, lowMem) {
  var p = tvProfileSetting(s);
  return p === "saver" || (p === "auto" && lowMem === true);
}

// Minutes after which background tabs are unloaded (0 = never), and whether low memory unloads one at once.
function tvDiscard(s, lowMem) {
  if (s.discardMinutes === "auto") {
    return { minutes: tvLiteOn(s, lowMem) ? TV_LITE_DISCARD_MINUTES : TV_DISCARD_MINUTES, onLowMemory: true };
  }
  return { minutes: Number(s.discardMinutes) || 0, onLowMemory: false };
}

function tvLoad() {
  return chrome.storage.local.get(["settings", "hardware", "hwH264", "lowMem", "profile", "profileWhy", "dovi"])
      .then(function (r) {
    var s = Object.assign({}, TV_DEFAULTS, r.settings || {});
    s.memProfile = tvProfileSetting(r.settings || {});
    delete s.lite;
    // Settings saved before 2.5.0 hold discardMinutes 0, the old default "Never": they move to Auto once.
    if (r.settings && !(r.settings.settingsVersion >= 2) && Number(r.settings.discardMinutes) === 0) {
      s.discardMinutes = "auto";
    }
    return { settings: s, hardware: r.hardware !== false, hwH264: r.hwH264 === true, lowMem: r.lowMem === true,
             profile: typeof r.profile === "string" ? r.profile : null, profileWhy: r.profileWhy || "",
             dovi: typeof r.dovi === "boolean" ? r.dovi : null };
  });
}

// The launcher can see the current settings only at the next start. A fresh
// token distinguishes selecting Auto again from saving an unrelated setting.
function tvResetMemoryProfile(settings) {
  settings.memProfile = "auto";
  settings.memReset = crypto.randomUUID().replace(/-/g, "");
}

function tvSave(settings) {
  return chrome.storage.local.set({ settings: settings });
}
