#!/usr/bin/env python3
"""Write the main icon of a Windows .exe as a .ico file.

    python3 -I exe-icon.py MaxxECU.exe out.ico

Reads the PE resource directory: the first RT_GROUP_ICON and the RT_ICON
images it lists. Used to give the macOS launcher MTune's own icon, taken
from the user's own MTune install.
"""
import struct
import sys

RT_ICON, RT_GROUP_ICON = 3, 14


def sections(pe, b):
    nsec = struct.unpack_from("<H", b, pe + 6)[0]
    optsz = struct.unpack_from("<H", b, pe + 20)[0]
    first = pe + 24 + optsz
    return [struct.unpack_from("<8sIIII", b, first + i * 40) for i in range(nsec)]


def rva_to_off(secs, rva):
    for _name, vsize, va, rsize, raw in secs:
        if va <= rva < va + max(vsize, rsize):
            return rva - va + raw
    raise ValueError(f"RVA {rva:#x} is in no section")


def entries(b, base, off):
    """(id, data_or_subdir_offset, is_dir) for one resource directory."""
    named, ids = struct.unpack_from("<HH", b, off + 12)
    out = []
    for i in range(named + ids):
        name, target = struct.unpack_from("<II", b, off + 16 + i * 8)
        out.append((name, base + (target & 0x7FFFFFFF), bool(target & 0x80000000)))
    return out


def leaf(b, base, off, secs):
    """Follow name -> language down to the data of the first language."""
    for _id, sub, is_dir in entries(b, base, off):
        if is_dir:
            return leaf(b, base, sub, secs)
        rva, size = struct.unpack_from("<II", b, sub)
        return b[rva_to_off(secs, rva):rva_to_off(secs, rva) + size]
    raise ValueError("empty resource")


def main(exe, out):
    b = open(exe, "rb").read()
    pe = struct.unpack_from("<I", b, 0x3C)[0]
    magic = struct.unpack_from("<H", b, pe + 24)[0]
    dd = pe + 24 + (96 if magic == 0x10B else 112)
    res_rva = struct.unpack_from("<I", b, dd + 2 * 8)[0]
    secs = sections(pe, b)
    base = rva_to_off(secs, res_rva)
    types = {t: sub for t, sub, _ in entries(b, base, base)}
    icons = {i: sub for i, sub, _ in entries(b, base, types[RT_ICON])}
    group = leaf(b, base, entries(b, base, types[RT_GROUP_ICON])[0][1], secs)

    count = struct.unpack_from("<H", group, 4)[0]
    images = []
    for i in range(count):
        w, h, colors, _r, planes, bpp, _size, icon_id = struct.unpack_from("<BBBBHHIH", group, 6 + i * 14)
        images.append(((w, h, colors, planes, bpp), leaf(b, base, icons[icon_id], secs)))

    data_off = 6 + 16 * len(images)
    header = struct.pack("<HHH", 0, 1, len(images))
    table, blobs = b"", b""
    for (w, h, colors, planes, bpp), img in images:
        table += struct.pack("<BBBBHHII", w, h, colors, 0, planes, bpp, len(img), data_off + len(blobs))
        blobs += img
    with open(out, "wb") as f:
        f.write(header + table + blobs)


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    main(sys.argv[1], sys.argv[2])
