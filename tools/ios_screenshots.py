#!/usr/bin/env python3
"""Screens of the iPhone / iPad app in the simulator (CI): checks that the app starts and shows its screens.

    python3 tools/ios_screenshots.py build/ios/Build/Products/Debug-iphonesimulator/AstroStudio.app [outdir]

Makes a test image (FITS), starts an iPhone and an iPad simulator, opens the screens with the app's demo
arguments (DemoLaunch in MobileRootView.swift) and saves ios-*.png in outdir. Each picture is also printed
small as base64 between "=====SHOT name=====" and "=====END=====" (to look at it from the log of CI).
Needs Xcode's simulators and numpy.
"""
import base64
import json
import os
import struct
import subprocess
import sys
import time

import numpy as np

BUNDLE = "io.github.fukute.AstroStudio"


def run(*args, check=True, capture=True, timeout=300):
    try:
        r = subprocess.run(list(args), check=check, text=True, capture_output=capture, timeout=timeout)
    except subprocess.TimeoutExpired:
        print("timed out:", " ".join(args), flush=True)
        if check:
            raise
        return ""
    return r.stdout if capture else ""


def make_fits(path, w=1600, h=1067):
    """a star field with a nebula, RGB, 16 bit (linear, like a stack)"""
    rng = np.random.default_rng(7)
    y, x = np.mgrid[0:h, 0:w].astype(np.float32)
    img = np.zeros((3, h, w), np.float32)
    sky = 0.06 + 0.02 * (y / h)
    for c in range(3):
        img[c] = sky
    # nebula
    cx, cy = w * 0.55, h * 0.45
    r2 = ((x - cx) / (w * 0.22)) ** 2 + ((y - cy) / (h * 0.25)) ** 2
    neb = np.exp(-r2) * (0.6 + 0.4 * np.sin(x / 37.0) * np.cos(y / 29.0))
    img[0] += 0.10 * neb
    img[1] += 0.035 * neb
    img[2] += 0.05 * neb
    # stars
    n = 900
    sx, sy = rng.uniform(0, w, n), rng.uniform(0, h, n)
    flux = rng.pareto(1.6, n) * 0.04 + 0.02
    for i in range(n):
        x0, y0 = int(sx[i]), int(sy[i])
        r = 4
        xa, xb, ya, yb = max(0, x0 - r), min(w, x0 + r + 1), max(0, y0 - r), min(h, y0 + r + 1)
        g = np.exp(-(((x[ya:yb, xa:xb] - sx[i]) ** 2 + (y[ya:yb, xa:xb] - sy[i]) ** 2) / (2 * 1.3 ** 2)))
        tint = (1.0, 0.95 + 0.1 * rng.random(), 0.85 + 0.3 * rng.random())
        for c in range(3):
            img[c, ya:yb, xa:xb] += flux[i] * tint[c] * g
    img += rng.normal(0, 0.004, img.shape).astype(np.float32)
    data = (np.clip(img, 0, 1) * 65535 - 32768).round().astype(">i2")
    cards = [("SIMPLE", "T"), ("BITPIX", "16"), ("NAXIS", "3"), ("NAXIS1", str(w)), ("NAXIS2", str(h)),
             ("NAXIS3", "3"), ("BZERO", "32768"), ("BSCALE", "1")]
    header = "".join(f"{k:<8}= {v:>20}".ljust(80) for k, v in cards) + "END".ljust(80)
    header = header.ljust((len(header) + 2879) // 2880 * 2880)
    raw = data.tobytes()
    raw += b"\0" * ((-len(raw)) % 2880)
    with open(path, "wb") as f:
        f.write(header.encode("ascii"))
        f.write(raw)


def write_fits(path, img, bayer=""):
    """img: (h, w) or (3, h, w), values 0…1 → FITS 16 bit (bayer: a mosaic of this pattern)"""
    data = (np.clip(img, 0, 1) * 65535 - 32768).round().astype(">i2")
    dims = list(reversed(data.shape))
    cards = [("SIMPLE", "T"), ("BITPIX", "16"), ("NAXIS", str(len(dims)))]
    cards += [(f"NAXIS{i + 1}", str(d)) for i, d in enumerate(dims)]
    cards += [("BZERO", "32768"), ("BSCALE", "1")]
    if bayer:
        cards.append(("BAYERPAT", f"'{bayer}'"))
    header = "".join(f"{k:<8}= {v:>20}".ljust(80) for k, v in cards) + "END".ljust(80)
    header = header.ljust((len(header) + 2879) // 2880 * 2880)
    raw = data.tobytes()
    raw += b"\0" * ((-len(raw)) % 2880)
    with open(path, "wb") as f:
        f.write(header.encode("ascii"))
        f.write(raw)


def make_timelapse(folder, n=8, w=900, h=600):
    """photos of a sunset sky with a few stars getting brighter (for タイムラプス)"""
    os.makedirs(folder, exist_ok=True)
    rng = np.random.default_rng(3)
    y, x = np.mgrid[0:h, 0:w].astype(np.float32)
    sx, sy, flux = rng.uniform(0, w, 120), rng.uniform(0, h * 0.7, 120), rng.pareto(1.6, 120) * 0.05 + 0.03
    for k in range(n):
        t = k / max(1, n - 1)
        sky = (0.45 * (1 - t) + 0.05) * (0.6 + 0.4 * (y / h))
        img = np.stack([sky * 1.15, sky * 0.9, sky * 0.75]).astype(np.float32)
        ground = y > h * (0.78 + 0.04 * np.sin(x / 90.0))
        for i in range(len(sx)):
            g = np.exp(-(((x - sx[i] - 3 * k) ** 2 + (y - sy[i]) ** 2) / (2 * 1.2 ** 2))) * flux[i] * t
            img += g
        img[:, ground] = 0.02
        img += rng.normal(0, 0.006, img.shape).astype(np.float32)
        write_fits(os.path.join(folder, f"TL_{k + 1:04d}.fits"), img)


def make_planet(folder, n=24, size=320):
    """a burst of Jupiter: moving a little, sharper and softer frames, noise (for 月・惑星)"""
    os.makedirs(folder, exist_ok=True)
    rng = np.random.default_rng(5)
    y, x = np.mgrid[0:size, 0:size].astype(np.float32)
    for k in range(n):
        cx, cy = size / 2 + rng.normal(0, 4), size / 2 + rng.normal(0, 4)
        r = np.sqrt(((x - cx) / 1.07) ** 2 + (y - cy) ** 2) / (size * 0.3)
        disk = np.clip(1 - r ** 8, 0, 1) * np.sqrt(np.clip(1 - r ** 2, 0, 1))
        bands = 0.75 + 0.25 * np.sin((y - cy) / 9.0) + 0.02 * np.sin((x - cx) / 7.0 + (y - cy) / 13.0)
        spot = 0.25 * np.exp(-(((x - cx - 30) / 14) ** 2 + ((y - cy - 25) / 8) ** 2))
        lum = disk * bands
        img = np.stack([lum * 0.85 + disk * spot, lum * 0.72, lum * 0.55]).astype(np.float32)
        # seeing: some frames softer (a box blur of a random size)
        b = int(rng.integers(0, 4))
        if b:
            for c in range(3):
                for axis in (0, 1):
                    img[c] = sum(np.roll(img[c], s, axis=axis) for s in range(-b, b + 1)) / (2 * b + 1)
        img += rng.normal(0, 0.02, img.shape).astype(np.float32)
        write_fits(os.path.join(folder, f"Jupiter_{k + 1:03d}.fits"), np.clip(img * 0.8, 0, 1))


def pick_device_type(name_prefixes):
    types = json.loads(run("xcrun", "simctl", "list", "devicetypes", "-j"))["devicetypes"]
    for prefix in name_prefixes:
        for t in types:
            if t["name"].startswith(prefix):
                return t["identifier"], t["name"]
    raise SystemExit("no simulator for " + ", ".join(name_prefixes))


def latest_ios_runtime():
    runtimes = json.loads(run("xcrun", "simctl", "list", "runtimes", "-j"))["runtimes"]
    ios = [r for r in runtimes if r.get("platform", r["name"]).startswith("iOS") and r.get("isAvailable", True)]
    if not ios:
        raise SystemExit("no iOS runtime")
    return sorted(ios, key=lambda r: [int(p) for p in r["version"].split(".")])[-1]["identifier"]


def shot(udid, outdir, name, args, wait=7):
    run("xcrun", "simctl", "terminate", udid, BUNDLE, check=False, timeout=30)
    run("xcrun", "simctl", "launch", udid, BUNDLE, "-AstroStudio.language", "ja", *args)
    time.sleep(wait)
    png = os.path.join(outdir, f"ios-{name}.png")
    run("xcrun", "simctl", "io", udid, "screenshot", png)
    small = os.path.join(outdir, f"ios-{name}-small.jpg")
    run("sips", "-Z", "1000", "-s", "format", "jpeg", "-s", "formatOptions", "45", png, "--out", small)
    with open(small, "rb") as f:
        b64 = base64.b64encode(f.read()).decode("ascii")
    print(f"=====SHOT {name}=====")
    for i in range(0, len(b64), 76):
        print(b64[i:i + 76])
    print("=====END=====", flush=True)


def device(type_names, runtime, app, fits, outdir, shots):
    tid, tname = pick_device_type(type_names)
    udid = run("xcrun", "simctl", "create", "astro-" + tname.replace(" ", "-"), tid, runtime).strip()
    print("simulator", tname, udid, flush=True)
    run("xcrun", "simctl", "boot", udid)
    run("xcrun", "simctl", "bootstatus", udid, "-b")
    run("xcrun", "simctl", "install", udid, app)
    data = run("xcrun", "simctl", "get_app_container", udid, BUNDLE, "data").strip()
    docs = os.path.join(data, "Documents")
    os.makedirs(docs, exist_ok=True)
    target = os.path.join(docs, "M42-test.fits")
    with open(fits, "rb") as a, open(target, "wb") as b:
        b.write(a.read())
    y, x = np.mgrid[0:800, 0:1200].astype(np.float32)
    write_fits(os.path.join(docs, "mosaic.fits"), 0.25 + 0.15 * np.sin(x / 90) * np.cos(y / 70), bayer="RGGB")
    make_timelapse(os.path.join(docs, "TL"))
    make_planet(os.path.join(docs, "Planet"))
    # the first start makes its settings; then the screens
    shot(udid, outdir, tname.split()[0].lower() + "-start", [], wait=10)
    for name, args, *wait in shots:
        args = [a.replace("{fits}", target).replace("{docs}", docs) for a in args]
        shot(udid, outdir, tname.split()[0].lower() + "-" + name, args, *wait)
    # (the app first: a capture still running kept the shutdown waiting)
    run("xcrun", "simctl", "terminate", udid, BUNDLE, check=False, timeout=30)
    run("xcrun", "simctl", "shutdown", udid, check=False, timeout=120)
    run("xcrun", "simctl", "delete", udid, check=False, timeout=120)


def main():
    app = sys.argv[1]
    outdir = sys.argv[2] if len(sys.argv) > 2 else "."
    os.makedirs(outdir, exist_ok=True)
    fits = os.path.join(outdir, "M42-test.fits")
    make_fits(fits)
    runtime = latest_ios_runtime()
    print("runtime", runtime, flush=True)
    open_image = ["-AstroDemoOpen", "{fits}", "-AstroDemoScreen", "workspace"]
    device(["iPhone 16 Pro", "iPhone 16", "iPhone 15"], runtime, app, fits, outdir, [
        ("settings", ["-AstroDemoPart", "1"]),
        ("preview", ["-AstroDemoPart", "2", "-AstroDemoOpen", "{fits}", "-AstroDemoPreview", "1"]),
        ("adjust", open_image),
        ("adjust-effects", open_image + ["-AstroDemoPanel", "effects"]),
        ("adjust-wb", open_image + ["-AstroDemoEffect", "adjust.white_balance"]),
        ("adjust-neutral", open_image + ["-AstroDemoEffect", "color.bg_neutral"]),
        ("adjust-curves", open_image + ["-AstroDemoEffect", "tone.curves"]),
        ("adjust-crop", open_image + ["-AstroDemoEffect", "geometry.crop"]),
        ("adjust-crop-raw", ["-AstroDemoOpen", "{docs}/mosaic.fits", "-AstroDemoScreen", "workspace",
                             "-AstroDemoEffect", "geometry.crop"]),
        ("editor", ["-AstroDemoPart", "1", "-AstroDemoEditor", "1"]),
    ] + tools_shots(phone=True))
    device(["iPad Pro 13-inch", "iPad Pro (12.9-inch)", "iPad Air"], runtime, app, fits, outdir, [
        ("adjust", open_image + ["-AstroDemoPanel", "effects"]),
        ("editor", ["-AstroDemoEditor", "1"]),
    ] + tools_shots(phone=False))


def tools_shots(phone):
    """タイムラプス, 月・惑星, ライブスタック (the simulator's camera), 極軸合わせ (the simulator)"""
    tl = ["-AstroDemoScreen", "timelapse", "-AstroDemoTimelapse", "{docs}/TL"]
    planet = ["-AstroDemoScreen", "planetary", "-AstroDemoPlanetary", "{docs}/Planet"]
    live = ["-AstroDemoScreen", "livestack", "-AstroDemoLive", "1"]
    polar = ["-AstroDemoScreen", "polar", "-AstroDemoPolar", "1"]
    shots = [
        ("timelapse", tl + ["-AstroDemoToolPart", "1"], 14),
        ("planetary", planet + ["-AstroDemoToolPart", "1"], 16),
        ("live", live, 35),
        ("polar", polar + ["-AstroDemoToolPart", "1"], 25),
    ]
    if phone:
        shots += [
            ("timelapse-photos", tl + ["-AstroDemoToolPart", "0"], 12),
            ("timelapse-settings", tl + ["-AstroDemoToolPart", "2"], 12),
            ("timelapse-keyframes", tl + ["-AstroDemoToolPart", "1", "-AstroDemoSheet", "keyframes"], 12),
            ("timelapse-copy", tl + ["-AstroDemoToolPart", "1", "-AstroDemoSheet", "copy"], 12),
            ("planetary-settings", planet + ["-AstroDemoToolPart", "0", "-AstroDemoStack", "1"], 16),
            ("planetary-result", planet + ["-AstroDemoToolPart", "1", "-AstroDemoStack", "1"], 16),
            ("live-settings", ["-AstroDemoScreen", "livestack", "-AstroDemoToolPart", "0"], 8),
            ("polar-method", polar + ["-AstroDemoToolPart", "2"], 25),
        ]
    return shots


if __name__ == "__main__":
    main()
