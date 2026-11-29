#!/usr/bin/env python3
"""Generates the launcher box art / icons: original artwork only (a seaside scene with a
big scallop shell, pinwheel flowers and rolling hills). No game sprites, characters, logos or
screenshots."""
import math, glob, random
from PIL import Image, ImageDraw, ImageFont
fp = glob.glob('recomp-ui/assets/common/fonts/GunmanPixel.ttf')[0]
OUT = (40, 20, 60)

def lerp(a, b, t): return tuple(int(a[i] + (b[i] - a[i]) * t) for i in range(3))

def petals(d, cx, cy, r, col, ss):
    for k in range(4):
        a = k * math.pi / 2 + .4
        px, py = cx + math.cos(a) * r * .55, cy + math.sin(a) * r * .55
        d.ellipse([px - r * .5, py - r * .5, px + r * .5, py + r * .5], fill=col, outline=OUT, width=max(1, int(ss * 1.2)))
    d.ellipse([cx - r * .22, cy - r * .22, cx + r * .22, cy + r * .22], fill=(255, 230, 80), outline=OUT, width=max(1, int(ss)))

def shell(d, cx, cy, R, ss):
    w = max(2, int(ss * 2.4))
    # fan body
    body = [(cx - R * 1.05, cy + R * .55), (cx - R * .85, cy - R * .2)]
    pts = [(cx, cy + R * .95)]
    for i in range(0, 181, 6):
        a = math.radians(180 + i)
        pts.append((cx + math.cos(a) * R * 1.05, cy + R * .55 + math.sin(a) * R * 1.35))
    d.polygon(pts, fill=(250, 150, 60), outline=OUT, width=w)
    # ribs
    for i in range(-4, 5):
        a = math.radians(270 + i * 19)
        ex, ey = cx + math.cos(a) * R * 1.0, cy + R * .55 + math.sin(a) * R * 1.3
        d.line([(cx, cy + R * .95), (ex, ey)], fill=(200, 70, 40), width=max(1, int(ss * 1.6)))
    # glossy highlight
    d.ellipse([cx - R * .62, cy - R * .62, cx - R * .18, cy - R * .3], fill=(255, 225, 170))
    # hinge base
    d.rounded_rectangle([cx - R * .38, cy + R * .78, cx + R * .38, cy + R * 1.12], radius=int(R * .12), fill=(230, 110, 60), outline=OUT, width=w)

def art(W, H, ss=1.0, detail=True, seed=3):
    S = 4
    w, h = W * S, H * S
    im = Image.new("RGB", (w, h))
    px = im.load()
    for y in range(h):
        t = y / h
        c = lerp((70, 120, 235), (255, 240, 200), min(1, t / .62)) if t < .62 else lerp((90, 130, 235), (40, 60, 160), (t - .62) / .38)
        for x in range(w): px[x, y] = c
    d = ImageDraw.Draw(im)
    random.seed(seed)
    o = max(2, int(ss * S * 1.6))
    # sun
    d.ellipse([w * .07, h * .22 if H > W else h * .12, w * .07 + w * .2, (h * .22 if H > W else h * .12) + w * .2], fill=(255, 235, 130), outline=OUT, width=o)
    # clouds
    if detail:
        for cx, cy, sc in ((.62, .16, 1.0), (.3, .34, .7), (.85, .3, .6)):
            for dx, dy, r in ((-.07, 0, .05), (0, -.02, .07), (.07, 0, .05), (.02, .01, .06)):
                rr = r * w * sc
                d.ellipse([w * cx + dx * w * sc - rr, h * cy + dy * w * sc - rr * .7, w * cx + dx * w * sc + rr, h * cy + dy * w * sc + rr * .7], fill=(255, 255, 255))
    # sea
    sea_y = h * .6
    d.rectangle([0, sea_y, w, h], fill=(60, 100, 215))
    for i in range(9):
        yy = sea_y + (h - sea_y) * i / 9
        d.rectangle([0, yy, w, yy + (h - sea_y) / 18], fill=(70 + i * 3, 115 + i * 3, 225))
    # far island
    d.ellipse([w * .52, sea_y - h * .05, w * .98, sea_y + h * .06], fill=(80, 150, 120), outline=OUT, width=o)
    d.ellipse([w * .6, sea_y - h * .09, w * .8, sea_y + h * .03], fill=(110, 175, 130))
    # foreground hill with drippy underside
    hy = h * .74
    d.ellipse([-w * .25, hy, w * .85, h * 1.35], fill=(70, 200, 70), outline=OUT, width=o)
    d.ellipse([w * .35, hy + h * .07, w * 1.35, h * 1.4], fill=(45, 160, 60), outline=OUT, width=o)
    d.ellipse([-w * .25, hy + h * .1, w * .85, h * 1.35], fill=(70, 200, 70))
    d.ellipse([-w * .12, hy + h * .035, w * .72, hy + h * .16], fill=(130, 235, 90))
    # shell hero
    shell(d, w * .5, h * .76 - w * .27 * 1.12, w * .27, ss * S)
    if detail:
        petals(d, w * .17, h * .66, w * .075, (255, 90, 120), ss * S)
        petals(d, w * .84, h * .62, w * .06, (90, 170, 255), ss * S)
        petals(d, w * .76, h * .82, w * .07, (255, 140, 60), ss * S)
        for sx, sy in ((.2, .5), (.82, .45), (.1, .3)):
            d.ellipse([w * sx - w * .03, h * sy - w * .035, w * sx + w * .03, h * sy + w * .035], fill=(255, 205, 60), outline=OUT, width=max(1, o // 2))
    return im.resize((W, H), Image.LANCZOS)

box = art(270, 375, 1.0)
d = ImageDraw.Draw(box)
f = ImageFont.truetype(fp, 44); f2 = ImageFont.truetype(fp, 18)
d.text((137, 54), "PLOK", font=f, fill=(20, 20, 60), anchor="mm")
d.text((135, 52), "PLOK", font=f, fill=(255, 240, 200), anchor="mm")
d.text((135, 349), "RECOMP", font=f2, fill=(20, 20, 60), anchor="mm")
d.text((134, 348), "RECOMP", font=f2, fill=(255, 255, 255), anchor="mm")
box.save('launcher_assets/img/boxart.tga')
art(96, 96, .4, detail=False).save('launcher_assets/img/brand_game.tga')
ic = art(256, 256, 1.0)
ic.save('launcher_assets/icon/plok.png')
ic.save('launcher_assets/icon/plok.ico', sizes=[(16, 16), (32, 32), (64, 64), (128, 128), (256, 256)])
