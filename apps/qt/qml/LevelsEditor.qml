// The levels editor of the macOS app (LevelsEditorView): the histogram of the input with the transfer
// curve, three triangles (black point, midtone, white point) to drag; RGB = all, R / G / B = colour balance.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore
import "CurveDraw.js" as CurveDraw

ColumnLayout {
    id: root
    property var target: Studio
    property int step: -1
    property var histogram: []
    property bool autoAvailable: false   // the input image is known (自動 buttons)
    signal autoRequested(bool linked)
    property int channel: 0
    spacing: 8

    readonly property string suffix: ["", "R", "G", "B"][channel]
    readonly property int rev: target.revision
    function v(name) { root.rev; const x = parseFloat(root.target.value(root.step, name + root.suffix)); return isNaN(x) ? 0 : x }
    readonly property real b: { rev; channel; return v("black") }
    readonly property real m: { rev; channel; return v("mid") }
    readonly property real w: { rev; channel; return v("white") }
    property int dragging: -1  // 0 black, 1 mid, 2 white
    // room beside the plot, so that the marks at its ends are taken hold of from both sides
    readonly property int pad: Files.mobile ? 20 : 10

    function num(d) { return Number(d).toFixed(4).replace(/0+$/, "").replace(/\.$/, "") }
    function set(name, value) { root.target.setValue(root.step, name + root.suffix, num(value)) }
    function params() {
        let p = {}
        for (const k of ["black", "mid", "white"])
            for (const s of ["", "R", "G", "B"]) p[k + s] = root.target.value(root.step, k + s)
        return p
    }

    onRevChanged: canvas.requestPaint()
    onChannelChanged: canvas.requestPaint()
    onHistogramChanged: canvas.requestPaint()
    Connections {
        target: Theme
        function onChanged() { canvas.requestPaint() }
    }

    Segmented {
        Layout.fillWidth: true
        stretch: true
        model: [{ value: 0, text: "RGB" }, { value: 1, text: "R" }, { value: 2, text: "G" }, { value: 3, text: "B" }]
        current: root.channel
        onActivated: function(v) { root.channel = v }
    }

    Rectangle {
        Layout.fillWidth: true
        Layout.preferredHeight: 200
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
                const hh = height - 22, ww = width - 2 * root.pad
                ctx.translate(root.pad, 0)
                ctx.save()
                CurveDraw.grid(ctx, ww, hh, Theme)
                CurveDraw.histogram(ctx, ww, hh, root.histogram, root.channel)
                const colors = [Theme.text, "#ff3b30", "#34c759", "#0a84ff"]
                CurveDraw.samples(ctx, ww, hh, Catalog.transferCurve("tone.levels", root.params(), root.channel, 256),
                                  colors[root.channel], 1.5)
                ctx.restore()
                const xs = [root.b, root.b + root.m * (root.w - root.b), root.w]
                const fills = ["black", "gray", "white"]
                for (let k = 0; k < 3; ++k) {
                    const px = Math.min(1, Math.max(0, xs[k])) * ww
                    ctx.beginPath()
                    ctx.moveTo(px, hh + 2)
                    ctx.lineTo(px - 7, height - 2)
                    ctx.lineTo(px + 7, height - 2)
                    ctx.closePath()
                    ctx.fillStyle = fills[k]
                    ctx.fill()
                    ctx.strokeStyle = "gray"
                    ctx.lineWidth = 1
                    ctx.stroke()
                }
            }
        }
        MouseArea {
            anchors.fill: parent
            anchors.leftMargin: Files.mobile ? -8 : 0
            anchors.rightMargin: anchors.leftMargin
            readonly property real inset: root.pad - anchors.leftMargin + 1
            readonly property real w: Math.max(1, width - 2 * inset)
            property var close: []      // marks (nearly) on top of each other: the direction tells which one
            // (a finger: a mark follows after a sideways move, so that scrolling the panel over it changes nothing)
            property bool following: false
            property real startX
            property real startY
            property real offset
            preventStealing: !Files.mobile || following
            onPressed: function(mouse) {
                const xs = [root.b, root.b + root.m * (root.w - root.b), root.w].map(x => Math.min(1, Math.max(0, x)))
                const start = (mouse.x - inset) / w
                let best = 0
                for (let k = 1; k < 3; ++k) if (Math.abs(xs[k] - start) < Math.abs(xs[best] - start)) best = k
                root.dragging = Math.abs(xs[best] - start) * w < (Files.mobile ? 30 : 16) ? best : -1
                close = root.dragging < 0 ? [] : [0, 1, 2].filter(k => Math.abs(xs[k] - xs[best]) * w < 6)
                following = !Files.mobile
                startX = mouse.x
                startY = mouse.y
                offset = Files.mobile ? xs[best] * w - (mouse.x - inset) : 0
            }
            onPositionChanged: function(mouse) {
                if (root.dragging < 0) return
                if (!following) {
                    const dx = Math.abs(mouse.x - startX)
                    if (dx < 8 || dx < 1.5 * Math.abs(mouse.y - startY)) return
                    following = true
                    offset += startX - mouse.x
                }
                if (close.length > 1 && mouse.x !== startX) root.dragging = mouse.x > startX ? close[close.length - 1] : close[0]
                close = []
                const x = Math.min(1, Math.max(0, (mouse.x - inset + offset) / w))
                if (root.dragging === 0) root.set("black", Math.min(x, root.w - 0.002))
                else if (root.dragging === 2) root.set("white", Math.max(x, root.b + 0.002))
                else if (root.dragging === 1)
                    root.set("mid", Math.min(0.999, Math.max(0.001, (x - root.b) / Math.max(1e-6, root.w - root.b))))
            }
            onReleased: { root.dragging = -1; following = false }
            onCanceled: { root.dragging = -1; following = false }
        }
    }

    GridLayout {
        columns: 6
        columnSpacing: 8
        Repeater {
            model: [{ k: "black", t: I18n.t("黒点") }, { k: "mid", t: I18n.t("中間調") }, { k: "white", t: I18n.t("白点") }]
            delegate: Item {
                Layout.columnSpan: 2
                implicitWidth: row.implicitWidth
                implicitHeight: row.implicitHeight
                RowLayout {
                    id: row
                    spacing: 6
                    Label { text: modelData.t }
                    TextField {
                        implicitWidth: 64
                        horizontalAlignment: Text.AlignRight
                        text: { root.rev; root.channel; return root.target.value(root.step, modelData.k + root.suffix) }
                        onEditingFinished: root.target.setValue(root.step, modelData.k + root.suffix, text)
                    }
                }
            }
        }
    }

    Flow {
        Layout.fillWidth: true
        spacing: 6
        Button {
            text: I18n.t("自動（色を保つ）")
            visible: root.autoAvailable
            onClicked: root.autoRequested(true)
        }
        Button {
            text: I18n.t("自動（色ごと）")
            visible: root.autoAvailable
            onClicked: root.autoRequested(false)
        }
        Button {
            text: I18n.t("このチャンネルをリセット")
            onClicked: {
                root.set("black", 0)
                root.set("mid", 0.5)
                root.set("white", 1)
            }
        }
    }
    Label {
        text: I18n.t("下の三角（黒点・中間調・白点）をドラッグして調整します。RGB は全体、R・G・B はカラーバランスの調整です。")
        color: Theme.secondary
        font.pixelSize: 11
        wrapMode: Text.WordWrap
        Layout.fillWidth: true
    }
}
