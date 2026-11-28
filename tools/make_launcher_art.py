#!/usr/bin/env python3
"""Generates the launcher box art / icons: original abstract artwork only
(a spiral shell on hills). No game sprites, logos or screenshots."""
import math, glob
from PIL import Image, ImageDraw, ImageFont
fp = glob.glob('recomp-ui/assets/common/fonts/GunmanPixel.ttf')[0]
def art(W, H, s):
    im = Image.new("RGB", (W, H)); px = im.load()
    for y in range(H):
        for x in range(W):
            t = y / H; px[x, y] = (int(40+60*t), int(110+70*(1-t)), int(200-60*t))
    d = ImageDraw.Draw(im)
    d.ellipse([W*0.06, H*0.2, W*0.06+W*0.2, H*0.2+W*0.2], fill=(255, 226, 120))
    d.ellipse([-W*0.3, H*0.72, W*0.8, H*1.5], fill=(52, 170, 70))
    d.ellipse([W*0.3, H*0.80, W*1.4, H*1.6], fill=(36, 140, 60))
    cx, cy = W*0.5, H*0.52
    d.ellipse([cx-W*.3, cy-W*.3, cx+W*.3, cy+W*.3], fill=(240, 120, 60), outline=(120, 40, 20), width=max(2, int(s*3)))
    pts = []; t = 0.0
    while t < 4.5*math.pi:
        r = W*.27*t/(4.5*math.pi); pts.append((cx+r*math.cos(t), cy+r*math.sin(t)*.95)); t += .05
    d.line(pts, fill=(120, 40, 20), width=max(2, int(s*4)), joint="curve")
    return im
box = art(270, 375, 1); d = ImageDraw.Draw(box)
f = ImageFont.truetype(fp, 44); f2 = ImageFont.truetype(fp, 18)
d.text((137, 54), "PLOK", font=f, fill=(20, 20, 60), anchor="mm")
d.text((135, 52), "PLOK", font=f, fill=(255, 240, 200), anchor="mm")
d.text((135, 345), "RECOMP", font=f2, fill=(255, 255, 255), anchor="mm")
box.save('launcher_assets/img/boxart.tga')
art(96, 96, .4).save('launcher_assets/img/brand_game.tga')
ic = art(256, 256, 1); ic.save('launcher_assets/icon/plok.png')
ic.save('launcher_assets/icon/plok.ico', sizes=[(16,16),(32,32),(64,64),(128,128),(256,256)])
