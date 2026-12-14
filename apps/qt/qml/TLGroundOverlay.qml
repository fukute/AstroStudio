// The ground of a landscape (地上マスク, the GroundTool of the macOS app): the ridge traced on the whole photo.
// Click to add a point on the ridge, drag a point to move it, Alt + click a point to remove it. The line goes
// on level from the first and the last point to the edges of the photo; the ground below it is shaded.
import QtQuick
import AstroCore 1.0

Item {
    id: root
    property var viewer                  // the AstroImageView below
    readonly property int vrev: viewer ? viewer.viewRevision : 0
    property var points: Timelapse.ground   // fractions of the photo, by x
    property int dragging: -1

    function toItem(f) { vrev; return viewer.fractionToItem(f.x, f.y) }
    function toFraction(x, y) {
        const f = viewer.itemToFraction(x, y)
        return Qt.point(Math.min(1, Math.max(0, f.x)), Math.min(1, Math.max(0, f.y)))
    }
    function copy() {
        const out = []
        for (let k = 0; k < points.length; ++k) out.push(Qt.point(points[k].x, points[k].y))
        return out
    }
    function hit(x, y) {
        let best = -1, bestD = 10
        for (let k = 0; k < points.length; ++k) {
            const p = toItem(points[k])
            const d = Math.hypot(p.x - x, p.y - y)
            if (d < bestD) { best = k; bestD = d }
        }
        return best
    }

    onPointsChanged: canvas.requestPaint()
    onVrevChanged: canvas.requestPaint()
    onDraggingChanged: canvas.requestPaint()

    Canvas {
        id: canvas
        anchors.fill: parent
        onWidthChanged: requestPaint()
        onHeightChanged: requestPaint()
        onPaint: {
            const ctx = getContext("2d")
            ctx.reset()
            if (!root.viewer) return
            const pts = []
            for (let k = 0; k < root.points.length; ++k) pts.push(root.toItem(root.points[k]))
            if (pts.length >= 2) {
                const left = root.toItem(Qt.point(0, root.points[0].y))
                const right = root.toItem(Qt.point(1, root.points[root.points.length - 1].y))
                const bottomR = root.toItem(Qt.point(1, 1)), bottomL = root.toItem(Qt.point(0, 1))
                // the ground: shaded
                ctx.beginPath()
                ctx.moveTo(left.x, left.y)
                for (const p of pts) ctx.lineTo(p.x, p.y)
                ctx.lineTo(right.x, right.y)
                ctx.lineTo(bottomR.x, bottomR.y)
                ctx.lineTo(bottomL.x, bottomL.y)
                ctx.closePath()
                ctx.fillStyle = Qt.rgba(1.0, 0.58, 0.0, 0.28)
                ctx.fill()
                // the ridge
                ctx.beginPath()
                ctx.moveTo(left.x, left.y)
                for (const p of pts) ctx.lineTo(p.x, p.y)
                ctx.lineTo(right.x, right.y)
                ctx.lineWidth = 3.4
                ctx.strokeStyle = Qt.rgba(0, 0, 0, 0.55)
                ctx.stroke()
                ctx.lineWidth = 1.8
                ctx.strokeStyle = Qt.rgba(1, 1, 1, 0.95)
                ctx.stroke()
            }
            for (let k = 0; k < pts.length; ++k) {
                ctx.beginPath()
                ctx.arc(pts[k].x, pts[k].y, 5, 0, 2 * Math.PI)
                ctx.fillStyle = k === root.dragging ? Qt.rgba(0, 0, 0, 0.4) : "white"
                ctx.fill()
                ctx.lineWidth = 1.5
                ctx.strokeStyle = k === root.dragging ? "white" : Qt.rgba(0, 0, 0, 0.7)
                ctx.stroke()
            }
        }
    }

    MouseArea {
        anchors.fill: parent
        hoverEnabled: true
        acceptedButtons: Qt.LeftButton
        cursorShape: root.hit(mouseX, mouseY) >= 0 ? Qt.OpenHandCursor : Qt.CrossCursor
        onPressed: function(m) {
            const pts = root.copy()
            const k = root.hit(m.x, m.y)
            if (k >= 0) {
                if (m.modifiers & Qt.AltModifier) {   // remove the point
                    pts.splice(k, 1)
                    Timelapse.setGroundPoints(pts)
                    return
                }
                root.dragging = k
                return
            }
            // a new point on the ridge (kept in order from left to right)
            const f = root.toFraction(m.x, m.y)
            let at = pts.length
            for (let i = 0; i < pts.length; ++i) if (pts[i].x > f.x) { at = i; break }
            pts.splice(at, 0, f)
            root.dragging = at
            Timelapse.setGroundPoints(pts)
        }
        onPositionChanged: function(m) {
            if (!pressed || root.dragging < 0) return
            const pts = root.copy()
            const k = root.dragging
            if (k >= pts.length) return
            const f = root.toFraction(m.x, m.y)
            // stays between its neighbours (the order from left to right)
            const lo = k > 0 ? pts[k - 1].x + 0.0005 : 0
            const hi = k + 1 < pts.length ? pts[k + 1].x - 0.0005 : 1
            pts[k] = Qt.point(Math.min(Math.max(f.x, lo), Math.max(lo, hi)), f.y)
            Timelapse.setGroundPoints(pts)
        }
        onReleased: root.dragging = -1
    }
}
