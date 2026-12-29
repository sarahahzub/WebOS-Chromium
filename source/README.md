# WebOS Chromium source

This is the source of WebOS Chromium, a Chromium 159 browser that runs natively on LG webOS TVs (webOS 3.4 and
newer).

Only our own work is here: patches, build scripts, the launcher, TV Tools and the packaging. Chromium isn't
included, the build downloads it at a pinned commit. Nothing from LG's TV firmware is included either.

| Path | What |
|---|---|
| `config.env` | Versions and pins: the Chromium 159 commit, toolchains, NSS, app id |
| `args.gn` | GN build arguments |
| `patches/` | Our changes to Chromium, applied in name order. `patches/INDEX.md` has one line per patch. |
| `container/` | Build scripts: source, sysroot, gn, build, collect and the ABI checks |
| `modalapp/build.py` | Runs the build scripts on Modal |
| `tvproto/` | webOS Wayland protocol files |
| `package/` | The app: launcher (`bin/run`), start script, TV Tools, IPK builder, icons |
| `orderfile/` | The functions the linker places first (patch 0088) |
| `tools/` | Crash symbolizer, the Beta packaging script, `orderfile/`: how the function list is recorded, `readahead/`: what a start reads, `legacy/`: the libraries that TVs before webOS 4.4 lack, and `lint.sh`: the checks for our own code |

How to build it: [BUILDING.md](BUILDING.md).

## Credits

- [nevaoss/chromium](https://github.com/nevaoss/chromium): Chromium 159 with LG's
  [webOS OSE](https://www.webosose.org/) platform layer. Everything here is built on top of it.
- [Chromium](https://www.chromium.org/), the browser engine.
- [openlgtv buildroot-nc4](https://github.com/openlgtv/buildroot-nc4): the webOS SDK and the NSS/NSPR build recipes
  we use for webOS 4.
- [webOS Homebrew](https://www.webosbrew.org/): the NDL media headers from
  [webos-userland](https://github.com/webosbrew/webos-userland), used by the launcher.

## Licence

Our patches, scripts and app code are under the BSD 3-Clause licence (`LICENSE`), same as Chromium. Third-party
parts keep their own licences, see `NOTICE.md`. This project isn't affiliated with Google or LG.
