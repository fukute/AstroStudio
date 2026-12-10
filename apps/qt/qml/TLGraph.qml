// The brightness of the time-lapse (TLBrightnessGraph of the macOS app): above the brightness (measured,
// after Holy Grail, the smooth curve, the target of Auto Transition, the result), below the corrections (EV);
// keyframes as diamonds; click or drag to choose a photo
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore

Rectangle {
    id: root
    color: Qt.rgba(Theme.panel.r, Theme.panel.g, Theme.panel.b, 0.4)
    readonly property var g: Timelapse.graph
    readonly property color cMeasured: "#8e8e93"
    readonly property color cHG: "#ff9500"
    readonly property color cTransition: "#af52de"
    readonly property color cDeflicker: "#0a84ff"
    readonly property color cResult: "#34c759"
    readonly property color cKey: "#ffcc00"

    onGChanged: canvas.requestPaint()
    Connections {
        target: Timelapse
        function onSelectionChanged() { canvas.requestPaint() }
    }
    Connections {
        target: Theme
        function onChanged() { canvas.requestPaint() }
    }

    component Legend: RowLayout {
        property color c
        property string t
        property bool dashed: false
        spacing: 3
        Canvas {
            implicitWidth: 14
            implicitHeight: 6
            onPaint: {
                const ctx = getContext("2d")
                ctx.reset()
                ctx.strokeStyle = parent.c
                ctx.lineWidth = 2
                if (parent.dashed) {
                    for (let x = 0; x < 14; x += 5) { ctx.beginPath(); ctx.moveTo(x, 3); ctx.lineTo(x + 3, 3); ctx.stroke() }
                } else {
                    ctx.beginPath(); ctx.moveTo(0, 3); ctx.lineTo(14, 3); ctx.stroke()
                }
            }
        }
        Label { text: parent.t; font.pixelSize: 10; color: Theme.secondary }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 2
        Flow {
            Layout.fillWidth: true
            Layout.leftMargin: 8
            Layout.rightMargin: 8
            Layout.topMargin: 4
            spacing: 10
            Legend { c: root.cMeasured; t: I18n.t("測定") }
            Legend { c: root.cHG; t: I18n.t("HG 補正後") }
            Legend { c: root.cDeflicker; t: I18n.t("なめらかな明るさ"); dashed: true }
            Legend { c: root.cTransition; t: I18n.t("Auto Transition の目標"); dashed: true }
            Legend { c: root.cResult; t: I18n.t("結果（適用済み）") }
            Legend {
                visible: Timelapse.transitionDirty || Timelapse.deflickerDirty
                c: Qt.rgba(0.2, 0.78, 0.35, 0.6)
                t: I18n.t("未適用の計算")
                dashed: true
            }
            Label { text: "◆ " + I18n.t("キーフレーム"); font.pixelSize: 10; color: Theme.secondary }
        }
        Canvas {
            id: canvas
            Layout.fillWidth: true
            Layout.fillHeight: true
            function line(ctx, values, n, color, dashed, width, px, py) {
                if (!values || values.length === 0) return
                ctx.strokeStyle = color
                ctx.lineWidth = width
                let open = false
                let dist = 0, last = null
                ctx.beginPath()
                for (let i = 0; i < Math.min(n, values.length); ++i) {
                    const v = values[i]
                    if (v === undefined || v === null) { open = false; continue }
                    const x = px(i), y = py(v)
                    if (!open) { ctx.moveTo(x, y); open = true; last = { x: x, y: y }; continue }
                    if (dashed) {
                        // dashes along the line
                        const seg = Math.hypot(x - last.x, y - last.y)
                        const on = Math.floor(dist / 4) % 2 === 0
                        if (on) ctx.lineTo(x, y)
                        else ctx.moveTo(x, y)
                        dist += seg
                    } else {
                        ctx.lineTo(x, y)
                    }
                    last = { x: x, y: y }
                }
                ctx.stroke()
            }
            onPaint: {
                const ctx = getContext("2d")
                ctx.reset()
                const g = root.g
                const n = g.count || 0
                if (n <= 0) return
                const top = { x: 44, y: 12, w: Math.max(1, width - 52), h: Math.max(1, (height - 24) * 0.62) }
                const bottom = { x: 44, y: top.y + top.h + 10, w: top.w, h: Math.max(1, height - top.y - top.h - 14) }
                const px = i => top.x + top.w * (n > 1 ? i / (n - 1) : 0.5)
                const curves = [g.measured, g.hg, g.smooth, g.target, g.result, g.pendingResult]
                let all = []
                for (const c of curves) if (c) for (const v of c) if (v !== undefined && v !== null) all.push(v)
                let lo = all.length ? Math.min(...all) : -4, hi = all.length ? Math.max(...all) : 0
                if (hi - lo < 0.5) { lo -= 0.25; hi += 0.25 }
                const py = v => top.y + top.h - top.h * (v - lo) / (hi - lo)
                let corr = []
                for (const c of [g.holyGrail, g.transition, g.deflicker, g.visual, g.pendingTransition, g.pendingDeflicker])
                    if (c) for (const v of c) corr.push(Math.abs(v))
                const cmax = Math.max(0.25, corr.length ? Math.max(...corr) : 0.25)
                const cy = v => bottom.y + bottom.h / 2 - bottom.h / 2 * v / cmax
                // frames and grid
                ctx.strokeStyle = "rgba(128,128,128,0.25)"
                ctx.lineWidth = 0.5
                ctx.strokeRect(top.x, top.y, top.w, top.h)
                ctx.strokeRect(bottom.x, bottom.y, bottom.w, bottom.h)
                ctx.fillStyle = Theme.secondary
                ctx.font = "9px sans-serif"
                ctx.textAlign = "right"
                ctx.textBaseline = "middle"
                const stepEV = Math.max(1, Math.ceil((hi - lo) / 6))
                ctx.strokeStyle = "rgba(128,128,128,0.15)"
                for (let e = Math.ceil(lo); e <= hi; e += stepEV) {
                    ctx.beginPath(); ctx.moveTo(top.x, py(e)); ctx.lineTo(top.x + top.w, py(e)); ctx.stroke()
                    ctx.fillText((e >= 0 ? "+" : "") + e.toFixed(0), top.x - 4, py(e))
                }
                ctx.strokeStyle = "rgba(128,128,128,0.4)"
                ctx.beginPath(); ctx.moveTo(bottom.x, bottom.y + bottom.h / 2); ctx.lineTo(bottom.x + bottom.w, bottom.y + bottom.h / 2); ctx.stroke()
                ctx.fillText("±" + cmax.toFixed(1), bottom.x - 4, bottom.y + 6)
                ctx.textAlign = "left"
                ctx.textBaseline = "top"
                ctx.fillText(I18n.t("明るさ EV"), top.x + 4, top.y + 2)
                ctx.fillText(I18n.t("補正 EV"), bottom.x + 4, bottom.y + 2)
                // keyframes
                ctx.strokeStyle = Qt.rgba(1, 0.8, 0, 0.5)
                ctx.lineWidth = 1
                for (const f of g.keyframes || []) {
                    for (let y = top.y; y < bottom.y + bottom.h; y += 6) {
                        ctx.beginPath(); ctx.moveTo(px(f), y); ctx.lineTo(px(f), Math.min(y + 3, bottom.y + bottom.h)); ctx.stroke()
                    }
                }
                // brightness
                line(ctx, g.measured, n, root.cMeasured, false, 1.2, px, py)
                line(ctx, g.hg, n, root.cHG, false, 1.2, px, py)
                line(ctx, g.smooth, n, root.cDeflicker, true, 1.4, px, py)
                line(ctx, g.target, n, root.cTransition, true, 1.6, px, py)
                line(ctx, g.pendingResult, n, Qt.rgba(0.2, 0.78, 0.35, 0.6), true, 1.4, px, py)
                line(ctx, g.result, n, root.cResult, false, 1.8, px, py)
                ctx.fillStyle = root.cTransition
                for (const k of g.keyLevels || []) {
                    ctx.beginPath(); ctx.arc(px(k.frame), py(k.value), 3.5, 0, 2 * Math.PI); ctx.fill()
                }
                // corrections
                line(ctx, g.holyGrail, n, root.cHG, false, 1.2, px, cy)
                line(ctx, g.transition, n, root.cTransition, false, 1.2, px, cy)
                line(ctx, g.deflicker, n, root.cDeflicker, false, 1.2, px, cy)
                line(ctx, g.visual, n, root.cDeflicker, true, 1.2, px, cy)
                line(ctx, g.pendingTransition, n, Qt.rgba(0.69, 0.32, 0.87, 0.55), true, 1, px, cy)
                line(ctx, g.pendingDeflicker, n, Qt.rgba(0.04, 0.52, 1, 0.55), true, 1, px, cy)
                // keyframe diamonds
                for (const f of g.keyframes || []) {
                    const x = px(f)
                    ctx.beginPath()
                    ctx.moveTo(x, top.y - 7); ctx.lineTo(x + 5, top.y - 2); ctx.lineTo(x, top.y + 3); ctx.lineTo(x - 5, top.y - 2)
                    ctx.closePath()
                    ctx.fillStyle = root.cKey
                    ctx.fill()
                }
                // the photo shown
                const s = Timelapse.selection
                if (s >= 0) {
                    ctx.strokeStyle = Theme.accent
                    ctx.lineWidth = 1.5
                    ctx.beginPath(); ctx.moveTo(px(s), top.y); ctx.lineTo(px(s), bottom.y + bottom.h); ctx.stroke()
                }
                if (all.length === 0) {
                    ctx.fillStyle = Theme.secondary
                    ctx.font = "11px sans-serif"
                    ctx.textAlign = "center"
                    ctx.textBaseline = "middle"
                    ctx.fillText(I18n.t("「明るさを測定」で明るさのグラフが表示されます"), top.x + top.w / 2, top.y + top.h / 2)
                }
            }
            MouseArea {
                anchors.fill: parent
                function pick(mx) {
                    const n = root.g.count || 0
                    if (n <= 0) return
                    const x = Math.min(Math.max(0, mx - 44), width - 52)
                    Timelapse.selection = Math.min(n - 1, Math.max(0, Math.round(x / Math.max(1, width - 52) * (n - 1))))
                }
                onPressed: function(m) { pick(m.x) }
                onPositionChanged: function(m) { if (pressed) pick(m.x) }
            }
        }
    }
}
