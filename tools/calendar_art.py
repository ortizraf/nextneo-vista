#!/usr/bin/env python3
"""Calendar art: one background (no cat) + 4 cat sprites drawn on top at runtime
(+ 2 pair sprites, two cats together, on the P4 only).

Inputs  (assets/calendar/):  background_source.jpg (944x1120), cats/<name>.png (RGBA cutouts)
Outputs:
  esp32-s3/src/modules/calendar/calendar_art.c   3.5" (480x320): background JPEG + per cat a
                                                  JPEG sprite and a 4-bit RLE alpha mask
  esp32-p4/src/modules/calendar/calendar_art.c   5" landscape (1280x720), same format
  assets/calendar/out/<WxH>/background.jpg, <cat>.png   5" sets (720x1280 and 1280x720)
Run in Docker (Pillow + numpy live in the container):  ./tools/firmware.sh py tools/calendar_art.py
"""
import io
import numpy as np, os, sys
from PIL import Image, ImageEnhance, ImageFilter

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
A = os.path.join(ROOT, "assets", "calendar")
CATS = ["frajola", "tricolor", "laranja", "cinza"]          # CalendarCat order
# Cat placement on the 944x1120 source: height, centre x, bottom y (sits on the stump).
CAT_H, CAT_CX, CAT_BOTTOM = 450, 294, 812           # 294: ~10 px further left on 3.5"
# Pairs (P4 only, after the 4 cats in CalendarCat sprite order): two smaller cats side by
# side on the stump, left of the month card; the right one mirrored so they face each other
# a little, drawn first (the left one overlaps it).
PAIRS = [("frajola", "tricolor"), ("laranja", "cinza")]
PAIR_H, PAIR_CX = 380, (168, 334)                    # source px: height of each cat, centres x
PAIR_SIZES = {(1280, 720)}
# Crop of the source for each screen size (left, top, right, bottom).
CROPS = {(480, 320): (100, 320, 944, 883), (720, 1280): (157, 0, 787, 1120), (1280, 720): (0, 300, 944, 831)}

# Seams of the patches left where the cat was painted out of the source (source pixels):
# ("v", x, y0, y1) = vertical line between columns x-1|x; ("h", y, x0, x1) likewise.
SEAMS = [("v", 450, 360, 840), ("v", 183, 505, 780), ("v", 276, 368, 520),
         ("h", 375, 270, 456), ("h", 515, 178, 282), ("h", 775, 178, 456)]
def heal_seams(img, seams=SEAMS, w=18):
    """Mirror cross-fade across each seam: both sides meet at a 50/50 mix and fade back to
    the original over w px, keeping the brush texture (a blur would leave a soft stripe)."""
    a = np.asarray(img, dtype=np.float32).copy(); src = a.copy()
    for kind, p, q0, q1 in seams:
        v = src if kind == "v" else src.transpose(1, 0, 2)
        o = a if kind == "v" else a.transpose(1, 0, 2)
        L = q1 - q0; taper = np.ones(L, np.float32); e = min(25, L // 3)
        taper[:e] = np.linspace(0, 1, e); taper[-e:] = np.linspace(1, 0, e)
        for t in range(w):
            al = 0.5 * (1 - t / w) * taper[:, None]
            lo, hi = p - 1 - t, p + t                     # pixel on each side, mirrored
            o[q0:q1, lo] = (1 - al) * v[q0:q1, lo] + al * v[q0:q1, p + t]
            o[q0:q1, hi] = (1 - al) * v[q0:q1, hi] + al * v[q0:q1, p - 1 - t]
    return Image.fromarray(np.clip(a, 0, 255).astype(np.uint8))

def finish(img, size):
    img = img.resize(size, Image.LANCZOS)
    img = ImageEnhance.Color(img).enhance(1.06)
    return img.filter(ImageFilter.UnsharpMask(radius=1, percent=45, threshold=1))

def sprite_for(cat, size, cat_h=CAT_H, cat_cx=CAT_CX, mirror=False):
    """Cat cutout scaled for this screen and its top-left position."""
    l, t, r, b = CROPS[size]
    k = size[0] / (r - l)
    c = Image.open(os.path.join(A, "cats", cat + ".png")).convert("RGBA")
    if mirror: c = c.transpose(Image.FLIP_LEFT_RIGHT)
    h = round(cat_h * k); w = round(c.size[0] * h / c.size[1])
    c = c.resize((w, h), Image.LANCZOS)
    c = blend_in(c, k)
    x = round((cat_cx - l) * k) - w // 2 - c.pad; y = round((CAT_BOTTOM - t) * k) - h - c.pad
    return c, x, y

def pair_sprite(left, right, size):
    """Two cats in one sprite: the right one (mirrored) behind, the left one in front."""
    back, bx, by = sprite_for(right, size, PAIR_H, PAIR_CX[1], mirror=True)
    front, fx, fy = sprite_for(left, size, PAIR_H, PAIR_CX[0])
    x0, y0 = min(bx, fx), min(by, fy)
    x1, y1 = max(bx + back.size[0], fx + front.size[0]), max(by + back.size[1], fy + front.size[1])
    out = Image.new("RGBA", (x1 - x0, y1 - y0), (8, 14, 34, 0))
    out.alpha_composite(back, (bx - x0, by - y0))
    out.alpha_composite(front, (fx - x0, fy - y0))
    return out, x0, y0

def sprites_for(size):
    """(name, sprite, x, y) in firmware order: the 4 cats, then the pairs where supported."""
    out = [(cat,) + sprite_for(cat, size) for cat in CATS]
    if size in PAIR_SIZES:
        out += [(f"{a}_{b}",) + pair_sprite(a, b, size) for a, b in PAIRS]
    return out

def blend_in(cat, k):
    """Make the cutout belong to the night painting: blue moonlight grade on the cat, a
    soft dark halo around it and a contact shadow on the stump under the paws."""
    rgb, a = cat.convert("RGB"), cat.split()[3]
    rgb = ImageEnhance.Contrast(rgb).enhance(1.22)            # as punchy as the painting
    rgb = ImageEnhance.Color(rgb).enhance(1.15)
    night = Image.new("RGB", rgb.size, (28, 52, 120))
    rgb = Image.blend(rgb, night, 0.05)                       # light moonlit cast only
    pad = max(4, round(18 * k))
    W, H = cat.size[0] + 2 * pad, cat.size[1] + 2 * pad
    halo = Image.new("L", (W, H), 0); halo.paste(a, (pad, pad))
    halo = halo.filter(ImageFilter.GaussianBlur(max(2, 8 * k))).point(lambda v: int(v * 0.55))
    shadow = Image.new("L", (W, H), 0)                        # contact shadow under the paws
    from PIL import ImageDraw
    ImageDraw.Draw(shadow).ellipse((pad + cat.size[0] * 0.05, pad + cat.size[1] * 0.93,
                                    pad + cat.size[0] * 0.98, pad + cat.size[1] * 1.03), fill=150)
    shadow = shadow.filter(ImageFilter.GaussianBlur(max(2, 10 * k)))
    dark = Image.eval(Image.merge("L", (halo,)), lambda v: v)
    dark = Image.fromarray if False else dark
    base_a = Image.new("L", (W, H), 0)
    base_a.paste(255, mask=None) if False else None
    out = Image.new("RGBA", (W, H), (8, 14, 34, 0))
    shade = Image.new("RGBA", (W, H), (8, 14, 34, 255))
    sa = Image.new("L", (W, H)); sa = Image.composite(halo, shadow, halo.point(lambda v: 255 if v > 0 else 0))
    sa = Image.eval(sa, lambda v: v)
    from PIL import ImageChops
    sa = ImageChops.lighter(halo, shadow)
    shade.putalpha(sa)
    out = Image.alpha_composite(out, shade)
    body = Image.new("RGBA", (W, H), (0, 0, 0, 0)); rgba = rgb.copy(); rgba.putalpha(a); body.paste(rgba, (pad, pad))
    out = Image.alpha_composite(out, body)
    out.pad = pad
    return out

def rle4(alpha):
    """Alpha (L image) -> bytes of (run, value4) pairs, run 1..255."""
    px = [v >> 4 for v in alpha.tobytes()]
    out, i = bytearray(), 0
    while i < len(px):
        v, n = px[i], 1
        while i + n < len(px) and px[i + n] == v and n < 255: n += 1
        out += bytes((n, v)); i += n
    return bytes(out)

def jpeg(img, q=88):
    b = io.BytesIO(); img.convert("RGB").save(b, "JPEG", quality=q); return b.getvalue()

def c_array(name, data):
    rows = ",\n".join(", ".join(f"0x{x:02x}" for x in data[i:i + 20]) for i in range(0, len(data), 20))
    return f"static const uint8_t {name}[{len(data)}] = {{\n{rows}\n}};\n"

def main():
    bg_src = heal_seams(Image.open(os.path.join(A, "background_source.jpg")).convert("RGB"))
    for size in CROPS:                                   # 5" (and 3.5") sets as plain files
        d = os.path.join(A, "out", f"{size[0]}x{size[1]}"); os.makedirs(d, exist_ok=True)
        finish(bg_src.crop(CROPS[size]), size).save(os.path.join(d, "background.jpg"), quality=88)
        for i, (cat, s, x, y) in enumerate(sprites_for(size)):
            s.save(os.path.join(d, f"{cat}.png"))
            prev = finish(bg_src.crop(CROPS[size]), size).convert("RGBA")
            vis = s.crop((max(0, -x), max(0, -y), s.size[0], s.size[1]))
            prev.alpha_composite(vis, (max(0, x), max(0, y)))
            prev.convert("RGB").save(os.path.join(d, f"preview_{cat}.jpg"), quality=85)
            with open(os.path.join(d, "placement.txt"), "a" if i else "w") as f:
                f.write(f"{cat} x={x} y={y} w={s.size[0]} h={s.size[1]}\n")
    # firmware data: 3.5" (S3) and 5" landscape (P4), same format (calendar_art.h)
    for size, board, label in [((480, 320), "esp32-s3", '3.5"'), ((1280, 720), "esp32-p4", '5"')]:
        bg = finish(bg_src.crop(CROPS[size]), size)
        out = ["// GENERATED by tools/calendar_art.py - do not edit.\n"
               f"// Calendar {label} ({size[0]}x{size[1]}): background without cat + one sprite per cat\n"
               "// (JPEG colours on a neutral fill + 4-bit RLE alpha), blended on the board.\n"
               "#include <stdint.h>\n#include <stddef.h>\n#include \"modules/calendar/calendar_art.h\"\n\n",
               c_array("kBg", jpeg(bg))]
        entries = []
        for cat, s, x, y in sprites_for(size):
            rgb = Image.new("RGB", s.size, (40, 60, 110)); rgb.paste(s, mask=s.split()[3])
            out.append(c_array(f"kCat_{cat}", jpeg(rgb, 90)))
            out.append(c_array(f"kAlpha_{cat}", rle4(s.split()[3])))
            entries.append(f"  {{kCat_{cat}, sizeof kCat_{cat}, kAlpha_{cat}, sizeof kAlpha_{cat}, {x}, {y}, {s.size[0]}, {s.size[1]}}},")
        out.append("\nconst uint8_t *const kCalendarBg = kBg;\nconst size_t kCalendarBgSize = sizeof kBg;\n")
        out.append("const CalendarSprite kCalendarSprites[CALENDAR_SPRITES] = {\n" + "\n".join(entries) + "\n};\n")
        path = os.path.join(ROOT, board, "src", "modules", "calendar", "calendar_art.c")
        os.makedirs(os.path.dirname(path), exist_ok=True)
        open(path, "w").write("".join(out))
        print("wrote", path, os.path.getsize(path), "bytes of C")

if __name__ == "__main__":
    sys.exit(main())
