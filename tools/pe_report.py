#!/usr/bin/env python3
"""Static report on Windows PE files: what they import and what an Xbox UWP app cannot supply.

Usage: pe_report.py [--umbrella WindowsApp.lib] [--json OUT] PATH...   (PATH = file or folder)
Reads files only; never runs them.
"""
import argparse, collections, json, math, pathlib, struct, subprocess, sys

HINTS = {
    "graphics": ("d3d", "dxgi", "opengl32", "vulkan", "dxcompiler", "d2d1", "dwrite", "gdi32"),
    "audio": ("xaudio", "dsound", "winmm", "mmdevapi", "avrt", "fmod", "openal"),
    "network": ("ws2_32", "winhttp", "wininet", "iphlpapi", "libcurl", "mswsock", "dnsapi"),
    "voice/webrtc": ("webrtc", "opus", "vivox"),
    "web view": ("webview2", "ieframe", "mshtml"),
    "input": ("xinput", "dinput", "hid", "gameinput"),
}
MARKERS = {
    "child process": (b"CreateProcess", b"ShellExecute"), "downloads": (b"URLDownloadToFile", b"WinHttpOpen", b"InternetOpen", b"curl_easy_perform"),
    "voice": (b"webrtc", b"opus_encod", b"vivox", b"RTCPeerConnection"), "protection": (b"hyperion", b"byfron", b"vmprotect", b"themida", b"easyanticheat", b"battleye"),
    "hosts": (b"rokori.com", b"roblox.com", b"rbxcdn.com"),
}
MACHINES = {0x14C: "x86", 0x8664: "x64", 0xAA64: "arm64"}


class PE:
    def __init__(self, data):
        self.d = data
        if data[:2] != b"MZ": raise ValueError("not a PE file")
        o = self.u32(0x3C)
        if data[o:o + 4] != b"PE\0\0": raise ValueError("no PE signature")
        mach, n, _, _, _, optsz, self.chars = struct.unpack_from("<HHIIIHH", data, o + 4)
        self.machine, opt = MACHINES.get(mach, hex(mach)), o + 24
        self.p64 = self.u16(opt) == 0x20B
        self.entry, self.subsystem, self.dllchars = self.u32(opt + 16), self.u16(opt + 68), self.u16(opt + 70)
        self.base = struct.unpack_from("<Q", data, opt + 24)[0] if self.p64 else self.u32(opt + 28)
        ndir = self.u32(opt + (108 if self.p64 else 92)); dd = opt + (112 if self.p64 else 96)
        self.dirs = [struct.unpack_from("<II", data, dd + 8 * i) for i in range(min(ndir, 16))] + [(0, 0)] * 16
        self.secs = []
        for i in range(n):
            s = opt + optsz + 40 * i
            name = data[s:s + 8].rstrip(b"\0").decode("latin1")
            vs, va, rs, ro = struct.unpack_from("<IIII", data, s + 8)
            self.secs.append((name, va, vs, ro, rs, self.u32(s + 36)))

    def u16(self, o): return struct.unpack_from("<H", self.d, o)[0]
    def u32(self, o): return struct.unpack_from("<I", self.d, o)[0]

    def off(self, rva):
        for _, va, vs, ro, rs, _ in self.secs:
            if va <= rva < va + max(vs, rs) and rva - va < rs: return rva - va + ro
        raise ValueError(f"RVA {rva:#x} has no file data")

    def cstr(self, rva):
        o = self.off(rva); return self.d[o:self.d.index(b"\0", o)].decode("latin1")

    def thunks(self, rva):
        size, flag, out = (8, 1 << 63, []) if self.p64 else (4, 1 << 31, [])
        while True:
            v = struct.unpack_from("<Q" if self.p64 else "<I", self.d, self.off(rva))[0]
            if not v: return out
            out.append(f"#{v & 0xFFFF}" if v & flag else self.cstr((v & 0x7FFFFFFF) + 2)); rva += size

    def imports(self):
        out = collections.OrderedDict()
        for idx, step, namefield, thunkfield, kind in ((1, 20, 12, 0, "load"), (13, 32, 4, 16, "delay")):
            rva = self.dirs[idx][0]
            while rva:
                o = self.off(rva)
                name = self.u32(o + namefield)
                if not name: break
                fix = 0 if kind == "load" or self.u32(o) & 1 else self.base  # old delay tables hold VAs
                t = self.u32(o + thunkfield) or self.u32(o + 16)
                out.setdefault(self.cstr(name - fix).lower(), {"kind": kind, "names": []})["names"] += self.thunks(t - fix)
                rva += step
        return out


def entropy(b):
    if not b: return 0.0
    n = len(b); return -sum(c / n * math.log2(c / n) for c in collections.Counter(b).values())


def umbrella(lib):
    """Symbols Microsoft allows UWP apps to link: from WindowsApp.lib, or the list extracted from it."""
    if lib is None:
        return set((pathlib.Path(__file__).parent / "uwp_symbols.txt").read_text().split())
    r = subprocess.run(["llvm-nm", "--defined-only", lib], capture_output=True, text=True)
    syms = {l.split()[-1].removeprefix("__imp_") for l in r.stdout.splitlines() if l.strip()}
    if len(syms) < 1000: sys.exit(f"could not read {lib}: {r.stderr[:300]}")
    return syms


def report(path, syms, local):
    data = path.read_bytes(); pe = PE(data); r = {"file": str(path), "machine": pe.machine, "size": len(data)}
    r["kind"] = "dll" if pe.chars & 0x2000 else "exe"
    r["appcontainer"] = bool(pe.dllchars & 0x1000); r["signed"] = pe.dirs[4][1] > 0; r["dotnet"] = pe.dirs[14][1] > 0
    r["relocations"] = pe.dirs[5][1] > 0; r["tls"] = pe.dirs[9][1] > 0
    r["sections"] = [{"name": n, "entropy": round(entropy(data[ro:ro + rs]), 2), "flags": hex(f)} for n, _, _, ro, rs, f in pe.secs]
    r["notes"] = [f"section {s['name']} looks packed or encrypted" for s in r["sections"] if s["entropy"] > 7.6 and int(s["flags"], 16) & 0x20000020]
    r["notes"] += [f"section {s['name']} belongs to Hyperion/Byfron anti-tamper" for s in r["sections"] if s["name"] == ".byfron"]
    r["notes"] += [f"section {s['name']} is writable and executable (UWP forbids this)" for s in r["sections"] if int(s["flags"], 16) & 0xA0000000 == 0xA0000000]
    r["imports"] = {}
    for dll, v in pe.imports().items():
        crt = dll.startswith(("api-ms-win-crt", "vcruntime", "msvcp", "ucrtbase", "concrt"))
        status = "bundled" if dll in local else "crt" if crt else "system"
        bad = [n for n in v["names"] if not n.startswith("#") and n not in syms] if status == "system" else []
        r["imports"][dll] = {"kind": v["kind"], "status": status, "count": len(v["names"]), "ordinals": sum(n.startswith("#") for n in v["names"]), "not_in_uwp": bad}
    low = data.lower(); wide = lambda m: m.lower().decode().encode("utf-16le")
    r["markers"] = {k: hit for k, ms in MARKERS.items() if (hit := [m.decode() for m in ms if m.lower() in low or wide(m) in low])}
    r["areas"] = {a: hit for a, ks in HINTS.items() if (hit := [d for d in r["imports"] if d.startswith(ks)])}
    return r


def main():
    ap = argparse.ArgumentParser(description=__doc__); ap.add_argument("paths", nargs="+", type=pathlib.Path)
    ap.add_argument("--umbrella"); ap.add_argument("--json", type=pathlib.Path); a = ap.parse_args()
    files = [f for p in a.paths for f in (sorted(p.rglob("*")) if p.is_dir() else [p]) if f.is_file()]
    syms, local, out = umbrella(a.umbrella), {f.name.lower() for f in files}, []
    for f in files:
        with f.open("rb") as h:
            if h.read(2) != b"MZ": continue
        try: r = report(f, syms, local)
        except (ValueError, struct.error) as e: r = {"file": str(f), "error": str(e)}
        out.append(r)
        if "error" in r: print(f"\n## {f.name}: unreadable: {r['error']}"); continue
        print(f"\n## {f.name}: {r['machine']} {r['kind']}, {r['size']:,} bytes, signed={r['signed']}, relocations={r['relocations']}, tls={r['tls']}, dotnet={r['dotnet']}")
        for n in r["notes"]: print("  !", n)
        for d, v in r["imports"].items():
            print(f"  {v['kind']:5} {d:42} {v['status']:8} {v['count']:4} imports, {len(v['not_in_uwp']):4} not in UWP" + (f", {v['ordinals']} by ordinal" if v["ordinals"] else ""))
        if r["areas"]: print("  areas:", r["areas"])
        if r["markers"]: print("  strings:", r["markers"])
    if a.json: a.json.write_text(json.dumps(out, indent=1))


if __name__ == "__main__": main()
