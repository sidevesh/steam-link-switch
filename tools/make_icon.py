#!/usr/bin/env python3
"""Generate icon.jpg (256x256, required size for NRO icons). Original artwork:
two interlocked rings (a "link") over a dark gradient, with a small game-controller silhouette."""
from PIL import Image, ImageDraw
import math, sys
S = 1024  # draw large, downsample for antialiasing
img = Image.new("RGB", (S, S))
px = img.load()
top, bot = (23, 37, 62), (11, 18, 33)
for y in range(S):
    t = y / (S - 1)
    c = tuple(int(top[i] + (bot[i] - top[i]) * t) for i in range(3))
    for x in range(S): px[x, y] = c
d = ImageDraw.Draw(img, "RGBA")
# soft glow
for r, a in ((430, 18), (380, 22), (330, 26)):
    d.ellipse([S/2 - r, S/2 - r - 40, S/2 + r, S/2 + r - 40], fill=(60, 140, 220, a))
# interlocked rings
w = 70
R = 190
cy = S/2 - 60
lx, rx = S/2 - 105, S/2 + 105
blue, light = (66, 165, 245, 255), (200, 230, 255, 255)
d.ellipse([lx - R, cy - R, lx + R, cy + R], outline=blue, width=w)
d.ellipse([rx - R, cy - R, rx + R, cy + R], outline=light, width=w)
# controller silhouette
gy = S - 270
d.rounded_rectangle([S/2 - 230, gy, S/2 + 230, gy + 150], radius=75, fill=(235, 242, 250, 255))
d.ellipse([S/2 - 290, gy + 20, S/2 - 150, gy + 190], fill=(235, 242, 250, 255))
d.ellipse([S/2 + 150, gy + 20, S/2 + 290, gy + 190], fill=(235, 242, 250, 255))
d.rectangle([S/2 - 170, gy + 62, S/2 - 100, gy + 82], fill=(30, 50, 80, 255))
d.rectangle([S/2 - 145, gy + 37, S/2 - 125, gy + 107], fill=(30, 50, 80, 255))
for cx, cyy in ((S/2 + 130, gy + 45), (S/2 + 190, gy + 85), (S/2 + 130, gy + 105), (S/2 + 70, gy + 85)):
    d.ellipse([cx - 17, cyy - 17, cx + 17, cyy + 17], fill=(30, 50, 80, 255))
img.resize((256, 256), Image.LANCZOS).save(sys.argv[1] if len(sys.argv) > 1 else "icon.jpg", quality=92)
