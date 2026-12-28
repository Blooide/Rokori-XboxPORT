/* 128-bit IEEE <-> 80-bit x87, by bits so no compiler run-time library is needed. The x87 side keeps 64 of 113 fraction bits. */
#pragma once
union rx_q { __float128 q; unsigned long w[2]; }; union rx_l { long double l; struct { unsigned long m; unsigned short se; } s; };
static inline long double rx_from_quad(__float128 v) {
    union rx_q q = {v}; union rx_l o = {0}; unsigned long hi = q.w[1], e = hi >> 48 & 0x7fff, m = (hi & 0xffffffffffffUL) << 15 | q.w[0] >> 49; o.s.se = hi >> 48;
    if (e) { m |= 1UL << 63; if (e != 0x7fff && (q.w[0] >> 48 & 1) && !++m) { m = 1UL << 63; ++o.s.se; } } else m = 0; /* subnormals are below any use here */
    o.s.m = m; return o.l;
}
static inline __float128 rx_to_quad(long double v) {
    union rx_l l = {v}; union rx_q q; unsigned long m = l.s.m << 1, e = l.s.se; if (!(l.s.m >> 63)) { m = 0; e &= 0x8000; }
    q.w[1] = e << 48 | m >> 16; q.w[0] = m << 48; return q.q;
}
