"""entries.py chrome.func.zst TEXT_START TEXT_SIZE : function addresses for cov.c (see README.md)."""
import collections, pickle, struct, subprocess, sys
f, start, n = sys.argv[1], int(sys.argv[2], 0), int(sys.argv[3], 0)
syms, size = collections.defaultdict(set), {}
for l in subprocess.Popen(["zstd", "-dc", f], stdout=subprocess.PIPE, text=True).stdout:
    a, s, _, name = l.rstrip("\n").split(" ", 3)
    a, s = int(a, 16), int(s, 0)
    # V8's embedded builtins are one blob that must stay together
    if not (start <= (a & ~1) < start + n) or s == 0 or name.startswith("Builtins_") or "embedded_blob" in name:
        continue
    syms[a].add(name)
    size[a] = max(size.get(a, 0), s)
out, last = [], None
for a in sorted(syms, key=lambda a: a & ~1):
    if (a & ~1) != last:
        out.append(a)
        last = a & ~1
open("entries.bin", "wb").write(struct.pack("<%dI" % len(out), *out))
pickle.dump((dict(syms), size), open("syms.pkl", "wb"))
print(len(out), "functions,", round(sum(size[a] for a in out) / 1e6, 1), "MB")
