#!/usr/bin/env python3
"""mkipk.py: build the browser IPK (stdlib only, reproducible: fixed times and owners). Runs on the build host.

  python3 package/mkipk.py --browser dl/artifacts/<id>/browser.tar.zst --version 0.0.1 \
      --launcher package/launcher/out/cnrun --lib-dir <nss lib dir> --out dl/ipk
  -> dl/ipk/<APP_ID>_<version>_arm.ipk  (+ .sha256)

IPK = ar archive with members debian-binary, control.tar.gz, data.tar.gz (bare member names; GNU ar's trailing '/'
breaks installs). data.tar.gz holds usr/palm/applications/<APP_ID>/... and usr/palm/packages/<APP_ID>/packageinfo.json,
as LG's ares-package writes them (no "./" prefix): webosbrew's apps-repo checks read the package that way. The
directory name must equal the appinfo id.
APP_ID, APP_TITLE come from config.env. Never put anything from the TV rootfs into the IPK.
"""
import argparse
import contextlib
import gzip
import hashlib
import io
import json
import os
import re
import struct
import subprocess
import sys
import tarfile
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
MTIME = 1760000000


def config():
    c = {}
    for line in open(os.path.join(ROOT, "config.env")):
        line = line.split("#", 1)[0].strip()
        if "=" in line:
            k, v = line.split("=", 1)
            c[k] = v.strip().strip('"')  # the shell scripts source this file, so values with spaces are quoted
    return c


def tgz(entries, tight=False):
    """entries: list of (path, bytes or None for a directory, mode). tight: the same gzip format from pigz -11 (zopfli),
    2 % smaller, takes about ten minutes. The TVs' installers know nothing newer than gzip (webOS 4)."""
    b = io.BytesIO()
    with (contextlib.nullcontext(b) if tight else
          gzip.GzipFile(fileobj=b, mode="wb", mtime=MTIME, compresslevel=9)) as out, \
            tarfile.open(fileobj=out, mode="w", format=tarfile.GNU_FORMAT) as t:
        for path, data, mode in entries:
            ti = tarfile.TarInfo(path)
            ti.mtime, ti.mode, ti.uid, ti.gid, ti.uname, ti.gname = MTIME, mode, 0, 0, "root", "root"
            if data is None:
                ti.type = tarfile.DIRTYPE
                t.addfile(ti)
            else:
                ti.size = len(data)
                t.addfile(ti, io.BytesIO(data))
    if tight:
        return subprocess.run(["pigz", "-11", "-n", "-p", "2", "-c"], input=b.getvalue(), stdout=subprocess.PIPE, check=True).stdout
    return b.getvalue()


def ar(members):
    out = io.BytesIO(b"!<arch>\n")
    out.seek(0, 2)
    for name, data in members:
        out.write(("%-16s%-12d%-6d%-6d%-8o%-10d`\n" % (name, MTIME, 0, 0, 0o100644, len(data))).encode())
        out.write(data)
        if len(data) % 2:
            out.write(b"\n")
    return out.getvalue()


def tree(src, prefix):
    """{relative path: (bytes, mode)} for every file under src, stored under prefix/."""
    files = {}
    for r, _, fs in os.walk(src):
        for f in fs:
            p = os.path.join(r, f)
            rel = os.path.join(prefix, os.path.relpath(p, src))
            mode = 0o755 if os.access(p, os.X_OK) else 0o644
            files[rel] = (open(p, "rb").read(), mode)
    return files


def stripped(path):
    """The library without its symbol table and debug data (a fifth of the NSS libraries); the loader needs neither."""
    with tempfile.TemporaryDirectory() as tmp:
        out = os.path.join(tmp, "lib")
        subprocess.run(["arm-linux-gnueabi-strip", "--strip-unneeded", "-o", out, path], check=True)
        return open(out, "rb").read()


def shipped_libs(libdir):
    """{lib/<name>: (bytes, mode)} for the names in container/nss/ship-list.txt. Fails if one is missing from libdir."""
    names = [n.strip() for n in open(os.path.join(ROOT, "container", "nss", "ship-list.txt")) if n.strip()]
    files = {}
    for n in names:
        p = os.path.join(libdir, n)
        if not os.path.isfile(p):
            raise SystemExit("--lib-dir: %s is missing from %s" % (n, libdir))
        mode = 0o755 if os.access(p, os.X_OK) else 0o644
        files["lib/" + n] = (stripped(p), mode)
    return files


def old_loader(files):
    """Makes the programs in `files` load on webOS 3.4 to 4.3 as well: their loader (glibc 2.19) needs the relocation tables
    next to each other (tools/legacy/arm-layout.py). Newer TVs don't mind. The unwind tables must stay the same, and
    nothing may need a newer glibc."""
    names = ["bin/run"] + ["browser/" + n for n in ("chrome", "chrome_crashpad_handler", "libEGL.so", "libGLESv2.so")]
    readelf = lambda *x: subprocess.run(["readelf", *x], check=True, capture_output=True, text=True).stdout
    unwind = lambda paths: [[l for l in readelf("-uW", p).splitlines() if l.startswith("0x")] for p in paths]
    with tempfile.TemporaryDirectory() as tmp:
        paths = [os.path.join(tmp, os.path.basename(n)) for n in names]
        for n, p in zip(names, paths):
            with open(p, "wb") as f:
                f.write(files[n][0])
        before = unwind(paths)
        subprocess.run([sys.executable, os.path.join(ROOT, "tools", "legacy", "arm-layout.py"), *paths], check=True)
        if unwind(paths) != before:
            raise SystemExit("arm-layout.py changed the unwind tables")
        for n, p in zip(names, paths):
            newest = max(tuple(map(int, v.split("."))) for v in re.findall(r"GLIBC_([0-9.]+)", readelf("-VW", p)))
            if newest > (2, 19):
                raise SystemExit("%s needs glibc %s, webOS 3.4 has 2.19" % (n, ".".join(map(str, newest))))
            files[n] = (open(p, "rb").read(), files[n][1])


# What Chromium has in resources.pak and a TV never shows, by the names in browser/resource-names.txt (container/collect.sh),
# because the numbers change with every version. Pages: the first run (run.sh passes --no-first-run), features that are off in
# Chromium or by run.sh (toolbar and address bar as web pages, Glic, Contextual Tasks, ...), and pages for Chromium's own
# developers. Not in the list, although small and rarely seen: Lens (right click, "Search with Google Lens") and what
# signing in with one's own Google keys can lead to (BatchUpload, DataSharing, Compose, shopping). DevTools stay as well.
UNUSED_PAGES = {"k%sResources" % n for n in """
    Intro FeatureShowcase SearchEngineChoice WhatsNew DefaultBrowserModal Feedback Updater
    WebuiToolbar WebuiToolbarShared WebuiBrowser OmniboxPopup OmniboxEverywhere
    NewTabPageExtension ContextualTasksExtension AimEligibilityExtension
    Glic GlicUntrusted GlicExperimentalOptIn ContextualTasks ContextHub Skills Indigo IndigoBrowser OrganizerPanel Craft
    AiOverlayDialogUntrusted ActorOverlay CriticalActions DrivePickerHost DrivePickerHostUntrusted
    AccessCodeCast BrowserSwitch IwaDev WebuiGallery
    ActorInternals AutofillMlInternals BluetoothInternals BrowserActuatorInternals CommerceInternals ConnectorsInternals
    DataSharingInternals FamilyLinkUserInternals IndigoInternals MediaRouterInternals MultistepFilterInternals
    NotebooksInternals OnDeviceInternals OptimizationGuideInternals PrivateAiInternals SegmentationInternals
    TracesInternals UsbInternals WebnnInternals""".split()}
# Single resources: chrome://tracing, and the sounds of the first run (4.8 MB, they do not compress).
UNUSED_FILES = {"IDR_TRACING_ABOUT_TRACING_HTML", "IDR_TRACING_ABOUT_TRACING_JS"} | {
    "IDR_INTRO_SOUND_%s_FLAC" % n for n in ("ALL_SET", "AMBIENT", "FEATURE_SHOWCASE_AMBIENT", "FEATURE_SHOWCASE_PROGRESS",
                                            "LOGO", "WELCOME_BACK")}


def unused_ids(names):
    """The numbers of UNUSED_PAGES and UNUSED_FILES. names: resource-names.txt (number, name, page's table, path)."""
    rows = [line.split("\t") for line in names.decode().splitlines()]
    left = (UNUSED_PAGES | UNUSED_FILES) - {x for r in rows for x in r[1:3]}
    if left:
        print("note: not in this browser, so not left out: " + ", ".join(sorted(left)), file=sys.stderr)
    return {int(r[0]) for r in rows if r[1] in UNUSED_FILES or r[2] in UNUSED_PAGES}


def pak_without(pak, gone):
    """A data pack (version 5) without the resources whose numbers are in gone. All others keep number and content."""
    version, encoding, count, aliases = struct.unpack("<IBxxxHH", pak[:12])
    assert version == 5, "resources.pak: version %d" % version
    table = [struct.unpack_from("<HI", pak, 12 + 6 * i) for i in range(count + 1)]
    end = 12 + 6 * (count + 1)
    assert table[0][1] == end + 4 * aliases and table[count][1] == len(pak), "resources.pak: unexpected layout"
    entry = {number: i for i, (number, _) in enumerate(table[:count])}  # number -> index of its content
    entry.update(struct.unpack_from("<HH", pak, end + 4 * i) for i in range(aliases))
    new, same, place = [], [], {}
    for number in sorted(set(entry) - gone):
        i = entry[number]
        if i in place:
            same.append((number, place[i]))
        else:
            place[i] = len(new)
            new.append((number, pak[table[i][1]:table[i + 1][1]]))
    pos = 12 + 6 * (len(new) + 1) + 4 * len(same)
    out = [struct.pack("<IBxxxHH", version, encoding, len(new), len(same))]
    for number, data in new:
        out.append(struct.pack("<HI", number, pos))
        pos += len(data)
    out.append(struct.pack("<HI", 0, pos))
    out += [struct.pack("<HH", *a) for a in same] + [data for _, data in new]
    return b"".join(out)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--browser", required=True, help="browser.tar.zst from a build (artifacts/<id>/)")
    ap.add_argument("--version", required=True, help="x.y.z (three integers)")
    ap.add_argument("--out", default=os.path.join(ROOT, "dl", "ipk"))
    ap.add_argument("--launcher", default=os.path.join(HERE, "launcher", "out", "cnrun"),
                    help="cnrun binary (launcher/build.sh); becomes bin/run, run.sh becomes bin/run.sh. "
                         "'none' = old layout (run.sh as bin/run, no hardware video)")
    ap.add_argument("--requires", default="",
                    help="minimum TV for bin/requires (launcher check), e.g. 'glibc=2.24,webos=webOS 4.4'")
    ap.add_argument("--lib-dir", default="",
                    help="folder with the NSS and NSPR libraries listed in container/nss/ship-list.txt; shipped as lib/<name>")
    ap.add_argument("--readahead", default="",
                    help="what a start reads from exactly these files (tools/readahead); becomes bin/readahead.list")
    ap.add_argument("--old-tv-libs", default="",
                    help="output folder of tools/legacy/build-libs.sh. The package then runs on webOS 3.4 and newer, not only "
                         "4.4 and newer")
    ap.add_argument("--locales", default="en-US", help="UI locales to ship, comma separated (run.sh uses --lang=en-US)")
    ap.add_argument("--tight", action="store_true", help="smallest gzip, for a release (needs pigz, about ten minutes)")
    ap.add_argument("--app-id", default="", help="app id instead of APP_ID from config.env")
    ap.add_argument("--title", default="", help="app title instead of APP_TITLE from config.env")
    ap.add_argument("--badge", default="",
                    help="small label on the launcher icons, e.g. OLD for the old app id's last release (needs Pillow)")
    ap.add_argument("--moved-to", default="",
                    help="last release under an old app id: the app id it moved to. Adds bin/moved-to (run.sh then hands "
                         "bookmarks and history over and opens moved.html)")
    a = ap.parse_args()
    c = config()
    app_id, title = a.app_id or c["APP_ID"], a.title or c["APP_TITLE"]
    assert all(p.isdigit() for p in a.version.split(".")) and a.version.count(".") == 2, "version must be x.y.z"
    files = {}
    with tempfile.TemporaryDirectory() as tmp:
        subprocess.run(f"zstd -dc '{a.browser}' | tar -C '{tmp}' -xf -", shell=True, check=True)
        files.update(tree(os.path.join(tmp, "browser"), "browser"))
    # Only the wanted UI locales (all of them take 121 MB), and no files this build never uses: Vulkan (off in run.sh) and
    # headless resources. chrome_200_percent.pak has to stay: the UI is drawn at 1.5x, which loads the 2x icons.
    keep = {"browser/locales/%s.pak" % l for l in a.locales.split(",")}
    # about_credits.html ships compressed (below); chrome://credits comes from resources.pak.
    drop = {"browser/libvk_swiftshader.so", "browser/vk_swiftshader_icd.json",
            "browser/headless_command_resources.pak", "browser/about_credits.html", "browser/libvulkan.so.1"}
    # Chromium's credits (every third-party licence, as chrome://credits) ship compressed in licenses/ (2 MB, not 19 MB)
    credits = files.get("browser/about_credits.html")
    if credits:
        files["licenses/chromium-credits.html.gz"] = (gzip.compress(credits[0], 9, mtime=0), 0o644)
    for rel in list(files):
        if (rel.startswith("browser/locales/") and rel not in keep) or rel in drop:
            del files[rel]
    assert "licenses/chromium-credits.html.gz" in files, "browser.tar.zst has no about_credits.html"
    assert keep <= set(files), "locale pak missing: %s" % (keep - set(files))
    names = files.pop("browser/resource-names.txt", None)
    if names:
        pak, mode = files["browser/resources.pak"]
        files["browser/resources.pak"] = (pak_without(pak, unused_ids(names[0])), mode)
    else:
        print("note: no resource-names.txt in browser.tar.zst, so every built-in page stays", file=sys.stderr)
    files.update(tree(os.path.join(HERE, "ext"), "ext"))  # built-in extensions (run.sh --load-extension)
    files["fonts.conf"] = (open(os.path.join(HERE, "fonts.conf"), "rb").read(), 0o644)  # run.sh FONTCONFIG_FILE
    if a.lib_dir:
        files.update(shipped_libs(a.lib_dir))
    lic = os.path.join(ROOT, "package", "licenses")
    if os.path.isdir(lic):
        files.update(tree(lic, "licenses"))
    if a.old_tv_libs:  # a folder of their own: run.sh uses them only on TVs older than webOS 4.4, newer ones have better
        libs = tree(os.path.join(a.old_tv_libs, "out"), "lib/old-tv")
        notices = tree(os.path.join(a.old_tv_libs, "licenses"), "licenses/old-tv")
        if set(libs) != {"lib/old-tv/" + n for n in ("libdbus-1.so.3", "libwayland-client.so.0",
                                                      "libudev.so.1", "libxkbcommon.so.0")} or len(notices) != 5:
            raise SystemExit("Incomplete libraries or notices for old TVs")
        files.update(libs)
        files.update(notices)
        a.requires = a.requires or "glibc=2.19,webos=webOS 3.4"
    if a.moved_to:
        files["bin/moved-to"] = (a.moved_to.encode() + b"\n", 0o644)
        files["moved.html"] = (open(os.path.join(HERE, "moved.html"), "rb").read(), 0o644)
    info = open(os.path.join(HERE, "appinfo.json.in")).read()
    info = info.replace("@APP_ID@", app_id).replace("@VERSION@", a.version).replace("@APP_TITLE@", title)
    json.loads(info)
    files["appinfo.json"] = (info.encode(), 0o644)
    run_sh = open(os.path.join(HERE, "run.sh"), "rb").read()
    if a.launcher != "none":
        # hardware video: luna-service2 lets only the role's exe (bin/run) use the app's media bus names
        files["bin/run"] = (open(a.launcher, "rb").read(), 0o755)
        files["bin/run.sh"] = (run_sh, 0o755)
        if a.readahead:
            files["bin/readahead.list"] = (open(a.readahead, "rb").read(), 0o644)
        if a.requires:
            files["bin/requires"] = ("\n".join(x.strip() for x in a.requires.split(",")).encode() + b"\n", 0o644)
    else:
        files["bin/run"] = (run_sh, 0o755)
    if a.old_tv_libs:
        old_loader(files)
    for name in ("icon.png", "largeIcon.png", "splash.png"):  # Chromium logo (chrome/app/theme/chromium/product_logo_256.png)
        icon = os.path.join(HERE, name)
        if os.path.isfile(icon):
            files[name] = (open(icon, "rb").read(), 0o644)
    if a.badge:  # small grey label on the launcher icons (tools/beta/badge.py, needs Pillow)
        with tempfile.TemporaryDirectory() as tmp:
            for name in ("icon.png", "largeIcon.png"):
                out = os.path.join(tmp, name)
                subprocess.run([sys.executable, os.path.join(ROOT, "tools", "beta", "badge.py"), os.path.join(HERE, name),
                                out, a.badge, "small"], check=True)
                files[name] = (open(out, "rb").read(), 0o644)
    base = "usr/palm/applications/" + app_id
    # data/: the browser profile, cache and lastlog (bin/run.sh). The installer extracts the app folder as root with
    # the modes in this archive, so the app's own user can only write to a folder that comes writable from here.
    # run.sh keeps the profile and cache themselves private (mode 700, owned by the app's user).
    ents = [("usr", None, 0o755), ("usr/palm", None, 0o755), ("usr/palm/applications", None, 0o755),
            (base, None, 0o755), (base + "/data", None, 0o1777)]
    dirs = set()
    for rel in sorted(files):
        parts = rel.split("/")[:-1]
        for i in range(1, len(parts) + 1):
            d = "/".join(parts[:i])
            if d not in dirs:
                dirs.add(d)
                ents.append((base + "/" + d, None, 0o755))
        data, mode = files[rel]
        ents.append((base + "/" + rel, data, mode))
    # packageinfo.json: which app (and services) the package holds, as ares-package writes it. webosbrew-ipk-verify
    # (apps-repo PR check) opens a package through this file.
    pkg = "usr/palm/packages/" + app_id
    pinfo = json.dumps({"id": app_id, "version": a.version, "app": app_id, "services": []}, indent=2).encode() + b"\n"
    ents += [("usr/palm/packages", None, 0o755), (pkg, None, 0o755), (pkg + "/packageinfo.json", pinfo, 0o644)]
    kib = sum(len(d) for d, _ in files.values()) // 1024 + 1
    control = (f"Package: {app_id}\nVersion: {a.version}\nSection: misc\nPriority: optional\nArchitecture: arm\n"
               f"Installed-Size: {kib}\nMaintainer: chromium-native\nDescription: {title} (native webOS Chromium)\n"
               "webOS-Package-Format-Version: 2\nwebOS-Packager-Version: x.y.x\n")
    data = ar([("debian-binary", b"2.0\n"), ("control.tar.gz", tgz([("control", control.encode(), 0o644)])),
               ("data.tar.gz", tgz(ents, a.tight))])
    os.makedirs(a.out, exist_ok=True)
    out = os.path.join(a.out, f"{app_id}_{a.version}_arm.ipk")
    with open(out, "wb") as f:
        f.write(data)
    h = hashlib.sha256(data).hexdigest()
    with open(out + ".sha256", "w") as f:
        f.write(f"{h}  {os.path.basename(out)}\n")
    print(f"{out}: {len(data) / 1e6:.1f} MB, installed {kib / 1024:.0f} MB, sha256 {h}")


if __name__ == "__main__":
    main()
