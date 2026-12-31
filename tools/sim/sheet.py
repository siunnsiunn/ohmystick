#!/usr/bin/env python3
"""All pictures of tools/sim/draw_all.c on one sheet: sheet.py <folder with .ppm> <out.png> [columns] [scale]"""
import glob, os, sys
from PIL import Image, ImageDraw

files = sorted(glob.glob(os.path.join(sys.argv[1], "*.ppm")))
cols = int(sys.argv[3]) if len(sys.argv) > 3 else 12
k = int(sys.argv[4]) if len(sys.argv) > 4 else 1
w, h = 135 * k + 16, 240 * k + 26
sheet = Image.new("RGB", (cols * w, (len(files) + cols - 1) // cols * h), (60, 60, 66))
draw = ImageDraw.Draw(sheet)
for i, f in enumerate(files):
    x, y = i % cols * w + 8, i // cols * h + 18
    im = Image.open(f)
    sheet.paste(im.resize((im.width * k, im.height * k), Image.NEAREST), (x, y))
    draw.text((x, y - 14), os.path.basename(f)[:-4], fill=(230, 230, 230))
sheet.save(sys.argv[2])
