#!/usr/bin/env python3
# The app icon of AstroStudio (a spiral galaxy seen through a lens ring, a bright star on the ring), drawn from
# code, and every size the apps need:
#   Resources/Icon/AppIcon-1024.png                 the master (full bleed, iPhone / iPad: the system rounds it)
#   Resources/AstroStudio.xcassets/AppIcon.appiconset  Mac (the rounded body with its shadow) and iOS
#   apps/qt/resources/icons/astrostudio-*.png       the Qt app's window icon (Windows, Linux)
#   apps/qt/resources/AstroStudio.ico               Windows (AstroStudio.exe)
#   apps/qt/android/res/mipmap-*                    Android (adaptive icon: background + foreground, and the old one)
#
#   pip install numpy opencv-python-headless cairocffi pillow
#   python3 tools/icon/make_icons.py
import json, os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from icon_draw import *
from PIL import Image

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))


def squircle_mask(size, inset, radius, ss=4):
    # a superellipse-like rounded square (continuous corners), antialiased
    n = size * ss
    y, x = np.mgrid[0:n, 0:n].astype(np.float32) / ss
    c = size / 2
    half = size / 2 - inset
    ax, ay = np.abs(x - c), np.abs(y - c)
    # rounded square with radius, corners as superellipse (exponent 5) for the Apple look
    k = 5.0
    qx = np.clip(ax - (half - radius), 0, None) / radius
    qy = np.clip(ay - (half - radius), 0, None) / radius
    inside = ((qx ** k + qy ** k) <= 1) & (ax <= half) & (ay <= half)
    m = inside.astype(np.float32).reshape(size, ss, size, ss).mean(axis=(1, 3))
    return m


def design_a():
    """the aperture: a galaxy seen through a lens ring, a bright star"""
    bg = gradient((6, 10, 34), (22, 14, 58))
    lin = np.zeros((S, S, 3), np.float32)
    starfield(lin, 260, amp=0.5, seed=2)
    cx, cy, R0, R1 = 512, 516, 446, 404
    d = np.sqrt((xx - cx) ** 2 + (yy - cy) ** 2)
    inside = np.clip((R1 - d) / 2.0, 0, 1)
    sky = np.zeros_like(lin)
    sky += nebula(cx - 50, cy + 40, 380, seed=21, cols=((0.55, 0.2, 0.75), (0.1, 0.45, 0.8))) * 0.45
    starfield(sky, 320, amp=0.7, seed=5)
    sky += galaxy(cx, cy + 6, 372, tilt=0.46, rot=-0.52, seed=4) * 1.2
    lin = lin * (1 - inside[..., None]) + sky * inside[..., None]
    disc = gradient((14, 22, 64), (8, 10, 36)) * 0.6
    rgb = bg * (1 - inside[..., None]) + disc * inside[..., None] + tonemap(lin, 1.3)
    surf = surface_from(to_u8(rgb))
    ctx = cairo.Context(surf)
    # the ring: a lens barrel seen from the front
    ctx.set_fill_rule(cairo.FILL_RULE_EVEN_ODD)
    ctx.arc(cx, cy, R0, 0, 2 * math.pi)
    ctx.arc(cx, cy, R1, 0, 2 * math.pi)
    g = cairo.LinearGradient(cx - R0, cy - R0, cx + R0, cy + R0)
    g.add_color_stop_rgb(0.0, 0.62, 0.70, 0.86)
    g.add_color_stop_rgb(0.35, 0.22, 0.26, 0.40)
    g.add_color_stop_rgb(0.7, 0.10, 0.11, 0.20)
    g.add_color_stop_rgb(1.0, 0.30, 0.34, 0.52)
    ctx.set_source(g)
    ctx.fill()
    # grip ribs on the ring
    for k in range(96):
        a = 2 * math.pi * k / 96
        ctx.move_to(cx + math.cos(a) * (R1 + 10), cy + math.sin(a) * (R1 + 10))
        ctx.line_to(cx + math.cos(a) * (R0 - 10), cy + math.sin(a) * (R0 - 10))
    ctx.set_source_rgba(0, 0, 0, 0.22)
    ctx.set_line_width(3)
    ctx.stroke()
    # bevels
    ctx.set_line_width(4)
    ctx.arc(cx, cy, R0 - 2, 0, 2 * math.pi)
    ctx.set_source_rgba(1, 1, 1, 0.18)
    ctx.stroke()
    ctx.arc(cx, cy, R1 + 3, 0, 2 * math.pi)
    ctx.set_source_rgba(0.6, 0.8, 1.0, 0.35)
    ctx.stroke()
    ctx.arc(cx, cy, R0 - 7, math.radians(195), math.radians(300))
    ctx.set_line_width(5)
    ctx.set_source_rgba(1, 1, 1, 0.16)
    ctx.stroke()
    out = surface_to(surf)[..., :3].astype(np.float32) / 255
    star = np.zeros_like(out)
    a45 = math.radians(-45)
    bright_star(star, cx + math.cos(a45) * (R0 + R1) / 2, cy + math.sin(a45) * (R0 + R1) / 2, 122,
                col=(0.9, 0.95, 1.0), angle=math.radians(45))
    return np.clip(out + tonemap(star, 1.0), 0, 1)



def premul_resize(rgba, size):
    """resize straight-alpha RGBA (float) without dark fringes"""
    pm = rgba.copy()
    pm[..., :3] *= pm[..., 3:4]
    r = cv2.resize(pm, (size, size), interpolation=cv2.INTER_AREA)
    a = r[..., 3:4]
    r[..., :3] = np.where(a > 1e-4, r[..., :3] / np.maximum(a, 1e-4), 0)
    return np.clip(r, 0, 1)


def mac_icon(rgb):
    """macOS: the 824 px body on the 1024 canvas, with its shadow"""
    body = cv2.resize(rgb, (824, 824), interpolation=cv2.INTER_AREA)
    canvas = np.zeros((S, S, 3), np.float32)
    canvas[100:924, 100:924] = body
    m = squircle_mask(S, 100, 185)
    sh = blur(np.roll(m, 12, axis=0), 14) * 0.45
    alpha = m + sh * (1 - m)
    col = canvas * m[..., None] / np.maximum(alpha, 1e-6)[..., None]
    return np.dstack([np.clip(col, 0, 1), np.clip(alpha, 0, 1)])


def rounded_icon(rgb, inset=0.03):
    """Windows, Linux, old Android: the picture as a rounded square, transparent around it"""
    i = int(S * inset)
    body = cv2.resize(rgb, (S - 2 * i, S - 2 * i), interpolation=cv2.INTER_AREA)
    canvas = np.zeros((S, S, 3), np.float32)
    canvas[i:S - i, i:S - i] = body
    m = squircle_mask(S, i, int((S - 2 * i) * 0.2))
    return np.dstack([canvas, m])


def save_rgba(path, rgba):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    cv2.imwrite(path, cv2.cvtColor(to_u8(rgba), cv2.COLOR_RGBA2BGRA))


def save_rgb(path, rgb):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    cv2.imwrite(path, cv2.cvtColor(to_u8(rgb), cv2.COLOR_RGB2BGR))


def main():
    rgb = design_a()
    save_rgb(os.path.join(ROOT, "Resources/Icon/AppIcon-1024.png"), rgb)

    # Xcode: one icon set for the Mac (sizes 16 … 512 @1x / @2x) and iOS (one 1024 px, no transparency)
    iconset = os.path.join(ROOT, "Resources/AstroStudio.xcassets/AppIcon.appiconset")
    os.makedirs(iconset, exist_ok=True)
    mac = mac_icon(rgb)
    images = [{"filename": "ios-1024.png", "idiom": "universal", "platform": "ios", "size": "1024x1024"}]
    save_rgb(os.path.join(iconset, "ios-1024.png"), rgb)
    for pt in (16, 32, 128, 256, 512):
        for scale in (1, 2):
            px = pt * scale
            name = f"mac-{pt}@{scale}x.png"
            save_rgba(os.path.join(iconset, name), premul_resize(mac, px))
            images.append({"filename": name, "idiom": "mac", "scale": f"{scale}x", "size": f"{pt}x{pt}"})
    with open(os.path.join(iconset, "Contents.json"), "w") as f:
        json.dump({"images": images, "info": {"author": "xcode", "version": 1}}, f, indent=2)
    with open(os.path.join(ROOT, "Resources/AstroStudio.xcassets/Contents.json"), "w") as f:
        json.dump({"info": {"author": "xcode", "version": 1}}, f, indent=2)

    # Qt: the window icon and Windows' .ico
    rounded = rounded_icon(rgb)
    qt = os.path.join(ROOT, "apps/qt/resources")
    for px in (16, 24, 32, 48, 64, 128, 256, 512):
        save_rgba(os.path.join(qt, "icons", f"astrostudio-{px}.png"), premul_resize(rounded, px))
    ico = Image.fromarray(to_u8(premul_resize(rounded, 256)), "RGBA")
    ico.save(os.path.join(qt, "AstroStudio.ico"), sizes=[(16, 16), (24, 24), (32, 32), (48, 48), (64, 64), (128, 128), (256, 256)])

    # Android: the adaptive icon (108 dp layers; the launcher shows the middle 72 dp in its shape) and the old one
    res = os.path.join(ROOT, "apps/qt/android/res")
    bg = gradient((6, 10, 34), (22, 14, 58))
    m = np.clip((0.985 - np.sqrt(((xx - S / 2) / (S / 2)) ** 2 + ((yy - S / 2) / (S / 2)) ** 2)) / 0.02, 0, 1)
    fg_full = np.dstack([rgb, m])  # the whole picture in a circle (its sky goes into the background's)
    fg = np.zeros((S, S, 4), np.float32)
    inner = int(S * 72 / 108)
    off = (S - inner) // 2
    fg[off:off + inner, off:off + inner] = premul_resize(fg_full, inner)
    for dens, px in (("mdpi", 48), ("hdpi", 72), ("xhdpi", 96), ("xxhdpi", 144), ("xxxhdpi", 192)):
        layer = int(px * 108 / 48)
        save_rgba(os.path.join(res, f"mipmap-{dens}", "ic_launcher.png"), premul_resize(rounded, px))
        save_rgb(os.path.join(res, f"mipmap-{dens}", "ic_launcher_background.png"),
                 cv2.resize(bg, (layer, layer), interpolation=cv2.INTER_AREA))
        save_rgba(os.path.join(res, f"mipmap-{dens}", "ic_launcher_foreground.png"), premul_resize(fg, layer))
    os.makedirs(os.path.join(res, "mipmap-anydpi-v26"), exist_ok=True)
    with open(os.path.join(res, "mipmap-anydpi-v26", "ic_launcher.xml"), "w") as f:
        f.write('<?xml version="1.0" encoding="utf-8"?>\n'
                '<adaptive-icon xmlns:android="http://schemas.android.com/apk/res/android">\n'
                '    <background android:drawable="@mipmap/ic_launcher_background"/>\n'
                '    <foreground android:drawable="@mipmap/ic_launcher_foreground"/>\n'
                '</adaptive-icon>\n')
    print("icons written")


if __name__ == "__main__":
    main()
