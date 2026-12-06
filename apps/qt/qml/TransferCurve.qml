// The transfer curve of a tone process (pinpoint, digital development, auto stretch …) over the
// histogram of its input (TransferCurveView of the macOS app)
import QtQuick
import AstroCore
import "CurveDraw.js" as CurveDraw

Rectangle {
    id: root
    property var curves: []      // [RGB, R, G, B] samples 0…1
    property var histogram: []
    color: Theme.panel
    border.color: Qt.rgba(0.5, 0.5, 0.5, 0.4)
    radius: 4

    onCurvesChanged: canvas.requestPaint()
    onHistogramChanged: canvas.requestPaint()
    Connections {
        target: Theme
        function onChanged() { canvas.requestPaint() }
    }

    function same(a, b) {
        if (!a || !b || a.length !== b.length) return false
        for (let i = 0; i < a.length; ++i) if (Math.abs(a[i] - b[i]) > 1e-5) return false
        return true
    }

    Canvas {
        id: canvas
        anchors.fill: parent
        anchors.margins: 1
        onPaint: {
            const ctx = getContext("2d")
            ctx.reset()
            CurveDraw.grid(ctx, width, height, Theme)
            CurveDraw.histogram(ctx, width, height, root.histogram, 0)
            if (!root.curves || root.curves.length < 4) return
            const colors = ["", "rgba(255,59,48,0.7)", "rgba(52,199,89,0.7)", "rgba(10,132,255,0.7)"]
            for (let ch = 1; ch < 4; ++ch)
                if (root.curves[ch].length > 1 && !root.same(root.curves[ch], root.curves[0]))
                    CurveDraw.samples(ctx, width, height, root.curves[ch], colors[ch], 1.5)
            CurveDraw.samples(ctx, width, height, root.curves[0], Theme.text, 2)
        }
    }
}
