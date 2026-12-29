# patches/

Our changes to Chromium 159 (`nevaoss/chromium` `neva-main` at `C159_COMMIT` in `config.env`). `container/apply-patches.py` applies them in name order to a clean checkout before every build. Only `*.patch` files are applied.
`INDEX.md` lists them with the reason from each file's header.

How they're kept:

- One change per file, named `NNNN-short-name.patch`. Missing numbers are patches we merged into others or dropped.
- Paths start with `src/`, relative to the repo root.
- Each patch starts with a few `# why:` lines before the diff.
- Changes in upstream files are marked `chromium-native (patch NNNN):`.
- Our log lines start with `cn-`. They use `LOG(ERROR)` also for information, because a release build writes nothing
  below that level to `browser.log`.
- An old patch isn't changed for something unrelated; that gets a new patch.

To apply them by hand:

```sh
git clone https://github.com/nevaoss/chromium c159 && cd c159
git checkout c183cd456b768376555627fed6b169ab6484e74a
for p in /path/to/patches/*.patch; do git apply "$p" || break; done
```
