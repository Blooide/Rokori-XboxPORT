"""Compares two files of tests/pictures_test.cpp. A point is off when a colour differs by more than 3 of 255; edges may fall one point apart."""
import sys
N = 64; S = 32 + N * N * 4; a, b = (open(p, 'rb').read() for p in sys.argv[1:3]); bad = 0
if len(a) != len(b): print('FAIL: not the same number of pictures:', len(a) // S, len(b) // S)
for i in range(min(len(a), len(b)) // S):
    x, y = a[i * S:(i + 1) * S], b[i * S:(i + 1) * S]; n = x[:32].split(b'\0')[0].decode(); x, y = x[32:], y[32:]
    off = [max(abs(x[p + k] - y[p + k]) for k in range(4)) for p in range(0, N * N * 4, 4)]; m = sum(o > 3 for o in off); same = len(set(y[p:p + 4] for p in range(0, len(y), 4)))
    if m > 24 or same < 2: bad += 1; print('  differs: %-22s %4d of %d points, by up to %d; %d colours' % (n, m, N * N, max(off), same)); open('diff_%s_old.raw' % n.replace(' ', '_'), 'wb').write(x); open('diff_%s_new.raw' % n.replace(' ', '_'), 'wb').write(y)
    elif m: print('  %-22s %d points off' % (n, m))
print('%s pictures: %d compared, %d differ' % ('FAIL' if bad or len(a) != len(b) else 'PASS', min(len(a), len(b)) // S, bad)); sys.exit(bool(bad))
