"""mkorder.py RUNS [extra names file] : writes webos-arm.order from cov.c's recordings (see README.md).

RUNS has one folder per browser run with its cov.<pid> files; the lowest pid is the browser, the others are pages. Order:
used by every process, by every page, by every browser start, then the optional extra names, then the rest by how many
runs used it; inside a group by first use."""
import array
import collections
import glob
import pickle
import sys
syms, size = pickle.load(open("syms.pkl", "rb"))
ent = array.array("I", open("entries.bin", "rb").read())
n, B, R = len(ent), [], []
for d in sorted(glob.glob(sys.argv[1] + "/*/")):
    for i, f in enumerate(sorted(glob.glob(d + "cov.*"), key=lambda f: int(f.rsplit(".", 1)[1]))):
        h = array.array("I", open(f, "rb").read())[4:]
        if sum(1 for x in h if x) >= 3000:  # shorter ones died before Chrome's own code ran
            (B if i == 0 else R).append(h)
cb, cr, first = [0] * n, [0] * n, [1 << 30] * n
for hs, c in ((B, cb), (R, cr)):
    for h in hs:
        for i, x in enumerate(h):
            if x:
                c[i] += 1
                first[i] = min(first[i], x)
def group(i):
    b, r = cb[i] / len(B), cr[i] / len(R)
    if b == 1 and r >= .8: return 0
    if r >= .8: return 1
    if b == 1: return 2
    if r >= .3: return 4
    if b >= .5: return 5
    return 6 if cr[i] else 7
used = [i for i in range(n) if (cb[i] or cr[i]) and not all("LongThunk_" in s for s in syms[ent[i]])]
used.sort(key=lambda i: (group(i), first[i]))
where = collections.Counter(s for ss in syms.values() for s in ss)
def names(i):
    """Every name of the function: identical functions are merged and share an address, and other compiler settings merge
    them differently. With one name only, a merged function that splits up later is missing from the list and lies alone
    somewhere in the program, and the kernel maps 64 KB around it."""
    return sorted((s for s in syms[ent[i]] if "LongThunk_" not in s and "@" not in s and "$" != s[0]),
                  key=lambda s: (where[s], len(s), s))
extra = open(sys.argv[2]).read().split() if len(sys.argv) > 2 else []
out = [s for i in used if group(i) <= 2 for s in names(i)] + extra + [s for i in used if group(i) > 2 for s in names(i)]
out = list(dict.fromkeys(out))
open("webos-arm.order", "w").write("\n".join(out) + "\n")
print(len(B), "browser and", len(R), "page recordings;", len(used), "functions,", len(out), "names,", round(sum(size[ent[i]] for i in used) / 1e6, 1), "MB")
