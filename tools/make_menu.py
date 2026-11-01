#!/usr/bin/env python3
# ki_menu.bin for the picture menu, from any image: 1280x720 of RGB bytes. It goes beside the .xex and stays out of the repository
# and of the .xex: a picture with a game's art is yours to keep, not this project's to hand out. Needs Pillow.
#   tools/make_menu.py image.jpg ki_menu.bin
# The cabinets are expected where menu_cabinet in src/ki_main.c says, in 1280x720: the first in x 150 to 600, the second in 705 to 1125.
# Any image of about 16:9 with the cabinets there will do; a different layout means changing menu_cabinet too.
import os
import sys
from PIL import Image

src, out = sys.argv[1], sys.argv[2]
if os.path.exists(out):
    raise SystemExit("exists: " + out)
data = Image.open(src).convert("RGB").resize((1280, 720), Image.LANCZOS).tobytes()
with open(out, "wb") as f:
    f.write(data)
print(out, len(data), "bytes")
