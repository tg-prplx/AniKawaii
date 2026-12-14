#!/usr/bin/env python3
"""Draws the LiveArea images (8-bit palette PNGs, as the Vita requires). Needs Pillow."""
import os
from PIL import Image, ImageDraw, ImageFont
ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
S = 4
TOP, BOT, ACC, ACC2 = (35, 38, 52), (18, 19, 27), (127, 140, 240), (88, 103, 208)

def grad(w, h, a, b):
    im = Image.new("RGB", (1, h))
    for y in range(h):
        im.putpixel((0, y), tuple(round(p + (q - p) * y / max(1, h - 1)) for p, q in zip(a, b)))
    return im.resize((w, h))

def logo(im, cx, cy, r):
    m = Image.new("L", im.size, 0)
    ImageDraw.Draw(m).rounded_rectangle((cx - r, cy - r, cx + r, cy + r), r * .42, fill=255)
    g = Image.new("RGB", im.size)
    g.paste(grad(int(2 * r), int(2 * r), ACC, ACC2), (int(cx - r), int(cy - r)))
    im.paste(g, (0, 0), m)
    k = r * .5
    ImageDraw.Draw(im).polygon([(cx - k * .7, cy - k), (cx - k * .7, cy + k), (cx + k, cy)], fill="white")

def text(im, x, y, size, s, fill, anchor="lm"):
    f = ImageFont.truetype(os.path.join(ROOT, "assets/Nunito.ttf"), size)
    f.set_variation_by_axes([900])
    ImageDraw.Draw(im).text((x, y), s, font=f, fill=fill, anchor=anchor)

def save(im, w, h, path):
    im = im.resize((w, h), Image.LANCZOS).quantize(256, dither=Image.Dither.FLOYDSTEINBERG)
    im.save(os.path.join(ROOT, "sce_sys", path), optimize=True)

im = grad(128 * S, 128 * S, ACC, ACC2)
k = 128 * S * .24; c = 64 * S
ImageDraw.Draw(im).polygon([(c - k * .7, c - k), (c - k * .7, c + k), (c + k, c)], fill="white")
save(im, 128, 128, "icon0.png")
im = grad(840 * 2, 500 * 2, TOP, BOT); save(im, 840, 500, "livearea/contents/bg.png")
im = grad(280 * S, 158 * S, (43, 47, 64), TOP); logo(im, 88 * S, 79 * S, 34 * S); text(im, 138 * S, 79 * S, 46 * S, "Ani", "white")
save(im, 280, 158, "livearea/contents/startup.png")
im = grad(960 * 2, 544 * 2, TOP, BOT); logo(im, 960, 544, 110); save(im, 960, 544, "pic0.png")
