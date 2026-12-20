# make_banner.py - makes the DJ Bot's banner (djbot_banner.jpg, 1980 x 720) from the WAKANDA flag picture (djbot_flag.jpg: the
# red, black and green flag with the panther badge, WAKANDA under it, on black), and its icon (djbot.ico) from the panther
# emblem in the DJ picture (djbot_art.jpg).
# Run from Desktop/PaltalkDJBot:  python djbot/make_banner.py
#
# The banner fills the window's whole width: the flag runs from edge to edge
# across the top - its stripes carried on with the picture's own worn stripes, the panther badge in the middle exactly as drawn -
# and WAKANDA sits under it on black, as in the picture. Nothing is stretched. 1980 x 720 = 660 x 240 in the window at 100 %,
# three times over (sharp on a 150 % screen and at any Window size).
from PIL import Image, ImageDraw, ImageEnhance
import os

HERE = os.path.dirname(os.path.abspath(__file__))
W, H = 1980, 720

# --- the banner (places in the 500 x 500 picture)
src = Image.open(os.path.join(HERE, "djbot_flag.jpg")).convert("RGB")
if src.size != (500, 500):
    src = src.resize((500, 500), Image.LANCZOS)
FLAG = (25, 87, 473, 311)                # the flag: green, red, green stripes
TEXT = (33, 323, 457, 447)               # WAKANDA
L_END, R_START = 165, 330                # the plain stripes end / start again either side of the panther badge
FADE = 18                                # (the soft join between two stretches of stripe)


def blend_into(base, piece, x, fade, both_sides=False):
    """Pastes piece into base at x, its first `fade` columns (and its last, with both_sides) blended into what is there."""
    h = piece.height
    for k in range(piece.width):
        a = min(1.0, (k + 1) / (fade + 1))
        if both_sides:
            a = min(a, (piece.width - k) / (fade + 1))
        if not 0 <= x + k < base.width:
            continue
        col = piece.crop((k, 0, k + 1, h))
        if a < 1.0:
            col = Image.blend(base.crop((x + k, 0, x + k + 1, h)), col, a)
        base.paste(col, (x + k, 0))


def wide_flag(width):
    """The flag made `width` wide (in the picture's pixels): the badge in the middle, the stripes running on in the picture's
    own plain stretches of stripe (left and right of the badge, taken in turn, each softly joined to the next)."""
    fx0, fy0, fx1, fy1 = FLAG
    h = fy1 - fy0
    mid = src.crop((L_END, fy0, R_START, fy1))
    pieces = [src.crop((fx0 + 3, fy0, L_END, fy1)), src.crop((R_START, fy0, fx1 - 3, fy1))]   # (+3: past the frayed edge)
    flag = Image.new("RGB", (width, h))
    x, i = 0, 0
    while x < width:
        blend_into(flag, pieces[i % 2], x, FADE if x else 0)
        x += pieces[i % 2].width - FADE
        i += 1
    blend_into(flag, mid, (width - mid.width) // 2, FADE, both_sides=True)
    return flag


s = H / (224 + 14 + 124 + 16)            # flag, gap, WAKANDA, room under it: the banner's height
flag = wide_flag(round(W / s) + 2).resize((W, round(224 * s)), Image.LANCZOS)
word = src.crop(TEXT)
word = word.resize((round(word.width * s), round(word.height * s)), Image.LANCZOS)
banner = Image.new("RGB", (W, H), (0, 0, 0))
banner.paste(flag, (0, 0))
banner.paste(word, ((W - word.width) // 2, flag.height + round(14 * s)))
banner.save(os.path.join(HERE, "djbot_banner.jpg"), quality=92, subsampling=0, optimize=True)

# --- the icon: the panther emblem (the round badge on the flag in the DJ picture), with a thin gold ring
art = Image.open(os.path.join(HERE, "djbot_art.jpg")).convert("RGB")
cx, cy, r = 514, 216, 114                                    # (in the 1024 x 1024 picture)
emblem = art.crop((cx - r, cy - r, cx + r, cy + r)).resize((512, 512), Image.LANCZOS)
emblem = ImageEnhance.Contrast(emblem).enhance(1.15)
mask = Image.new("L", (512, 512), 0)
ImageDraw.Draw(mask).ellipse((10, 10, 502, 502), fill=255)
icon = Image.new("RGBA", (512, 512), (0, 0, 0, 0))
icon.paste(emblem, (0, 0), mask)
ring = ImageDraw.Draw(icon)
ring.ellipse((6, 6, 506, 506), outline=(250, 200, 60, 255), width=14)
icon.save(os.path.join(HERE, "djbot.ico"), sizes=[(16, 16), (20, 20), (24, 24), (32, 32), (40, 40), (48, 48), (64, 64), (128, 128), (256, 256)])
icon.resize((96, 96), Image.LANCZOS).save(os.path.join(HERE, "djbot_mark.png"))       # (to look at)
print("banner", banner.size, "flag", flag.size, "WAKANDA", word.size, "icon done")
