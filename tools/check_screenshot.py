#!/usr/bin/env python3
"""Checks a screenshot of the app taken by ASTRO_SCREENSHOT (CI): it has the expected size and is not blank.

  python3 tools/check_screenshot.py shot.png [more.png …]
"""
import sys

from PIL import Image


def check(path):
    im = Image.open(path).convert("RGB")
    w, h = im.size
    small = im.resize((w // 4, h // 4))
    data = small.tobytes()
    pixels = [tuple(data[i:i + 3]) for i in range(0, len(data), 3)]
    colors = len(set(pixels))
    bright = sum(1 for p in pixels if sum(p) > 300)
    print(f"{path}: {w}x{h}, {colors} colors, {100.0 * bright / (small.width * small.height):.1f}% bright pixels")
    return w >= 900 and h >= 560 and colors >= 40 and bright > 0


if __name__ == "__main__":
    ok = all([check(p) for p in sys.argv[1:]])
    sys.exit(0 if ok else 1)
