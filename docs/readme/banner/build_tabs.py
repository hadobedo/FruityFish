"""docs/readme/tabs.jpg: the three phone pictures in one strip, on the banner's background."""
from pathlib import Path
from PIL import Image, ImageDraw

HERE = Path(__file__).resolve().parent
SRC = HERE.parent
W, GAP, R, BG = 1600, 28, 26, (30, 20, 31)
names = ['station.jpg', 'upnext.jpg', 'settings.jpg']
pw = (W - GAP * (len(names) + 1)) // len(names)
ims = [Image.open(SRC / n).convert('RGB') for n in names]
ph = round(ims[0].height * pw / ims[0].width)
out = Image.new('RGB', (W, ph + 2 * GAP), BG)
for i, im in enumerate(ims):
    im = im.resize((pw, ph), Image.LANCZOS)
    mask = Image.new('L', (pw * 4, ph * 4)); ImageDraw.Draw(mask).rounded_rectangle((0, 0, pw * 4 - 1, ph * 4 - 1), radius=R * 4, fill=255)
    out.paste(im, (GAP + i * (pw + GAP), GAP), mask.resize((pw, ph), Image.LANCZOS))
out.save(SRC / 'tabs.jpg', quality=88, optimize=True)
print(out.size)
