# Patch index

Applied in name order to `nevaoss/chromium` (`neva-main`, Chromium 159) at the commit in `config.env`. Missing numbers were merged into other patches
or are no longer needed.

| Patch | Why |
|---|---|
| `0001-webos-softfp-dynamic-linker.patch` | The TV loads programs with /lib/ld-linux.so.3 (softfp). |
| `0003-webos-text-model-use-extension-header.patch` | wayland-text-client-protocol.h is not generated from the TV's protocols, and the generated wayland-webos-extension-client-protocol.h already defines text_model and text_model_factory. |
| `0004-webos-object-drop-text-include.patch` | Drop the include of wayland-text-client-protocol.h, which is not generated. |
| `0006-run-i386-host-tools-under-qemu.patch` | For a 32-bit ARM target, V8's snapshot and generator tools are i386 binaries. |
| `0009-chrome-link-neva-app-runtime.patch` | With use_neva_appruntime, content/ and extensions/ call neva_app_runtime, neva_user_agent functions that only app_shell and browser_shell link, so //chrome:chrome fails to link. |
| `0011-webos-shell-surface-set-app-id.patch` | LG's compositor (LSM) only shows windows that carry the webOS appId and _WEBOS_WINDOW_TYPE properties. |
| `0012-arm-float-abi-and-fpu-flags.patch` | This GN-only build does not pass -mfloat-abi/-mfpu, so the arm-linux-gnueabihf triple made hard-float objects while the TV's userland is softfp, and Chrome crashed at start (in frexp()). |
| `0013-browser-window-insets-before-frame-exists.patch` | Neva creates the webOS toplevel inside WaylandWindow::Initialize(), so SetSizeConstraints() and TriggerStateChanges() reach CalculateInsetsInDIP() and UpdateFrameHints() before platform_window(), the native widget and the frame view exist, and Chrome crashed on its first window. |
| `0014-webos-wl-shell-surface-configured.patch` | WaylandFrameManager waits for OnSurfaceConfigureEvent() before the first frame, but the webOS wl_shell path never calls it, and LSM only shows a window after its first buffer, so nothing was ever drawn. |
| `0015-webos-activate-on-key-press.patch` | The remote's keys reach Chrome, but the window loses aura activation at wl_keyboard.enter and LSM never sends an "activated" state to restore it. |
| `0016-webos-keyboard-on-any-seat.patch` | WaylandConnection::IsKeyboardAvailable() looks at one wl_seat only. |
| `0017-webos-tv-remote-and-keyboard.patch` | Makes the LG remote and LG's on-screen keyboard work with Chrome's own UI. |
| `0019-tv-libwayland-link.patch` | Chrome must use the TV's libwayland: the TV's EGL driver uses it, and two libwayland copies sharing one wl_display crash at GPU start. use_system_libwayland does not work, because Chrome needs protocol headers newer than the TV's libwayland 1.20. New gn arg use_tv_libwayland keeps Chromium's headers but links the ARM target against the TV's libwayland-client and libwayland-cursor; host tools keep the bundled copy. |
| `0023-webos-hwvideo-renderer.patch` | Hardware video, part 1. Clear H.264, HEVC, VP9 and AV1 video (files and MSE) plays on LG's decoder through NDL DirectMedia in the app's launcher (package/launcher/cnrun.c), the only process allowed to use the app's media names. |
| `0024-webos-hwvideo-viz-hole.patch` | Hardware video, part 2. The TV shows the video on a plane below the window, so viz must leave a transparent hole. |
| `0025-webos-hwvideo-video-window.patch` | Hardware video, part 3. LSM shows the video plane only for a video window exported from the app window's own surface. |
| `0027-no-sandbox-warning.patch` | Chrome's warning bar for --no-sandbox shows at every start, as in stock Chrome, without the X. Its buttons are stacked on the right and look the same: "Hide" (until the next start), and from the third time the bar is shown "Don't show again" under it (kept in Local State), so everyone sees the warning at least twice. |
| `0028-neva-null-webcontents-delegate.patch` | Neva's app-runtime code calls web_contents->GetDelegate()->GetAllowLocalResourceLoad() without a null check, which crashes when a tab commits its first navigation before it has a delegate (for example DevTools opening about:blank). |
| `0030-webos-menus-fit-browser-window.patch` | Neva builds with USE_SINGLE_WINDOW_MODE, so menus are child windows inside the browser window, but MenuController skips screen fitting on Wayland and uses the display bounds. |
| `0031-glibc-compat-older-tvs.patch` | One build for older TVs (glibc 2.24, libwayland 1.10 and newer). |
| `0032-webos-ui-scale-without-viewporter.patch` | Sharp UI at 1080p. |
| `0033-egl14-platform-display-fallback.patch` | Chrome calls eglGetPlatformDisplay (EGL 1.5) without checking that the driver has it, and crashes at GPU start on TVs with EGL 1.4. Fall back to eglGetPlatformDisplayEXT when the driver lists a Wayland platform extension, then to eglGetDisplay. |
| `0035-webos-optional-wayland-interfaces.patch` | Older TVs lack Wayland interfaces that Chromium takes for granted. |
| `0039-webos-hwvideo-old-ndl-gate.patch` | Hardware video on webOS 4 (NDL API 1, CN_NDL_API=old). |
| `0041-glibc224-memfd-seals.patch` | Glibc 2.24 (webOS 4) lacks memfd_create(), the F_ADD_SEALS/F_GET_SEALS/F_SEAL_* constants (added in 2.27) and, on ARM, PTRACE_GET_THREAD_AREA/PTRACE_GETVFPREGS. V8 calls memfd_create through the raw syscall, as mojo does, and mojo and the Linux sandbox files define the kernel's values when the headers lack them. |
| `0045-webos-root-surface-whole-input-region.patch` | LSM sends pointer events only where a surface's input region contains the pointer, and on some TVs the Magic Remote pointer never reached the window. |
| `0047-webos-luna-no-handle-log-once.patch` | Chrome's media session calls to LG's luna services fail without a luna handle, and each failure logged an error, about once a second during video. |
| `0049-webos-media-playstate-file.patch` | Chrome's media session calls to com.webos.service.mediacontroller fail without a luna handle, so webOS never knew media was playing and the screen saver came on. |
| `0053-webos-no-caption-buttons.patch` | The window is always full screen on webOS, yet the tab strip showed minimise, maximise and close buttons. |
| `0056-armv8-aarch32-fpu-and-tune.patch` | Opt-in, no change with the default args.gn (arm_version 7). |
| `0058-wayland-watcher-exit-hang.patch` | Chrome's exit could hang after its window had closed (a black screen until bin/run killed it). |
| `0059-no-google-background-services.patch` | Fewer background requests to Google: no FCM invalidation listeners (cloud policy and remote commands, which a TV never has; they checked in and registered with android.clients.google.com and mtalk.google.com at every start), no requests to accounts.google.com while no OAuth client is set up (ListAccounts at every start; signing in can't work without keys, and with the user's own keys the block steps aside), and no on-device AI models manifest (update.googleapis.com and edgedl.me.gvt1.com at every start). |
| `0060-profile-menu-signin-unavailable.patch` | Without Google API keys, signing in to the browser and sync can't work, but the account menu offered "Sign in to Chromium" anyway. |
| `0064-webos-memory-pressure.patch` | The browser never noticed low memory. |
| `0066-exit-without-library-destructors.patch` | With the GPU on, Chrome crashes at every exit on TVs with a Mali GPU. After ChromeMain returns, exit() runs the shared libraries' destructors, and the Mali EGL driver's destructor destroys its Wayland proxies (wl_proxy_destroy) after Chrome has already disconnected the wl_display. |
| `0069-webos-fullscreen-bubble-watchdog.patch` | Full screen (F11, the menu's button, or a page's requestFullscreen) goes back to the normal window by itself after 1.5-3 s on some TVs (issue #39). |
| `0071-extension-value-store-no-compression.patch` | run.sh reads TV Tools' Lite mode by grepping the extension's chrome.storage LevelDB. A saved value is plain text only while it is in the .log. |
| `0072-webos-gamepad-without-udev.patch` | Gamepads never reached pages (navigator.getGamepads() empty). |
| `0073-webos-compressed-audio.patch` | The sound of hardware video (patch 0023) goes to the TV's decoder as it is, as LG's own browser does. |
| `0077-webos-hdr-video.patch` | HDR video played as SDR (#51), with washed-out colours. |
| `0078-webos-storage-host.patch` | The storage service (local storage, IndexedDB, caches) kept a utility process of its own running on the TV (25 MB). |
| `0079-webos-navigation-reclaim.patch` | Gives back memory that a page no longer needs. |
| `0080-webos-tvtools-pressure.patch` | TV Tools' 30 s memory check (tab unloading below 100 MB free) started its service worker, and so its renderer, every 30 s. |
| `0082-webos-link-fixes.patch` | Fix two final link errors on Chromium 159 for webOS ARMv7 Thumb with TV libwayland. |
| `0083-webos-sync-tvtools-load.patch` | On Chromium 159, UnpackedInstaller::LoadFromCommandLine runs PreloadCheckGroup asynchronously before calling InstallExtension(), so StartupBrowserCreator opens chrome://new-tab-page/ (spawning a persistent --ntp-process renderer, ~33 MiB Private_Dirty / ~74 MiB PSS) before TV Tools registers its New Tab override. |
| `0084-webos-fullscreen-dip-bounds.patch` | On Chromium 159, WaylandWindowWebos::SetContentsBounds() passed DIP sizes (GetContentsSize() and display::Screen::GetPrimaryDisplay().bounds()) to SetBoundsInPixels(), which divides by device_scale_factor again. |
| `0086-webos-fullscreen-only-when-requested.patch` | Chromium 159 started without tabs, address bar and menu. |
| `0087-webos-dolby-vision.patch` | Dolby Vision video didn't play as such, and files or streams announced only as Dolby Vision (dvh1, dvhe) were refused even where their HDR10 or HLG base layer would play. |
| `0088-webos-function-order.patch` | A page touches about 25-50 MB of Chrome's 130 MB of code, but in functions spread over all of it, so 45-60 MB is mapped in every process. |
| `0089-webos-drop-relocation-pages.patch` | Chrome is position independent, so the dynamic linker reads 9 MB of relocations from the file at every process start. |
| `0091-webos-early-zygote.patch` | The zygote is normally this program executed a second time, so the dynamic linker writes the same 6 MB of relocated tables twice, once for the browser and once for the zygote and its renderers, and does that work twice at every start. |
| `0092-webos-compress-foreground-strings.patch` | Chromium keeps the source text of scripts compressed when it is not used, but only in background tabs and only after a minute. |
| `0093-webos-no-histograms.patch` | This port sends usage statistics to nobody, but every process collected them. |
| `0094-webos-small-string-cache.patch` | Blink gives every page and worker thread a 256 KB lookup cache for short strings. |
| `0095-webos-fresh-process-per-site.patch` | All pages shared one process for the browser's whole life, and what a site leaves behind there (memory still in use here and there in otherwise empty blocks, fonts, caches) stayed: after six sites an empty page held 79 MB, 55 MB more than New Tab. run.sh allows two page processes (--renderer-process-limit=2), so an address that is typed or opened from New Tab gets a new process and the old one ends with all it had. |
| `0096-webos-page-leftovers.patch` | (1) Skia's cache of drawn letters has a limit of 1 MB but does not count most of what it holds. |
| `0099-webos-paused-video-picture.patch` | The TV has one video decoder, and LG's player shows nothing before it has several frames. |
| `0101-webos-long-page-title.patch` | A Wayland message holds at most 4096 bytes, and the title goes to the TV in one. |
| `0102-webos-desktop-user-agent.patch` | Neva's Chromium says "Web0S; Linux" in the user agent. |
| `0103-webos-wasm-memory-limit.patch` | Some pages ask for very large WebAssembly memories, such as 512 MB for a key derivation at sign-in. |
| `0104-webos-output-without-done.patch` | The browser starts on webOS 3 (#56). |
| `0105-egl-window-8-bits-per-channel.patch` | EglChooseConfig treats the colour sizes as minimums and lists the deepest first. |
| `0106-webos-buffer-scale-only-when-changed.patch` | LG's webOS 3.9 compositor announces wl_compositor version 3 but has no handler for this version 3 request. libwayland-server then aborts ("listener function for opcode 8 of wl_surface is NULL") and the TV's whole window system restarts, seconds after the browser's first picture. |
| `0107-webos-script-text-changes-once.patch` | Neva reports the field's text to the TV's keyboard on every change of the caret outside of key presses. |
| `0108-webos-live-video-decoder.patch` | Live video (WebRTC: Xbox Cloud Gaming, calls) was decoded in software, on one CPU core: media streams don't go through media::Renderer, where patch 0023 hands ordinary video to the TV's decoder (issue #57). |
| `0111-webos-popups-as-tabs.patch` | Sign-in windows (Google, Facebook and others) closed the browser, as it seemed (issue #58): the pop-up was a second window over the whole screen, and when it closed after "Continue", LG's compositor went to the Home screen instead of back to the page. |
| `0112-webos-right-click-with-the-remote.patch` | The remote had no right click, so links, pictures and tabs had no context menu without a USB mouse (issue #58). |
| `0114-webos-file-dialog.patch` | WebOS has no file dialog for apps. |
| `0115-webos-remote-keys-with-keyboard.patch` | Once LG's keyboard has been open in a text field, the TV sends the remote's keys through its keyboard service, as keysyms, until another element is selected. |
| `0116-webos-arrow-keys-in-pages.patch` | The remote's arrows reach the links and controls of a page and find a way out of it. |
| `0121-webos-delete-downloaded-files.patch` | "Delete from history" on the downloads page only takes the entry off the list; the file stays. |
| `0122-gpu-workaround-list-largest-id.patch` | TVs with a Mali-G52 GPU closed the browser right after every start with the GPU on. |
| `0124-angle-bgra-without-texture-storage.patch` | On webOS 3.4 TVs with a PowerVR GPU the screen flickered without end. |
| `0126-angle-powervr-flush.patch` | On a webOS 3.4 TV with a PowerVR GPU (#56) the whole window flashed while something on the page changed over a video, such as YouTube's volume bubble. |
| `0128-rust-arm-fpu-and-thumb.patch` | Everything written in Rust ran without the TV's FPU and with the larger ARM instructions. |
| `0129-webos-site-user-agent.patch` | TV Tools set the user agent of websites with a declarativeNetRequest rule. |
| `0130-webos-link-time-optimisation.patch` | The program was linked without optimisation across source files, because Linux's settings for it made it 13 MB bigger. |
| `0131-webos-close-background-pages-first.patch` | When the TV runs out of memory, run.sh's memory guard closed the largest page, which is often the one in front. |
| `0132-webos-ndl-playback-control.patch` | A full decoder queue could delay seeks, and the hardware player could stutter after running out of data or drift from the requested playback speed. |
