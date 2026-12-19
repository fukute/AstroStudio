#!/usr/bin/env python3
"""Checks a screenshot of the app taken by ASTRO_SCREENSHOT (CI): it has the expected size and is not blank.

  python3 tools/check_screenshot.py shot.png [more.png …]
  python3 tools/check_screenshot.py --min 400x400 phone.png   # (smaller windows: the phone layout)
"""
import sys

from PIL import Image


MIN_W, MIN_H = 900, 560


def check(path):
    im = Image.open(path).convert("RGB")
    w, h = im.size
    small = im.resize((w // 4, h // 4))
    data = small.tobytes()
    pixels = [tuple(data[i:i + 3]) for i in range(0, len(data), 3)]
    colors = len(set(pixels))
    bright = sum(1 for p in pixels if sum(p) > 300)
    print(f"{path}: {w}x{h}, {colors} colors, {100.0 * bright / (small.width * small.height):.1f}% bright pixels")
    return w >= MIN_W and h >= MIN_H and colors >= 40 and bright > 0


if __name__ == "__main__":
    args = sys.argv[1:]
    if len(args) >= 2 and args[0] == "--min":
        MIN_W, MIN_H = (int(v) for v in args[1].lower().split("x"))
        args = args[2:]
    ok = all([check(p) for p in args])
    sys.exit(0 if ok else 1)
