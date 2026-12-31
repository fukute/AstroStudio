// The crop frame as in the macOS app (CropRect): middle, size and angle in pixels of the image. The frame stays on
// the picture ("回転したとき画像の内側に収める"): turning shrinks it as far as needed and gives the size back.
.pragma library

let base = null, last = ""   // the size before turning (fractions: the preview and the full image have different pixels);
                            // what turning made of it

function isInside(p) { return p !== "0" && p !== "false" }

function read(value, W, H) {
    const n = (k, d) => { const v = parseFloat(value(k)); return isNaN(v) ? d : v }
    return { x: n("cx", 0.5) * W, y: n("cy", 0.5) * H, w: n("w", 1) * W, h: n("h", 1) * H, angle: n("angle", 0) }
}

function extent(r) {
    const t = r.angle * Math.PI / 180, c = Math.abs(Math.cos(t)), s = Math.abs(Math.sin(t))
    return { x: (r.w * c + r.h * s) / 2, y: (r.w * s + r.h * c) / 2 }
}

function fitted(r, W, H) {
    let o = { x: r.x, y: r.y, w: r.w, h: r.h, angle: r.angle }, e = extent(o)
    const k = Math.min(1, W / Math.max(1e-6, 2 * e.x), H / Math.max(1e-6, 2 * e.y))
    o.w *= k; o.h *= k
    e = extent(o)
    o.x = Math.min(Math.max(o.x, e.x), W - e.x)
    o.y = Math.min(Math.max(o.y, e.y), H - e.y)
    return o
}

function within(r, W, H) {
    const e = extent(r)
    return r.x - e.x >= -1 && r.y - e.y >= -1 && r.x + e.x <= W + 1 && r.y + e.y <= H + 1
}

// another size, the corner opposite to (su, sv) staying in place
function resized(r, w, h, su, sv) {
    const t = r.angle * Math.PI / 180, c = Math.cos(t), s = Math.sin(t)
    const dx = su * (w - r.w) / 2, dy = sv * (h - r.h) / 2
    return { x: r.x + dx * c - dy * s, y: r.y + dx * s + dy * c, w: w, h: h, angle: r.angle }
}

// a corner is dragged: it stops at the edge of the picture (locked: width and height go together)
function dragged(r, w, h, su, sv, locked, W, H) {
    const want = resized(r, w, h, su, sv)
    if (within(want, W, H)) return want
    if (!within(r, W, H)) return fitted(want, W, H)
    function reach(make) {
        if (within(make(1), W, H)) return make(1)
        let lo = 0, hi = 1
        for (let i = 0; i < 24; ++i) { const m = (lo + hi) / 2; if (within(make(m), W, H)) lo = m; else hi = m }
        return make(lo)
    }
    if (locked) return reach(t => resized(r, r.w + (w - r.w) * t, r.h + (h - r.h) * t, su, sv))
    const first = resized(r, Math.min(w, r.w), Math.min(h, r.h), su, sv), w1 = first.w, h1 = first.h
    const wide = reach(t => resized(first, w1 + (w - w1) * t, h1, su, sv))
    return reach(t => resized(wide, wide.w, h1 + (h - h1) * t, su, sv))
}

// the values to store
function values(r, W, H, inside) {
    const f = inside ? fitted(r, W, H) : r
    let a = f.angle
    while (a > 180) a -= 360
    while (a <= -180) a += 360
    return { cx: f.x / W, cy: f.y / H, w: Math.max(1, f.w) / W, h: Math.max(1, f.h) / H, angle: Math.round(a * 100) / 100 }
}

function key(v) { return [v.w, v.h, v.angle].map(x => Number(x).toFixed(4)).join(" ") }

// turned to `deg`: the frame keeps the size it had before turning and shrinks only as needed
function turned(r, deg, W, H, inside) {
    if (!base || key({ w: r.w / W, h: r.h / H, angle: r.angle }) !== last) base = { w: r.w / W, h: r.h / H }
    const v = values({ x: r.x, y: r.y, w: base.w * W, h: base.h * H, angle: deg }, W, H, inside)
    last = key(v)
    return v
}

function quarter(r, clockwise, W, H, inside) {  // the picture turns clockwise when the frame turns the other way
    return values({ x: r.x, y: r.y, w: r.h, h: r.w, angle: r.angle + (clockwise ? -90 : 90) }, W, H, inside)
}

// the ratio width / height of the setting "aspect" (0: free)
function ratio(aspect, W, H) {
    if (aspect === "original") return W / H
    const m = /^([\d.]+):([\d.]+)$/.exec(aspect)
    return m ? parseFloat(m[1]) / parseFloat(m[2]) : 0
}

function withRatio(r, k, W, H, inside) {
    const area = r.w * r.h
    return values({ x: r.x, y: r.y, w: Math.sqrt(area * k), h: Math.sqrt(area / k), angle: r.angle }, W, H, inside)
}

// points: of the frame (from its middle, along its sides) to the image, and back
function world(r, x, y) {
    const t = r.angle * Math.PI / 180, c = Math.cos(t), s = Math.sin(t)
    return { x: r.x + x * c - y * s, y: r.y + x * s + y * c }
}

function local(r, x, y) {
    const t = r.angle * Math.PI / 180, c = Math.cos(t), s = Math.sin(t), dx = x - r.x, dy = y - r.y
    return { x: dx * c + dy * s, y: -dx * s + dy * c }
}

// the lean from the nearest quarter turn
function lean(angle) { return angle - Math.round(angle / 90) * 90 }
