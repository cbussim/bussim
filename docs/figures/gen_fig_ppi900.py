#!/usr/bin/env python3
# Generator for fig-ppi900.svg (created 2026-11-27 for reproducibility;
# redrawn on a horizontal time axis on 2026-12-06).
#
# Input: the PRESENT time column of the seqgen default configuration
# (Standard 900) feeder sequence. Build and run in fw-transfer:
#   gcc -std=c99 -O1 -I. -I../fw-engine tools/dump_ppi_times.c \
#       seqgen.c seq_codec.c -o /tmp/dump_ppi -lm
#   /tmp/dump_ppi > docs/design/figures/ppi_times.txt
# Usage: python3 gen_fig_ppi900.py ppi_times.txt fig-ppi900.svg
#
# The horizontal axis is the time in one scan (4 s = azimuth 0-360 deg).
# The bar height is the number of presentations per 10 ms, so the
# density of the data along the scan is read directly.
import bisect
import sys
from collections import Counter

SCAN_US = 4_000_000.0
W, H = 860, 440
X0, X1 = 60.0, 830.0
YTOP, YBASE = 84.0, 244.0
BIN_US = 10_000


def X(t_ms):
    return X0 + (X1 - X0) * (t_ms / 4000.0)


def main():
    times = [int(x) for x in open(sys.argv[1]) if x.strip()]
    out_path = sys.argv[2]
    n = len(times)
    n_sweep = n // 9
    n_resp = n - n_sweep

    az = sorted(t / SCAN_US * 360.0 for t in times)
    quad = [0, 0, 0, 0]
    for a in az:
        quad[int(a // 90)] += 1

    # Densest 3.5-degree window (circular scan)
    ext = az + [a + 360.0 for a in az]
    best_cnt, win_lo = 0, 0.0
    for i, a in enumerate(az):
        j = bisect.bisect_right(ext, a + 3.5, i, i + n)
        if j - i > best_cnt:
            best_cnt, win_lo = j - i, a
    win_hi = win_lo + 3.5

    bins = Counter(t // BIN_US for t in times)
    max_bin = max(bins.values())
    scale = (YBASE - YTOP) / 100.0  # 100 presentations -> full height

    def text(x, y, s, size=11.5, bold=False, color='#111827', anchor='start'):
        w = ' font-weight="bold"' if bold else ''
        return (f"<text x='{x:.0f}' y='{y:.0f}' font-size='{size}'{w} "
                f"text-anchor='{anchor}' font-family='Noto Sans, "
                f"sans-serif' fill='{color}'>{s}</text>")

    def deg2ms(d):
        return d / 360.0 * 4000.0

    parts = [f"<svg xmlns='http://www.w3.org/2000/svg' width='{W}' "
             f"height='{H}' viewBox='0 0 {W} {H}'>",
             f"<rect width='{W}' height='{H}' fill='white'/>"]
    parts.append(text(30, 32, '900-item data (Standard 900)', 14.5, True))
    parts.append(text(30, 54,
                      f'{n:,} presentations ({n_resp:,} replies + '
                      f'{n_sweep:,} sweeps) in one scan, plotted against time'))
    # shaded spans: small-peak sectors, then the densest window
    for d0, d1 in ((33.8, 45.0), (213.8, 225.0)):
        x0, x1 = X(deg2ms(d0)), X(deg2ms(d1))
        parts.append(f"<rect x='{x0:.1f}' y='{YTOP:.0f}' width='{x1 - x0:.1f}' "
                     f"height='{YBASE - YTOP:.0f}' fill='#dbeafe'/>")
    wx0, wx1 = X(deg2ms(win_lo)), X(deg2ms(win_hi))
    parts.append(f"<rect x='{wx0:.1f}' y='{YTOP:.0f}' width='{wx1 - wx0:.1f}' "
                 f"height='{YBASE - YTOP:.0f}' fill='#fecaca' opacity='0.85'/>")
    # quadrant dividers and counts
    for k in range(4):
        cx = X(1000 * k + 500)
        parts.append(text(cx, YTOP - 8, f'{quad[k]:,}', 11, True,
                          '#374151', 'middle'))
        if k:
            x = X(1000 * k)
            parts.append(f"<line x1='{x:.1f}' y1='{YTOP:.0f}' x2='{x:.1f}' "
                         f"y2='{YBASE:.0f}' stroke='#9ca3af' "
                         f"stroke-dasharray='4 3'/>")
    # 50-count gridline
    gy = YBASE - 50 * scale
    parts.append(f"<line x1='{X0:.0f}' y1='{gy:.1f}' x2='{X1:.0f}' "
                 f"y2='{gy:.1f}' stroke='#e5e7eb'/>")
    parts.append(text(X0 - 6, gy + 4, '50', 9.5, False, '#6b7280', 'end'))
    parts.append(text(X0 - 6, YTOP + 4, 'per 10 ms', 9.5, False, '#6b7280', 'end'))
    # bars
    bw = (X1 - X0) / (SCAN_US / BIN_US)
    for b in range(int(SCAN_US / BIN_US)):
        c = bins.get(b, 0)
        if not c:
            continue
        x = X0 + b * bw
        h = c * scale
        parts.append(f"<rect x='{x:.1f}' y='{YBASE - h:.1f}' "
                     f"width='{bw:.2f}' height='{h:.1f}' "
                     f"fill='#1d4ed8' opacity='0.55'/>")
    # axis
    parts.append(f"<line x1='{X0:.0f}' y1='{YBASE:.0f}' x2='{X1:.0f}' "
                 f"y2='{YBASE:.0f}' stroke='#111827'/>")
    for ms in range(0, 4001, 500):
        x = X(ms)
        parts.append(f"<line x1='{x:.1f}' y1='{YBASE:.0f}' x2='{x:.1f}' "
                     f"y2='{YBASE + 5:.0f}' stroke='#111827'/>")
        parts.append(text(x, YBASE + 20, f'{ms:,}', 10, False, '#111827', 'middle'))
    parts.append(text((X0 + X1) / 2, YBASE + 42,
                      'Time in one scan (ms) — azimuth equivalent 0–360°',
                      11, False, '#111827', 'middle'))
    # annotations
    ay = YBASE + 78
    parts.append(text(60, ay,
                      'Presentations per quadrant: ' +
                      ' / '.join(f'{q:,}' for q in quad), 11, True))
    parts.append(text(60, ay + 22,
                      'Small-peak sectors (measured density): 33.8–45.0° and '
                      '213.8–225.0° — shaded spans (376–500 ms and '
                      '2,376–2,500 ms)', 11))
    parts.append(text(60, ay + 44,
                      f'Densest 3.5° window: {win_lo:.1f}–{win_hi:.1f}° '
                      f'({best_cnt} presentations) — red span '
                      f'({deg2ms(win_lo):,.0f}–{deg2ms(win_hi):,.0f} ms)', 11))
    parts.append(text(60, ay + 72,
                      'Default configuration of the generator seqgen '
                      '(seed 20261113, 6 replies per item),', 10.5,
                      False, '#374151'))
    parts.append(text(60, ay + 90,
                      'drawn from actual data generated with it. Bar height '
                      'is the number of presentations per 10 ms.', 10.5,
                      False, '#374151'))
    parts.append('</svg>')
    with open(out_path, 'w', encoding='utf-8') as f:
        f.write('\n'.join(parts) + '\n')
    print(f'points={n} quadrants={quad} window={win_lo:.1f}-{win_hi:.1f} '
          f'count={best_cnt} resp={n_resp} sweep={n_sweep} maxbin={max_bin}')


if __name__ == '__main__':
    main()
