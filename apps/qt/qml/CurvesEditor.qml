// The tone curve editor of the macOS app (CurveEditorView): RGB / R / G / B, the histogram of the input
// behind the curve. Drag a point, click an empty place to add one, drag a point out of the frame to remove it.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore
import "CurveDraw.js" as CurveDraw

ColumnLayout {
    id: root
    property var target: Studio      // value(step, key) / setValue(step, key, value) / revision
    property int step: -1
    property var histogram: []        // [R, G, B, L] 0…1 (the input of the process)
    property int channel: 0
    spacing: 8

    readonly property string key: ["curve", "curveR", "curveG", "curveB"][channel]
    readonly property string text: { root.target.revision; return root.target.value(root.step, key) || "0,0;1,1" }
    property var pts: parse(text)
    property int dragIndex: -1
    property bool removed: false
    // phones: the height of the panel the curve is in (the whole curve is seen at once, without scrolling)
    readonly property real viewHeight: {
        for (let p = root.parent; p; p = p.parent) if (p.contentY !== undefined) return p.height
        return 0
    }
    // room around the plot, so that the points at its edges are taken hold of from all sides
    readonly property int pad: Files.mobile ? 16 : 10

    onTextChanged: { if (dragIndex < 0) pts = parse(text); canvas.requestPaint() }
    onHistogramChanged: canvas.requestPaint()
    onChannelChanged: { pts = parse(text); canvas.requestPaint() }
    Connections {
        target: Theme
        function onChanged() { canvas.requestPaint() }
    }

    function parse(t) {
        let out = []
        for (const item of String(t).split(";")) {
            const xy = item.split(",")
            if (xy.length === 2) {
                const x = parseFloat(xy[0]), y = parseFloat(xy[1])
                if (!isNaN(x) && !isNaN(y)) out.push({ x: Math.min(1, Math.max(0, x)), y: Math.min(1, Math.max(0, y)) })
            }
        }
        out.sort((a, b) => a.x - b.x)
        return out.length >= 2 ? out : [{ x: 0, y: 0 }, { x: 1, y: 1 }]
    }
    function num(d) { return d.toFixed(4).replace(/0+$/, "").replace(/\.$/, "") }
    function format(p) { return p.map(q => num(q.x) + "," + num(q.y)).join(";") }

    // the monotone cubic curve of the core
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

    Segmented {
        Layout.fillWidth: true
        stretch: true
        model: [{ value: 0, text: "RGB" }, { value: 1, text: "R" }, { value: 2, text: "G" }, { value: 3, text: "B" }]
        current: root.channel
        onActivated: function(v) { root.channel = v }
    }

    Rectangle {
        id: frame
        Layout.fillWidth: true
        Layout.preferredHeight: !Files.mobile ? width : Math.round(Math.max(116, Math.min(width * 0.8, root.viewHeight > 0 ? root.viewHeight - 52 : width)))
        color: Theme.panel
        border.color: Qt.rgba(0.5, 0.5, 0.5, 0.4)
        radius: 4
        Canvas {
            id: canvas
            anchors.fill: parent
            anchors.margins: 1
            onPaint: {
                const ctx = getContext("2d")
                ctx.reset()
                const w = width - 2 * root.pad, h = height - 2 * root.pad
                ctx.translate(root.pad, root.pad)
                ctx.strokeStyle = "rgba(128,128,128,0.35)"
                ctx.lineWidth = 1
                ctx.strokeRect(0.5, 0.5, w - 1, h - 1)
                CurveDraw.grid(ctx, w, h, Theme)
                CurveDraw.histogram(ctx, w, h, root.histogram, root.channel)
                const colors = [Theme.text, "#ff3b30", "#34c759", "#0a84ff"]
                ctx.strokeStyle = colors[root.channel]
                ctx.lineWidth = 2
                ctx.beginPath()
                for (let k = 0; k <= 200; ++k) {
                    const x = k / 200
                    const y = root.evaluate(root.pts, x)
                    if (k === 0) ctx.moveTo(x * w, (1 - y) * h)
                    else ctx.lineTo(x * w, (1 - y) * h)
                }
                ctx.stroke()
                ctx.fillStyle = Theme.accent
                for (let i = 0; i < root.pts.length; ++i) {
                    const r = (i === root.dragIndex ? 6 : 4.5) * (Files.mobile ? 1.35 : 1)
                    ctx.beginPath()
                    ctx.arc(root.pts[i].x * w, (1 - root.pts[i].y) * h, r, 0, 2 * Math.PI)
                    ctx.fill()
                }
            }
        }
        MouseArea {
            id: area
            // (a little beyond the frame; positions below are those of the plot)
            anchors.fill: parent
            anchors.margins: Files.mobile ? -8 : 0
            readonly property real inset: root.pad - anchors.margins + 1
            readonly property real w: width - 2 * inset
            readonly property real h: height - 2 * inset
            // (a finger: scrolling the panel over the curve changes nothing; a tap adds a point, a point is dragged)
            preventStealing: !Files.mobile || root.dragIndex >= 0
            function toCurve(mx, my) {
                return { x: Math.min(1, Math.max(0, mx / w)), y: Math.min(1, Math.max(0, 1 - my / h)) }
            }
            onPressed: function(event) {
                const mouse = { x: event.x - inset, y: event.y - inset }
                root.removed = false
                let best = -1, bestD = Files.mobile ? 30 : 12
                for (let i = 0; i < root.pts.length; ++i) {
                    const d = Math.hypot(root.pts[i].x * w - mouse.x, (1 - root.pts[i].y) * h - mouse.y)
                    if (d < bestD) { bestD = d; best = i }
                }
                hadPoint = best >= 0
                press = Qt.point(mouse.x, mouse.y)
                offset = Files.mobile && best >= 0 ? Qt.point(root.pts[best].x * w - mouse.x, (1 - root.pts[best].y) * h - mouse.y)
                                                   : Qt.point(0, 0)
                if (best >= 0) root.dragIndex = best
                else if (!Files.mobile) add(mouse)
                canvas.requestPaint()
            }
            property bool hadPoint: false
            property point press
            property point offset
            onClicked: function(event) {
                const mouse = { x: event.x - inset, y: event.y - inset }
                if (!Files.mobile || hadPoint || Math.hypot(mouse.x - press.x, mouse.y - press.y) > 12) return
                add(mouse)
                root.dragIndex = -1
            }
            function add(mouse) {
                const np = toCurve(mouse.x, mouse.y)
                let idx = root.pts.findIndex(p => p.x > np.x)
                if (idx < 0) idx = root.pts.length
                if (idx === 0 || idx === root.pts.length) return  // outside the end points
                if (np.x - root.pts[idx - 1].x < 0.01 || root.pts[idx].x - np.x < 0.01) return
                let list = root.pts.slice()
                list.splice(idx, 0, np)
                root.pts = list
                root.dragIndex = idx
                root.target.setValue(root.step, root.key, root.format(list))
                canvas.requestPaint()
            }
            onCanceled: { root.dragIndex = -1; root.removed = false; canvas.requestPaint() }
            onPositionChanged: function(event) {
                const mouse = { x: event.x - inset, y: event.y - inset }
                const i = root.dragIndex
                if (i < 0 || root.removed) return
                let list = root.pts.slice()
                const px = mouse.x + offset.x, py = mouse.y + offset.y, far = Files.mobile ? 44 : 24
                const outside = px < -far || py < -far || px > w + far || py > h + far
                if (outside && i !== 0 && i !== list.length - 1 && list.length > 2) {
                    list.splice(i, 1)
                    root.removed = true
                    root.dragIndex = -1
                    root.pts = list
                    root.target.setValue(root.step, root.key, root.format(list))
                    canvas.requestPaint()
                    return
                }
                let p = toCurve(mouse.x + offset.x, mouse.y + offset.y)
                const lo = i === 0 ? 0 : list[i - 1].x + 0.01
                const hi = i === list.length - 1 ? 1 : list[i + 1].x - 0.01
                p.x = Math.min(hi, Math.max(lo, p.x))
                list[i] = p
                root.pts = list
                root.target.setValue(root.step, root.key, root.format(list))
                canvas.requestPaint()
            }
            onReleased: {
                root.dragIndex = -1
                root.removed = false
                root.pts = root.parse(root.text)
                canvas.requestPaint()
            }
        }
    }

    RowLayout {
        Layout.fillWidth: true
        Button {
            text: I18n.t("このカーブをリセット")
            onClicked: root.target.setValue(root.step, root.key, "0,0;1,1")
        }
        Item { Layout.fillWidth: true }
        Label {
            text: I18n.t("%@ 点", [root.pts.length])
            color: Theme.secondary
            font.pixelSize: 11
        }
    }
    Label {
        text: I18n.t("点をドラッグして調整、空いている所をクリックして点を追加、枠の外へドラッグして削除します。")
        color: Theme.secondary
        font.pixelSize: 11
        wrapMode: Text.WordWrap
        Layout.fillWidth: true
    }
}
