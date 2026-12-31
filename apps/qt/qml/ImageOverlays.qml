// Tools drawn over the image of the Image Adjustment (CanvasTools of the macOS app): the crop frame, the
// shape of a mask (ellipse / rectangle / linear gradient) with its handles, and the brush of a mask.
// Positions are fractions of the image, so they fit the preview and the full image alike.
import QtQuick
import QtQuick.Controls
import AstroCore
import "CropMath.js" as CropMath

Item {
    id: root
    property var viewer          // the AstroImageView below
    // the settings edited: value(-1, key) / setValue(-1, key, value) / revision (Adjust, Timelapse, a ParamStore)
    property var target: Adjust
    property bool crop: Adjust.activeId === "geometry.crop"
    property bool maskShape: Adjust.activeId === "mask.shape"
    property string maskTool: Adjust.maskTool
    readonly property int rev: target.revision
    readonly property int vrev: viewer ? viewer.viewRevision : 0
    readonly property real imgW: viewer ? Math.max(1, viewer.imageWidth) : 1
    readonly property real imgH: viewer ? Math.max(1, viewer.imageHeight) : 1
    readonly property real scale: { vrev; return viewer ? viewer.itemScale() : 1 }
    readonly property string shape: { rev; return maskShape ? root.target.value(-1, "shape") : "" }
    property bool repair: Adjust.activeId === "repair.heal"  // スマート補修: the places to repair are painted
    property bool repairStrokes: Adjust.showRepairStrokes    // (they are drawn over the image)
    readonly property bool brushing: repair || maskShape && (shape === "brush" || maskTool !== "shape")

    // where the crop frame is taken hold of (corners, sides, the arrows that turn it)
    readonly property var cropHandles: cropTool.visible ? cropTool.handles.map(h => h.at) : []

    function num(key, d) { rev; const v = parseFloat(root.target.value(-1, key)); return isNaN(v) ? d : v }
    function fmt(d) { const t = Number(d).toFixed(5).replace(/0+$/, "").replace(/\.$/, ""); return t === "-0" ? "0" : t }
    // image pixels <-> overlay coordinates
    function toItem(px, py) { vrev; return viewer.fractionToItem(px / imgW, py / imgH) }
    function toImage(x, y) { const f = viewer.itemToFraction(x, y); return Qt.point(f.x * imgW, f.y * imgH) }
    function set(values) { for (const k in values) root.target.setValue(-1, k, fmt(values[k])) }
    function addStroke(t) {
        const old = root.target.value(-1, "strokes")
        root.target.setValue(-1, "strokes", old ? old + "|" + t : t)
    }

    // the circle that turns a frame (its parent, drawn turned by `angle` around `center`): above the frame, or
    // inside it when there is no room above (the frame reaches the edge of the view)
    component RotationHandle: Rectangle {
        id: knob
        property real size: 16
        property point center
        property real angle: 0
        property real step: 5       // with Shift
        signal turned(real a)
        readonly property real stem: size + 6
        readonly property real reach: parent.height / 2 - y - size / 2  // from the middle of the frame
        readonly property bool above: {
            const t = angle * Math.PI / 180, d = parent.height / 2 + stem + size / 2
            const x = center.x + d * Math.sin(t), y = center.y - d * Math.cos(t)
            return x > size / 2 && y > size / 2 && x < root.width - size / 2 && y < root.height - size / 2
        }
        width: size
        height: size
        radius: size / 2
        color: Qt.rgba(0, 0, 0, 0.35)
        border.color: "white"
        border.width: 2
        x: parent.width / 2 - width / 2
        y: above ? -stem - size / 2 : Math.min(stem, parent.height / 2) - size / 2
        Rectangle {  // the stem to the edge of the frame
            x: knob.width / 2 - 1
            y: knob.above ? knob.height : -height
            width: 2
            height: Math.max(0, knob.above ? -knob.y - knob.height : knob.y)
            color: "white"
            opacity: 0.7
        }
        Icon { anchors.centerIn: parent; visible: knob.size > 20; name: "rotate"; color: "white"; implicitWidth: knob.size - 10; implicitHeight: knob.size - 10 }
        MouseArea {
            anchors.fill: parent
            anchors.margins: Files.mobile ? -14 : -6
            preventStealing: true
            cursorShape: Qt.CrossCursor
            onPositionChanged: function(m) {
                const p = mapToItem(root, m.x, m.y)
                let a = Math.atan2(p.y - knob.center.y, p.x - knob.center.x) * 180 / Math.PI + 90
                if (m.modifiers & Qt.ShiftModifier) a = Math.round(a / knob.step) * knob.step
                else if (Math.abs(a - 90 * Math.round(a / 90)) < 1) a = 90 * Math.round(a / 90)  // (straight is easy to find)
                while (a > 180) a -= 360
                while (a < -180) a += 360
                knob.turned(a)
            }
        }
    }

    // ================================================================ crop frame
    // As on the Mac and iPhone (CropTool): inside: moves, corners and sides: size, the curved arrows at the corners:
    // turns. The viewer below hands the pointer over (toolPress …), so that two fingers always zoom the image.
    Item {
        id: cropTool
        anchors.fill: parent
        visible: root.crop && root.viewer && root.viewer.image !== null
        readonly property bool touch: Files.mobile
        // the frame in pixels of the image, on the screen
        readonly property var now: { root.rev; return CropMath.read(k => root.target.value(-1, k), root.imgW, root.imgH) }
        readonly property bool inside: { root.rev; return CropMath.isInside(root.target.value(-1, "inside")) }
        readonly property real shownW: now.w * root.scale
        readonly property real shownH: now.h * root.scale
        readonly property real grabRadius: touch ? 26 : 11
        // the smallest frame that can still be taken hold of (image pixels)
        readonly property real least: Math.min(root.imgW, root.imgH, Math.max(4, (touch ? 72 : 32) / root.scale))
        // the whole picture and the handles at its edges in sight when the tool opens
        onVisibleChanged: { drag = null; if (visible && root.viewer) root.viewer.fit() }
        Binding { target: root.viewer; property: "tool"; value: cropTool; when: cropTool.visible; restoreMode: Binding.RestoreBindingOrValue }

        // a point of the frame (from its middle, in screen points along its sides) on the screen
        function at(x, y) {
            const p = CropMath.world(now, x / root.scale, y / root.scale)
            return root.toItem(p.x, p.y)
        }
        // the curved arrow of a corner: outside it, or inside where there is no room on the screen
        readonly property real arrowOut: touch ? 34 : 24
        readonly property real arrowIn: 48
        function arrow(sx, sy) {
            const d = arrowOut / Math.SQRT2, p = at(sx * (shownW / 2 + d), sy * (shownH / 2 + d))
            const room = p.x > 9 && p.y > 9 && p.x < width - 9 && p.y < height - 9
            const within = !room && Math.min(shownW, shownH) > 150
            const e = (within ? -arrowIn : arrowOut) / Math.SQRT2
            return { within: within, at: at(sx * (shownW / 2 + e), sy * (shownH / 2 + e)), corner: at(sx * shownW / 2, sy * shownH / 2) }
        }
        readonly property var handles: {
            root.vrev
            const out = []
            for (const s of [[-1, -1], [1, -1], [1, 1], [-1, 1], [0, -1], [1, 0], [0, 1], [-1, 0]])
                out.push({ sx: s[0], sy: s[1], at: at(s[0] * shownW / 2, s[1] * shownH / 2) })
            for (const s of [[-1, -1], [1, -1], [1, 1], [-1, 1]]) {
                const a = arrow(s[0], s[1])
                out.push({ sx: s[0], sy: s[1], at: a.at, turns: true, within: a.within, corner: a.corner })
            }
            return out
        }

        // ------------------------------------------------ the pointer
        property var drag: null
        function hit(x, y) {
            const p = root.toImage(x, y), l = CropMath.local(now, p.x, p.y)
            // (a small frame: its middle still moves it)
            const central = Math.abs(l.x) < now.w / 4 && Math.abs(l.y) < now.h / 4
            let best = null, d = central ? 9 : grabRadius
            for (const h of handles) {
                const e = Math.hypot(h.at.x - x, h.at.y - y)
                if (e <= d && (!best || e < d)) { best = h; d = e }
            }
            if (best) return best
            if (Math.abs(l.x) <= now.w / 2 && Math.abs(l.y) <= now.h / 2) return { moves: true }
            // outside the frame, on the image: turns (a finger: only the curved arrows)
            if (!touch && p.x >= 0 && p.y >= 0 && p.x <= root.imgW && p.y <= root.imgH) return { turns: true }
            return null
        }
        function direction(x, y) {
            const c = root.toItem(now.x, now.y)
            return Math.atan2(y - c.y, x - c.x) * 180 / Math.PI
        }
        function toolPress(x, y, finger) {
            const h = hit(x, y)
            if (!h) return false
            const keep = {}
            for (const k of ["cx", "cy", "w", "h", "angle"]) keep[k] = root.target.value(-1, k)
            drag = { what: h, x: x, y: y, keep: keep, cx: now.x / root.imgW, cy: now.y / root.imgH,
                     from: direction(x, y), angle: now.angle,
                     dx: h.at ? h.at.x - x : 0, dy: h.at ? h.at.y - y : 0 }
            return true
        }
        function store(v) { for (const k in v) root.target.setValue(-1, k, Number(v[k]).toFixed(k === "angle" ? 2 : 6)) }
        function toolMove(x, y, shift) {
            if (!drag) return
            const W = root.imgW, H = root.imgH, g = drag, h = g.what
            let r = CropMath.read(k => root.target.value(-1, k), W, H)
            if (h.moves) {
                r.x = g.cx * W + (x - g.x) / root.scale
                r.y = g.cy * H + (y - g.y) / root.scale
                if (!inside) { r.x = Math.max(0, Math.min(W, r.x)); r.y = Math.max(0, Math.min(H, r.y)) }
                const v = CropMath.values(r, W, H, inside)
                store({ cx: v.cx, cy: v.cy })
            } else if (h.turns) {
                let a = g.angle + direction(x, y) - g.from
                const q = Math.round(a / 90) * 90
                if (Math.abs(a - q) < (touch ? 0.4 : 0.2)) a = q  // (straight is easy to find)
                if (shift) a = Math.round(a / 5) * 5
                store(CropMath.turned(r, a, W, H, inside))
            } else {
                // the opposite corner or side stays
                const p = root.toImage(x + g.dx, y + g.dy), l = CropMath.local(r, p.x, p.y)
                const k = CropMath.ratio(root.target.value(-1, "aspect"), W, H)
                let w = h.sx !== 0 ? Math.max(least, l.x * h.sx + r.w / 2) : r.w
                let t = h.sy !== 0 ? Math.max(least, l.y * h.sy + r.h / 2) : r.h
                if (k > 0) {
                    if (h.sy === 0 || h.sx !== 0 && w / t > k) t = w / k
                    else w = t * k
                }
                store(CropMath.values(inside ? CropMath.dragged(r, w, t, h.sx, h.sy, k > 0, W, H)
                                             : CropMath.resized(r, w, t, h.sx, h.sy), W, H, false))
            }
        }
        function toolRelease() { drag = null }
        function toolCancel() {
            if (drag) for (const k in drag.keep) root.target.setValue(-1, k, drag.keep[k])
            drag = null
        }
        function toolHover(x, y) {
            const h = hit(x, y)
            if (!h) return -1
            if (h.moves) return Qt.SizeAllCursor
            if (h.turns) return Qt.PointingHandCursor
            return h.sx === 0 ? Qt.SizeVerCursor : h.sy === 0 ? Qt.SizeHorCursor : Qt.CrossCursor
        }

        // ------------------------------------------------ the drawing
        Canvas {
            id: shade
            anchors.fill: parent
            property var handles: cropTool.handles
            onHandlesChanged: requestPaint()
            onPaint: {
                const ctx = getContext("2d")
                ctx.reset()
                const c = handles
                if (c.length < 12) return
                // the outside of the frame darkened
                ctx.fillStyle = "rgba(0,0,0,0.55)"
                ctx.beginPath()
                ctx.rect(0, 0, width, height)
                ctx.moveTo(c[0].at.x, c[0].at.y)
                for (let k = 3; k >= 0; --k) ctx.lineTo(c[k].at.x, c[k].at.y)
                ctx.closePath()
                ctx.fill()
                // thirds
                const mix = (a, b, f) => Qt.point(a.x + (b.x - a.x) * f, a.y + (b.y - a.y) * f)
                const line = (a, b) => { ctx.beginPath(); ctx.moveTo(a.x, a.y); ctx.lineTo(b.x, b.y); ctx.stroke() }
                ctx.strokeStyle = "rgba(255,255,255,0.55)"
                ctx.lineWidth = 0.8
                for (const f of [1 / 3, 2 / 3]) {
                    line(mix(c[0].at, c[1].at, f), mix(c[3].at, c[2].at, f))
                    line(mix(c[0].at, c[3].at, f), mix(c[1].at, c[2].at, f))
                }
                // the frame and the curved arrows, each with a dark line around it
                const turn = cropTool.now.angle * Math.PI / 180, head = cropTool.touch ? 10 : 7
                const trace = () => {
                    ctx.beginPath()
                    ctx.moveTo(c[0].at.x, c[0].at.y)
                    for (let k = 1; k < 4; ++k) ctx.lineTo(c[k].at.x, c[k].at.y)
                    ctx.closePath()
                    ctx.stroke()
                }
                ctx.strokeStyle = "rgba(0,0,0,0.5)"; ctx.lineWidth = 3; trace()
                ctx.strokeStyle = "white"; ctx.lineWidth = 1.5; trace()
                ctx.lineCap = "round"
                ctx.lineJoin = "round"
                for (const pass of [["rgba(0,0,0,0.5)", 2.5], ["white", 0]]) {
                    ctx.strokeStyle = pass[0]
                    ctx.lineWidth = (cropTool.touch ? 3 : 2) + pass[1]
                    for (let k = 8; k < 12; ++k) {
                        const h = c[k], radius = h.within ? cropTool.arrowIn : cropTool.arrowOut, half = h.within ? 0.38 : 0.5
                        const mid = Math.atan2(h.sy, h.sx) + turn + (h.within ? Math.PI : 0)
                        ctx.beginPath()
                        ctx.arc(h.corner.x, h.corner.y, radius, mid - half, mid + half, false)
                        ctx.stroke()
                        for (const side of [-1, 1]) {
                            const a = mid + side * half, back = a - side * Math.PI / 2
                            const tip = Qt.point(h.corner.x + radius * Math.cos(a), h.corner.y + radius * Math.sin(a))
                            for (const spread of [-0.6, 0.6])
                                line(tip, Qt.point(tip.x + head * Math.cos(back + spread), tip.y + head * Math.sin(back + spread)))
                        }
                    }
                }
            }
        }
        Repeater {  // corners and sides
            model: 8
            delegate: Rectangle {
                readonly property var handle: cropTool.handles[index]
                width: (index < 4 ? 11 : 8) + (cropTool.touch ? 3 : 0)
                height: width
                radius: width / 2
                color: "white"
                border.color: Qt.rgba(0, 0, 0, 0.6)
                x: handle.at.x - width / 2
                y: handle.at.y - height / 2
            }
        }
        Rectangle {  // the lean, inside the frame below its upper side
            readonly property point p: { root.vrev; return cropTool.at(0, -cropTool.shownH / 2 + Math.min(26, cropTool.shownH / 2)) }
            readonly property real lean: CropMath.lean(cropTool.now.angle)
            x: p.x - width / 2
            y: p.y - height / 2
            width: leanLabel.implicitWidth + 12
            height: leanLabel.implicitHeight + 4
            radius: 4
            color: Qt.rgba(0, 0, 0, 0.6)
            Text {
                id: leanLabel
                anchors.centerIn: parent
                color: Math.abs(parent.lean) < 0.05 ? Theme.success : "white"
                font.pixelSize: cropTool.touch ? 15 : 12
                font.bold: true
                text: (Math.abs(parent.lean) < 0.05 ? 0 : parent.lean).toFixed(1) + "°"
            }
        }
    }

    // ================================================================ mask: ellipse / rectangle
    Item {
        id: shapeTool
        anchors.fill: parent
        visible: root.maskShape && !root.brushing && (root.shape === "ellipse" || root.shape === "rect")
        readonly property real cx: root.num("cx", 0.5) * root.imgW
        readonly property real cy: root.num("cy", 0.5) * root.imgH
        readonly property real a: root.num("rx", 0.25) * root.imgW
        readonly property real b: root.num("ry", 0.25) * root.imgH
        readonly property real angle: root.num("angle", 0)
        readonly property point c: { root.vrev; return root.toItem(cx, cy) }

        Item {
            id: shapeFrame
            x: shapeTool.c.x - width / 2
            y: shapeTool.c.y - height / 2
            width: Math.max(6, 2 * shapeTool.a * root.scale)
            height: Math.max(6, 2 * shapeTool.b * root.scale)
            rotation: shapeTool.angle
            Rectangle {
                anchors.fill: parent
                color: "transparent"
                border.color: "white"
                border.width: 1.5
                radius: root.shape === "ellipse" ? Math.min(width, height) / 2 : 0
                visible: root.shape === "rect" || Math.abs(width - height) < 1
            }
            Canvas {  // an ellipse that is not a circle
                anchors.fill: parent
                anchors.margins: -2
                visible: root.shape === "ellipse"
                onWidthChanged: requestPaint()
                onHeightChanged: requestPaint()
                onPaint: {
                    const ctx = getContext("2d")
                    ctx.reset()
                    ctx.strokeStyle = "white"
                    ctx.lineWidth = 1.5
                    ctx.beginPath()
                    ctx.ellipse(2, 2, width - 4, height - 4)
                    ctx.stroke()
                    ctx.strokeStyle = "rgba(0,0,0,0.5)"
                    ctx.lineWidth = 0.75
                    ctx.beginPath()
                    ctx.ellipse(3, 3, width - 6, height - 6)
                    ctx.stroke()
                }
            }
            MouseArea {  // move
                anchors.fill: parent
                cursorShape: Qt.SizeAllCursor
                property point start
                property real cx0
                property real cy0
                onPressed: function(m) { start = mapToItem(root, m.x, m.y); cx0 = shapeTool.cx; cy0 = shapeTool.cy }
                onPositionChanged: function(m) {
                    const p = mapToItem(root, m.x, m.y)
                    root.set({ cx: (cx0 + (p.x - start.x) / root.scale) / root.imgW, cy: (cy0 + (p.y - start.y) / root.scale) / root.imgH })
                }
            }
            Repeater {  // the radii
                model: [[1, 0], [-1, 0], [0, 1], [0, -1]]
                delegate: Rectangle {
                    width: 12
                    height: 12
                    radius: 6
                    color: "white"
                    border.color: "#555"
                    x: shapeFrame.width * (modelData[0] + 1) / 2 - width / 2
                    y: shapeFrame.height * (modelData[1] + 1) / 2 - height / 2
                    MouseArea {
                        anchors.fill: parent
                        anchors.margins: Files.mobile ? -14 : -6
                        cursorShape: modelData[0] !== 0 ? Qt.SizeHorCursor : Qt.SizeVerCursor
                        onPositionChanged: function(m) {
                            const pi = mapToItem(root, m.x, m.y)
                            const P = root.toImage(pi.x, pi.y)
                            const t = shapeTool.angle * Math.PI / 180
                            const dx = P.x - shapeTool.cx, dy = P.y - shapeTool.cy
                            const lx = Math.abs(dx * Math.cos(t) + dy * Math.sin(t)), ly = Math.abs(-dx * Math.sin(t) + dy * Math.cos(t))
                            if (m.modifiers & Qt.ShiftModifier) {
                                const r = Math.max(1, modelData[0] !== 0 ? lx : ly)
                                root.set({ rx: r / root.imgW, ry: r / root.imgH })
                            } else if (modelData[0] !== 0) {
                                root.set({ rx: Math.max(1, lx) / root.imgW })
                            } else {
                                root.set({ ry: Math.max(1, ly) / root.imgH })
                            }
                        }
                    }
                }
            }
            RotationHandle {
                size: Files.mobile ? 26 : 14
                center: shapeTool.c
                angle: shapeTool.angle
                step: 15
                onTurned: function(a) { root.set({ angle: a }) }
            }
        }
    }

    // ================================================================ mask: linear gradient
    Item {
        id: linearTool
        anchors.fill: parent
        visible: root.maskShape && !root.brushing && root.shape === "linear"
        readonly property point p1: { root.vrev; return root.toItem(root.num("x1", 0.5) * root.imgW, root.num("y1", 0.3) * root.imgH) }
        readonly property point p2: { root.vrev; return root.toItem(root.num("x2", 0.5) * root.imgW, root.num("y2", 0.7) * root.imgH) }
        Canvas {
            anchors.fill: parent
            property var pts: [linearTool.p1, linearTool.p2]
            onPtsChanged: requestPaint()
            onPaint: {
                const ctx = getContext("2d")
                ctx.reset()
                const a = linearTool.p1, b = linearTool.p2
                const dx = b.x - a.x, dy = b.y - a.y, len = Math.max(1, Math.hypot(dx, dy))
                const nx = -dy / len * 2000, ny = dx / len * 2000
                ctx.strokeStyle = "white"
                ctx.lineWidth = 1.5
                for (const p of [a, b]) {  // 100 % and 0 % lines
                    ctx.beginPath(); ctx.moveTo(p.x - nx, p.y - ny); ctx.lineTo(p.x + nx, p.y + ny); ctx.stroke()
                }
                ctx.setLineDash ? ctx.setLineDash([4, 4]) : 0
                ctx.beginPath(); ctx.moveTo(a.x, a.y); ctx.lineTo(b.x, b.y); ctx.stroke()
            }
        }
        Repeater {
            model: [0, 1, 2]  // start, end, middle
            delegate: Rectangle {
                readonly property point at: modelData === 0 ? linearTool.p1 : modelData === 1 ? linearTool.p2
                                            : Qt.point((linearTool.p1.x + linearTool.p2.x) / 2, (linearTool.p1.y + linearTool.p2.y) / 2)
                width: modelData === 2 ? 10 : 16
                height: width
                radius: width / 2
                x: at.x - width / 2
                y: at.y - height / 2
                color: modelData === 0 ? "white" : (modelData === 2 ? Qt.rgba(1, 1, 1, 0.8) : "transparent")
                border.color: modelData === 1 ? "white" : "#555"
                border.width: modelData === 1 ? 2.5 : 1
                MouseArea {
                    anchors.fill: parent
                    anchors.margins: -6
                    cursorShape: Qt.SizeAllCursor
                    property point start
                    property var v0
                    onPressed: function(m) {
                        start = mapToItem(root, m.x, m.y)
                        v0 = [root.num("x1", 0.5), root.num("y1", 0.3), root.num("x2", 0.5), root.num("y2", 0.7)]
                    }
                    onPositionChanged: function(m) {
                        const p = mapToItem(root, m.x, m.y)
                        const fx = (p.x - start.x) / root.scale / root.imgW, fy = (p.y - start.y) / root.scale / root.imgH
                        if (modelData === 0) root.set({ x1: v0[0] + fx, y1: v0[1] + fy })
                        else if (modelData === 1) root.set({ x2: v0[2] + fx, y2: v0[3] + fy })
                        else root.set({ x1: v0[0] + fx, y1: v0[1] + fy, x2: v0[2] + fx, y2: v0[3] + fy })
                    }
                }
            }
        }
    }

    // ================================================================ mask: brush
    Item {
        id: brushTool
        anchors.fill: parent
        visible: root.brushing
        readonly property real radius: root.num("brushSize", 4) / 100 * Math.min(root.imgW, root.imgH) * root.scale
        property var points: []
        property bool erase: false
        // スマート補修: what has been painted (light red, erased parts dark)
        Canvas {
            id: painted
            anchors.fill: parent
            readonly property string text: { root.rev; return root.repair && root.repairStrokes ? root.target.value(-1, "strokes") : "" }
            readonly property int view: root.vrev
            onTextChanged: requestPaint()
            onViewChanged: if (text !== "") requestPaint()
            onPaint: {
                const ctx = getContext("2d")
                ctx.reset()
                if (text === "") return
                ctx.lineCap = "round"
                ctx.lineJoin = "round"
                const side = Math.min(root.imgW, root.imgH) * root.scale
                for (const item of text.split("|")) {
                    const colon = item.indexOf(":")
                    if (colon < 2) continue
                    const pts = item.substring(colon + 1).split(";").map(t => t.split(" ").map(Number)).filter(p => p.length === 2)
                        .map(p => root.viewer.fractionToItem(p[0], p[1]))
                    if (pts.length === 0) continue
                    ctx.lineWidth = 2 * parseFloat(item.substring(1)) * side
                    ctx.strokeStyle = item[0] === "-" ? "rgba(0,0,0,0.25)" : "rgba(255,59,48,0.22)"
                    ctx.beginPath()
                    ctx.moveTo(pts[0].x, pts[0].y)
                    for (let k = 1; k < pts.length; ++k) ctx.lineTo(pts[k].x, pts[k].y)
                    if (pts.length === 1) ctx.lineTo(pts[0].x + 0.1, pts[0].y)
                    ctx.stroke()
                }
            }
        }
        Canvas {
            id: strokeCanvas
            anchors.fill: parent
            onPaint: {
                const ctx = getContext("2d")
                ctx.reset()
                const pts = brushTool.points
                if (pts.length === 0) return
                ctx.lineCap = "round"
                ctx.lineJoin = "round"
                ctx.lineWidth = 2 * brushTool.radius
                ctx.strokeStyle = brushTool.erase ? "rgba(0,0,0,0.25)" : "rgba(255,59,48,0.22)"
                ctx.beginPath()
                ctx.moveTo(pts[0].x, pts[0].y)
                for (let k = 1; k < pts.length; ++k) ctx.lineTo(pts[k].x, pts[k].y)
                if (pts.length === 1) ctx.lineTo(pts[0].x + 0.1, pts[0].y)
                ctx.stroke()
            }
        }
        Rectangle {  // the brush under the pointer
            visible: brushArea.containsMouse
            width: 2 * brushTool.radius
            height: width
            radius: width / 2
            x: brushArea.mouseX - width / 2
            y: brushArea.mouseY - height / 2
            color: "transparent"
            border.color: "white"
            border.width: 1
        }
        function begin(x, y, other) {
            erase = (root.maskTool === "erase") !== other
            points = [Qt.point(x, y)]
            strokeCanvas.requestPaint()
        }
        function extend(x, y) {
            const pts = points
            if (pts.length === 0) return
            const last = pts[pts.length - 1]
            if (Math.hypot(x - last.x, y - last.y) < 2) return
            pts.push(Qt.point(x, y))
            points = pts
            strokeCanvas.requestPaint()
        }
        function drop() {
            points = []
            strokeCanvas.requestPaint()
        }
        function finish() {
            const pts = points
            if (pts.length > 0) {
                const r = root.num("brushSize", 4) / 100
                const feather = Math.min(1, Math.max(0, root.num("brushFeather", 50) / 100))
                const flow = Math.min(1, Math.max(0.01, root.num("brushFlow", 100) / 100))
                let text = (erase ? "-" : "+") + r.toFixed(5) + "," + feather.toFixed(3) + "," + flow.toFixed(3) + ":"
                text += pts.map(p => {
                    const f = root.viewer.itemToFraction(p.x, p.y)
                    return root.fmt(f.x) + " " + root.fmt(f.y)
                }).join(";")
                root.addStroke(text)
            }
            drop()
        }
        MouseArea {
            id: brushArea
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.CrossCursor
            enabled: root.brushing && !Files.mobile
            onPressed: function(m) { brushTool.begin(m.x, m.y, (m.modifiers & Qt.AltModifier) !== 0) }
            onPositionChanged: function(m) { if (pressed) brushTool.extend(m.x, m.y) }
            onReleased: brushTool.finish()
            onCanceled: brushTool.drop()
        }
        // fingers: one paints, two zoom and move the image (the stroke begun by the first is dropped)
        MultiPointTouchArea {
            id: fingers
            anchors.fill: parent
            enabled: root.brushing && Files.mobile
            maximumTouchPoints: 2
            property bool pinching: false
            property point middle
            property real distance
            touchPoints: [TouchPoint { id: f1 }, TouchPoint { id: f2 }]
            function measure() {
                middle = Qt.point((f1.x + f2.x) / 2, (f1.y + f2.y) / 2)
                distance = Math.hypot(f1.x - f2.x, f1.y - f2.y)
            }
            onPressed: {
                if (f1.pressed && f2.pressed) {
                    brushTool.drop()
                    pinching = true
                    measure()
                } else if (!pinching) {
                    const p = f1.pressed ? f1 : f2
                    brushTool.begin(p.x, p.y, false)
                }
            }
            onUpdated: {
                if (pinching) {
                    if (!f1.pressed || !f2.pressed) return
                    const m = middle, d = distance
                    measure()
                    root.viewer.pinch(m.x, m.y, middle.x, middle.y, d > 8 && distance > 8 ? distance / d : 1)
                } else {
                    const p = f1.pressed ? f1 : f2
                    brushTool.extend(p.x, p.y)
                }
            }
            onReleased: {
                if (!pinching) brushTool.finish()
                else if (!f1.pressed && !f2.pressed) pinching = false
            }
            onCanceled: { brushTool.drop(); pinching = false }
        }
    }
}
