#!/usr/bin/env python3
# make_logo.py image out.bin: the menu's logo, ki_logo.bin beside the .xex, the player's own (never in the .xex or this repository).
# Width and height as two big-endian 16-bit words, then the pixels as bytes R G B A; 256 pixels wide at most.
import struct, sys
from PIL import Image
img = Image.open(sys.argv[1]).convert("RGBA")
img = img.crop(img.getbbox())
if img.width > 256:
    img = img.resize((256, round(img.height * 256 / img.width)), Image.LANCZOS)
with open(sys.argv[2], "xb") as f:
    f.write(struct.pack(">HH", img.width, img.height) + img.tobytes())
print(img.width, img.height)
