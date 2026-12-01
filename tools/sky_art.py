#!/usr/bin/env python3
"""Céus do Relógio e do Clima em qualquer resolução (P4: 1280x720).

Mesmo estilo dos céus da S3 (480x320): gradiente do céu, sol/lua com halo, nuvens em
ruído fractal (fBm), três camadas de montanhas e, à noite, estrelas. Tudo procedural:
nada de fotos de terceiros. Gera JPEGs e um .c com o mesmo enum SkyId (sky_images.h).

  pip install numpy pillow
  python3 tools/sky_art.py --size 1280x720 --out esp32-p4/src/modules/clock/sky_images.c
  python3 tools/sky_art.py --size 1280x720 --preview /tmp/ceus.png   # folha para conferir
"""
import argparse
import io
import math

import numpy as np
from PIL import Image, ImageFilter

NAMES = ["sky_day_clear", "sky_day_partly", "sky_overcast_day", "sky_rain", "sky_storm", "sky_fog",
         "sky_dawn", "sky_dusk", "sky_night_clear", "sky_night_partly", "sky_night_overcast"]


def fbm(w, h, seed, octaves=6, base=3.0, aspect=1.0):
    """Fractal value noise in [0,1], smooth (bicubic upsampling of random grids)."""
    rng = np.random.default_rng(seed)
    out = np.zeros((h, w), np.float32)
    amp, tot = 1.0, 0.0
    for o in range(octaves):
        gx = max(2, int(base * aspect * 2 ** o)) + 1
        gy = max(2, int(base * 2 ** o)) + 1
        g = rng.random((gy, gx)).astype(np.float32)
        layer = np.asarray(Image.fromarray((g * 255).astype(np.uint8)).resize((w, h), Image.BICUBIC), np.float32) / 255
        out += layer * amp
        tot += amp
        amp *= 0.52
    out /= tot
    return (out - out.min()) / (out.max() - out.min() + 1e-6)


def vgrad(h, w, stops):
    """Vertical gradient from (pos 0..1, (r,g,b)) stops."""
    y = np.linspace(0, 1, h, dtype=np.float32)
    pos = [p for p, _ in stops]
    cols = np.array([c for _, c in stops], np.float32)
    img = np.stack([np.interp(y, pos, cols[:, k]) for k in range(3)], -1)
    return np.repeat(img[:, None, :], w, 1)


def glow(img, cx, cy, r_core, r_halo, color, core=1.0, halo=0.55):
    h, w, _ = img.shape
    yy, xx = np.mgrid[0:h, 0:w].astype(np.float32)
    d = np.hypot(xx - cx, yy - cy)
    c = np.array(color, np.float32)
    a_halo = halo * np.exp(-(d / r_halo) ** 2)
    a_core = core * np.clip((r_core + 1.5 - d) / 1.5, 0, 1)
    for a in (a_halo, a_core):
        img[:] = img * (1 - a[..., None]) + c * a[..., None]


def clouds(img, seed, cover, color, shade, opacity, top=0.0, bottom=0.78, stretch=2.2, soft=0.12):
    """Blend fBm clouds: cover 0 (none) .. 1 (overcast)."""
    h, w, _ = img.shape
    n = fbm(w, h, seed, octaves=7, base=4.0, aspect=(w / h) / stretch)   # wide, flat cloud shapes
    thr = 1.0 - cover
    a = np.clip((n - thr) / soft, 0, 1) * opacity
    y = np.linspace(0, 1, h, dtype=np.float32)[:, None]
    a *= np.clip((bottom - y) / 0.12, 0, 1) * np.clip((y - top) / 0.05 + 1, 0, 1)
    lit = np.clip((n - thr) / 0.35, 0, 1)[..., None]     # thicker = darker underside
    col = np.array(color, np.float32) * (1 - lit * 0.35) + np.array(shade, np.float32) * lit * 0.35
    img[:] = img * (1 - a[..., None]) + col * a[..., None]


def ridges(img, seed, layers):
    """Mountain silhouettes: [(baseline 0..1, amplitude px, (r,g,b), haze 0..1)], far to near."""
    h, w, _ = img.shape
    rng = np.random.default_rng(seed)
    yy = np.arange(h, dtype=np.float32)[:, None]
    for base, amp, color, haze in layers:
        x = np.linspace(0, 1, w, dtype=np.float32)
        prof = np.zeros(w, np.float32)
        for k in range(1, 7):                          # sum of sines with random phases = ridge line
            prof += np.sin(x * math.tau * (k * 1.7 + rng.random()) + rng.random() * 6.28) / (k ** 1.15)
        rough = fbm(w, 8, int(rng.integers(1 << 30)), octaves=5, base=6, aspect=30)[4] - 0.5
        prof = prof / np.abs(prof).max() * amp + rough * amp * 0.6
        top = base * h - prof
        a = np.clip(yy - top[None, :] + 1, 0, 1)
        col = np.array(color, np.float32)
        img[:] = img * (1 - a[..., None]) + col * a[..., None]


def stars(img, seed, count, max_y=0.7, bright=1.0):
    h, w, _ = img.shape
    rng = np.random.default_rng(seed)
    for _ in range(count):
        x, y = rng.integers(0, w), rng.integers(0, int(h * max_y))
        b = (0.45 + 0.55 * rng.random()) * bright
        r = 1 if rng.random() < 0.85 else 2
        img[max(0, y - r + 1):y + r, max(0, x - r + 1):x + r] = np.maximum(
            img[max(0, y - r + 1):y + r, max(0, x - r + 1):x + r], 255 * b)


def rain_streaks(img, seed, count, opa):
    h, w, _ = img.shape
    rng = np.random.default_rng(seed)
    over = np.zeros((h, w), np.float32)
    for _ in range(count):
        x, y, L = rng.integers(0, w), rng.integers(0, h), rng.integers(h // 40, h // 14)
        for t in range(L):
            yy, xx = y + t, x - t * 0.22
            if 0 <= yy < h and 0 <= int(xx) < w:
                over[yy, int(xx)] = 1
    img[:] = img * (1 - over[..., None] * opa) + 210 * over[..., None] * opa


def make(name, W, H):
    s = H / 320.0                                      # S3 reference height: sizes scale with it
    day_r = [(0.70, 18 * s, (120, 150, 160), 0), (0.78, 22 * s, (74, 104, 112), 0), (0.88, 18 * s, (38, 58, 62), 0)]
    grey_r = [(0.70, 18 * s, (150, 152, 156), 0), (0.78, 22 * s, (108, 110, 114), 0), (0.88, 18 * s, (58, 60, 64), 0)]
    dark_r = [(0.72, 18 * s, (54, 56, 64), 0), (0.80, 22 * s, (34, 36, 42), 0), (0.89, 18 * s, (16, 17, 22), 0)]
    night_r = [(0.72, 18 * s, (40, 48, 78), 0), (0.80, 22 * s, (24, 28, 50), 0), (0.89, 18 * s, (8, 10, 22), 0)]
    if name == "sky_day_clear":
        img = vgrad(H, W, [(0, (22, 74, 190)), (0.55, (70, 140, 225)), (0.75, (170, 205, 235)), (1, (170, 205, 235))])
        glow(img, W * 0.80, H * 0.14, 26 * s, 90 * s, (255, 252, 235), halo=0.75)
        ridges(img, 1, day_r)
    elif name == "sky_day_partly":
        img = vgrad(H, W, [(0, (30, 90, 200)), (0.6, (90, 155, 228)), (1, (170, 205, 235))])
        glow(img, W * 0.82, H * 0.14, 26 * s, 80 * s, (255, 252, 235), halo=0.7)
        clouds(img, 2, 0.58, (245, 246, 250), (150, 160, 178), 0.95)
        ridges(img, 1, day_r)
    elif name == "sky_overcast_day":
        img = vgrad(H, W, [(0, (150, 154, 160)), (1, (196, 198, 202))])
        clouds(img, 3, 0.95, (205, 207, 211), (120, 124, 130), 0.85, soft=0.5)
        ridges(img, 1, grey_r)
    elif name == "sky_rain":
        img = vgrad(H, W, [(0, (82, 86, 94)), (1, (128, 132, 138))])
        clouds(img, 4, 0.95, (120, 124, 130), (62, 66, 72), 0.85, soft=0.5)
        ridges(img, 1, [(b, a, tuple(int(c * 0.75) for c in col), z) for b, a, col, z in grey_r])
        rain_streaks(img, 5, int(1400 * s), 0.18)
    elif name == "sky_storm":
        img = vgrad(H, W, [(0, (30, 32, 38)), (1, (52, 54, 60))])
        clouds(img, 6, 0.75, (70, 72, 80), (24, 25, 30), 0.85, soft=0.3)
        ridges(img, 1, dark_r)
    elif name == "sky_fog":
        img = vgrad(H, W, [(0, (196, 198, 202)), (1, (225, 226, 228))])
        ridges(img, 1, [(0.72, 18 * s, (186, 188, 192), 0), (0.80, 22 * s, (166, 168, 172), 0), (0.89, 18 * s, (140, 142, 146), 0)])
        clouds(img, 7, 0.9, (226, 228, 230), (200, 202, 206), 0.55, top=0.4, bottom=1.1, soft=0.6)
    elif name == "sky_dawn":
        img = vgrad(H, W, [(0, (40, 50, 120)), (0.35, (150, 90, 140)), (0.62, (250, 140, 90)), (0.75, (255, 200, 120)), (1, (255, 200, 120))])
        glow(img, W * 0.55, H * 0.76, 30 * s, 120 * s, (255, 236, 170), halo=0.85)
        clouds(img, 8, 0.25, (255, 170, 140), (170, 90, 110), 0.55, bottom=0.45)
        ridges(img, 1, [(0.74, 18 * s, (120, 70, 80), 0), (0.81, 22 * s, (70, 40, 54), 0), (0.89, 18 * s, (30, 18, 26), 0)])
    elif name == "sky_dusk":
        img = vgrad(H, W, [(0, (22, 26, 80)), (0.45, (74, 54, 130)), (0.72, (210, 100, 110)), (1, (240, 130, 110))])
        glow(img, W * 0.62, H * 0.80, 18 * s, 110 * s, (255, 150, 120), core=0, halo=0.6)
        clouds(img, 9, 0.2, (220, 130, 150), (110, 60, 110), 0.6, bottom=0.5)
        stars(img, 10, int(60 * s), max_y=0.35, bright=0.7)
        ridges(img, 1, [(0.74, 18 * s, (90, 50, 80), 0), (0.81, 22 * s, (50, 30, 54), 0), (0.89, 18 * s, (20, 12, 24), 0)])
    elif name == "sky_night_clear":
        img = vgrad(H, W, [(0, (6, 10, 32)), (0.7, (22, 34, 78)), (1, (30, 44, 90))])
        stars(img, 11, int(420 * s), max_y=0.8)
        clouds(img, 12, 0.35, (60, 70, 110), (20, 24, 50), 0.35)        # milky haze
        glow(img, W * 0.78, H * 0.23, 13 * s, 60 * s, (245, 245, 238), halo=0.45)
        ridges(img, 1, night_r)
    elif name == "sky_night_partly":
        img = vgrad(H, W, [(0, (10, 14, 40)), (0.7, (34, 44, 90)), (1, (40, 52, 98))])
        stars(img, 13, int(250 * s), max_y=0.8)
        glow(img, W * 0.80, H * 0.23, 13 * s, 60 * s, (245, 245, 238), halo=0.45)
        clouds(img, 14, 0.5, (70, 78, 110), (20, 22, 40), 0.85)
        ridges(img, 1, night_r)
    else:                                              # sky_night_overcast
        img = vgrad(H, W, [(0, (20, 22, 28)), (1, (34, 36, 44))])
        clouds(img, 15, 0.9, (44, 46, 54), (18, 19, 24), 0.8, soft=0.4)
        ridges(img, 1, dark_r)
    im = Image.fromarray(np.clip(img, 0, 255).astype(np.uint8))
    return im.filter(ImageFilter.GaussianBlur(0.6 * s))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--size", default="1280x720")
    ap.add_argument("--out", help=".c file (JPEG arrays + kSkyImages)")
    ap.add_argument("--preview", help="contact sheet PNG")
    ap.add_argument("--quality", type=int, default=86)
    a = ap.parse_args()
    W, H = map(int, a.size.split("x"))
    imgs = {n: make(n, W, H) for n in NAMES}
    if a.preview:
        tw, th = W // 4, H // 4
        sheet = Image.new("RGB", (tw * 4, th * 3))
        for i, n in enumerate(NAMES):
            sheet.paste(imgs[n].resize((tw, th)), ((i % 4) * tw, (i // 4) * th))
        sheet.save(a.preview)
    if a.out:
        parts = [f"// Céus pré-renderizados {W}x{H} (JPEG, decodificados sob demanda na PSRAM).\n"
                 "// Gerado por tools/sky_art.py (procedural: gradiente + nuvens fBm + montanhas).\n"
                 "#include <stdint.h>\n#include <stddef.h>\n#include \"modules/clock/sky_images.h\"\n"]
        total = 0
        for n in NAMES:
            buf = io.BytesIO()
            imgs[n].save(buf, "JPEG", quality=a.quality, optimize=True, subsampling=0)
            b = buf.getvalue(); total += len(b)
            rows = ",\n  ".join(",".join(f"0x{x:02x}" for x in b[i:i + 24]) for i in range(0, len(b), 24))
            parts.append(f"\nstatic const uint8_t {n}[{len(b)}] = {{\n  {rows}\n}};\n")
        parts.append("\nconst SkyImage kSkyImages[SKY_COUNT] = {\n" +
                     "".join(f"  {{{n}, sizeof {n}}},\n" for n in NAMES) + "};\n")
        open(a.out, "w").write("".join(parts))
        print(f"{a.out}: {len(NAMES)} céus, {total // 1024} KB")


if __name__ == "__main__":
    main()
