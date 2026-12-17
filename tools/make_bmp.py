"""Converts pictures to the format the photo page reads: 240x240, 24 bit BMP.

    python tools/make_bmp.py foto1.jpg foto2.png -o E:\\

E:\\ is the SD card in the card reader. Pictures are cropped to a square from
the centre, then scaled. Output names are IMG01.BMP, IMG02.BMP, ...
Needs Pillow:  pip install pillow
"""
import argparse
import os
from PIL import Image, ImageOps

parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
parser.add_argument("images", nargs="+", help="input pictures")
parser.add_argument("-o", "--out", default=".", help="output folder (the SD card)")
args = parser.parse_args()

for number, path in enumerate(args.images, start=1):
    image = ImageOps.exif_transpose(Image.open(path)).convert("RGB")
    image = ImageOps.fit(image, (240, 240), Image.LANCZOS)
    target = os.path.join(args.out, f"IMG{number:02d}.BMP")
    image.save(target, format="BMP")
    print(f"{path} -> {target} ({os.path.getsize(target)} bytes)")
