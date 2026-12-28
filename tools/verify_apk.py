#!/usr/bin/env python3
"""Verify an APK Signature Scheme v2/v3 signature and content digest against pinned certificates.
Usage: verify_apk.py APP.apk CERT_SHA256...   (needs the 'cryptography' package)"""
import hashlib, struct, sys
from cryptography import x509
from cryptography.hazmat.primitives import hashes
from cryptography.hazmat.primitives.asymmetric import padding
ALGS = {0x0101: ("pss", hashes.SHA256, "sha256"), 0x0102: ("pss", hashes.SHA512, "sha512"),
        0x0103: ("v15", hashes.SHA256, "sha256"), 0x0104: ("v15", hashes.SHA512, "sha512")}


def lp(b, o=0):
    n = struct.unpack_from("<I", b, o)[0]
    if o + 4 + n > len(b): raise ValueError("truncated")
    return b[o + 4:o + 4 + n], o + 4 + n


def seq(b):
    o, out = 0, []
    while o < len(b): v, o = lp(b, o); out.append(v)
    return out


def verify(path, pins):
    d = open(path, "rb").read(); e = d.rfind(b"PK\5\6"); cd = struct.unpack_from("<I", d, e + 16)[0]
    if d[cd - 16:cd] != b"APK Sig Block 42": raise ValueError("no v2/v3 signature")
    start = cd - struct.unpack_from("<Q", d, cd - 24)[0] - 8
    o, blocks = start + 8, {}
    while o < cd - 24:
        n, i = struct.unpack_from("<QI", d, o); blocks[i] = d[o + 12:o + 8 + n]; o += 8 + n
    eocd = d[e:e + 16] + struct.pack("<I", start) + d[e + 20:]  # the digest treats the signing block as absent
    done = []
    for ident, name in ((0x7109871A, "v2"), (0xF05368C0, "v3"), (0x1B93AD61, "v3.1")):
        if ident not in blocks: continue
        for signer in seq(lp(blocks[ident])[0]):
            signed, o = lp(signer); o += 8 if name != "v2" else 0
            sigs, o = lp(signer, o)
            digests, p = lp(signed); certs, p = lp(signed, p); cert = seq(certs)[0]
            pin = hashlib.sha256(cert).hexdigest()
            if pin not in pins: raise ValueError(f"signed by an unknown key {pin}")
            key = x509.load_der_x509_certificate(cert).public_key(); ok = 0
            want = {struct.unpack_from("<I", x)[0]: lp(x, 4)[0] for x in seq(digests)}
            for s in seq(sigs):
                alg = struct.unpack_from("<I", s)[0]
                if alg not in ALGS: continue
                kind, h, hn = ALGS[alg]
                pad = padding.PSS(padding.MGF1(h()), h.digest_size) if kind == "pss" else padding.PKCS1v15()
                key.verify(lp(s, 4)[0], signed, pad, h())
                chunks = [hashlib.new(hn, b"\xa5" + struct.pack("<I", len(c)) + c).digest() for part in (d[:start], d[cd:e], eocd)
                          for c in (part[k:k + 1048576] for k in range(0, len(part), 1048576))]
                if hashlib.new(hn, b"\x5a" + struct.pack("<I", len(chunks)) + b"".join(chunks)).digest() != want[alg]: raise ValueError("contents do not match the signature")
                ok += 1
            if not ok: raise ValueError(f"{name}: no supported signature")
            done.append((name, pin))
    if not done: raise ValueError("no signers")
    return done


if __name__ == "__main__":
    try: print("VERIFIED", *verify(sys.argv[1], set(sys.argv[2:])))
    except Exception as e: sys.exit(f"NOT VERIFIED: {type(e).__name__} {e}")
