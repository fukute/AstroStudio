// The histogram of the macOS app (HistogramView): bins = [R[], G[], B[], L[]] (0..1 of the highest bin),
// R / G / B / luminance, log scale and the peak (the most frequent brightness, usually the sky background)
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore

ColumnLayout {
    id: root
    property var bins: []
    property string title: ""        // what it shows ("（カーブ の結果）")
    property bool header: true
    property bool foldable: false    // phones: the title shows / hides it; the switches open with their button
    property bool folded: false
    property bool switches: false
    property bool options: true      // the channel / log / peak switches below
    property int plotHeight: 110
    property bool logScale: false
    property bool peaks: false
    property var shown: [true, true, true, true]
    spacing: 4

    onBinsChanged: canvas.requestPaint()
    onLogScaleChanged: canvas.requestPaint()
    onPeaksChanged: canvas.requestPaint()
    onShownChanged: canvas.requestPaint()
    Connections {
        target: Theme
        function onChanged() { canvas.requestPaint() }
    }

    RowLayout {
        visible: root.header
        Layout.fillWidth: true
        spacing: 6
        Label { text: I18n.t("ヒストグラム"); font.bold: true }
        Label {
            text: root.title
            color: Theme.secondary
            font.pixelSize: 11
            elide: Text.ElideRight
            Layout.fillWidth: true
        }
        IconButton {
            visible: root.foldable && root.options && !root.folded
            iconName: "slider"
            iconSize: 14
            tint: root.switches ? Theme.accent : Theme.secondary
            onClicked: root.switches = !root.switches
            tip: I18n.t("表示する色・対数・ピーク")
        }
        IconButton {
            visible: root.foldable
            iconName: "chevronLeft"
            rotation: root.folded ? -90 : 90
            iconSize: 14
            tint: Theme.secondary
            onClicked: root.folded = !root.folded
            tip: root.folded ? I18n.t("ヒストグラムを表示") : I18n.t("ヒストグラムを隠す")
        }
        TapHandler { enabled: root.foldable; onTapped: root.folded = !root.folded }
    }

    Rectangle {
        visible: !root.folded
        Layout.fillWidth: true
        Layout.preferredHeight: root.plotHeight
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
                const fills = ["rgba(255,59,48,0.5)", "rgba(52,199,89,0.5)", "rgba(10,132,255,0.5)"]
                const lines = ["rgb(255,59,48)", "rgb(52,199,89)", "rgb(10,132,255)",
                               Theme.dark ? "rgba(230,230,230,0.85)" : "rgba(60,60,60,0.85)"]
                if (!root.bins || root.bins.length < 4) return
                const scale = v => root.logScale ? Math.log(1 + v * 1000) / Math.log(1001) : v
                for (let c = 0; c < 4; ++c) {
                    if (!root.shown[c]) continue
                    const bins = root.bins[c]
                    const n = bins.length
                    ctx.beginPath()
                    ctx.moveTo(0, h)
                    for (let k = 0; k < n; ++k) ctx.lineTo(k / (n - 1) * w, h - Math.min(1, scale(bins[k])) * (h - 2))
                    ctx.lineTo(w, h)
                    ctx.closePath()
                    if (c < 3) {
                        ctx.fillStyle = fills[c]
                        ctx.fill()
                    } else {
                        ctx.strokeStyle = lines[3]
                        ctx.lineWidth = 1.2
                        ctx.stroke()
                    }
                }
                if (root.peaks) {
                    for (let c = 0; c < 4; ++c) {
                        if (!root.shown[c]) continue
                        const bins = root.bins[c]
                        let best = 1
                        for (let k = 1; k < bins.length - 1; ++k) if (bins[k] > bins[best]) best = k
                        const x = Math.round(best / (bins.length - 1) * w) + 0.5
                        ctx.strokeStyle = lines[c]
                        ctx.lineWidth = 1
                        for (let y = 0; y < h; y += 6) {
                            ctx.beginPath(); ctx.moveTo(x, y); ctx.lineTo(x, Math.min(h, y + 3)); ctx.stroke()
                        }
                    }
                }
            }
        }
    }
    Flow {
        visible: root.options && !root.folded && (!root.foldable || root.switches)
        Layout.fillWidth: true
        spacing: 0
        Repeater {
            model: ["R", "G", "B", I18n.t("輝度")]
            delegate: CheckBox {
                text: modelData
                checked: root.shown[index]
                font.pixelSize: 11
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
            font.pixelSize: 11
            onToggled: root.logScale = checked
            ToolTip.visible: hovered
            ToolTip.delay: 600
            ToolTip.text: I18n.t("縦軸（画素数）を対数で表示します。少ない画素数の部分も見えます")
        }
        CheckBox {
            text: I18n.t("ピーク")
            checked: root.peaks
            font.pixelSize: 11
            onToggled: root.peaks = checked
            ToolTip.visible: hovered
            ToolTip.delay: 600
            ToolTip.text: I18n.t("最も多い明るさ（ふつうは空の背景）を表示します")
        }
    }
}
