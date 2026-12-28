#!/usr/bin/env python3
"""Test only. Listens on 127.0.0.1:443, reads the host name from each TLS hello and tunnels it through HTTPS_PROXY.
It never decrypts anything. For machines whose only way out is an HTTP proxy."""
import asyncio, os, sys, urllib.parse
P = urllib.parse.urlparse(os.environ['HTTPS_PROXY']); seen = {}
def sni(d):
    try:
        i = 43; i += 1 + d[i]; i += 2 + int.from_bytes(d[i:i+2], 'big'); i += 1 + d[i]; end = i + 2 + int.from_bytes(d[i:i+2], 'big'); i += 2
        while i < end:
            t, n = int.from_bytes(d[i:i+2], 'big'), int.from_bytes(d[i+2:i+4], 'big')
            if t == 0: return d[i+9:i+9+int.from_bytes(d[i+7:i+9], 'big')].decode()
            i += 4 + n
    except IndexError: pass
async def pipe(r, w):
    try:
        while (b := await r.read(65536)): w.write(b); await w.drain()
    except OSError: pass
    finally: w.close()
async def serve(r, w):
    try:
        h = await r.readexactly(5); d = h + await r.readexactly(int.from_bytes(h[3:5], 'big')); host = sni(d)
        if not host: return w.close()
        pr, pw = await asyncio.open_connection(P.hostname, P.port); pw.write(f'CONNECT {host}:443 HTTP/1.1\r\nHost: {host}:443\r\n\r\n'.encode()); s = await pr.readuntil(b'\r\n\r\n'); code = s.split()[1].decode()
        seen[host] = seen.get(host, 0) + 1
        if seen[host] == 1: print(host, code, flush=True)
        if code != '200': return w.close()
        pw.write(d); await asyncio.gather(pipe(r, pw), pipe(pr, w))
    except (OSError, asyncio.IncompleteReadError): w.close()
async def main():
    async with await asyncio.start_server(serve, '127.0.0.1', 443) as s: await s.serve_forever()
asyncio.run(main())
