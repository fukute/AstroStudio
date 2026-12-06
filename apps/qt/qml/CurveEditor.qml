// A tone curve: control points "x,y;x,y;…" (0…1), drawn as the monotone cubic curve of the core
import QtQuick
import QtQuick.Controls
import AstroCore

Item {
    id: root
    property string points: "0,0;1,1"
    signal edited(string text)

    property var pts: parse(points)
    property int dragging: -1

    onPointsChanged: { if (dragging < 0) { pts = parse(points); canvas.requestPaint() } }

    Connections {
        target: Theme
        function onChanged() { canvas.requestPaint() }
    }

    function parse(text) {
        let out = []
        for (const item of text.split(";")) {
            const xy = item.split(",")
            if (xy.length === 2) {
                const x = parseFloat(xy[0]), y = parseFloat(xy[1])
                if (!isNaN(x) && !isNaN(y)) out.push({ x: Math.min(1, Math.max(0, x)), y: Math.min(1, Math.max(0, y)) })
            }
        }
        out.sort((a, b) => a.x - b.x)
        return out.length >= 2 ? out : [{ x: 0, y: 0 }, { x: 1, y: 1 }]
    }

    function num(d) {
        let t = d.toFixed(4)
        return t.replace(/0+$/, "").replace(/\.$/, "")
    }

    function format(p) { return p.map(q => num(q.x) + "," + num(q.y)).join(";") }

    function evaluate(p, x) {
        const n = p.length
        if (n < 2) return x
        if (x <= p[0].x) return p[0].y
        if (x >= p[n - 1].x) return p[n - 1].y
        let d = [], m = []
        for (let i = 0; i < n - 1; ++i) d.push((p[i + 1].y - p[i].y) / Math.max(1e-9, p[i + 1].x - p[i].x))
        for (let i = 0; i < n; ++i) m.push(0)
        m[0] = d[0]
        m[n - 1] = d[n - 2]
        for (let i = 1; i < n - 1; ++i) m[i] = d[i - 1] * d[i] <= 0 ? 0 : (d[i - 1] + d[i]) / 2
        for (let i = 0; i < n - 1; ++i) {
            if (d[i] === 0) { m[i] = 0; m[i + 1] = 0; continue }
            const a = m[i] / d[i], b = m[i + 1] / d[i]
            const s = a * a + b * b
            if (s > 9) {
                const t = 3 / Math.sqrt(s)
                m[i] = t * a * d[i]
                m[i + 1] = t * b * d[i]
            }
        }
        let i = 0
        while (i + 2 < n && x > p[i + 1].x) i++
        const h = p[i + 1].x - p[i].x
        const t = (x - p[i].x) / h, t2 = t * t, t3 = t2 * t
        const y = (2 * t3 - 3 * t2 + 1) * p[i].y + (t3 - 2 * t2 + t) * h * m[i]
                + (-2 * t3 + 3 * t2) * p[i + 1].y + (t3 - t2) * h * m[i + 1]
        return Math.min(1, Math.max(0, y))
    }

    function toPoint(px, py) {
        return { x: Math.min(1, Math.max(0, px / width)), y: Math.min(1, Math.max(0, 1 - py / height)) }
    }

    function nearest(px, py) {
        let best = -1, bestD = 12 * 12
        for (let i = 0; i < pts.length; ++i) {
            const dx = pts[i].x * width - px, dy = (1 - pts[i].y) * height - py
            const dd = dx * dx + dy * dy
            if (dd < bestD) { bestD = dd; best = i }
        }
        return best
    }

    Rectangle {
        anchors.fill: parent
        color: Theme.panel
        border.color: Theme.separator
        radius: 3
    }

    Canvas {
        id: canvas
        anchors.fill: parent
        onPaint: {
            const ctx = getContext("2d")
            ctx.reset()
            const w = width, h = height
            ctx.strokeStyle = Qt.rgba(Theme.text.r, Theme.text.g, Theme.text.b, 0.10)
            ctx.lineWidth = 1
            for (let k = 1; k < 4; ++k) {
                ctx.beginPath(); ctx.moveTo(w * k / 4, 0); ctx.lineTo(w * k / 4, h); ctx.stroke()
                ctx.beginPath(); ctx.moveTo(0, h * k / 4); ctx.lineTo(w, h * k / 4); ctx.stroke()
            }
            ctx.strokeStyle = Qt.rgba(Theme.text.r, Theme.text.g, Theme.text.b, 0.22)
            ctx.beginPath(); ctx.moveTo(0, h); ctx.lineTo(w, 0); ctx.stroke()
            ctx.strokeStyle = Theme.accent
            ctx.lineWidth = 2
            ctx.beginPath()
            const steps = Math.max(40, Math.round(w / 2))
            for (let k = 0; k <= steps; ++k) {
                const x = k / steps
                const y = root.evaluate(root.pts, x)
                if (k === 0) ctx.moveTo(x * w, (1 - y) * h)
                else ctx.lineTo(x * w, (1 - y) * h)
            }
            ctx.stroke()
            ctx.fillStyle = Theme.text
            for (const p of root.pts) {
                ctx.beginPath()
                ctx.arc(p.x * w, (1 - p.y) * h, 4, 0, 2 * Math.PI)
                ctx.fill()
            }
        }
    }

    MouseArea {
        anchors.fill: parent
        preventStealing: true
        onPressed: function(mouse) {
            let i = root.nearest(mouse.x, mouse.y)
            if (i < 0) {
                const p = root.toPoint(mouse.x, mouse.y)
                let list = root.pts.slice()
                list.push(p)
                list.sort((a, b) => a.x - b.x)
                i = list.indexOf(p)
                root.pts = list
            }
            root.dragging = i
            canvas.requestPaint()
        }
        onPositionChanged: function(mouse) {
            if (root.dragging < 0) return
            let list = root.pts.slice()
            const i = root.dragging
            let p = root.toPoint(mouse.x, mouse.y)
            // a point stays between its neighbours; the ends keep their x
            const lo = i > 0 ? list[i - 1].x + 0.005 : 0
            const hi = i < list.length - 1 ? list[i + 1].x - 0.005 : 1
            p.x = i === 0 ? (list.length > 1 ? Math.min(p.x, hi) : p.x) : (i === list.length - 1 ? Math.max(p.x, lo) : Math.min(hi, Math.max(lo, p.x)))
            list[i] = p
            root.pts = list
            canvas.requestPaint()
        }
        onReleased: {
            if (root.dragging >= 0) {
                root.dragging = -1
                root.edited(root.format(root.pts))
            }
        }
        onDoubleClicked: function(mouse) {
            const i = root.nearest(mouse.x, mouse.y)
            if (i > 0 && i < root.pts.length - 1) {
                let list = root.pts.slice()
                list.splice(i, 1)
                root.pts = list
                canvas.requestPaint()
                root.edited(root.format(list))
            }
        }
    }
}
