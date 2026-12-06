// A histogram: bins = [R[], G[], B[], L[]] (bins 0..1 of the brightest bin), with R / G / B / luminance and log
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore

ColumnLayout {
    id: root
    property var bins: []
    property bool logScale: false
    property var shown: [true, true, true, true]
    spacing: 4

    onBinsChanged: canvas.requestPaint()
    onLogScaleChanged: canvas.requestPaint()
    onShownChanged: canvas.requestPaint()
    Connections {
        target: Theme
        function onChanged() { canvas.requestPaint() }
    }

    Rectangle {
        Layout.fillWidth: true
        Layout.fillHeight: true
        color: Theme.panel
        border.color: Theme.separator
        radius: 4
        Canvas {
            id: canvas
            anchors.fill: parent
            anchors.margins: 1
            onPaint: {
                const ctx = getContext("2d")
                ctx.reset()
                const w = width, h = height
                const colors = ["rgba(255,59,48,0.55)", "rgba(52,199,89,0.55)", "rgba(10,132,255,0.55)",
                                Theme.dark ? "rgba(230,230,230,0.8)" : "rgba(60,60,60,0.8)"]
                if (!root.bins || root.bins.length < 4) return
                for (let c = 0; c < 4; ++c) {
                    if (!root.shown[c]) continue
                    const bins = root.bins[c]
                    const n = bins.length
                    ctx.beginPath()
                    ctx.moveTo(0, h)
                    for (let k = 0; k < n; ++k) {
                        let v = bins[k]
                        if (root.logScale) v = Math.log(1 + v * 1000) / Math.log(1001)
                        ctx.lineTo(k / (n - 1) * w, h - Math.min(1, v) * (h - 2))
                    }
                    ctx.lineTo(w, h)
                    ctx.closePath()
                    if (c < 3) {
                        ctx.fillStyle = colors[c]
                        ctx.fill()
                    } else {
                        ctx.strokeStyle = colors[c]
                        ctx.lineWidth = 1.2
                        ctx.stroke()
                    }
                }
            }
        }
    }
    RowLayout {
        spacing: 2
        Repeater {
            model: ["R", "G", "B", I18n.t("輝度")]
            delegate: CheckBox {
                text: modelData
                checked: root.shown[index]
                onToggled: {
                    const s = root.shown.slice()
                    s[index] = checked
                    root.shown = s
                }
            }
        }
        CheckBox {
            text: I18n.t("対数")
            checked: root.logScale
            onToggled: root.logScale = checked
        }
    }
}
