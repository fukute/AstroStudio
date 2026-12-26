# Drawing helpers of the app icon (tools/icon/make_icons.py): night-sky pictures with numpy / OpenCV (glows)
# and cairo (shapes)
import math, sys
import numpy as np, cv2, cairocffi as cairo

S = 1024
rng = np.random.default_rng(7)
yy, xx = np.mgrid[0:S, 0:S].astype(np.float32)

def blur(a, s):
    return cv2.GaussianBlur(a, (0, 0), s) if s > 0 else a

def gradient(top, bottom, angle=0.0):
    t = (yy / (S - 1))
    if angle:
        t = np.clip(((yy - S / 2) * math.cos(angle) + (xx - S / 2) * math.sin(angle)) / S + 0.5, 0, 1)
    top, bottom = np.array(top, np.float32) / 255, np.array(bottom, np.float32) / 255
    return top[None, None, :] * (1 - t[..., None]) + bottom[None, None, :] * t[..., None]

def splat(img, x, y, sig, col, amp):
    # a small gaussian star
    r = int(sig * 4 + 2)
    x0, x1, y0, y1 = int(x) - r, int(x) + r + 1, int(y) - r, int(y) + r + 1
    if x1 < 0 or y1 < 0 or x0 >= S or y0 >= S: return
    xs, ys = slice(max(x0, 0), min(x1, S)), slice(max(y0, 0), min(y1, S))
    g = np.exp(-((xx[ys, xs] - x) ** 2 + (yy[ys, xs] - y) ** 2) / (2 * sig * sig)) * amp
    img[ys, xs] += g[..., None] * np.array(col, np.float32)[None, None, :]

STAR_COLS = [(0.75, 0.85, 1.0), (0.9, 0.95, 1.0), (1.0, 1.0, 1.0), (1.0, 0.93, 0.8), (1.0, 0.8, 0.6)]

def starfield(img, n, mask=None, amp=1.0, seed=1):
    r = np.random.default_rng(seed)
    for _ in range(n):
        x, y = r.uniform(0, S), r.uniform(0, S)
        if mask is not None and mask[int(y), int(x)] < r.uniform(0, 1): continue
        b = r.pareto(2.2) * 0.35 + 0.15
        sig = 0.7 + min(b, 3) * 0.55
        splat(img, x, y, sig, STAR_COLS[r.integers(len(STAR_COLS))], min(b, 1.8) * amp)

def bright_star(img, x, y, size, col=(1, 1, 1), spikes=4, angle=0.0, spike_len=1.0):
    dx, dy = xx - x, yy - y
    r2 = dx * dx + dy * dy
    r = np.sqrt(r2)
    core = np.exp(-r2 / (2 * (size * 0.13) ** 2)) * 3.2
    halo = np.exp(-r / (size * 0.32)) * 0.6 + np.exp(-r / (size * 1.1)) * 0.12
    sp = np.zeros_like(xx)
    L = size * 1.25 * spike_len
    for k in range(spikes):
        a = angle + math.pi * 2 * k / spikes
        ca, sa = math.cos(a), math.sin(a)
        along = dx * ca + dy * sa
        perp = -dx * sa + dy * ca
        t = np.clip(along / L, 0, 1)
        w = size * 0.05 * (1 - 0.75 * t) + 0.6
        on = (along > 0) & (along < L)
        sp += np.where(on, np.exp(-perp * perp / (2 * w * w)) * (1 - t) ** 1.6, 0) * 1.4
    tot = core + halo + sp
    img += tot[..., None] * np.array(col, np.float32)[None, None, :]

def noise(octaves, seed, base=4, persist=0.55):
    r = np.random.default_rng(seed)
    out = np.zeros((S, S), np.float32)
    amp, tot = 1.0, 0.0
    for o in range(octaves):
        n = base * 2 ** o
        g = r.standard_normal((n, n)).astype(np.float32)
        out += cv2.resize(g, (S, S), interpolation=cv2.INTER_CUBIC) * amp
        tot += amp
        amp *= persist
    out /= tot
    return (out - out.mean()) / (out.std() + 1e-6)

def galaxy(cx, cy, radius, tilt=0.55, rot=-0.45, seed=3, arms=2, n=260000, knots=0.004):
    r = np.random.default_rng(seed)
    pitch = math.radians(17)
    rr = np.concatenate([r.gamma(1.5, 0.16, n // 3), r.uniform(0.12, 1.0, n - n // 3) ** 0.9])
    rr = rr[rr < 1.1]
    k = r.integers(arms, size=rr.size)
    th = k * (2 * math.pi / arms) + np.log(rr + 0.06) / math.tan(pitch) + r.normal(0, 0.22, rr.size) * (0.7 + rr)
    px, py = rr * np.cos(th), rr * np.sin(th) * tilt
    c, s = math.cos(rot), math.sin(rot)
    X = cx + (px * c - py * s) * radius
    Y = cy + (px * s + py * c) * radius
    ok = (X >= 0) & (X < S) & (Y >= 0) & (Y < S)
    Xi, Yi = X[ok].astype(int), Y[ok].astype(int)
    dens = np.zeros((S, S), np.float32)
    blue = np.zeros((S, S), np.float32)
    pink = np.zeros((S, S), np.float32)
    np.add.at(dens, (Yi, Xi), 1.0)
    np.add.at(blue, (Yi, Xi), np.clip(rr[ok] * 1.5, 0, 1))
    m = (rr[ok] > 0.3) & (r.uniform(0, 1, Xi.size) < knots)
    np.add.at(pink, (Yi[m], Xi[m]), 1.0)
    d = blur(dens, radius * 0.008) * 0.5 + blur(dens, radius * 0.025) * 1.0 + blur(dens, radius * 0.07) * 1.4
    b = blur(blue, radius * 0.012) + blur(blue, radius * 0.05)
    p = blur(pink, radius * 0.008)
    d = np.arcsinh(d / (np.percentile(d, 97) + 1e-6) * 3) / 3
    b = np.arcsinh(b / (np.percentile(b, 97) + 1e-6) * 3) / 3
    p /= np.percentile(p, 99.9) + 1e-6
    dx, dy = xx - cx, yy - cy
    ex = (dx * c + dy * s) / radius
    ey = (-dx * s + dy * c) / (radius * tilt)
    rb = np.sqrt(ex * ex + ey * ey)
    bulge = np.exp(-rb / 0.06) * 1.8 + np.exp(-rb / 0.18) * 0.5
    disk = np.exp(-rb / 0.45) * 0.25
    dust = 1 - 0.35 * np.exp(-((ey + 0.16) / 0.09) ** 2) * np.exp(-(ex / 0.5) ** 2)
    img = np.zeros((S, S, 3), np.float32)
    warm = np.array([1.0, 0.85, 0.62], np.float32)
    cool = np.array([0.5, 0.7, 1.0], np.float32)
    mix = np.clip(b / (d + 1e-3), 0, 1)[..., None]
    img += (d[..., None] * (warm * (1 - mix) + cool * mix)) * 0.8
    img += (bulge + disk)[..., None] * warm[None, None, :]
    img += np.clip(p, 0, 1.5)[..., None] * np.array([1.0, 0.45, 0.7], np.float32)[None, None, :] * 0.18
    img *= dust[..., None]
    return img

def nebula(cx, cy, rad, seed=11, cols=((0.95, 0.25, 0.45), (0.15, 0.75, 0.85))):
    n1 = noise(7, seed, base=3)
    n2 = noise(7, seed + 5, base=3)
    dx, dy = (xx - cx) / rad, (yy - cy) / rad
    fall = np.exp(-(dx * dx + dy * dy) * 1.4)
    a = np.clip(0.5 + 0.38 * n1, 0, 1) ** 2.2 * fall
    b2 = np.clip(0.5 + 0.38 * n2, 0, 1) ** 2.6 * np.exp(-(dx * dx + dy * dy) * 3.0)
    img = a[..., None] * np.array(cols[0], np.float32) * 0.9 + b2[..., None] * np.array(cols[1], np.float32) * 0.8
    # dark dust filaments
    dd = np.clip(noise(6, seed + 9, base=5) - 0.6, 0, None)
    img *= (1 - np.clip(dd * 0.55, 0, 0.8))[..., None]
    return img

def tonemap(lin, k=1.0):
    return 1 - np.exp(-lin * k)

def to_u8(rgb):
    return (np.clip(rgb, 0, 1) * 255 + 0.5).astype(np.uint8)

def surface_from(rgb):
    # cairo ARGB32 (premultiplied, BGRA in memory)
    a = np.dstack([rgb[..., 2], rgb[..., 1], rgb[..., 0], np.full(rgb.shape[:2], 255, np.uint8)]).copy()
    surf = cairo.ImageSurface(cairo.FORMAT_ARGB32, S, S)
    buf = np.ndarray((S, S, 4), np.uint8, buffer=surf.get_data())
    buf[:] = a
    surf.mark_dirty()
    return surf

def surface_to(surf):
    surf.flush()
    buf = np.ndarray((S, S, 4), np.uint8, buffer=surf.get_data()).copy()
    return buf[..., [2, 1, 0, 3]]  # RGBA (premultiplied)

def rounded(ctx, x, y, w, h, r):
    ctx.new_sub_path()
    ctx.arc(x + w - r, y + r, r, -math.pi / 2, 0)
    ctx.arc(x + w - r, y + h - r, r, 0, math.pi / 2)
    ctx.arc(x + r, y + h - r, r, math.pi / 2, math.pi)
    ctx.arc(x + r, y + r, r, math.pi, 1.5 * math.pi)
    ctx.close_path()
