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


def run(*args, check=True, capture=True):
    r = subprocess.run(list(args), check=check, text=True, capture_output=capture)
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
    run("xcrun", "simctl", "terminate", udid, BUNDLE, check=False)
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
    # the first start makes its settings; then the screens
    shot(udid, outdir, tname.split()[0].lower() + "-start", [], wait=10)
    for name, args in shots:
        args = [a.replace("{fits}", target) for a in args]
        shot(udid, outdir, tname.split()[0].lower() + "-" + name, args)
    run("xcrun", "simctl", "shutdown", udid, check=False)
    run("xcrun", "simctl", "delete", udid, check=False)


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
        ("editor", ["-AstroDemoPart", "1", "-AstroDemoEditor", "1"]),
    ])
    device(["iPad Pro 13-inch", "iPad Pro (12.9-inch)", "iPad Air"], runtime, app, fits, outdir, [
        ("adjust", open_image + ["-AstroDemoPanel", "effects"]),
        ("editor", ["-AstroDemoEditor", "1"]),
    ])


if __name__ == "__main__":
    main()
