"""Keep ARM REL tables adjacent for the old webOS dynamic loader.

LLD places the exception index between .rel.dyn and .rel.plt. The loader of
webOS 3 reads into that index during immediate binding. Move the index after
both tables and preserve its PREL31 targets. Reject unrecognized layouts.

Programs also get the address gap before their code closed. Linux
before 4.1 lets small libraries land there once cnrun.c has chosen the older
memory layout. The 2.19 loader then takes libdl for a part of the program and
refuses its dlopen calls ("invalid caller").
"""
import os
from pathlib import Path
from struct import pack, unpack_from, pack_into
import sys


def move_index(path):
    data = bytearray(path.read_bytes())

    def word(pos):
        return unpack_from("<I", data, pos)[0]

    def put(pos, value):
        pack_into("<I", data, pos, value)

    if data[:6] != b"\x7fELF\x01\x01" or word(16) != (40 << 16 | 3):
        raise ValueError(f"{path} must be a little-endian ARM ELF shared object or PIE")
    ph, sh = word(28), word(32)
    ps, np, ss, ns, names = unpack_from("<5H", data, 42)
    strings = word(sh + names * ss + 16)
    sections = {}
    for off in range(sh, sh + ss * ns, ss):
        name = strings + word(off)
        sections[data[name:data.index(0, name)].decode()] = off
    rel, ex, plt, dyn = (sections[k] for k in (".rel.dyn", ".ARM.exidx", ".rel.plt", ".dynamic"))
    x, nx = word(ex+16), word(ex+20)
    p, n = word(plt+16), word(plt+20)
    if word(rel+16)+word(rel+20) == p:
        return
    if not (word(rel+16)+word(rel+20) == x and x+nx == p and nx % 8 == n % 8 == 0
            and word(ex+12) == x and word(plt+12) == p and word(ex+4) == 0x70000001
            and word(rel+4) == word(plt+4) == 9):
        raise ValueError(f"unexpected REL layout in {path}")
    headers = range(ph, ph+ps*np, ps)
    index, = [h for h in headers if word(h) == 0x70000001]
    if [word(index+i) for i in (4, 8, 12, 16, 20)] != [x, x, x, nx, nx]:
        raise ValueError("unexpected EXIDX segment")
    tags = {word(t): t+4 for t in range(word(dyn+16), word(dyn+16)+word(dyn+20), 8)}
    if word(tags[23]) != p or word(tags[2]) != n or word(tags[17])+word(tags[18]) != x:
        raise ValueError("dynamic tags disagree with sections")
    for off in range(x, p, 8):
        # First word is always relative. Second can instead be CANTUNWIND
        # or the inline compact representation.
        for pos in (off, off+4):
            value = word(pos)
            if pos != off and (value == 1 or value & 0x80000000):
                continue
            displacement = (value ^ 0x40000000) - 0x40000000 - n
            if not -(1 << 30) <= displacement < (1 << 30):
                raise ValueError("PREL31 out of range")
            put(pos, displacement & 0x7fffffff)
    data[x:p+n] = data[p:p+n] + data[x:p]
    for off in (ex+12, ex+16, index+4, index+8, index+12):
        put(off, x+n)
    for off in (plt+12, plt+16, tags[23]):
        put(off, x)
    tmp = path.with_suffix(path.suffix + ".new")
    with tmp.open("xb") as stream:
        stream.write(data)
    tmp.chmod(path.stat().st_mode & 0o777)
    os.replace(tmp, path)
    print(path.name, "aligned REL tables, moved", nx // 8, "unwind entries")


def close_gap(path):
    with path.open("r+b") as stream:
        start = stream.read(4096)
        ph, = unpack_from("<I", start, 28)
        ps, np = unpack_from("<2H", start, 42)
        headers = [(o, *unpack_from("<7I", start, o)) for o in range(ph, ph+ps*np, ps)]
        if not any(h[1] == 3 for h in headers):  # a library: the loader reserves its whole range
            return
        size = path.stat().st_size
        loads = [h for h in headers if h[1] == 1]
        for (o, _, off, addr, _, filesz, memsz, flags), after in zip(loads, loads[1:]):
            full = (after[3] & ~0xfff) - addr
            if not after[7] & 1 or full <= memsz:  # what follows is not code, or there is no gap
                continue
            if flags & 2 or filesz != memsz or off + full > size:
                raise ValueError(f"cannot extend a segment of {path}")
            stream.seek(o + 16)
            stream.write(pack("<2I", full, full))
            print(path.name, f"closed {full - memsz} bytes after {addr:#x}")


if __name__ == "__main__":
    for arg in sys.argv[1:]:
        move_index(Path(arg))
        close_gap(Path(arg))
