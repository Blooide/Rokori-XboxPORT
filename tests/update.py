#!/usr/bin/env python3
"""Tests the updater under Wine against a server here. Usage: update.py update_test.exe OLD.apk NEW.apk WORKDIR
OLD and NEW are two real copies of Rokori's app. The other files are small ones made and signed here with keys of our own, in good and in broken ways."""
import hashlib, http.server, io, os, shutil, struct, subprocess, sys, threading, time, zipfile, datetime
from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import padding, rsa
from cryptography.x509.oid import NameOID
EXE, OLD, NEW, W = map(os.path.abspath, sys.argv[1:5]); ROKORI = "836d0ca5ee0d91631ea6b1c1a3a9c6478674b158a2e644d7c7431a50b5bed6f4"; shutil.rmtree(W, ignore_errors=True); os.makedirs(W)
def key():
    k = rsa.generate_private_key(65537, 2048); n = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, "test")]); t = datetime.datetime(2026, 1, 1)
    c = x509.CertificateBuilder().subject_name(n).issuer_name(n).public_key(k.public_key()).serial_number(7).not_valid_before(t).not_valid_after(t.replace(year=2050)).sign(k, hashes.SHA256()); return k, c.public_bytes(serialization.Encoding.DER)
GOOD, EVIL = key(), key(); PIN = hashlib.sha256(GOOD[1]).hexdigest(); MAN = zipfile.ZipFile(NEW).read("AndroidManifest.xml"); lp = lambda b: struct.pack("<I", len(b)) + b
def make(tag, code=1059, who=GOOD, alg=0x0103, package=None, engine=True, assets=None, v3=False, sign=True):
    m = MAN
    if package: a, b = "com.rokori.client".encode("utf-16le"), package.encode("utf-16le"); assert len(a) == len(b) and (a in m or b"com.rokori.client" in m); m = m.replace(a, b).replace(b"com.rokori.client", package.encode())
    i = m.find(CODE); assert i > 0; m = m[:i + 16] + struct.pack("<I", code) + m[i + 20:]
    f = io.BytesIO(); z = zipfile.ZipFile(f, "w", zipfile.ZIP_DEFLATED); z.writestr("AndroidManifest.xml", m); z.writestr("big.bin", os.urandom(2500000) + tag.encode())
    if engine: z.writestr("lib/x86_64/libroblox.so", tag)
    for n, t in (assets or {"a.txt": "a"}).items(): z.writestr("assets/" + n, t)
    z.close(); d = f.getvalue(); return seal(d, who, alg, v3) if sign else d
def seal(d, who, alg, v3):
    e = d.rfind(b"PK\5\6"); cd = struct.unpack_from("<I", d, e + 16)[0]; h = hashes.SHA512() if not alg & 1 else hashes.SHA256(); hn = h.name; parts = [d[:cd], d[cd:e], d[e:]]
    c = [hashlib.new(hn, b"\xa5" + struct.pack("<I", len(x)) + x).digest() for p in parts for x in (p[k:k + 1048576] for k in range(0, len(p), 1048576))]; top = hashlib.new(hn, b"\x5a" + struct.pack("<I", len(c)) + b"".join(c)).digest()
    data = lp(lp(struct.pack("<I", alg) + lp(top))) + lp(lp(who[1])) + (struct.pack("<II", 28, 99) if v3 else b"") + lp(b""); pad = padding.PSS(padding.MGF1(h), h.digest_size) if alg < 0x103 else padding.PKCS1v15()
    sig = who[0].sign(data, pad, h); signer = lp(data) + (struct.pack("<II", 28, 99) if v3 else b"") + lp(lp(struct.pack("<I", alg) + lp(sig))) + lp(b"")
    v = struct.pack("<I", 0xF05368C0 if v3 else 0x7109871A) + lp(lp(signer)); pairs = struct.pack("<Q", len(v)) + v; n = len(pairs) + 24; block = struct.pack("<Q", n) + pairs + struct.pack("<Q", n) + b"APK Sig Block 42"
    return d[:cd] + block + d[cd:e + 16] + struct.pack("<I", cd + len(block)) + d[e + 20:]
CODE = b""
def find_code(): # the attribute android:versionCode in the binary description: size 8, kind 16 (a number), then the value
    global CODE
    at = 8; ids = []
    while at < len(MAN):
        t, hs, n = struct.unpack_from("<HHI", MAN, at)
        if t == 0x180: ids = struct.unpack_from(f"<{(n - hs) // 4}I", MAN, at + hs)
        if t == 0x102:
            f, each, cnt = struct.unpack_from("<HHH", MAN, at + 24)
            for i in range(cnt):
                p = at + 16 + f + i * each
                if struct.unpack_from("<I", MAN, p + 4)[0] < len(ids) and ids[struct.unpack_from("<I", MAN, p + 4)[0]] == 0x0101021B: CODE = MAN[p:p + 16]; return struct.unpack_from("<I", MAN, p + 16)[0]
            raise SystemExit("no version code")
        at += n
REAL = find_code(); now = {"d": b"", "tag": None, "cut": 0, "up": True}
class H(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def do_HEAD(self): self.go(False)
    def do_GET(self): self.go(True)
    def go(self, body):
        if not now["up"]: self.send_error(503); return
        d = now["d"]; self.send_response(200); self.send_header("ETag", '"%s"' % (now["tag"] or hashlib.md5(d).hexdigest())); self.send_header("Content-Length", str(len(d))); self.end_headers()
        if body: self.wfile.write(d[:len(d) - now["cut"]])
srv = http.server.ThreadingHTTPServer(("127.0.0.1", int(sys.argv[6])), H); threading.Thread(target=srv.serve_forever, daemon=True).start(); fails = []
def serve(d, tag=None, cut=0, up=True): now.update(d=d, tag=tag, cut=cut, up=up)
def run(box, steps, pin=PIN):
    os.makedirs(f"{W}/{box}", exist_ok=True); r = subprocess.run(["/usr/lib/wine/wine64", EXE, "Z:" + f"{W}/{box}".replace("/", "\\"), pin, steps, sys.argv[6]], capture_output=True, text=True, timeout=100, env={k: os.environ[k] for k in ("HOME", "PATH", "WINEPREFIX")} | {"LC_ALL": "C.UTF-8", "WINEDEBUG": "-all"}); sys.stderr.write("".join(l + "\n" for l in r.stderr.splitlines() if "took" in l and pin == ROKORI)); return r.stdout + ("" if not r.returncode else f"ended with {r.returncode}")
def ck(name, out, *want, no=()):
    ok = all(w in out for w in want) and not any(w in out for w in no); print("PASS" if ok else "FAIL", name); 
    if not ok: fails.append(name); print("   wanted", want, "without", no, "\n   got", out.replace("\n", " | "))
files = lambda box: sorted(f for f in os.listdir(f"{W}/{box}") if f != "assets")
A, B, C = make("one"), make("two"), make("three", code=1060)
def real():
    os.makedirs(f"{W}/real"); shutil.copy(OLD, f"{W}/real/Rokori.apk"); serve(open(NEW, "rb").read())
    ck("real: 0.9's copy is taken over, and Rokori's new file is news", run("real", "o?n?", ROKORI), "have 1 now [unknown]", "news 1", "now [unknown (72c6)]"); ck("real: update from the old file to the new one", run("real", "ons?us?", ROKORI), "update 1", "signed by Rokori", "use 1 2.742.0.1059 trial 1", "now [2.742.1059 (e420)] other [2.742.1059 (72c6)]"); ck("real: runs, and is then up to date", run("real", "opn?", ROKORI), "The new Rokori runs", "news 0")
    d = bytearray(open(NEW, "rb").read()); d[150_000_000] ^= 1; open(f"{W}/real/Rokori-e4200c7d29e30ae1b13cf108bf755281.apk", "wb").write(d); ck("real: one changed bit among 316 million bytes is found, and the one before is used", run("real", "os?", ROKORI), "not what was signed", "use 1 2.742.0.1059 trial 0", "now [2.742.1059 (72c6)] other []")
def small():
    serve(A); ck("first start downloads it", run("a", "o?nus?"), "have 0", "update 1", "use 1 2.742.0.1059 trial 0"); ck("no news when nothing changed", run("a", "onps"), "news 0", "use 1"); serve(B); ck("same version number, other content: news", run("a", "on"), "news 1")
    ck("the new one is tried, the old one kept", run("a", "ous"), "update 1", "trial 1"); ck("a second try", run("a", "os"), "trial 1"); ck("two failed starts: back to the one before", run("a", "o?s"), "did not run in two starts", "trial 0", "other []"); ck("the failed one is not taken again", run("a", "on"), "news 0"); ck("only the good one is left on the disk", " ".join(files("a")), hashlib.md5(A).hexdigest(), no=(hashlib.md5(B).hexdigest(),))
    serve(C); ck("but a later one is", run("a", "onusp?"), "news 1", "update 1", "The new Rokori runs"); ck("change over by hand, and no nagging", run("a", "own?w?n"), "swap 1", "news 0", "swap 1"); serve(b"", up=False); ck("no server: play on", run("a", "ons"), "news 0", "use 1")
    serve(A); run("b", "ousp"); serve(B); run("b", "ous"); serve(C); ck("an update over an unproved one keeps the good one", run("b", "ous") + " ".join(files("b")), "update 1", hashlib.md5(A).hexdigest(), hashlib.md5(C).hexdigest(), no=(hashlib.md5(B).hexdigest(),)); run("b", "os"); ck("and goes back to the good one", run("b", "o?") + " ".join(files("b")), "did not run", hashlib.md5(A).hexdigest(), no=(hashlib.md5(C).hexdigest(),))
    serve(A); run("c", "ousp"); serve(make("old", code=5)); ck("an older version is refused", run("c", "ouns"), "it is older", "update 0", "news 0", "use 1")
    bad = {"signed by a stranger": (make("x", who=EVIL), "unknown key"), "not signed": (make("x", sign=False), "not signed"), "another app": (make("x", package="com.rokori.studio"), "another app"), "no engine for this processor": (make("x", engine=False), "no engine"), "not an app at all": (b"<html>sorry</html>" * 9000, "not a complete app file")}
    d = bytearray(B); d[1_300_000] ^= 4; bad["changed content"] = (bytes(d), "not what was signed"); d = bytearray(B); i = B.find(GOOD[1]); d[i - 40] ^= 1; bad["changed digest"] = (bytes(d), "signature is wrong"); d = bytearray(B); d[-1:] = b"\1"; bad["changed end"] = (bytes(d), "The downloaded Rokori is not used"); bad["cut in half"] = (B[:len(B) // 2], "not a complete app file")
    d = bytearray(B); j = i + len(GOOD[1]) - 60; d[j] ^= 1; bad["changed certificate"] = (bytes(d), "unknown key"); s = B.find(b"APK Sig Block 42") - 8; d = bytearray(B); d[s:s + 8] = struct.pack("<Q", 1 << 40); bad["absurd signature size"] = (bytes(d), "not signed")
    for n, (f, why) in bad.items(): serve(f); ck("refused: " + n, run("c", "ounsn?") + " ".join(files("c")), "update 0", why, "use 1", "news 0", no=("Rokori-new",))
    serve(B, cut=70000); ck("a broken download changes nothing, and is tried again", run("c", "ouns"), "download failed", "update 0", "news 1", "use 1"); serve(bad["changed content"][0], tag="e" * 32); ck("damaged on the way: tried again next time", run("c", "oun"), "update 0", "news 1")
    for n, k in (("SHA-512", dict(alg=0x104)), ("scheme 3", dict(v3=True)), ("PSS, SHA-256", dict(alg=0x101)), ("PSS, SHA-512", dict(alg=0x102, v3=True))): serve(make(n, **k)); ck("taken: " + n, run("d", "ousp"), "update 1", "use 1")
    serve(A, tag="W/\\weird ../../x tag"); ck("a strange fingerprint does no harm", run("e", "onu?n") + " ".join(files("e")), "update 1", "news 0", "Rokori-Wweird....xtag.apk")
    open(f"{W}/e/versions.txt", "wb").write(os.urandom(3000)); ck("spoilt notes: starts afresh", run("e", "o?nus"), "have 0", "update 1", "use 1"); open(f"{W}/e/Rokori-new.apk.part", "wb").write(b"x"); ck("left-overs are cleared away", run("e", "o") + " ".join(files("e")), "versions.txt", no=("part",)); ck("the note for the next start works once", run("e", "ox") + run("e", "ott"), "next 1", "next 0")
    def assets(d, body): open(f"{W}/f/a.apk", "wb").write(body); return run("f", "a")
    os.makedirs(f"{W}/f"); one = {"same.txt": "s", "sub/changes.txt": "1", "goes.txt": "g"}; two = {"same.txt": "s", "sub/changes.txt": "22", "sub/new/comes.txt": "n"}; p = f"{W}/f/assets/"
    ck("files: all at first", assets("f", make("p", assets=one)), "unpacked 3 of 3", "assets 1"); ck("files: only what changed", assets("f", make("q", assets=two)), "unpacked 2 of 3 files, 0 MiB, 1 taken away", "assets 1"); ck("files: right afterwards", str((open(p + "sub/changes.txt").read(), open(p + "sub/new/comes.txt").read(), os.path.exists(p + "goes.txt"))), "('22', 'n', False)"); ck("files: nothing to do", run("f", "a"), "assets 1", no=("unpacked",))
    t = open(p + ".complete").read(); open(p + ".complete", "w").write(t.split("\n")[0]); ck("files: 0.9's list, same app", run("f", "a"), "assets 1", no=("unpacked",)); ck("files: 0.9's list, new app", assets("f", make("r", assets=one)), "unpacked 3 of 3", "assets 1"); t = open(p + ".complete").read(); open(p + ".complete", "w").write("changing\n" + "\n".join(x for x in t.split("\n")[1:] if "same" in x) + "\n"); os.remove(p + "goes.txt"); ck("files: a start cut short is made good", run("f", "a"), "unpacked 2 of 3", "assets 1")
t = time.time(); (real if "real" in sys.argv[5:] else small)(); print("FAIL" if fails else "PASS", "updates:", len(fails), f"failed, {time.time() - t:.0f} s, Rokori's own number {REAL}"); sys.exit(bool(fails))
