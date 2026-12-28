"""Write plain placeholder logos (no Rokori branding). Usage: make_assets.py OUTDIR"""
import pathlib
import struct
import sys
import zlib


def png(path, w, h):
    bg, fg = b"\x0d\x0f\x17", b"\x3d\xd6\x7a"
    mark = b"\0" + b"".join(fg if w * .3 < x < w * .7 else bg for x in range(w))
    edge = b"\0" + bg * w
    raw = b"".join(mark if h * .3 < y < h * .7 else edge for y in range(h))

    def chunk(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))

    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
                     + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))


out = pathlib.Path(sys.argv[1])
out.mkdir(parents=True, exist_ok=True)
for name, w, h in (("StoreLogo", 50, 50), ("Square150", 150, 150), ("Square44", 44, 44), ("Splash", 620, 300)):
    png(out / f"{name}.png", w, h)
