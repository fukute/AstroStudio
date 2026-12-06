// The quality of every frame (Moon and planets): orange = frames to stack, a dotted line at the threshold,
// the frame shown marked; click to show a frame
import QtQuick
import QtQuick.Controls
import AstroCore

Rectangle {
    id: root
    color: Theme.panel
    border.color: Theme.separator

    Connections {
        target: Planetary
        function onAnalyzedChanged() { canvas.requestPaint() }
        function onSettingsChanged() { canvas.requestPaint() }
        function onFrameChanged() { canvas.requestPaint() }
    }
    Connections {
        target: Theme
        function onChanged() { canvas.requestPaint() }
    }

    Canvas {
        id: canvas
        anchors.fill: parent
        anchors.margins: 2
        onPaint: {
            const ctx = getContext("2d")
            ctx.reset()
            const q = Planetary.quality
            const n = q.length
            if (n === 0) return
            const w = width, h = height, t = Planetary.threshold
            // one column per pixel: the best frame in it
            const cols = Math.max(1, Math.min(n, Math.floor(w)))
            for (let c = 0; c < cols; ++c) {
                const a = Math.floor(c * n / cols), b = Math.max(a + 1, Math.floor((c + 1) * n / cols))
                let m = 0
                for (let i = a; i < b; ++i) m = Math.max(m, q[i])
                ctx.fillStyle = m >= t && m > 0 ? "rgba(255,149,0,0.9)" : (Theme.dark ? "rgba(150,150,155,0.6)" : "rgba(120,120,125,0.5)")
                const x = c * w / cols
                ctx.fillRect(x, h - m * (h - 2), Math.max(1, w / cols - (cols > 200 ? 0 : 1)), m * (h - 2))
            }
            ctx.strokeStyle = Theme.dark ? "rgba(255,255,255,0.6)" : "rgba(0,0,0,0.5)"
            ctx.setLineDash([4, 3])
            ctx.beginPath()
            ctx.moveTo(0, h - t * (h - 2))
            ctx.lineTo(w, h - t * (h - 2))
            ctx.stroke()
            ctx.setLineDash([])
            ctx.strokeStyle = Theme.accent
            ctx.lineWidth = 2
            const fx = (Planetary.frameIndex + 0.5) / n * w
            ctx.beginPath()
            ctx.moveTo(fx, 0)
            ctx.lineTo(fx, h)
            ctx.stroke()
        }
    }
    MouseArea {
        anchors.fill: parent
        onPressed: function(m) { pick(m.x) }
        onPositionChanged: function(m) { if (pressed) pick(m.x) }
        function pick(x) {
            const n = Planetary.quality.length
            if (n > 0) Planetary.frameIndex = Math.max(0, Math.min(n - 1, Math.floor(x / width * n)))
        }
    }
    ToolTip.visible: hover.hovered
    ToolTip.text: I18n.t("クリックでそのフレームを表示")
    HoverHandler { id: hover }
}
