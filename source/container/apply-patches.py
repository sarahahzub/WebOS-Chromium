#!/usr/bin/env python3
"""apply-patches.py: apply patches/*.patch (in name order) to the clean Chromium 159 checkout, keeping timestamps
stable so ninja only rebuilds what really changed.

The CI source snapshot strips .git directories to keep cache size down, so git apply runs directly in REPO with
GIT_CEILING_DIRECTORIES set to W (allowing submodule paths such as src/v8/ and src/third_party/wayland/src/ to
be patched uniformly).
Environment: REPO, W, SNAP (set by lib.sh).
"""
import glob
import hashlib
import json
import os
import subprocess
import sys
import time

REPO, W, SNAP = os.environ["REPO"], os.environ["W"], os.environ["SNAP"]
PATCHES = sorted(glob.glob("/opt/cn/patches/*.patch"))
STATE_IN = os.path.join(SNAP, "patch-state.json")
STATE_OUT = os.path.join(W, "patch-state.json")
ENV = dict(os.environ, GIT_CEILING_DIRECTORIES=W)


def git_apply(*a):
    return subprocess.run(["git", "apply", *a], cwd=REPO, env=ENV, check=True, capture_output=True, text=True).stdout


def sha(p):
    with open(p, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def main():
    old = {}
    if os.path.isfile(STATE_IN):
        with open(STATE_IN) as f:
            old = json.load(f)
    paths = []
    for p in PATCHES:
        for line in git_apply("--numstat", p).splitlines():
            paths.append(line.split("\t", 2)[2])
    for p in PATCHES:
        try:
            git_apply("--whitespace=nowarn", p)
        except subprocess.CalledProcessError as e:
            sys.exit(f"patch does not apply: {os.path.basename(p)}\n{e.stderr}")
        print("applied", os.path.basename(p))
    now = time.time()
    new, rebuilt = {}, []
    for rel in sorted(set(paths)):
        full = os.path.join(REPO, rel)
        if not os.path.isfile(full):
            continue
        h = sha(full)
        prev = old.get(rel)
        if prev and prev["sha"] == h:
            os.utime(full, (prev["mtime"], prev["mtime"]))
            new[rel] = prev
        else:
            os.utime(full, (now, now))
            new[rel] = {"sha": h, "mtime": now}
            rebuilt.append(rel)
    for rel in old:
        if rel not in new and os.path.isfile(os.path.join(REPO, rel)):
            os.utime(os.path.join(REPO, rel), (now, now))
            rebuilt.append(rel + " (patch removed)")
    with open(STATE_OUT, "w") as f:
        json.dump(new, f, indent=1, sort_keys=True)
    print(f"{len(PATCHES)} patches, {len(new)} patched files, {len(rebuilt)} will rebuild:", *rebuilt[:30], sep="\n  ")


if __name__ == "__main__":
    main()
