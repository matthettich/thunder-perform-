#!/usr/bin/env python3
"""Makes the app's icons: Thunder Plus's two dogs over a grid of clips, on ink (its own icon has no background).
Usage: python3 tools/make-icon.py   (needs Pillow, numpy, cairocffi; the thunder-plus submodule for the dogs)
Writes app/icons/ (the 1024 master, .ico, .icns) and the Android adaptive icon's layers and its fallback."""
import os
import cairocffi as cairo
import numpy as np
from PIL import Image, ImageFilter

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')
RES = os.path.join(ROOT, 'app/platform/android/app/src/main/res')
INK, PINK, GREEN, PAPER, OFF = (0x14, 0x14, 0x14), (0xFF, 0x2D, 0x8A), (0x1F, 0x9E, 0x5A), (0xE9, 0xE8, 0xE3), (0x3A, 0x3A, 0x3A)
# Four tracks by four scenes: the clips that show around the dogs. p = playing (pink), g = green, . = an empty slot.
GRID = ['p.gp', '.p..', 'g..p', 'p.g.']


def grid(size, inset):
    """The clip grid on ink. `inset`: the margin around the grid, as a share of the size."""
    s = cairo.ImageSurface(cairo.FORMAT_ARGB32, size, size)
    c = cairo.Context(s)
    c.set_source_rgb(*[v / 255 for v in INK]); c.paint()
    x0, cell = size * inset, size * (1 - 2 * inset) / 4
    gap = cell * 0.12
    for r, row in enumerate(GRID):
        for k, ch in enumerate(row):
            c.rectangle(x0 + k * cell + gap / 2, x0 + r * cell + gap / 2, cell - gap, cell - gap)
            c.set_source_rgb(*[v / 255 for v in {'p': PINK, 'g': GREEN, '.': OFF}[ch]]); c.fill()
    a = np.frombuffer(bytes(s.get_data()), np.uint8).reshape(size, s.get_stride() // 4, 4)[:, :size]
    return Image.fromarray(a[..., [2, 1, 0, 3]].copy(), 'RGBA')


def dogs(size, share):
    """The dogs, `share` of the size wide or tall, centred, with a paper edge so their ink outline reads on ink."""
    art = Image.open(os.path.join(ROOT, 'thunder-plus/icons/plus-icon-512.png')).convert('RGBA')
    art = art.crop(art.getbbox())
    k = size * share / max(art.size)
    art = art.resize((round(art.width * k), round(art.height * k)), Image.LANCZOS)
    out = Image.new('RGBA', (size, size))
    out.alpha_composite(art, ((size - art.width) // 2, (size - art.height) // 2))
    edge = out.getchannel('A')
    for _ in range(max(1, round(size * 0.016 / 2))):
        edge = edge.filter(ImageFilter.MaxFilter(5) if _ % 2 else ImageFilter.MaxFilter(3))
    edge = edge.filter(ImageFilter.GaussianBlur(size / 700))
    base = Image.new('RGBA', (size, size), PAPER + (0,)); base.putalpha(edge)
    base.alpha_composite(out)
    return base


def save(im, *path):
    p = os.path.join(*path); os.makedirs(os.path.dirname(p), exist_ok=True); im.save(p); print(os.path.relpath(p, ROOT))


# Desktop: a square plate, the skin's own shape, with a little air around it as desktop icons have.
plate = Image.new('RGBA', (1024, 1024))
plate.alpha_composite(grid(896, 0.05), (64, 64))
plate.alpha_composite(dogs(1024, 0.70))
save(plate, ROOT, 'app/icons/icon.png')
plate.save(os.path.join(ROOT, 'app/icons/icon.ico'), sizes=[(n, n) for n in (16, 24, 32, 48, 64, 128, 256)])
plate.save(os.path.join(ROOT, 'app/icons/icon.icns'))
# Android's adaptive icon: 108 dp layers of which the launcher shows the middle 72 and never cuts the middle 66 circle.
save(grid(432, 0.12), RES, 'drawable-nodpi/ic_launcher_back.png')
save(dogs(432, 0.50), RES, 'drawable-nodpi/ic_launcher_front.png')
