#!/usr/bin/env python3
"""Writes src/filler_tables.h: the column and row remaps of filler frames (src/filler.c).

A pure yaw turn has no parallax: logical column d of a frame turned by t shows column
x_s = 80 + 64 tan(atan((d + 0.5 - 80) / 64) + t) of the frame before (focal length 64 logical px,
yaw increasing turns right). Tables for t = k half yaw steps (2 pi / 512), k = 0 .. K only: a left
turn (-k) is the right turn mirrored (column d -> 159 - d), built at runtime by filler.c.

A row program for fillerRow (filler.S): header L, n, R, then n ops (s, len). The row is: L copies of
source column 0 (columns turned in from past the left edge), then per op len bytes from source
column s on, then R copies of the last byte written (past the right edge). Exactly 160 bytes;
n >= 1, every len >= 1.

Vertical: turning also changes each column's depth, so a column scales about the horizon by
s(x) = 1 / (cos t - (x / 64) sin t) (x of the destination column's centre). h(x) = round(256 (s - 1)),
which never decreases along the columns L .. 159 - R that the ops copy (for -k: -h(159 - x)). With
r = y + 1/2 - horizon, m = |2 r| and sign = sign(r) sign(k), destination row y shows source row
y + 2 sign J, J = floor((m h + 512) / 1024) (the offset in steps of 2 rows), J clamped so the row
stays in the frame. J changes at the columns where h first reaches a threshold: filler_inv[v] is
the first such column for h >= v, v = hmin + 1 .. hmax. filler_q[m / 2] = 2 * 65536 / m: the
thresholds in 1/256 (16 bits: the rows where it does not fit have no steps at these angles).
"""
import math
import os

K = 5           # half steps each way: the most a filler turns (5: 3.9 logical px at the centre)
W = 160
F = 64.0
OPS_MAX = 30    # filler.c prog_buf


def columns(k):
    t = k * 2 * math.pi / 512
    src = []
    for d in range(W):
        a = math.atan((d + 0.5 - W / 2) / F) + t
        s = W / 2 + F * math.tan(a) if abs(a) < math.pi / 2 - 0.01 else math.copysign(1e9, a)
        src.append(min(W - 1, max(0, math.floor(s))))
    return src


def program(k):
    src = columns(k)
    L = 0
    while L < W and src[L] == 0:
        L += 1
    R = 0
    while R < W and src[W - 1 - R] == W - 1:
        R += 1
    L, R = max(L - 1, 0), max(R - 1, 0)      # one real copy of each edge column stays an op
    ops = []
    for v in src[L:W - R]:
        if ops and v == ops[-1][0] + ops[-1][1]:
            ops[-1][1] += 1
        else:
            ops.append([v, 1])
    assert expand([L, len(ops), R] + [b for op in ops for b in op]) == src, k
    assert ops and len(ops) <= OPS_MAX and L < 256 and R < 256, k
    return [L, len(ops), R] + [b for op in ops for b in op]


def expand(p):
    """the source column per destination column (the replay of fillerRow)"""
    out = [0] * p[0]
    for i in range(p[1]):
        s, n = p[3 + 2 * i], p[4 + 2 * i]
        assert n >= 1
        out += list(range(s, s + n))
    return out + [out[-1]] * p[2]


def mirror(p):
    """filler.c mirrorProg"""
    ops = [(p[3 + 2 * i], p[4 + 2 * i]) for i in range(p[1])]
    return [p[2], p[1], p[0]] + [b for s, n in reversed(ops) for b in (W - s - n, n)]


def hcol(k):
    t = abs(k) * 2 * math.pi / 512
    h = [math.floor(256 * (1 / (math.cos(t) - ((x + 0.5 - W / 2) / F) * math.sin(t)) - 1) + 0.5)
         for x in range(W)]
    return h if k >= 0 else [-h[W - 1 - x] for x in range(W)]


def inverse(h, L, R):
    x0, x1 = L, W - 1 - R
    assert all(h[x] <= h[x + 1] for x in range(x0, x1))
    hmin, hmax = h[x0], h[x1]
    assert -128 <= hmin <= hmax <= 127
    return hmin, hmax, [next(x for x in range(x0, x1 + 1) if h[x] >= v) for v in range(hmin + 1, hmax + 1)]


def check(k):
    """mirroring, and the rows: the filler.c formula against the exact mapping (worst rows off)"""
    p = program(abs(k)) if k >= 0 else mirror(program(-k))
    if k < 0:
        assert expand(p) == [W - 1 - c for c in reversed(expand(program(-k)))], k
    h = hcol(k)
    hmin, hmax, inv = inverse(h, p[0], p[2])
    if k < 0:
        # filler.c: from the right turn's table
        hm, hx, iv = inverse(hcol(-k), *program(-k)[0:3:2])
        assert (hmin, hmax) == (-hx, -hm)
        assert inv == [160 - iv[(1 - v) - hm - 1] for v in range(hmin + 1, hmax + 1)], k
    t = k * 2 * math.pi / 512
    worst = 0
    for hz in range(60 - 32, 60 + 33, 8):
        for y in range(120):
            r = y + 0.5 - hz
            m = abs(int(2 * r))
            sign = (1 if r > 0 else -1) * (1 if k >= 0 else -1)
            lo, hi = (-(y // 2), (119 - y) // 2) if sign > 0 else (-((119 - y) // 2), y // 2)
            for x in range(p[0], W - p[2]):
                j = min(hi, max(lo, (m * h[x] + 512) // 1024))
                row = y + 2 * sign * j
                exact = hz + r / (math.cos(t) - ((x + 0.5 - W / 2) / F) * math.sin(t)) - 0.5
                exact = min(119, max(0, exact))
                worst = max(worst, abs(row - exact))
    return worst


def main():
    progs = [program(k) for k in range(K + 1)]
    offs, data = [], []
    for p in progs:
        offs.append(len(data))
        data += p
    vinfo, inv_all, hs = [], [], []
    for k, p in enumerate(progs):
        h = hcol(k)
        hmin, hmax, inv = inverse(h, p[0], p[2])
        vinfo.append((hmin, hmax, len(inv_all)))
        inv_all += inv
        hs.append(h)
    worst = max(check(k) for k in (-16, -9, -4, -1, 0, 3, 7, 12, 16))
    assert worst < 1.5, worst
    q = [2 * 65536 // m for m in range(1, 2 * 120 + 2, 2)]
    for i, v in enumerate(q):
        if v > 65535:       # no J step in such a row: J is the same at both ends for every k
            m = 2 * i + 1
            for hmin, hmax, _ in vinfo:
                assert (m * hmin + 512) // 1024 == (m * hmax + 512) // 1024, m
            q[i] = 65535
    path = os.path.join(os.path.dirname(__file__), '..', 'src', 'filler_tables.h')

    def arr(f, decl, vals):
        f.write(f'{decl} = {{\n')
        for i in range(0, len(vals), 24):
            f.write('    ' + ', '.join(map(str, vals[i:i + 24])) + ',\n')
        f.write('};\n\n')

    with open(path, 'w') as f:
        f.write('// generated by utils/gen_filler.py (its docstring is the format): do not edit\n')
        f.write('#ifndef FILLER_TABLES_H\n#define FILLER_TABLES_H\n\n#include <stdint.h>\n\n')
        f.write(f'#define FILLER_K {K}\n#define FILLER_OPS_MAX {OPS_MAX}\n\n')
        arr(f, f'static const uint16_t filler_index[{len(offs)}]', offs)
        arr(f, f'static const uint8_t filler_ops[{len(data)}]', data)
        f.write('// per k: hmin, hmax, the offset of its filler_inv entries\n')
        f.write('typedef struct { int8_t hmin, hmax; uint16_t inv; } filler_v_t;\n')
        f.write(f'static const filler_v_t filler_v[{len(vinfo)}] = {{' +
                ', '.join(f'{{{a}, {b}, {c}}}' for a, b, c in vinfo) + '};\n\n')
        arr(f, f'static const uint8_t filler_inv[{len(inv_all)}]', inv_all)
        arr(f, f'static const uint16_t filler_q[{len(q)}]', q)
        f.write('#ifdef FILLER_CHECK\n')
        arr(f, f'static const int8_t filler_h[{len(hs) * W}]', [v for h in hs for v in h])
        f.write('#endif\n\n#endif\n')
    size = 2 * len(offs) + len(data) + 4 * len(vinfo) + len(inv_all) + 2 * len(q)
    print(f'{size} bytes (ops {len(data)}, inv {len(inv_all)}), ops per row: max {max(p[1] for p in progs)}, '
          f'rows off at most {worst:.2f}')


if __name__ == '__main__':
    main()
