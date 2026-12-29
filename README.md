<p align="center"><img src="assets/icon.png" width="96" alt="Chromium icon"></p>

<h1 align="center">WebOS Chromium</h1>

<p align="center"><b>Chromium Browser</b>: Chromium with the full Chrome interface, running natively on LG webOS TVs.<br>
GPU drawing and hardware video. No root needed.<br>
<b>Runs on webOS 3.4 to 11.</b></p>

<p align="center">
  <a href="https://github.com/sarahahzub/WebOS-Chromium/releases/latest"><img src="https://img.shields.io/github/v/release/sarahahzub/WebOS-Chromium?label=stable" alt="stable release"></a>
  <a href="https://github.com/sarahahzub/WebOS-Chromium/releases"><img src="https://img.shields.io/github/v/release/sarahahzub/WebOS-Chromium?include_prereleases&label=latest%20build" alt="latest build"></a>
  <a href="https://github.com/sarahahzub/WebOS-Chromium/releases"><img src="https://img.shields.io/github/downloads/sarahahzub/WebOS-Chromium/total" alt="downloads"></a>
  <a href="https://github.com/sarahahzub/WebOS-Chromium/actions/workflows/build.yml"><img src="https://img.shields.io/github/actions/workflow/status/sarahahzub/WebOS-Chromium/build.yml?label=build" alt="build status"></a><br>
  <a href="#features"><img src="https://img.shields.io/badge/Chromium-159-4285F4" alt="Chromium 159"></a>
  <a href="https://github.com/sarahahzub/WebOS-Chromium/issues"><img src="https://img.shields.io/github/issues/sarahahzub/WebOS-Chromium" alt="open issues"></a>
  <a href="https://github.com/sarahahzub/WebOS-Chromium/stargazers"><img src="https://img.shields.io/github/stars/sarahahzub/WebOS-Chromium?style=flat" alt="stars"></a>
</p>

<p align="center">
  <a href="#features">Features</a> ·
  <a href="#install">Install</a> ·
  <a href="#changelog">Changelog</a> ·
  <a href="#supported-tvs">Supported TVs</a> ·
  <a href="#tv-tools">TV Tools</a> ·
  <a href="#known-limitations">Known limitations</a>
</p>

---

## Features

Desktop Chromium 159 as a normal webOS app:

- **Full Chrome interface:** tabs, address bar, bookmarks, history, downloads and settings.
- **Extensions** from the Chrome Web Store.
- **Tuned for TVs:** light on memory and processor, so it works well on older and slower TVs too.
- **Hardware video** on any site, up to 1080p at 60 fps. 4K can be turned on.
- **GPU drawing** for pages and the interface, sharp in Full HD.
- **HDR and Dolby Digital sound** on webOS 5 and newer.
- **Made for the remote:** arrows, OK, Back, Magic Remote pointer, right click and LG's on-screen keyboard.
- **TV Tools:** TV or desktop version of a site, video quality limits, tab limits and a screen saver switch.
- **Memory profiles** that fit the browser to your TV's RAM.
- **Your data stays:** bookmarks, logins and settings survive restarts and updates.

## How it runs

There's no emulation, no extra display server and no Linux userland in a container. The browser is built for the
TV's 32-bit ARM processor and links against the TV's own libraries. Its window is a normal app window on LG's
compositor, it draws with the TV's OpenGL ES driver, and video goes to LG's NDL DirectMedia, the same decoder library
LG's own apps use.

The only helper is a small launcher, `bin/run`, written in C. webOS lets only an app's main program use the TV's
media services, so the launcher starts Chromium and holds that connection. Chromium hands it the compressed video,
and the launcher passes it to the decoder unchanged.

If the graphics driver fails the check at the start, or the browser crashes twice in a row within its first minute, it
draws in software until the next update. Hardware video stays on.

## TV Tools

The browser comes with TV Tools, an extension made for the TV. Its button is pinned to the toolbar: press it for quick
settings, or open All settings for the full page. You can choose the TV or desktop version of a site, limit video quality
and open tabs, pick a memory profile and turn the screen saver off. Everything can be changed or turned off.

If a site misbehaves, turn TV Tools off for that site from its toolbar button to see whether it's the cause.

<details>
<summary><b>All settings explained</b></summary>

| Setting | Options | What it does |
|---|---|---|
| Memory profile | Auto (default), Full, Medium, Saver | How hard the browser saves memory. See [Memory profiles](#memory-profiles). |
| Website version | TV (default), Desktop, Custom | TV asks sites for their TV layout (YouTube opens its TV interface, made for the remote). Desktop asks for normal pages. Custom sends a user agent you type in. |
| Per-site version | TV or desktop for the current site | Keeps one site on its desktop version. A site that shows a Cloudflare check switches to desktop by itself. |
| Maximum video resolution | Auto, 4K, 1080p, 720p, 480p, 360p | Limits video quality on every site, not only YouTube. 4K is opt-in and can stutter when a video starts. |
| Maximum frame rate | Auto, 60 fps, 30 fps | Skips streams above that frame rate. |
| Video codec | Auto, H.264 only | H.264 only is the safest choice if a video won't play. |
| Per-site video limits | On or off for the current site | Lets a site make its own choice. |
| Dolby Vision (experimental) | Off (default), On | For TVs with Dolby Vision only: On plays Dolby Vision videos without copy protection (profiles 5 and 8) in Dolby Vision. Off plays a video that also carries HDR10 or HLG as that. Not yet confirmed on a Dolby Vision TV. |
| Unload background tabs | Auto (default), Never, 5 min, 15 min, 30 min, 1 hour | Frees memory from tabs you haven't looked at. They reload when you open them. Auto: after 30 minutes (10 with Saver), and the least recently used one at once when the TV has less than 100 MB free. |
| Maximum open tabs | No limit, 3, 5, 8, 10 | Opening one more tab closes the one you used least recently. |
| Pause videos in background tabs | Off, On | Pauses a video when you switch tabs. |
| Screen saver | Auto (default), Off | Auto: the TV's screen saver comes on as usual, but not while a video or sound plays. Off: no screen saver while the browser is in front, for players where Auto doesn't notice the video. On an OLED TV a still picture can burn in, so use Off only while you watch. |

Tabs playing sound and pinned tabs are never unloaded or closed. Auto means up to 1080p60 in any codec the TV's
decoder supports. On webOS 3 and 4, where the decoder only does H.264, Auto means H.264 up to 1080p30.

The video limit works on any site in two ways. When a player asks whether the TV can play a stream above the limit,
TV Tools says no; that's how YouTube and most players choose. It also removes those streams from HLS (`.m3u8`) and
DASH (`.mpd`) playlists before the player reads them. At least the smallest stream always stays, and a plain single
`.mp4` plays as it is.

</details>

<details>
<summary><b>What it changes on pages</b></summary>

TV Tools changes pages: on every site it answers the site's video checks (MediaSource, `canPlayType`,
`mediaCapabilities`) and removes streams above your limit from HLS and DASH playlists, which means it wraps `fetch`
and `XMLHttpRequest`. In TV mode it sends the webOS TV user agent and hides `navigator.userAgentData`. It keeps its
settings for each site in that site's localStorage, under the key `__tvtools_cfg`.

</details>

### Memory profiles

Set in TV Tools > Memory profile. A change applies the next time the browser opens.

| Profile | What it does |
|---|---|
| Full | Chrome's own New Tab page. |
| Medium | A lighter New Tab page from TV Tools: search, your shortcuts and your most visited sites. The browser starts with about 45 MB less memory. |
| Saver | Medium, plus lighter pages (no animations, images load when you scroll to them, muted videos don't start by themselves), tabs unloaded after 10 minutes, caches trimmed from 250 MB free, and memory freed sooner after you leave a large page (about 50 MB sooner after YouTube; the next page can pause for about 0.1 s once). |

**Auto** (default) picks the right one for your TV's memory.

<details>
<summary><b>How Auto chooses</b></summary>

Auto picks Full on TVs with 1.7 GB of memory or more, Medium from 1 GB, and Saver below, as the TV
reports it (LG's own figure is a little higher). It moves one profile lighter, and stays there, after two starts in
a row with less free memory than the profile needs (Full 300 MB, Medium 220 MB). It never moves back by itself: choose
Auto again to start over. TV Tools shows what Auto picked and why.

Saver replaces Lite mode: Lite mode On became Saver, Off became Full, Auto stays Auto.

</details>

<details>
<summary><b>How every profile saves memory</b></summary>

In every profile the storage service runs inside the browser, one process fewer, and TV Tools only wakes for its
memory check when the TV is low on memory.

Also in every profile:

- A site gets a new page process when the current one holds more than 32 MB of its own, so what earlier sites left
  behind is freed. Going back to a site can take about 0.1 s longer.
- 5 seconds after a page has loaded, the garbage from loading it is freed.
- Crash files and Chrome's internal statistics (`chrome://histograms`) are off. [Flags](TESTING-FLAGS.md) turn them back on.
- When the TV is about to run out of memory, the largest page in the background is closed first. It loads again when you
  go back to its tab.
- Decoded pictures that nothing draws any more keep at most 8 MB of graphics memory, about 90 MB less after scrolling
  through a long news page.
- Drawn parts of a page that are far from the screen are freed after 8 seconds.

</details>

### Flags for testing

A few extra switches help to find the cause of a problem, for example software drawing or another video player. They
are set over SSH, and most people never need them. **[Open the list of flags](TESTING-FLAGS.md)**

## Install

### Homebrew Channel

Chromium Browser is in Homebrew Channel's main repository.

1. Install [Homebrew Channel](https://github.com/webosbrew/webos-homebrew-channel) on the TV (no root needed).
2. Open Homebrew Channel, find **Chromium Browser** in the app list and select Install.

New releases show up there as updates. Updating keeps your bookmarks and settings.

### Install the IPK manually

This works without Homebrew Channel. You need a computer in the same network as the TV.

1. On the TV, install LG's **Developer Mode** app from the LG Content Store and sign in with an LG developer account.
   Turn on Dev Mode Status (the TV restarts), then Key Server.
2. On the computer, download `io.github.sarahahzub.chromium_<version>_arm.ipk` from the
   [latest release](https://github.com/sarahahzub/WebOS-Chromium/releases/latest).
3. Install the file in one of these ways:
   - with [webOS Dev Manager](https://github.com/webosbrew/dev-manager-desktop), which needs no command line: add your
     TV, then install the IPK in its app list;
   - or with LG's command line tools: add the TV with `ares-setup-device`, then run
     `ares-install -d <your-tv> io.github.sarahahzub.chromium_<version>_arm.ipk`.
4. Open **Chromium Browser** from the TV's app list.

To update, install the newer IPK the same way. Your bookmarks and settings stay.

> [!TIP]
> LG's Developer Mode session runs out after a while, and LG then removes developer apps. Extend the session from time to
> time in the Developer Mode app.

### Moving from the old Chromium app

Do you still have the old **Chromium** app (0.0.67 or older)? Your bookmarks and history can come along.
**[How to move to Chromium Browser](MOVING-FROM-OLD-APP.md)**

## Supported TVs

webOS 3.4 (2016 models with the latest firmware) to webOS 11.

Reported working by users, each with the version they had at the time:

| TV | webOS | Report |
|---|---|---|
| LG OLED55C54LA (C5) | 11.2.0 | [#53](https://github.com/sarahahzub/WebOS-Chromium/issues/53) |
| LG 50NANO81A6A | 11.2.0 | [#52](https://github.com/sarahahzub/WebOS-Chromium/issues/52) |
| LG C4 | 11 | [#28](https://github.com/sarahahzub/WebOS-Chromium/issues/28) |
| LG 43UR7500PSC | 10.3.2 | our test TV |
| LG OLED65B4AUA (B4) | 10.3.2 | [#45](https://github.com/sarahahzub/WebOS-Chromium/issues/45) |
| LG OLED65C3PUA (C3) | 8 | [#9](https://github.com/sarahahzub/WebOS-Chromium/issues/9) |
| LG LQ630B6LA | 7.6.0 | [#8](https://github.com/sarahahzub/WebOS-Chromium/issues/8) |
| LG 32LQ620BPSB | 7.6.0 | [#57](https://github.com/sarahahzub/WebOS-Chromium/issues/57) |
| LG 43UQ7500PSF | 7.6.0 | [#26](https://github.com/sarahahzub/WebOS-Chromium/issues/26), [#42](https://github.com/sarahahzub/WebOS-Chromium/issues/42) |
| LG OLED55C1 (C1) | 6.5.3 | [#2](https://github.com/sarahahzub/WebOS-Chromium/issues/2), [#43](https://github.com/sarahahzub/WebOS-Chromium/issues/43) |
| LG 50UP7750PVB | 6.5.1 | [#44](https://github.com/sarahahzub/WebOS-Chromium/issues/44) |
| LG 43NANO756PR | 6 | [#39](https://github.com/sarahahzub/WebOS-Chromium/issues/39) |
| LG OLED55GX6LA (GX) | 5.6.2 | [#11](https://github.com/sarahahzub/WebOS-Chromium/issues/11), [#12](https://github.com/sarahahzub/WebOS-Chromium/issues/12) |
| LG OLED55CX9LA (CX) | 5.6.2 | [#5](https://github.com/sarahahzub/WebOS-Chromium/issues/5) |
| LG OLED48CX (CX) | 5.5.0 | [#2](https://github.com/sarahahzub/WebOS-Chromium/issues/2) |
| LG OLED65C97LA (C9) | 4.10.2 | [#6](https://github.com/sarahahzub/WebOS-Chromium/issues/6) |
| LG B9 | 4.5 | [#12](https://github.com/sarahahzub/WebOS-Chromium/issues/12) |
| LG 49SK8000PVA | 4.4.3 | [#37](https://github.com/sarahahzub/WebOS-Chromium/issues/37) |
| LG 55UJ675V | 3.9 | [#56](https://github.com/sarahahzub/WebOS-Chromium/issues/56) |
| LG 49UH650V | 3.4.3 | [#56](https://github.com/sarahahzub/WebOS-Chromium/issues/56) |
| LG UH6500 | 3.4.3 | [#60](https://github.com/sarahahzub/WebOS-Chromium/issues/60) |

How fast it is depends a lot on the model. If you try it on another TV, please report it with the TV compatibility
issue template, whether it works or not.

## Version numbers

A version number has three parts, for example **1.2.34**:

| Change | Example | What it means |
|---|---|---|
| **1.x**: the middle number goes up | 1.1 → 1.2 | **Major update.** A big step, such as a new Chromium version, support for more TVs or large new features. |
| **1.x.y**: only the last number goes up | 1.2.34 → 1.2.35 | **Minor update.** Fixes and small improvements to the same major version. |

- The last number is a counter, not a decimal: 1.2.34 is newer than 1.2.9.
- Test builds use up numbers too, so there are gaps. That's why the first 1.2 for everyone is 1.2.34 and not 1.2.0.
- Releases marked **Pre-release** are for testing. Homebrew Channel only offers the one marked **Latest**.
- Chromium has its own version number (now 159). You can see it in the browser at `chrome://version`.

## Changelog

Every major update, and the latest three minor ones of the current series (see [Version numbers](#version-numbers)). The
notes of all other versions are on the [Releases](https://github.com/sarahahzub/WebOS-Chromium/releases) page.

### 1.2.34 (2026-12-29): major update

Compared with 1.1.39 on an LG 43UR7500:

- **Starts 41% faster**
- **Speedometer 3.1 score 94% higher**
- **Pages load up to 54% faster**
- **Uses up to 31% less memory**
- **YouTube 1080p60 needs 38% less processor time**

<details>
<summary>All measurements</summary>

| | 1.1.39 | 1.2.34 |
|---|---|---|
| Start until the New Tab page shows | 4.6 s | 2.7 s |
| Speedometer 3.1 (higher is better) | 1.17 | 2.27 |
| Wikipedia article, first content | 2.4 s | 1.0 s |
| Wikipedia article, main content | 4.1 s | 1.9 s |
| BBC News, first content | 1.1 s | 0.6 s |
| BBC News, main content | 2.8 s | 2.1 s |
| Memory, New Tab page | 114 MB | 79 MB |
| Memory, Wikipedia article | 247 MB | 183 MB |
| Memory, BBC News | 222 MB | 210 MB |
| YouTube 1080p at 60 fps, processor load of the browser (100 % = one core) | 53 % | 33 % |

Page load is the time until the main content shows. Both had a new profile and one run to warm up. Before each run the browser was closed and the RAM cleared, and before
each page also the browser's cache. Start, pages and memory are the median of four runs, Speedometer and YouTube the
average of two. YouTube in 4K at 60 fps still stutters on this TV, so 4K stays off unless you choose it in TV Tools.

</details>

**New**

- Chromium 159 instead of 151.
- Works on webOS 3.4 to 4.3 too (2016 to 2018 TVs), with hardware video in H.264.
- Right click with the remote's red button.
- File dialog for uploads and "Save as", made for the remote.
- Finished downloads can be deleted from the TV.
- Video speed from 0.5x to 2x with hardware video.
- Dolby Vision setting in TV Tools: experimental, off by default, not confirmed on a Dolby Vision TV yet.

**Fixed**

- Login pop-ups open as tabs and no longer close the browser.
- Pages with several videos: each stays in its place, and a paused one no longer blocks the others.
- After a short network drop, video goes on where it was.
- The arrows reach links and buttons they used to skip.
- When memory runs out, a background tab is closed first, not the page you're looking at.
- "Relaunch" starts the browser again, and "Stay" on a page's leave question keeps it open.
- "Fix the tab slowing your browser" no longer covers the page.
- No black picture in full screen, and no crash at the start, on some TVs with a Mali graphics chip.

### Minor updates (1.2.xx)

None yet. The next ones, from 1.2.35 on, are listed here.

### Earlier major updates

Select a version to open its notes.

<details>
<summary><b>1.1.0 (2026-11-23)</b></summary>

- Smoother hardware video on webOS 5 and newer: video now goes to LG's buffered player, so videos that stuttered
  in 1.0.0 (often films) play smoothly.
- Video on some sites showed a white or grey box instead of the picture. Fixed.
- Low memory: the browser frees memory from background tabs when the TV runs low. If one page still takes all the
  memory, its tab shows "Aw, Snap!" and can be reloaded, instead of the TV resetting.
- Lite mode is now Auto (the new default), Off or On, and also makes JavaScript use less memory (since 1.1.38:
  [Memory profiles](#memory-profiles)).
- LG's keyboard opens in extension popups, for example a VPN extension's sign-in form.
- The address bar reacts faster again on some TVs (thanks [@ViieeS](https://github.com/ViieeS)).

</details>

<details>
<summary><b>1.0.0 (2026-11-19)</b></summary>

- A new app, Chromium Browser, with its own id, for webOS 4.4 and newer (see
  [Moving from the old Chromium app](MOVING-FROM-OLD-APP.md)).
- Back works like in a TV app: back to the previous page, and on the first page "Press Back again to exit". Exit in
  the 3-dot menu closes the app; it used to leave a black screen.
- The arrows work in pop-ups ("Bookmark added", the account menu, permission prompts) and on Chrome's own pages such
  as History and Settings.
- The warning about the missing sandbox shows at every start, with Hide, and from the third start also "Don't show
  again". See [Known limitations](#known-limitations).
- Fewer background requests to Google: no network time checks, no cloud policy messages and no AI model downloads.
- The package includes the licences of Chromium, NSS and NSPR.

</details>

## Using it with the remote

| Key | What it does |
|---|---|
| Arrows | Move focus on the page. Up from the top of a page goes to the toolbar, Up again to the tabs. |
| OK | Click. On a text field it opens LG's keyboard. |
| Red button | Right click: opens the menu at the pointer, or of the link, picture or tab you selected with the arrows. |
| Back | Closes menus and popups, leaves fullscreen, then goes back. A page that uses Back itself (like YouTube's TV interface) gets it first. On the first page it shows "Press Back again to exit"; a second Back closes the app. |
| Magic Remote pointer | Works as a mouse. |

## Known limitations

- **No Chromium sandbox.** The TV's kernel has no user namespaces or seccomp, and a Developer Mode app can't be
  setuid, so Chromium runs with `--no-sandbox`. Sites can share a page process, and the GPU and network code run in
  the browser process. A page that exploits a bug in Chromium could reach everything the browser holds: cookies
  and logins for every site, and saved passwords (stored without a system keyring). The browser still runs as its
  own user inside webOS's app jail. Keep it updated, and think twice before signing in to important accounts or
  saving passwords on the TV. A warning bar says this at every start (it has a Hide button, and from the third start
  "Don't show again").
- Google traffic that stays: Chrome's New Tab page (the Full profile) talks to www.google.com and www.gstatic.com
  because Google is the default search engine. Choosing another search engine in Settings stops that.
- No DRM: there's no Widevine, so Netflix, Prime Video and similar sites won't play.
- Dolby sound and HDR need webOS 5 or newer. On webOS 3 and 4 sites get stereo sound and SDR video. Dolby Vision is off
  by default (see [TV Tools](#tv-tools)): those videos then play as HDR10 or HLG where the site offers that.
- webOS 3 and 4: hardware video is H.264 up to 1080p at 30 fps. Live streams (video calls, cloud games) are decoded by the
  TV's processor there and can stutter.
- No Google account sync. Chromium builds have no Google API keys, so the account menu says sync isn't available.
- Memory: the TV shares its RAM between all running apps (about 630 MB on our test TV), so several heavy tabs get
  slow.
- Cloudflare checks can take a while on a TV.
- On some TVs, video still stutters a little, and with an eARC sound bar the sound can stay off until you switch
  the TV's sound output once. We're still working on both.

## Roadmap

What we're working towards, in no fixed order and without dates:

- Sync: bookmarks, history and passwords shared with your phone or computer. Google closed Chrome sync to all other
  Chromium builds in 2021, so this would go through another service.
- DRM (Widevine) for Netflix, Prime Video and similar sites. It's the hardest item, and we don't know yet whether it
  can work on the TV.
- 4K video without having to turn it on in TV Tools.

## Building from source

The source is in [`source/`](source/): our patches to Chromium, the build scripts, the launcher, TV Tools and the
packaging. [`source/BUILDING.md`](source/BUILDING.md) has the steps. You don't need a TV to build it.

The first build is a full Chromium build. It takes a few hours on 64 cores (roughly $15 to $30 on Modal). Later
builds reuse its compile cache and take minutes. Each release's source is tagged with its version.

## Reporting issues

Use the [issue templates](https://github.com/sarahahzub/WebOS-Chromium/issues/new/choose): bug report, TV
compatibility report or feature request. Please include your TV model, webOS version and the app version (Homebrew
Channel or the TV's app list shows it).

## License

This project's patches, scripts and app code are under the BSD 3-Clause license
([`source/LICENSE`](source/LICENSE)), same as Chromium. Chromium's third-party code keeps its own licenses, and
[`source/NOTICE.md`](source/NOTICE.md) lists the other third-party parts. This project isn't affiliated with Google or
LG.
