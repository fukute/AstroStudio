// The polar camera's picture fitted into the view (or enlarged about the axis / the tracked star) with the solution
// drawn on it: the stars and their names, the celestial pole, the turn so far, the RA axis and the target, the
// directions of altitude and azimuth; for the drift method the detected stars and the tracked one. A click picks a
// star (drift).
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore

Item {
    id: root
    clip: true
    readonly property real iw: Polar.pictureWidth
    readonly property real ih: Polar.pictureHeight
    readonly property real fit: iw > 0 && ih > 0 ? Math.min(width / iw, height / ih) : 1
    readonly property real sc: fit * Math.max(1, Polar.zoom)
    readonly property var focusPoint: Polar.method === "drift" ? Polar.driftStar : (Polar.axis || Polar.turnedAxis)
    readonly property real ox: Polar.zoom <= 1.001 ? (width - iw * sc) / 2 : width / 2 - (focusPoint ? focusPoint.x : iw / 2) * sc
    readonly property real oy: Polar.zoom <= 1.001 ? (height - ih * sc) / 2 : height / 2 - (focusPoint ? focusPoint.y : ih / 2) * sc

    Rectangle { anchors.fill: parent; color: "black" }
    Image {
        visible: Polar.pictureSerial > 0
        x: root.ox
        y: root.oy
        width: root.iw * root.sc
        height: root.ih * root.sc
        source: Polar.pictureSerial > 0 ? "image://polar/" + Polar.pictureSerial : ""
        cache: false
        smooth: true
        fillMode: Image.Stretch
    }
    ColumnLayout {
        visible: Polar.pictureSerial === 0
        anchors.centerIn: parent
        width: Math.min(parent.width - 60, 460)
        spacing: 10
        Icon { name: "target"; color: "#8e8e93"; implicitWidth: 42; implicitHeight: 42; Layout.alignment: Qt.AlignHCenter }
        Label {
            text: !Polar.connected ? I18n.t("カメラを選んで「接続して写す」を押してください") : I18n.t("最初のフレームを待っています…")
            color: "#a0a0a5"
            wrapMode: Text.WordWrap
            horizontalAlignment: Text.AlignHCenter
            Layout.fillWidth: true
        }
        Label {
            text: I18n.t("カメラがなくても、シミュレーター（極軸カメラ）で練習できます")
            color: "#8e8e93"
            font.pixelSize: 11
            wrapMode: Text.WordWrap
            horizontalAlignment: Text.AlignHCenter
            Layout.fillWidth: true
        }
    }

    Canvas {
        id: overlay
        anchors.fill: parent
        visible: Polar.pictureSerial > 0
        function vx(x) { return root.ox + x * root.sc }
        function vy(y) { return root.oy + y * root.sc }
        function label(ctx, text, x, y, color, size) {
            ctx.font = "600 " + (size || 12) + "px sans-serif"
            ctx.fillStyle = color
            ctx.textAlign = "left"
            ctx.textBaseline = "middle"
            ctx.fillText(text, x, y)
        }
        function cross(ctx, x, y, r, color, w) {
            ctx.strokeStyle = color
            ctx.lineWidth = w
            ctx.beginPath()
            ctx.moveTo(x - r, y)
            ctx.lineTo(x + r, y)
            ctx.moveTo(x, y - r)
            ctx.lineTo(x, y + r)
            ctx.stroke()
        }
        function circle(ctx, x, y, r, color, w) {
            ctx.strokeStyle = color
            ctx.lineWidth = w
            ctx.beginPath()
            ctx.arc(x, y, r, 0, 2 * Math.PI)
            ctx.stroke()
        }
        function arrow(ctx, x, y, dx, dy, text, color) {
            const l = 46
            const qx = x + dx * l, qy = y + dy * l
            const a = Math.atan2(dy, dx)
            ctx.strokeStyle = color
            ctx.globalAlpha = 0.75
            ctx.lineWidth = 1.2
            ctx.beginPath()
            ctx.moveTo(x, y)
            ctx.lineTo(qx, qy)
            for (const s of [2.6, -2.6]) {
                ctx.moveTo(qx, qy)
                ctx.lineTo(qx + 8 * Math.cos(a + s), qy + 8 * Math.sin(a + s))
            }
            ctx.stroke()
            ctx.globalAlpha = 1
            ctx.font = "10px sans-serif"
            ctx.fillStyle = color
            ctx.textAlign = "center"
            ctx.textBaseline = "middle"
            ctx.fillText(text, qx + dx * 12, qy + dy * 12)
        }
        function drawSolution(ctx) {
            if (!Polar.solved) return
            const s = Polar.solution
            if (Polar.showStars) {
                for (const st of s.stars || []) {
                    const x = vx(st.x), y = vy(st.y)
                    const r = Math.max(5, 9 - st.mag * 0.5)
                    ctx.globalAlpha = 0.7
                    circle(ctx, x, y, r, "#34c759", 1)
                    ctx.globalAlpha = 1
                    if (st.name && (st.mag < 6.5 || st.name === "Polaris"))
                        label(ctx, st.name === "Polaris" ? I18n.t("北極星 Polaris") : st.name, x + r + 3, y, "#34c759", 12)
                }
            }
            // the celestial pole
            if (s.pole) {
                const x = vx(s.pole.x), y = vy(s.pole.y)
                cross(ctx, x, y, 7, Qt.rgba(1, 1, 1, 0.9), 1)
                label(ctx, Polar.south ? I18n.t("天の南極") : I18n.t("天の北極"), x + 9, y - 9, Qt.rgba(1, 1, 1, 0.9), 11)
            }
            // the axis so far (turning) / the axis and the target
            if (Polar.step === 1 && Polar.turnedAxis) {
                const x = vx(Polar.turnedAxis.x), y = vy(Polar.turnedAxis.y)
                cross(ctx, x, y, 12, "#ffd60a", 1.5)
                label(ctx, I18n.t("回転の中心（%@°）", [Math.abs(Polar.turned || 0).toFixed(0)]), x + 14, y + 12, "#ffd60a", 11)
            }
            if (Polar.step === 2 && Polar.axis) {
                const ax = vx(Polar.axis.x), ay = vy(Polar.axis.y)
                const e = Polar.error
                if (e.targetX !== undefined) {
                    const tx = vx(e.targetX), ty = vy(e.targetY)
                    ctx.strokeStyle = Qt.rgba(0.2, 0.85, 0.95, 0.8)
                    ctx.lineWidth = 1.5
                    ctx.setLineDash([5, 4])
                    ctx.beginPath()
                    ctx.moveTo(tx, ty)
                    ctx.lineTo(ax, ay)
                    ctx.stroke()
                    ctx.setLineDash([])
                    for (const r of [6, 12]) circle(ctx, tx, ty, r, "#32d2f0", 2)
                    label(ctx, I18n.t("目標"), tx + 15, ty, "#32d2f0", 12)
                    // the directions of altitude / azimuth at the axis
                    arrow(ctx, ax, ay, e.upX, e.upY, I18n.t("高度＋"), "#ff9500")
                    arrow(ctx, ax, ay, e.eastX, e.eastY, I18n.t("東"), "#ff9500")
                }
                cross(ctx, ax, ay, 18, "#ff3b30", 2)
                circle(ctx, ax, ay, 4, "#ff3b30", 1.5)
                label(ctx, I18n.t("赤経軸"), ax + 20, ay + 14, "#ff3b30", 11)
            }
        }
        function drawDrift(ctx) {
            ctx.globalAlpha = 0.45
            for (const s of Polar.stars) circle(ctx, vx(s.x), vy(s.y), 5, "#34c759", 1)
            ctx.globalAlpha = 1
            const st = Polar.driftStar
            if (!st) return
            const x = vx(st.x), y = vy(st.y)
            const color = Polar.lost ? "#ff3b30" : "#ffd60a"
            circle(ctx, x, y, 14, color, 2)
            label(ctx, Polar.lost ? I18n.t("見失いました（クリックで選び直す）") : I18n.t("追いかけている星"), x + 18, y - 14, color, 11)
            const w = Polar.west
            if (w) {
                arrow(ctx, x, y, w.x, w.y, I18n.t("西"), "#ff9500")
                const n = Polar.mirrored ? { x: -w.y, y: w.x } : { x: w.y, y: -w.x }
                arrow(ctx, x, y, n.x, n.y, I18n.t("北"), "#32d2f0")
            }
        }
        onPaint: {
            const ctx = getContext("2d")
            ctx.reset()
            if (Polar.method === "drift") drawDrift(ctx)
            else drawSolution(ctx)
        }
        Connections {
            target: Polar
            function onSolutionChanged() { overlay.requestPaint() }
            function onRotateChanged() { overlay.requestPaint() }
            function onDriftChanged() { overlay.requestPaint() }
            function onPictureChanged() { overlay.requestPaint() }
            function onViewChanged() { overlay.requestPaint() }
            function onMethodChanged() { overlay.requestPaint() }
        }
        onWidthChanged: requestPaint()
        onHeightChanged: requestPaint()
    }
    MouseArea {
        anchors.fill: parent
        enabled: Polar.method === "drift" && Polar.pictureSerial > 0
        onClicked: function(m) { Polar.pickStar((m.x - root.ox) / root.sc, (m.y - root.oy) / root.sc) }
    }
}
