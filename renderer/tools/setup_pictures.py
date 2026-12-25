#!/usr/bin/env python3
"""setup_pictures.py NAME ORIGINAL NEW [LEFT TOP WIDTH]: the pair of pictures beside an option of the setup program (NAME: cars, rooms), the same cut-out of both, as src/b3setup/pictures/NAME-original.png and NAME-new.png (594x330, three pixels for each unit of the page)."""
import sys
from pathlib import Path
from PIL import Image
name, *pics = sys.argv[1:4]; w, h = 594, 330
for p, k in zip(pics, ('original', 'new')):
    i = Image.open(p).convert('RGB'); W, H = i.size
    x, y, b = map(float, sys.argv[4:7]) if len(sys.argv) > 4 else (0, max(0, (H - W * h / w) / 2), min(W, H * w / h))
    i.crop((round(x), round(y), round(x + b), round(y + b * h / w))).resize((w, h), Image.LANCZOS).save(Path(__file__).parent.parent / f'src/b3setup/pictures/{name}-{k}.png', optimize=True)
