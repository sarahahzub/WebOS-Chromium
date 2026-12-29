#!/usr/bin/env python3
"""record.py APP_DIR OUT -- COMMAND...: makes bin/readahead.list, the parts of the app's files that a start reads, in the order
of their use ("offset length file" per line; the launcher's READ-AHEAD fetches them ahead of the browser).

APP_DIR is the unpacked app folder (the one with appinfo.json) on a file system of its own, for example an ext4 image mounted
with -o loop. COMMAND starts the app from there, waits until the New Tab page is on the screen and closes it again; several
"-- COMMAND..." are recorded one after another and put together (with the TV's graphics chip and without, say). The kernel
tells which pages of the files get into its cache (tracefs, so this needs root and runs on a Linux PC, not on the TV), with its
own read-ahead off, so that only what is really asked for counts.

The offsets are only right for the very files that were recorded: pack, record with the unpacked package, then pack once more
with mkipk.py --readahead OUT."""
import collections
import os
import re
import subprocess
import sys

GAP = 32 * 1024 // 4096  # pages: two parts closer than this are read as one
TRACE = "/sys/kernel/tracing/instances/readahead"
EVENT = TRACE + "/events/filemap/mm_filemap_add_to_page_cache"


def put(path, text):
    with open(path, "w") as f:
        f.write(text)


def record(app, inodes, command):
    """[(file, page, number of pages)] in the order in which they were read"""
    for path in inodes.values():
        fd = os.open(os.path.join(app, path), os.O_RDONLY)
        os.posix_fadvise(fd, 0, 0, os.POSIX_FADV_DONTNEED)
        os.close(fd)
    dev = os.stat(app).st_dev
    disk = os.path.realpath("/sys/dev/block/%d:%d" % (os.major(dev), os.minor(dev)))
    ahead = disk + ("/queue" if os.path.isdir(disk + "/queue") else "/../queue") + "/read_ahead_kb"
    before = open(ahead).read()
    os.mkdir(TRACE)
    try:
        put(ahead, "0")
        put(TRACE + "/buffer_size_kb", "8192")
        put(EVENT + "/filter", "s_dev == %d" % (os.major(dev) << 20 | os.minor(dev)))
        put(EVENT + "/enable", "1")
        subprocess.run(command, check=True)
        put(EVENT + "/enable", "0")
        text = open(TRACE + "/trace").read()
    finally:
        put(ahead, before)
        os.rmdir(TRACE)
    reads = []
    for ino, ofs, order in re.findall(r"add_to_page_cache: dev \S+ ino (\w+) pfn=\S+ ofs=(\d+) order=(\d+)", text):
        if int(ino, 16) in inodes:
            reads.append((inodes[int(ino, 16)], int(ofs) // 4096, 1 << int(order)))
    if not reads:
        raise SystemExit("nothing was read from %s: does the command start the app from there?" % app)
    return reads


def main():
    app, out, dashes, *rest = sys.argv[1:]
    assert dashes == "--" and rest, __doc__
    commands = [[]]
    for word in rest:
        if word == "--":
            commands.append([])
        else:
            commands[-1].append(word)
    # not data/, which the app writes itself, and not bin/, which has been read before the browser starts
    inodes = {}
    for folder, _, names in os.walk(app):
        for n in names:
            path = os.path.relpath(os.path.join(folder, n), app)
            if not path.startswith(("data/", "bin/")) and not os.path.islink(os.path.join(app, path)):
                inodes[os.stat(os.path.join(app, path)).st_ino] = path
    first = collections.defaultdict(dict)  # file -> page -> when it was first needed
    when = 0
    for command in commands:
        for path, page, n in record(app, inodes, command):
            when += 1
            for p in range(page, page + n):
                first[path].setdefault(p, when)
        print("%.1f MB so far" % (sum(map(len, first.values())) * 4096 / 1e6))
    parts = []
    for path, pages in first.items():
        size = os.path.getsize(os.path.join(app, path))
        start = end = at = None
        for p in sorted(pages) + [None]:
            if p is not None and end is not None and p - end <= GAP:
                end, at = p + 1, min(at, pages[p])
                continue
            if end is not None:
                parts.append((at, start * 4096, min(end * 4096, size) - start * 4096, path))
            if p is not None:
                start, end, at = p, p + 1, pages[p]
    parts.sort()
    put(out, "".join("%d %d %s\n" % part[1:] for part in parts))
    print("%s: %d parts, %.1f MB" % (out, len(parts), sum(p[2] for p in parts) / 1e6))


main()
