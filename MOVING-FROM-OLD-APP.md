# Moving from the old Chromium app

Up to 0.0.66 the app was called Chromium, with the id `org.nativechromium.browser`. From 1.0.0 it's **Chromium
Browser**, `io.github.sarahahzub.chromium`, because Homebrew Channel's main repository wants app ids under a name
the developer owns. webOS can't rename an installed app, so it's a new app.

## Steps

1. Update the old app in Homebrew Channel. Its last update, 0.0.67, is called **Chromium (old)** and has a small OLD
   badge. Open it once: it shows a "Chromium has moved" page and leaves a copy of your bookmarks and history.
2. Install Chromium Browser and open it. Your bookmarks and history come over by themselves, even if you opened
   Chromium Browser first.
3. Saved passwords and site logins don't move, so sign in again. Then remove Chromium (old). Until you do, the copy
   of your bookmarks and history stays in its folder, where other apps on the TV can read it.

## The old repository

If you added this project's own repository (`.../WebOS-Chromium/main/webosbrew/apps.json`) to Homebrew Channel earlier,
keep it until you've moved: the old app's last update is only there. After that you can remove it in Homebrew Channel's
settings. Chromium Browser itself is in Homebrew Channel's main repository, see [Install](README.md#install).
