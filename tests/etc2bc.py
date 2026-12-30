#!/usr/bin/env python3
"""Checks android/etc2bc.h against other people's code (pip install etcpak texture2ddecoder numpy pillow). Usage: etc2bc.py library.so [pictures...]"""
import ctypes, sys, time, numpy as np, texture2ddecoder as td, etcpak
from PIL import Image
L = ctypes.CDLL(sys.argv[1]); L.convert.argtypes = L.read_all.argtypes = [ctypes.c_int, ctypes.c_char_p, ctypes.c_void_p, ctypes.c_size_t]; bad = 0
def call(f, k, d, n, out): b = ctypes.create_string_buffer(n * out); f(k, d, b, n); return b.raw
def blocks(img, w, h): return img.reshape(h // 4, 4, w // 4, 4, 4).swapaxes(1, 2).reshape(-1, 16, 4)
dec = [td.decode_etc2, td.decode_etc2a1, td.decode_etc2a8]; rng = np.random.default_rng(5); W, H = 1024, 512; N = W * H // 16
for k, name in enumerate(['RGB', 'RGB with one-bit alpha', 'RGBA']):  # every mode turns up among random blocks
    d = rng.integers(0, 256, N * (16 if k == 2 else 8), dtype=np.uint8).tobytes(); want = blocks(np.frombuffer(dec[k](d, W, H), np.uint8).reshape(H, W, 4)[:, :, [2, 1, 0, 3]], W, H); got = np.frombuffer(call(L.read_all, k, d, N, 64), np.uint8).reshape(-1, 16, 4)
    seen = want[:, :, 3:] > 0 if k == 1 else np.ones_like(want[:, :, 3:], bool); wrong = int((np.abs(want.astype(int) - got) * np.where(seen, 1, [0, 0, 0, 1])).max(axis=(1, 2)).astype(bool).sum()); bad += wrong; print(f"{'FAIL' if wrong else 'PASS'} reading {name}: {wrong} of {N} random blocks differ")
def psnr(a, b, alpha): # colour counts by how much of it is seen
    w = a[..., 3:].astype(float) / 255 if alpha else 1.0; e = (((a[..., :3].astype(float) - b[..., :3]) * w) ** 2).mean(); f = ((a[..., 3].astype(float) - b[..., 3]) ** 2).mean(); return tuple(99 if x < 1e-9 else round(10 * np.log10(65025 / x), 1) for x in (e, f))
worst = 99
for path in sys.argv[2:]:
    im = Image.open(path).convert('RGBA'); w, h = [max(4, x // 4 * 4) for x in im.size]; a = np.asarray(im.crop((0, 0, w, h))).copy(); alpha = bool((a[..., 3] < 255).any()); n = w * h // 16; k = 2 if alpha else 0
    raw = a[:, :, [2, 1, 0, 3]].tobytes(); e = None
    for f in (['compress_etc2_rgba', 'compress_to_etc2_rgba'] if alpha else ['compress_etc2_rgb', 'compress_to_etc2']):
        try: e = getattr(etcpak, f)(raw, w, h); break
        except Exception as x: err = x
    etc = np.frombuffer(dec[k](e, w, h), np.uint8).reshape(h, w, 4)[:, :, [2, 1, 0, 3]]; etc = etc.copy()
    t = time.perf_counter(); b = call(L.convert, k, e, n, 16); t = time.perf_counter() - t; bc = np.frombuffer(td.decode_bc7(b, w, h), np.uint8).reshape(h, w, 4)[:, :, [2, 1, 0, 3]]
    orig = a if abs(a[..., 0].astype(int) - etc[..., 0]).mean() < abs(a[..., 2].astype(int) - etc[..., 0]).mean() else a[:, :, [2, 1, 0, 3]]
    q = psnr(etc, bc, alpha); worst = min(worst, *q); print(f"{path.split('/')[-1][:34]:34} {w}x{h} {'RGBA' if alpha else 'RGB '} converted against ETC2 {q} dB; against the original: ETC2 {psnr(orig, etc, alpha)}, converted {psnr(orig, bc, alpha)}; {t * 1e9 / n:.0f} ns a block")
if sys.argv[2:]: bad += worst < 34; print(f"{'FAIL' if worst < 34 else 'PASS'} quality: never below {worst} dB of the ETC2 picture")
sys.exit(bool(bad))
