#!/usr/bin/env python3
"""Draw docs/speedup.svg (no third-party modules needed).

Data: Raspberry Pi 3, short10.mp4 (1280x720, 302 frames, 10 s) shown on a
1920x1080 area.  Measured values are in eval/TEST-render-speed.md.
Run: python3 docs/make-speedup-chart.py
"""
# (label, convert ms/frame with 1 thread, with 2 threads, frames shown with 1, with 2)
STAGES = [
    ("swscale",   94.35, 56.81, 100, 174),
    ("自前 初版", 58.38, 35.54, 170, 266),
    ("自前 2 版", 36.82, 19.72, 270, 302),
]
TOTAL_FRAMES = 302
LIMIT_MS = 1000.0 / 30       # time budget of one frame at 30 FPS

C1, C2, INK, GRID = "#9db4cc", "#1f5fa8", "#222", "#999"
W, H = 1280, 520
ROW0, ROWH = 130, 118
BAR = 38
LX0, LW = 230, 330           # left panel plot area (ms)
RX0, RW = 790, 400           # right panel plot area (frames)
MAXMS = 100.0

out = []
def t(x, y, s, size=24, anchor="start", weight="normal", fill=INK, halo=False):
    # halo: white outline so that a dashed line behind the text does not cut it
    h = ' stroke="#fff" stroke-width="6" paint-order="stroke"' if halo else ""
    out.append(f'<text x="{x}" y="{y}" font-size="{size}" text-anchor="{anchor}" '
               f'font-weight="{weight}" fill="{fill}"{h}>{s}</text>')

def ms(v):
    """one decimal, halves rounded up (94.35 -> 94.4)"""
    from decimal import Decimal, ROUND_HALF_UP
    return str(Decimal(str(v)).quantize(Decimal("0.1"), rounding=ROUND_HALF_UP))

out.append(f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {W} {H}" width="{W}" height="{H}" '
           f'font-family="Noto Sans CJK JP, IPAexGothic, sans-serif">')
out.append(f'<rect width="{W}" height="{H}" fill="#fff"/>')
t(LX0, 44, "変換時間 (ms / フレーム)  小さいほど良い", 26, weight="bold")
t(RX0 - 20, 44, f"表示フレーム数 (全 {TOTAL_FRAMES})  多いほど良い", 26, weight="bold")
t(LX0, 76, "Raspberry Pi 3、1280x720 → 1920x1080", 20, fill="#555")

# legend
out.append(f'<rect x="{LX0}" y="92" width="22" height="22" fill="{C1}"/>')
t(LX0 + 30, 110, "1 スレッド", 20)
out.append(f'<rect x="{LX0 + 150}" y="92" width="22" height="22" fill="{C2}"/>')
t(LX0 + 180, 110, "2 スレッド", 20)

# reference lines
xl = LX0 + LW * LIMIT_MS / MAXMS
out.append(f'<line x1="{xl:.1f}" y1="{ROW0 - 6}" x2="{xl:.1f}" y2="{ROW0 + ROWH * len(STAGES) - 14}" '
           f'stroke="#c0392b" stroke-width="2" stroke-dasharray="6 5"/>')
t(xl + 6, ROW0 + ROWH * len(STAGES) + 12, "33 ms = 30 FPS", 18, fill="#c0392b")
xr = RX0 + RW
out.append(f'<line x1="{xr}" y1="{ROW0 - 6}" x2="{xr}" y2="{ROW0 + ROWH * len(STAGES) - 14}" '
           f'stroke="#c0392b" stroke-width="2" stroke-dasharray="6 5"/>')
t(xr, ROW0 + ROWH * len(STAGES) + 12, "全フレーム", 18, anchor="end", fill="#c0392b")

for i, (label, m1, m2, f1, f2) in enumerate(STAGES):
    y = ROW0 + i * ROWH
    t(LX0 - 16, y + BAR + 14, label, 26, anchor="end", weight="bold" if i == len(STAGES) - 1 else "normal")
    for k, (m, f, col) in enumerate(((m1, f1, C1), (m2, f2, C2))):
        yy = y + k * (BAR + 8)
        wl = LW * m / MAXMS
        out.append(f'<rect x="{LX0}" y="{yy}" width="{wl:.1f}" height="{BAR}" fill="{col}"/>')
        t(LX0 + wl + 8, yy + BAR - 9, ms(m), 22, halo=True)
        wr = RW * f / TOTAL_FRAMES
        out.append(f'<rect x="{RX0}" y="{yy}" width="{wr:.1f}" height="{BAR}" fill="{col}"/>')
        t(RX0 + wr + 8 if f < TOTAL_FRAMES else RX0 + wr - 8, yy + BAR - 9, f"{f}",
          22, anchor="start" if f < TOTAL_FRAMES else "end",
          fill=INK if f < TOTAL_FRAMES else "#fff", halo=f < TOTAL_FRAMES)
out.append(f'<line x1="{LX0}" y1="{ROW0 - 6}" x2="{LX0}" y2="{ROW0 + ROWH * len(STAGES) - 14}" stroke="{GRID}"/>')
out.append(f'<line x1="{RX0}" y1="{ROW0 - 6}" x2="{RX0}" y2="{ROW0 + ROWH * len(STAGES) - 14}" stroke="{GRID}"/>')
out.append('</svg>')
open("docs/speedup.svg", "w", encoding="utf-8").write("\n".join(out) + "\n")
print("wrote docs/speedup.svg")
