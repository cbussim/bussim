#!/usr/bin/env python3
# fig-ppi900.svg の生成スクリプト（2026-11-27、図の再現可能性のため新設）
#
# 入力：seqgen 既定構成（標準900）の feeder 列の PRESENT 時刻列。
#   fw-transfer で次をビルド・実行して作る：
#     gcc -std=c99 -O1 -I. -I../fw-engine tools/dump_ppi_times.c \
#         seqgen.c seq_codec.c -o /tmp/dump_ppi -lm
#     /tmp/dump_ppi > docs/design/figures/ppi_times.txt
# 使い方： python3 gen_fig_ppi900.py ppi_times.txt fig-ppi900.svg
#
# 方位は提示時刻の換算（4秒スキャン）、半径は模式（データに距離の
# 情報はない）。半径は時刻から決定的に散らす（再生成で同一になる）。
import math
import sys

SCAN_US = 4_000_000.0
CX, CY, R = 300.0, 300.0, 245.0


def xy(az_deg, r):
    a = math.radians(az_deg)
    return CX + r * math.sin(a), CY - r * math.cos(a)


def wedge(az0, az1, fill, opacity):
    x0, y0 = xy(az0, R)
    x1, y1 = xy(az1, R)
    large = 1 if (az1 - az0) > 180 else 0
    return (f"<path d='M{CX:.0f},{CY:.0f} L{x0:.1f},{y0:.1f} "
            f"A{R:.0f},{R:.0f} 0 {large} 1 {x1:.1f},{y1:.1f} Z' "
            f"fill='{fill}' opacity='{opacity}'/>")


def main():
    times = [int(x) for x in open(sys.argv[1]) if x.strip()]
    out_path = sys.argv[2]
    az = sorted(t / SCAN_US * 360.0 for t in times)
    n = len(az)

    quad = [0, 0, 0, 0]
    for a in az:
        quad[int(a // 90)] += 1

    # 最も密な 3.5° 窓（循環を考慮した走査）
    ext = az + [a + 360.0 for a in az]
    best_cnt, best_lo, j = 0, 0.0, 0
    for i in range(n):
        while j < i + n and ext[j] - ext[i] <= 3.5:
            j += 1
        if j - i > best_cnt:
            best_cnt, best_lo = j - i, ext[i]
    win_lo, win_hi = best_lo, best_lo + 3.5

    # 内訳は生成器の定義から：スイープは応答8通に1通なので、
    # 提示総数の 1/9 がスイープ、残りが応答
    n_sweep = n // 9
    n_resp = n - n_sweep

    parts = []
    parts.append("<?xml version='1.0' encoding='UTF-8'?>")
    parts.append("<svg xmlns='http://www.w3.org/2000/svg' width='830' "
                 "height='600' viewBox='0 0 830 600'>")
    parts.append(wedge(33.8, 45.0, '#bfdbfe', '1.0'))
    parts.append(wedge(213.8, 225.0, '#bfdbfe', '1.0'))
    parts.append(wedge(win_lo, win_hi, '#2563eb', '0.55'))
    for r in (82, 163, 245):
        parts.append(f"<circle cx='300' cy='300' r='{r}' fill='none' "
                     f"stroke='#475569' stroke-width='0.7'/>")
    for a in range(0, 360, 30):
        x, y = xy(a, 265)
        parts.append(
            f"<text x='{x:.1f}' y='{y + 4:.1f}' font-size='11' "
            f"text-anchor='middle' font-family='Noto Sans, "
            f"sans-serif' fill='#111827'>{a}°</text>")
    for t in times:
        a = t / SCAN_US * 360.0
        r = 30 + ((t * 2654435761) >> 16) % 210
        x, y = xy(a, r)
        parts.append(f"<circle cx='{x:.1f}' cy='{y:.1f}' r='1.5' "
                     f"fill='#1d4ed8' opacity='0.5'/>")

    def text(x, y, s, size=11.5, bold=False, color='#111827'):
        w = ' font-weight="bold"' if bold else ''
        return (f"<text x='{x}' y='{y}' font-size='{size}'{w} "
                f"text-anchor='start' font-family='Noto Sans, "
                f"sans-serif' fill='{color}'>{s}</text>")

    parts.append(text(585, 96, '900-item data (Standard 900)', 13, True))
    parts.append(text(585, 124, f'{n:,} presentations ({n_resp:,} replies +'))
    parts.append(text(585, 142, f'{n_sweep:,} sweeps) converted to azimuth'))
    parts.append(text(585, 170, 'Presentations per quadrant', bold=True))
    parts.append(text(585, 190, ' / '.join(str(q) for q in quad)))
    parts.append(text(585, 218, 'Small-peak sectors (measured density)', bold=True))
    parts.append(text(585, 238, '33.8–45.0° and 213.8–225.0°'))
    parts.append(text(585, 266,
                      f'Densest 3.5° window: {win_lo:.1f}–{win_hi:.1f}°',
                      bold=True))
    parts.append(text(585, 286, f'({best_cnt} presentations)'))
    parts.append(text(585, 330, 'Default configuration of the generator seqgen', 10.5,
                      color='#374151'))
    parts.append(text(585, 348, '(seed 20261113, 6 replies per item)', 10.5,
                      color='#374151'))
    parts.append(text(585, 366, 'drawn from actual data generated with it.', 10.5,
                      color='#374151'))
    parts.append(text(585, 384, 'Azimuth is converted from presentation time;', 10.5,
                      color='#374151'))
    parts.append(text(585, 402, 'the radius is schematic', 10.5,
                      color='#374151'))
    parts.append(text(585, 420, '(the data carries no distance information).', 10.5,
                      color='#374151'))
    parts.append('</svg>')
    with open(out_path, 'w', encoding='utf-8') as f:
        f.write('\n'.join(parts))
    print(f"points={n} quadrants={quad} window={win_lo:.1f}-{win_hi:.1f} "
          f"count={best_cnt} resp={n_resp} sweep={n_sweep}")


if __name__ == '__main__':
    main()
