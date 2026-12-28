"""Stands in for the app's web client in tests: host_test.exe asks for an address over plain TCP and this fetches it. Usage: web_helper.py [seconds]
With seconds, that long after the first question it answers the hand-over with a placeholder result. The engine must not send that to Rokori, so tests/relay.py, the engine's
only way out, is stopped first; without a running relay to stop, no placeholder is given."""
import signal, socketserver, subprocess, sys, time
import os, urllib.request, urllib.error
FIRST, AFTER = [], float(sys.argv[1]) if len(sys.argv) > 1 else None
def cut():
    p = subprocess.run(['pgrep', '-f', 'tests/relay.py'], capture_output=True, text=True).stdout.split()
    for i in p: os.kill(int(i), signal.SIGKILL)
    time.sleep(.5); return not subprocess.run(['pgrep', '-f', 'tests/relay.py'], capture_output=True).stdout
class H(socketserver.StreamRequestHandler):
    def handle(self):
        url = self.rfile.readline().decode().strip(); shown = url.split('?')[0]; asked = '/v1/captcha/handoff/' in url
        if asked: shown = shown.rsplit('/', 1)[0] + '/<once>'
        if asked and AFTER is not None and (FIRST or FIRST.append(time.time()) or FIRST) and time.time() - FIRST[0] > AFTER and cut(): code, body = 200, b'{"token":"PLACEHOLDER"}'; shown += ' -> placeholder, network cut'
        else:
            try:
                with urllib.request.urlopen(urllib.request.Request(url, headers={'User-Agent': 'Rokori-Xbox'}), timeout=10) as r: code, body = r.status, r.read()
            except urllib.error.HTTPError as e: code, body = e.code, b''
            except Exception as e: code, body = 0, b''
        print(code, len(body), shown, flush=True); self.wfile.write(b'%d\n' % code + body)
class T(socketserver.ThreadingTCPServer): allow_reuse_address = True; daemon_threads = True
T(('127.0.0.1', 18099), H).serve_forever()
