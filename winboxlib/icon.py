"""Runs in a sandbox: /in is an .exe or .ico, writes the largest icon to stdout as PNG."""
import io, struct, sys
from PIL import Image

d = open("/in", "rb").read(300 << 20)


def ico_from_pe(d):
    pe = struct.unpack_from("<I", d, 0x3C)[0]
    assert d[pe:pe + 4] == b"PE\0\0"
    nsec, optsize = struct.unpack_from("<H", d, pe + 6)[0], struct.unpack_from("<H", d, pe + 20)[0]
    opt = pe + 24
    dirs = opt + (112 if struct.unpack_from("<H", d, opt)[0] == 0x20B else 96)
    rva = struct.unpack_from("<I", d, dirs + 16)[0]
    secs = [struct.unpack_from("<IIII", d, opt + optsize + 40 * i + 8) for i in range(nsec)]

    def off(r):
        for vsize, va, rsize, raw in secs:
            if va <= r < va + max(vsize, rsize):
                return r - va + raw
        raise ValueError("bad address")
    base = off(rva)

    def entries(o):
        n = sum(struct.unpack_from("<HH", d, base + o + 12))
        return [struct.unpack_from("<II", d, base + o + 16 + 8 * i) for i in range(n)]

    def leaf(o):
        while o & 0x80000000:
            o = entries(o & 0x7FFFFFFF)[0][1]
        r, size = struct.unpack_from("<II", d, base + o)
        return d[off(r):off(r) + size]
    types = {i: o & 0x7FFFFFFF for i, o in entries(0)}
    icons = {i: o for i, o in entries(types[3])}
    group = leaf(entries(types[14])[0][1])
    n = struct.unpack_from("<H", group, 4)[0]
    head, body = struct.pack("<HHH", 0, 1, n), b""
    for i in range(n):
        e = group[6 + 14 * i:20 + 14 * i]
        data = leaf(icons[struct.unpack_from("<H", e, 12)[0]])
        head += e[:8] + struct.pack("<II", len(data), 6 + 16 * n + len(body))
        body += data
    return head + body


img = Image.open(io.BytesIO(ico_from_pe(d) if d[:2] == b"MZ" else d))
img.size = max(img.info["sizes"])
out = io.BytesIO()
img.convert("RGBA").resize((128, 128)).save(out, "PNG")
sys.stdout.buffer.write(out.getvalue())
