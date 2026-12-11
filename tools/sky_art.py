#!/usr/bin/env python3
"""Céus do Relógio e do Clima em qualquer resolução (P4: 1280x720).

Mesmo estilo dos céus da S3 (480x320): gradiente do céu, sol/lua com halo, nuvens em
ruído fractal (fBm), três camadas de montanhas e, à noite, estrelas. Tudo procedural:
nada de fotos de terceiros. Gera JPEGs e um .c com o mesmo enum SkyId (sky_images.h).

Roda no Docker (pillow e numpy ficam no container, nada instalado no computador):
  ./tools/firmware.sh py tools/sky_art.py --size 1280x720 --keep --out esp32-p4/src/modules/clock/sky_images.c
  ./tools/firmware.sh py tools/sky_art.py --size 480x320 --s3 --keep --quality 86 --out esp32-s3/src/modules/clock/sky_images.c
  (--keep mantém os bytes dos céus que já estão no .c e só gera os que faltam; --redo <nome> refaz um)
  ./tools/firmware.sh py tools/sky_art.py --size 1280x720 --preview ceus.png   # folha para conferir
  (caminhos relativos à raiz do repositório: o container só enxerga a pasta do projeto)
"""
import argparse
import io
import math

import numpy as np
from PIL import Image, ImageFilter

NAMES = ["sky_day_clear", "sky_day_partly", "sky_overcast_day", "sky_rain", "sky_storm", "sky_fog",
         "sky_dawn", "sky_dusk", "sky_night_clear", "sky_night_partly", "sky_night_overcast"]
# Matriz de nuvens (limpo / ~20 % / ~50 % / 100 %) para dia, noite e nascer/pôr do sol, mais a
# garoa. Entram depois dos 11 originais, na mesma ordem do enum SkyId (shared/.../sky_pick.h).
EXTRA = ["sky_day_mostly", "sky_night_mostly", "sky_twilight_cloudy", "sky_twilight_overcast", "sky_drizzle",
         "sky_day_cloudy"]   # dia ~75 %: muitas nuvens, pequenos espaços azuis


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


def warp_fbm(w, h, seed, octaves=7, base=4.0, aspect=1.0, amount=0.08):
    """fBm with domain warping: billowy, less 'blobby' shapes."""
    n = fbm(w, h, seed, octaves, base, aspect)
    wx = (fbm(w, h, seed + 101, 4, base * 0.7, aspect) - 0.5) * amount * w
    wy = (fbm(w, h, seed + 202, 4, base * 0.7, aspect) - 0.5) * amount * h
    yy, xx = np.mgrid[0:h, 0:w]
    return n[np.clip((yy + wy).astype(int), 0, h - 1), np.clip((xx + wx).astype(int), 0, w - 1)]


def clouds(img, seed, cover, color, shade, opacity, top=0.0, bottom=0.78, stretch=2.2, soft=0.12,
           sun=None, rim=(255, 250, 235)):
    """Lit cumulus: density from warped fBm; the side away from the sun and the thick
    bottoms are shaded, thin edges facing the sun get a bright rim (silver lining)."""
    h, w, _ = img.shape
    n = warp_fbm(w, h, seed, octaves=7, base=4.0, aspect=(w / h) / stretch)
    thr = 1.0 - cover
    d = np.clip((n - thr) / soft, 0, 1)
    y = np.linspace(0, 1, h, dtype=np.float32)[:, None]
    d *= np.clip((bottom - y) / 0.12, 0, 1) * np.clip((y - top) / 0.05 + 1, 0, 1)
    thick = np.clip((n - thr) / 0.30, 0, 1)
    sx, sy = (sun if sun else (w * 0.5, -h))
    ang = math.atan2(sy - h * 0.4, sx - w * 0.5)
    k = int(h * 0.025)
    dx, dy = int(math.cos(ang) * k), int(math.sin(ang) * k)
    toward = np.roll(np.roll(thick, -dy, 0), -dx, 1)          # cloud between this point and the sun
    light = np.clip(1.0 - toward * 0.75 - thick * 0.25, 0, 1)
    under = np.clip((y * h - (np.argmax(d > 0.05, axis=0)[None, :])) / (h * 0.25), 0, 1) * 0.0
    col = np.array(shade, np.float32) + (np.array(color, np.float32) - np.array(shade, np.float32)) * light[..., None]
    edge = np.clip(d * (1 - d) * 4, 0, 1) * (1 - toward) * 0.55            # thin, lit edges
    col = col + (np.array(rim, np.float32) - col) * edge[..., None] * (0.6 if sun else 0.25)
    a = d * opacity
    img[:] = img * (1 - a[..., None]) + col * a[..., None]


def ridges(img, seed, layers, sun_x=0.5, sky_haze=None):
    """Mountains: ridged noise profile, slopes lit from the sun side, each range fading into
    the horizon colour (aerial perspective). layers: [(baseline 0..1, amplitude px, (r,g,b), haze 0..1)]."""
    h, w, _ = img.shape
    rng = np.random.default_rng(seed)
    yy = np.arange(h, dtype=np.float32)[:, None]
    hz = np.array(sky_haze if sky_haze else img[int(h * 0.7), w // 2], np.float32)
    for li, (base, amp, color, haze) in enumerate(layers):
        x = np.linspace(0, 1, w, dtype=np.float32)
        prof = np.zeros(w, np.float32)
        f, a0 = 0.9 + rng.random() * 0.6, 1.0
        for k in range(6):                             # ridged octaves: sharp peaks, round valleys
            ph = rng.random() * 6.28
            v = 1 - np.abs(np.sin(x * math.pi * f + ph))
            prof += (v ** 2) * a0
            f *= 2.1; a0 *= 0.42
        prof = (prof - prof.min()) / (prof.max() - prof.min() + 1e-6)
        prof = prof * amp * 1.6
        top = base * h - prof
        ker = np.hanning(max(5, w // 90)); ker /= ker.sum()
        slope = np.convolve(np.gradient(top), ker, mode="same")   # smoothed: no per-column stripes
        lit = np.clip(0.5 + slope * (1 if sun_x > 0.5 else -1) * 0.35, 0, 1)
        # 2D relief below the ridge: a height field whose x-gradient is lit like the slopes
        relief = fbm(w, h, int(rng.integers(1 << 30)), 6, 5, (w / h) * 1.6)
        gx = np.gradient(relief, axis=1) * w * 0.02
        sgn = 1 if sun_x > 0.5 else -1
        c = np.array(color, np.float32)
        depth = np.clip((yy - top[None, :]) / (h * 0.10), 0, 1)              # darker lower down
        near = np.exp(-depth * 4)[..., None]                                  # ridge-line slope near the top,
        shade2 = np.clip(0.5 - gx * sgn, 0, 1)[..., None]                    # 2D relief further down
        L = lit[None, :, None] * near + shade2 * (1 - near)
        col = c[None, None, :] * (0.78 + 0.40 * L) * (1 - 0.25 * depth[..., None])
        col = col + (hz - col) * (haze * (1 - depth[..., None] * 0.6))
        mask = np.clip(yy - top[None, :] + 1, 0, 1)
        img[:] = img * (1 - mask[..., None]) + col * mask[..., None]
        # mist band at the foot of the range
        fog = np.exp(-((yy - (base * h + amp * 0.3)) / (h * 0.03)) ** 2) * 0.22 * (1 - li * 0.25)
        img[:] = img * (1 - fog[..., None]) + hz * fog[..., None]


def stars(img, seed, count, max_y=0.7, bright=1.0, milky=False):
    h, w, _ = img.shape
    rng = np.random.default_rng(seed)
    if milky:                                          # soft diagonal band of the Milky Way
        yy, xx = np.mgrid[0:h, 0:w].astype(np.float32)
        dist = np.abs((yy - h * 0.55) - (xx - w * 0.5) * -0.45) / (h * 0.16)
        band = np.exp(-dist ** 2) * (0.4 + 0.6 * fbm(w, h, seed + 7, 6, 5, w / h)) * np.clip((max_y * h - yy) / (h * 0.2), 0, 1)
        img[:] = img + np.array([60, 66, 96], np.float32) * band[..., None] * 0.55
        count = int(count * 1.4)
    cols = [(255, 255, 255), (200, 215, 255), (255, 236, 205), (255, 210, 180)]
    for _ in range(count):
        x, y = rng.integers(0, w), int(h * max_y * rng.random() ** 1.2)
        b = (0.30 + 0.70 * rng.random() ** 2) * bright
        c = np.array(cols[rng.integers(0, 4)], np.float32)
        r = 0.6 + rng.random() ** 6 * 1.8
        x0, x1, y0, y1 = max(0, x - 3), min(w, x + 4), max(0, y - 3), min(h, y + 4)
        gy, gx = np.mgrid[y0:y1, x0:x1].astype(np.float32)
        a = np.clip(r + 0.5 - np.hypot(gx - x, gy - y), 0, 1) * b
        img[y0:y1, x0:x1] = img[y0:y1, x0:x1] * (1 - a[..., None]) + c * a[..., None]


def moon(img, cx, cy, r, glow_r):
    """Full moon with maria (dark seas) and a soft halo."""
    h, w, _ = img.shape
    glow(img, cx, cy, 0, glow_r, (210, 220, 245), core=0, halo=0.35)
    yy, xx = np.mgrid[0:h, 0:w].astype(np.float32)
    d = np.hypot(xx - cx, yy - cy)
    a = np.clip(r + 0.8 - d, 0, 1)
    tex = fbm(w, h, 77, 5, 9, w / h)
    shade = 0.80 + 0.2 * np.clip(1 - d / r, 0, 1) ** 0.5
    base = np.array([238, 236, 226], np.float32) * (shade * (0.82 + 0.18 * tex))[..., None]
    for mx, my, mr in ((-0.25, -0.2, 0.32), (0.2, 0.15, 0.28), (0.05, -0.35, 0.18)):
        m = np.clip(1 - np.hypot(xx - (cx + mx * r), yy - (cy + my * r)) / (mr * r), 0, 1) ** 0.7
        base = base * (1 - 0.22 * m[..., None])
    img[:] = img * (1 - a[..., None]) + base * a[..., None]


def sun(img, cx, cy, r, color=(255, 250, 232), halo=0.8, rays=True):
    """Sun with bloom: a wide warm glow, a tighter bright one and the disc."""
    h, w, _ = img.shape
    glow(img, cx, cy, 0, r * 9, (255, 236, 200), core=0, halo=halo * 0.45)
    glow(img, cx, cy, 0, r * 3.2, (255, 248, 225), core=0, halo=halo * 0.8)
    glow(img, cx, cy, r, r * 1.4, color, core=1.0, halo=0.9)


def sky(H, W, zenith, horizon, sun_xy=None, warm=(255, 220, 170), warm_amt=0.0):
    """Atmosphere: zenith -> horizon with a curved falloff, brighter towards the sun."""
    y = np.linspace(0, 1, H, dtype=np.float32)[:, None, None]
    t = np.clip(y / 0.72, 0, 1) ** 1.6
    img = np.array(zenith, np.float32) * (1 - t) + np.array(horizon, np.float32) * t
    img = np.repeat(img, W, 1)
    if sun_xy:
        yy, xx = np.mgrid[0:H, 0:W].astype(np.float32)
        d = np.hypot(xx - sun_xy[0], (yy - sun_xy[1]) * 1.4) / W
        k = np.exp(-(d / 0.35) ** 2) * warm_amt
        img = img + (np.array(warm, np.float32) - img) * k[..., None]
    return img


def blur(a, r):
    """Separable box blur x3 (~gaussian) on a float array."""
    r = max(1, int(r))
    for ax in (0, 1):
        for _ in range(3):
            c = np.cumsum(np.pad(a, [(r + 1, r) if i == ax else (0, 0) for i in range(2)], mode="edge"), axis=ax)
            a = (np.take(c, range(2 * r + 1, c.shape[ax]), ax) - np.take(c, range(0, c.shape[ax] - 2 * r - 1), ax)) / (2 * r + 1)
    return a


def puffs(img, seed, cover, top, bottom, scale, lit, shade, opacity=1.0, sun=None, flat=2.0,
          soft=0.10, rim=(255, 252, 240), ambient=0.35):
    """Volumetric-looking cumulus (Apple Weather style): billowy density, light marched
    from the sun through a blurred density field, darker flat bases, bright thin edges."""
    h, w, _ = img.shape
    n = warp_fbm(w, h, seed, octaves=7, base=2.2 * scale, aspect=(w / h) / flat, amount=0.12)
    n = n + (fbm(w, h, seed + 555, 4, 14 * scale, (w / h) / flat) - 0.5) * 0.09   # wispy, eroded edges
    y = np.linspace(0, 1, h, dtype=np.float32)[:, None]
    band = np.clip((y - top) / 0.10, 0, 1) * np.clip((bottom - y) / 0.10, 0, 1)
    dens = np.clip((n - (1 - cover)) / 0.28, 0, 1) * band
    d = np.clip((n - (1 - cover)) / soft, 0, 1) * band
    D = blur(dens, h * 0.012)
    sx, sy = sun if sun else (w * 0.5, -h * 2)
    occ = np.zeros_like(D)
    for k in range(1, 7):                              # march toward the light
        t = k * h * 0.018
        ang = math.atan2(sy - h * 0.4, sx - w * 0.5)
        occ += np.roll(np.roll(D, -int(math.sin(ang) * t), 0), -int(math.cos(ang) * t), 1)
    light = np.exp(-occ * 0.55)
    base_dark = np.clip(blur(np.roll(dens, -int(h * 0.03), 0) - dens, h * 0.01) * 1.6, 0, 1)
    light = np.clip(light * (1 - 0.45 * base_dark), 0, 1)
    light = ambient + (1 - ambient) * light
    L, S = np.array(lit, np.float32), np.array(shade, np.float32)
    col = S + (L - S) * light[..., None]
    edge = np.clip((1 - dens) * d * 2.2, 0, 1) * light * (0.9 if sun else 0.3)
    col = col + (np.array(rim, np.float32) - col) * edge[..., None]
    a = d * opacity
    img[:] = img * (1 - a[..., None]) + col * a[..., None]


def virga(img, seed, color, opacity, top=0.35):
    """Light rain falling from the cloud base: soft, slightly slanted grey streaks that
    fade out towards the horizon (drizzle)."""
    h, w, _ = img.shape
    n = fbm(w, h, seed, 3, 3, (w / h) * 3.5)                    # tall soft cells -> rain shafts
    yy, xx = np.mgrid[0:h, 0:w]
    n = n[yy, np.clip((xx + (yy * 0.12)).astype(int), 0, w - 1)]  # wind slant
    n = blur(n, w * 0.006)
    y = np.linspace(0, 1, h, dtype=np.float32)[:, None]
    fade = np.clip((y - top) / 0.15, 0, 1) * np.clip((1.05 - y) / 0.45, 0, 1)
    a = np.clip((n - 0.40) / 0.45, 0, 1) * fade * opacity
    img[:] = img * (1 - a[..., None]) + np.array(color, np.float32) * a[..., None]


def make(name, W, H):
    """No landscape: deep gradient sky, soft bloom and big lit clouds in depth layers
    (small flat far clouds near the horizon, large ones near the top)."""
    s = H / 320.0
    sx, sy = W * 0.80, H * 0.14
    if name == "sky_day_clear":
        img = vgrad(H, W, [(0, (14, 78, 196)), (0.55, (52, 132, 226)), (1, (128, 186, 240))])
        sun(img, sx, sy, 13 * s, halo=0.9)
        puffs(img, 21, 0.32, 0.58, 1.05, 3.0, (250, 252, 255), (150, 176, 214), 0.85, (sx, sy), flat=3.5)
    elif name == "sky_day_partly":
        img = vgrad(H, W, [(0, (20, 88, 200)), (0.6, (62, 142, 228)), (1, (140, 192, 238))])
        sun(img, sx, sy, 13 * s, halo=0.8)
        puffs(img, 22, 0.35, 0.55, 1.05, 3.2, (236, 242, 250), (140, 164, 200), 0.9, (sx, sy), flat=3.0)
        puffs(img, 2, 0.48, -0.1, 0.75, 1.3, (255, 255, 255), (126, 148, 186), 1.0, (sx, sy), flat=1.6)
    elif name == "sky_overcast_day":
        img = vgrad(H, W, [(0, (104, 116, 134)), (1, (168, 178, 190))])
        puffs(img, 33, 0.7, -0.2, 1.2, 0.8, (186, 192, 202), (120, 128, 140), 0.7, None, flat=6.0, soft=0.5, ambient=0.6)
        puffs(img, 3, 0.62, -0.2, 1.2, 1.6, (214, 220, 228), (96, 104, 118), 1.0, (W * 0.5, -H), flat=2.2, soft=0.2, ambient=0.35)
    elif name == "sky_rain":
        img = vgrad(H, W, [(0, (58, 66, 80)), (1, (112, 122, 136))])
        puffs(img, 44, 0.7, -0.2, 1.2, 0.8, (110, 118, 132), (56, 62, 74), 0.7, None, flat=6.0, soft=0.5, ambient=0.6)
        puffs(img, 4, 0.65, -0.2, 1.2, 1.5, (140, 148, 162), (40, 46, 58), 1.0, (W * 0.5, -H), flat=2.0, soft=0.22, ambient=0.3)
    elif name == "sky_storm":
        img = vgrad(H, W, [(0, (18, 20, 30)), (1, (58, 62, 80))])
        puffs(img, 6, 0.9, -0.2, 1.2, 1.4, (116, 122, 148), (12, 13, 20), 1.0, (W * 0.3, -H), flat=1.8,
              soft=0.2, rim=(170, 180, 220), ambient=0.25)
    elif name == "sky_fog":
        img = vgrad(H, W, [(0, (164, 172, 182)), (1, (214, 218, 222))])
        puffs(img, 7, 0.9, 0.2, 1.3, 1.2, (232, 234, 236), (190, 194, 200), 0.65, None, flat=4.0, soft=0.7, ambient=0.7)
    elif name == "sky_dawn":
        dx, dy = W * 0.55, H * 0.92
        img = vgrad(H, W, [(0, (40, 62, 132)), (0.45, (150, 128, 170)), (0.8, (246, 166, 130)), (1, (255, 206, 150))])
        sun(img, dx, dy, 18 * s, (255, 236, 190), halo=1.0)
        puffs(img, 8, 0.30, 0.15, 0.75, 2.4, (255, 196, 160), (128, 92, 136), 0.85, (dx, dy), flat=4.0, rim=(255, 230, 190))
    elif name == "sky_dusk":
        dx, dy = W * 0.62, H * 0.95
        img = vgrad(H, W, [(0, (16, 22, 70)), (0.45, (92, 62, 130)), (0.8, (226, 116, 110)), (1, (255, 168, 110))])
        stars(img, 10, int(50 * s), max_y=0.28, bright=0.5)
        sun(img, dx, dy, 16 * s, (255, 210, 160), halo=0.9)
        puffs(img, 9, 0.28, 0.2, 0.8, 2.4, (250, 150, 150), (84, 52, 104), 0.85, (dx, dy), flat=4.0, rim=(255, 200, 160))
    elif name == "sky_night_clear":
        img = vgrad(H, W, [(0, (3, 7, 24)), (0.6, (12, 24, 60)), (1, (30, 50, 96))])
        stars(img, 11, int(420 * s), max_y=0.95, milky=True)
        moon(img, W * 0.78, H * 0.18, 11 * s, 80 * s)
    elif name == "sky_night_partly":
        img = vgrad(H, W, [(0, (6, 10, 32)), (0.6, (18, 30, 70)), (1, (36, 54, 100))])
        stars(img, 13, int(260 * s), max_y=0.95)
        mx, my = W * 0.80, H * 0.18
        moon(img, mx, my, 11 * s, 80 * s)
        puffs(img, 14, 0.40, 0.05, 1.05, 1.1, (70, 82, 116), (16, 22, 42), 0.78, (mx, my), flat=3.0,
              soft=0.28, rim=(140, 152, 190), ambient=0.45)   # dark, soft, faint moonlit edges
    elif name == "sky_day_mostly":                     # código 1: azul com poucas nuvens pequenas e esparsas
        img = vgrad(H, W, [(0, (16, 82, 198)), (0.55, (56, 136, 228)), (1, (132, 188, 240))])
        sun(img, sx, sy, 13 * s, halo=0.9)
        puffs(img, 23, 0.30, 0.55, 1.05, 3.0, (248, 250, 255), (148, 172, 210), 0.85, (sx, sy), flat=3.5)
        puffs(img, 24, 0.22, 0.05, 0.55, 2.6, (255, 255, 255), (150, 170, 206), 0.9, (sx, sy), flat=2.4, soft=0.14)
    elif name == "sky_drizzle":                        # garoa / chuva fraca: cinza mais claro que a chuva, base enevoada
        img = vgrad(H, W, [(0, (76, 86, 102)), (1, (138, 148, 162))])
        puffs(img, 45, 0.7, -0.2, 1.2, 0.8, (136, 146, 160), (80, 88, 104), 0.7, None, flat=6.0, soft=0.5, ambient=0.6)
        puffs(img, 46, 0.62, -0.2, 0.75, 1.5, (170, 178, 192), (66, 74, 90), 1.0, (W * 0.5, -H), flat=2.2, soft=0.22, ambient=0.35)
        virga(img, 48, (104, 114, 130), 0.45, top=0.40)
        puffs(img, 47, 0.9, 0.62, 1.3, 1.2, (164, 172, 184), (140, 148, 160), 0.45, None, flat=5.0, soft=0.7, ambient=0.7)
    elif name == "sky_twilight_cloudy":                # nascer/pôr do sol com nuvens: nuvens grandes acesas por baixo
        dx, dy = W * 0.58, H * 0.93
        img = vgrad(H, W, [(0, (28, 36, 96)), (0.4, (118, 84, 148)), (0.75, (236, 132, 112)), (1, (255, 186, 120))])
        sun(img, dx, dy, 17 * s, (255, 222, 170), halo=1.0)
        puffs(img, 19, 0.50, -0.1, 0.82, 1.6, (255, 170, 130), (74, 48, 98), 0.95, (dx, dy), flat=2.6,
              soft=0.16, rim=(255, 214, 160), ambient=0.30)
        puffs(img, 27, 0.32, 0.45, 0.98, 2.6, (255, 196, 150), (130, 80, 120), 0.85, (dx, dy), flat=4.0, rim=(255, 226, 180))
    elif name == "sky_twilight_overcast":              # teto quase todo coberto, acendido por baixo pelo sol
        pad = W // 10; W2 = W + 2 * pad                 # wider canvas: puffs' light march wraps at the edges
        dx, dy = pad + W * 0.40, H * 0.97
        img = vgrad(H, W2, [(0, (40, 36, 62)), (0.5, (96, 70, 98)), (0.82, (222, 120, 92)), (1, (255, 178, 112))])
        sun(img, dx, dy, 16 * s, (255, 214, 160), halo=0.9)
        puffs(img, 56, 0.96, -0.2, 0.88, 1.0, (150, 98, 114), (58, 44, 68), 0.92, (dx, dy), flat=3.0,
              soft=0.35, rim=(240, 160, 130), ambient=0.45)          # textured deck
        puffs(img, 57, 0.70, -0.2, 0.86, 1.4, (240, 140, 104), (54, 42, 66), 1.0, (dx, dy), flat=2.6,
              soft=0.22, rim=(255, 190, 140), ambient=0.30)          # lit cumulus
        puffs(img, 59, 0.50, 0.45, 0.92, 2.2, (255, 164, 112), (120, 70, 92), 0.9, (dx, dy), flat=4.0,
              soft=0.18, rim=(255, 210, 160), ambient=0.35)          # warm undersides near the horizon
        img = np.ascontiguousarray(img[:, pad:pad + W])
    elif name == "sky_day_cloudy":                     # ~75 %: nuvens com volume, só pequenos espaços azuis
        pad = W // 10; W2 = W + 2 * pad
        sxx = sx + pad
        img = vgrad(H, W2, [(0, (24, 88, 192)), (0.6, (64, 134, 220)), (1, (136, 182, 232))])
        sun(img, sxx, sy, 13 * s, halo=0.7)
        puffs(img, 76, 0.68, -0.15, 1.15, 2.8, (250, 251, 255), (112, 126, 156), 1.0, (sxx, sy), flat=2.4,
              soft=0.10, ambient=0.35)
        puffs(img, 77, 0.58, 0.45, 1.15, 3.4, (242, 246, 252), (112, 126, 156), 0.95, (sxx, sy), flat=3.2,
              soft=0.10, ambient=0.35)
        img = np.ascontiguousarray(img[:, pad:pad + W])
    elif name == "sky_night_mostly":                   # noite com poucas nuvens pequenas
        img = vgrad(H, W, [(0, (4, 8, 28)), (0.6, (14, 26, 64)), (1, (32, 52, 98))])
        stars(img, 12, int(360 * s), max_y=0.95)
        mx, my = W * 0.80, H * 0.18
        moon(img, mx, my, 11 * s, 80 * s)
        puffs(img, 18, 0.24, 0.10, 1.05, 2.0, (78, 90, 124), (18, 24, 46), 0.75, (mx, my), flat=3.0,
              soft=0.20, rim=(150, 162, 200), ambient=0.45)
    else:                                              # sky_night_overcast
        img = vgrad(H, W, [(0, (12, 14, 22)), (1, (34, 38, 52))])
        puffs(img, 55, 0.8, -0.2, 1.2, 0.8, (40, 44, 58), (18, 20, 28), 0.8, None, flat=6.0, soft=0.5, ambient=0.6)
        puffs(img, 15, 0.55, -0.2, 1.2, 1.2, (52, 58, 78), (14, 16, 24), 0.75, (W * 0.7, -H), flat=3.0,
              soft=0.3, rim=(84, 92, 120), ambient=0.45)
    y = np.linspace(0, 1, H, dtype=np.float32)[:, None, None]
    hz = np.exp(-((1 - y) / 0.22) ** 2) * (0.10 if name.startswith('sky_night') else 0.16)   # horizon haze
    img = img + (255 - img) * hz
    grain = (np.random.default_rng(99).random((H, W, 1)).astype(np.float32) - 0.5) * 3.0
    return Image.fromarray(np.clip(img + grain, 0, 255).astype(np.uint8))


# S3: every sky has the same three ranges of mountains, only tinted for the scene. New skies
# take the mountains (pixels below the far ridge line) from the closest original photo.
S3_MOUNTAINS_FROM = {"sky_day_mostly": "sky_day_partly", "sky_night_mostly": "sky_night_partly",
                     "sky_twilight_cloudy": "sky_dusk", "sky_twilight_overcast": "sky_dusk",
                     "sky_drizzle": "sky_overcast_day", "sky_day_cloudy": "sky_day_partly"}


def s3_ridge_line(photos):
    """Far ridge line of the S3 mountains (same in every original photo): per photo, the
    first clear step down in brightness in each column; the median over the photos, then
    a running median along x, removes clouds and noise."""
    H, W, _ = photos[0].shape
    tops = []
    for p in photos:
        L = p.mean(2)
        d = L[1:] - L[:-1]
        t = np.full(W, H - 1, np.int32)
        y0 = int(H * 0.64)
        for x in range(W):
            hit = np.nonzero(d[y0:, x] < -6)[0]
            if len(hit): t[x] = y0 + 1 + hit[0]
        tops.append(t)
    top = np.median(np.array(tops), 0)
    pad = np.pad(top, 2, mode="edge")
    return np.median(np.lib.stride_tricks.sliding_window_view(pad, 5), 1)


def s3_mountains(img, ref, top):
    """Copy the mountains of `ref` (an original S3 photo) below the ridge line onto img."""
    H, W, _ = img.shape
    yy = np.arange(H)[:, None]
    a = np.clip(yy - top[None, :] + 0.3, 0, 1)[..., None]   # from just below the edge: no light outline
    img[:] = img * (1 - a) + ref * a


def read_c(path):
    """name -> JPEG bytes of an existing sky_images.c (kept byte for byte)."""
    import re
    try:
        t = open(path).read()
    except OSError:
        return {}
    return {n: bytes(int(x, 16) for x in re.findall(r"0x([0-9a-fA-F]{2})", body))
            for n, body in re.findall(r"static const uint8_t (\w+)\[\d+\] = \{(.*?)\};", t, re.S)}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--size", default="1280x720")
    ap.add_argument("--out", help=".c file (JPEG arrays + kSkyImages)")
    ap.add_argument("--preview", help="contact sheet PNG")
    ap.add_argument("--quality", type=int, default=90)
    ap.add_argument("--s3", action="store_true", help="estilo do S3: montanhas em silhueta")
    ap.add_argument("--keep", action="store_true", help="mantém os bytes dos céus que já estão em --out")
    ap.add_argument("--redo", action="append", default=[], help="com --keep: gera de novo este céu (repetível)")
    a = ap.parse_args()
    W, H = map(int, a.size.split("x"))
    names = NAMES + EXTRA
    old = read_c(a.out) if a.keep and a.out else {}
    redo = {n: old.pop(n) for n in a.redo if n in old}         # regenerated, not kept
    imgs = {}
    for n in names:
        if n in old:
            imgs[n] = Image.open(io.BytesIO(old[n])).convert("RGB")
            continue
        im = make(n, W, H)
        if a.s3:
            arr = np.asarray(im, np.float32).copy()
            pic = lambda k: np.asarray(Image.open(io.BytesIO(old[k])).convert("RGB"), np.float32)
            if "ridge" not in locals():
                ridge = s3_ridge_line([pic(k) for k in ("sky_day_clear", "sky_dusk", "sky_overcast_day")])   # smooth skies
            s3_mountains(arr, pic(S3_MOUNTAINS_FROM[n]), ridge)
            im = Image.fromarray(np.clip(arr, 0, 255).astype(np.uint8))
        imgs[n] = im
    if a.preview:
        tw, th = W // 4, H // 4
        sheet = Image.new("RGB", (tw * 4, th * ((len(names) + 3) // 4)))
        for i, n in enumerate(names):
            sheet.paste(imgs[n].resize((tw, th)), ((i % 4) * tw, (i // 4) * th))
        sheet.save(a.preview)
    if a.out:
        style = ("montanhas copiadas dos céus originais do S3" if a.s3 else "atmosfera, nuvens volumétricas, sem paisagem")
        parts = [f"// Céus pré-renderizados {W}x{H} (JPEG, decodificados sob demanda na PSRAM).\n"
                 f"// Gerado por tools/sky_art.py (procedural: {style}).\n"
                 "#include <stdint.h>\n#include <stddef.h>\n#include \"modules/clock/sky_images.h\"\n"]
        total = 0
        for n in names:
            if n in old:
                b = old[n]
            else:
                buf = io.BytesIO()
                imgs[n].save(buf, "JPEG", quality=a.quality, optimize=True, subsampling=0)
                b = buf.getvalue()
            total += len(b)
            rows = ",\n  ".join(",".join(f"0x{x:02x}" for x in b[i:i + 24]) for i in range(0, len(b), 24))
            parts.append(f"\nstatic const uint8_t {n}[{len(b)}] = {{\n  {rows}\n}};\n")
        parts.append("\nconst SkyImage kSkyImages[SKY_COUNT] = {\n" +
                     "".join(f"  {{{n}, sizeof {n}}},\n" for n in names) + "};\n")
        open(a.out, "w").write("".join(parts))
        print(f"{a.out}: {len(names)} céus, {total // 1024} KB")


if __name__ == "__main__":
    main()
