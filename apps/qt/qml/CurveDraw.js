// Drawing shared by the curve, levels and transfer-curve editors (grid, histogram, curves)
.pragma library

function grid(ctx, w, h, theme) {
    ctx.strokeStyle = "rgba(128,128,128,0.25)"
    ctx.lineWidth = 1
    for (let k = 1; k < 4; ++k) {
        ctx.beginPath(); ctx.moveTo(Math.round(w * k / 4) + 0.5, 0); ctx.lineTo(Math.round(w * k / 4) + 0.5, h); ctx.stroke()
        ctx.beginPath(); ctx.moveTo(0, Math.round(h * k / 4) + 0.5); ctx.lineTo(w, Math.round(h * k / 4) + 0.5); ctx.stroke()
    }
    // the dashed diagonal (no change)
    ctx.strokeStyle = "rgba(128,128,128,0.35)"
    const len = Math.hypot(w, h), dash = 4
    for (let s = 0; s < len; s += 2 * dash) {
        const a = s / len, b = Math.min(1, (s + dash) / len)
        ctx.beginPath()
        ctx.moveTo(a * w, h - a * h)
        ctx.lineTo(b * w, h - b * h)
        ctx.stroke()
    }
}

// hist = [R, G, B, L] (0…1); channel 0: R, G and B together, 1…3: that one
function histogram(ctx, w, h, hist, channel) {
    if (!hist || hist.length < 3) return
    const colors = ["rgba(255,59,48,0.30)", "rgba(52,199,89,0.30)", "rgba(10,132,255,0.30)"]
    const mono = hist.length >= 3 && sameArrays(hist[0], hist[1]) && sameArrays(hist[1], hist[2])
    let sets = []
    if (mono) sets = [[0, "rgba(128,128,128,0.35)"]]
    else if (channel === 0) sets = [[0, colors[0]], [1, colors[1]], [2, colors[2]]]
    else sets = [[channel - 1, colors[channel - 1]]]
    for (const s of sets) {
        const bins = hist[s[0]]
        const n = bins.length
        if (n < 2) continue
        ctx.fillStyle = s[1]
        ctx.beginPath()
        ctx.moveTo(0, h)
        for (let k = 0; k < n; ++k) ctx.lineTo(k / (n - 1) * w, h - Math.min(1, bins[k]) * h * 0.92)
        ctx.lineTo(w, h)
        ctx.closePath()
        ctx.fill()
    }
}

function sameArrays(a, b) {
    if (!a || !b || a.length !== b.length) return false
    for (let i = 0; i < a.length; i += 7) if (Math.abs(a[i] - b[i]) > 1e-6) return false
    return true
}

// a curve given as samples (0…1) over the whole width
function samples(ctx, w, h, values, color, width) {
    if (!values || values.length < 2) return
    ctx.strokeStyle = color
    ctx.lineWidth = width
    ctx.beginPath()
    for (let k = 0; k < values.length; ++k) {
        const x = k / (values.length - 1) * w, y = (1 - Math.min(1, Math.max(0, values[k]))) * h
        if (k === 0) ctx.moveTo(x, y)
        else ctx.lineTo(x, y)
    }
    ctx.stroke()
}
