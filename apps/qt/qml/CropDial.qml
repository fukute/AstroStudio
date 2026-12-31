// Phones, 切り抜き・回転 (CropDial of the iPhone app): a scale below the image, moved sideways, turns the frame finely
// (0.1° for 1 point), quarter turns beside it; a double tap: 0°
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore
import "CropMath.js" as CropMath

RowLayout {
    id: root
    readonly property real imageW: Adjust.beforeImage ? Adjust.beforeImage.width : 1
    readonly property real imageH: Adjust.beforeImage ? Adjust.beforeImage.height : 1
    readonly property real angle: { Adjust.revision; const v = parseFloat(Adjust.value(-1, "angle")); return isNaN(v) ? 0 : v }
    readonly property real fine: CropMath.lean(angle)
    readonly property bool inside: { Adjust.revision; return CropMath.isInside(Adjust.value(-1, "inside")) }
    readonly property bool level: Math.abs(fine) < 0.05
    spacing: 6
    implicitHeight: 58

    function rect() { return CropMath.read(k => Adjust.value(-1, k), imageW, imageH) }
    function store(v) { for (const k in v) Adjust.setValue(-1, k, Number(v[k]).toFixed(k === "angle" ? 2 : 6)) }
    function set(f, quarter) { store(CropMath.turned(rect(), quarter + Math.min(44.9, Math.max(-44.9, f)), imageW, imageH, inside)) }

    component Turn: IconButton {
        property bool clockwise: false
        iconName: "rotate"
        tint: Theme.accent
        implicitWidth: 48
        implicitHeight: 48
        transform: Scale { xScale: clockwise ? 1 : -1; origin.x: 24 }
        onClicked: root.store(CropMath.quarter(root.rect(), clockwise, root.imageW, root.imageH, root.inside))
    }

    Turn { tip: I18n.t("左に 90°") }
    Item {
        Layout.fillWidth: true
        Layout.fillHeight: true
        Label {
            id: number
            anchors.horizontalCenter: parent.horizontalCenter
            y: 3
            text: (root.level ? 0 : root.fine).toFixed(1) + "°"
            font.pixelSize: 15
            font.bold: true
            color: root.level ? Theme.success : Theme.text
        }
        Canvas {
            id: ruler
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 6
            height: 24
            property real fine: root.fine
            onFineChanged: requestPaint()
            onWidthChanged: requestPaint()
            onPaint: {
                const ctx = getContext("2d"), mid = width / 2
                ctx.reset()
                for (let k = -45; k <= 45; ++k) {
                    const x = mid + (k - fine) * 10, h = k % 10 === 0 ? 16 : k % 5 === 0 ? 11 : 6
                    if (x < 0 || x > width) continue
                    ctx.strokeStyle = k === 0 ? Theme.success : Theme.secondary
                    ctx.lineWidth = k === 0 ? 2 : 1
                    ctx.beginPath(); ctx.moveTo(x, height - h); ctx.lineTo(x, height); ctx.stroke()
                }
                ctx.strokeStyle = Theme.accent
                ctx.lineWidth = 2
                ctx.beginPath(); ctx.moveTo(mid, 0); ctx.lineTo(mid, height); ctx.stroke()
            }
        }
        MouseArea {
            anchors.fill: parent
            preventStealing: true
            property real startX
            property real startFine
            property real quarter
            onPressed: function(m) { startX = m.x; startFine = root.fine; quarter = root.angle - root.fine }
            onPositionChanged: function(m) {
                let f = startFine - (m.x - startX) / 10
                if (Math.abs(f) < 0.15) f = 0
                root.set(f, quarter)
            }
            onDoubleClicked: root.set(0, root.angle - root.fine)
        }
    }
    Turn { clockwise: true; tip: I18n.t("右に 90°") }
}
