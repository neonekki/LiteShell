"""Builds the wizard's pictures from the icon's mark (apps/litesnip/res/icon/make_icon.py), one file per display scale:
logo-*.png (top right of the questions) and finish-*.png (left of the last page).

    python make_images.py      (needs Pillow)
"""
import os
import sys
from PIL import Image, ImageDraw

here = os.path.dirname(os.path.abspath(__file__))
sys.path.append(os.path.join(here, "..", "..", "apps", "litesnip", "res", "icon"))
from make_icon import BIG_MARK, BOTTOM, S, TINT, TOP, WHITE, tile  # noqa: E402

# Inno Setup's picture areas at 100, 125, 150, 175, 200, 225 and 250 %
LOGO = (58, 77, 97, 116, 124, 143, 159)
FINISH = ((202, 386), (269, 515), (336, 643), (403, 772), (430, 824), (498, 953), (534, 1022))


def finish():
    w, h = 1070, 2048
    out = Image.new("RGB", (w, h))
    draw = ImageDraw.Draw(out)
    for y in range(h):
        draw.line((0, y, w, y), tuple(round(a + (b - a) * y / (h - 1)) for a, b in zip(TOP, BOTTOM)))
    for (box, r), color in zip(BIG_MARK, (WHITE, TINT)):
        draw.rounded_rectangle([v + (w - S) // 2 if i % 2 == 0 else v + (h - S) // 2 for i, v in enumerate(box)], r, color)
    return out


logo, picture = tile(BIG_MARK), finish()
for s in LOGO:
    logo.resize((s, s), Image.LANCZOS).save(os.path.join(here, f"logo-{s}.png"), optimize=True)
for size in FINISH:
    picture.resize(size, Image.LANCZOS).save(os.path.join(here, f"finish-{size[0]}.png"), optimize=True)
