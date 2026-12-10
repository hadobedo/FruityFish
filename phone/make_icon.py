#!/usr/bin/env python3
"""FruityMusic's icon: two red cherries on joined green stems (a pair of beamed eighth notes), a leaf, on a purple-to-
magenta gradient.
Writes icon.png (512 x 512). Our own drawing: no other app's artwork."""
import os
from PIL import Image, ImageDraw, ImageFilter

S = 512
def main(path):
    top, bot = (74, 36, 128), (206, 52, 128)
    im = Image.new('RGBA', (S, S))
    px = im.load()
    for y in range(S):
        for x in range(S):
            t = (x + y) / (2 * S - 2)
            px[x, y] = tuple(int(top[i] + (bot[i] - top[i]) * t) for i in range(3)) + (255,)
    k = 4; B = S * k   # drawn 4x, then scaled down (smooth edges)
    art = Image.new('RGBA', (B, B), (0, 0, 0, 0)); d = ImageDraw.Draw(art)
    w = (255, 255, 255, 255); stem = (122, 196, 84, 255); leaf = (92, 176, 72, 255); red = (226, 28, 52, 255)
    def P(x, y): return (int(x * k), int(y * k))
    # the stems (the notes' stems) and the beam, a leaf at the joint
    d.line([P(176, 352), P(196, 140)], fill=stem, width=22 * k)
    d.line([P(336, 322), P(356, 110)], fill=stem, width=22 * k)
    d.polygon([P(184, 128), P(364, 98), P(366, 136), P(186, 166)], fill=stem)
    d.polygon([P(356, 104), P(404, 52), P(456, 60), P(420, 108)], fill=leaf)
    d.line([P(362, 100), P(440, 66)], fill=(60, 140, 52, 255), width=5 * k)
    # the cherries (the note heads)
    for cx, cy in ((150, 372), (310, 342)):
        d.ellipse([P(cx - 62, cy - 56), P(cx + 62, cy + 56)], fill=red)
        d.ellipse([P(cx - 36, cy - 36), P(cx - 4, cy - 12)], fill=(255, 170, 180, 255))   # a shine
    art = art.resize((S, S), Image.LANCZOS)
    shadow = Image.new('RGBA', (S, S), (0, 0, 0, 0)); shadow.putalpha(art.getchannel('A').point(lambda a: a * 0.25))
    shadow = shadow.filter(ImageFilter.GaussianBlur(8))
    im.alpha_composite(shadow, (0, 6)); im.alpha_composite(art)
    im.save(path)

if __name__ == '__main__':
    main(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'icon.png'))
