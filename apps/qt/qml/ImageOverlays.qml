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

    // where the crop frame is taken hold of (corners, the circle that turns it)
    readonly property var cropHandles: {
        if (!cropTool.visible) return []
        const t = cropTool.angle * Math.PI / 180, d = cropKnob.reach
        return shade.corners.concat([Qt.point(cropTool.c.x + d * Math.sin(t), cropTool.c.y - d * Math.cos(t))])
    }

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
    Item {
        id: cropTool
        anchors.fill: parent
        visible: root.crop && root.viewer && root.viewer.image !== null
        readonly property real cx: root.num("cx", 0.5) * root.imgW
        readonly property real cy: root.num("cy", 0.5) * root.imgH
        readonly property real fw: root.num("w", 1) * root.imgW
        readonly property real fh: root.num("h", 1) * root.imgH
        readonly property real angle: root.num("angle", 0)
        readonly property point c: { root.vrev; return root.toItem(cx, cy) }
        // the smallest frame that can still be taken hold of (image pixels)
        readonly property real least: Math.min(root.imgW, root.imgH, Math.max(4, (Files.mobile ? 72 : 32) / root.scale))
        // the whole picture and the handles at its edges in sight when the tool opens
        onVisibleChanged: if (visible && root.viewer) root.viewer.fit()
        readonly property bool inside: CropMath.isInside(root.target.value(-1, "inside"))
        function rect() { return CropMath.read(k => root.target.value(-1, k), root.imgW, root.imgH) }

        // the outside of the frame darkened
        Canvas {
            id: shade
            anchors.fill: parent
            property var corners: {
                root.vrev
                const t = cropTool.angle * Math.PI / 180, cs = Math.cos(t), sn = Math.sin(t)
                const hw = cropTool.fw / 2, hh = cropTool.fh / 2
                let out = []
                for (const s of [[-1, -1], [1, -1], [1, 1], [-1, 1]]) {
                    const lx = s[0] * hw, ly = s[1] * hh
                    out.push(root.toItem(cropTool.cx + lx * cs - ly * sn, cropTool.cy + lx * sn + ly * cs))
                }
                return out
            }
            onCornersChanged: requestPaint()
            onPaint: {
                const ctx = getContext("2d")
                ctx.reset()
                if (corners.length < 4) return
                ctx.fillStyle = "rgba(0,0,0,0.45)"
                ctx.beginPath()
                ctx.rect(0, 0, width, height)
                ctx.moveTo(corners[0].x, corners[0].y)
                for (let k = 3; k >= 0; --k) ctx.lineTo(corners[k].x, corners[k].y)
                ctx.closePath()
                ctx.fill()
                ctx.strokeStyle = "white"
                ctx.lineWidth = 1.5
                ctx.beginPath()
                ctx.moveTo(corners[0].x, corners[0].y)
                for (let k = 1; k < 4; ++k) ctx.lineTo(corners[k].x, corners[k].y)
                ctx.closePath()
                ctx.stroke()
                // thirds
                ctx.strokeStyle = "rgba(255,255,255,0.35)"
                ctx.lineWidth = 1
                for (const f of [1 / 3, 2 / 3]) {
                    ctx.beginPath()
                    ctx.moveTo(corners[0].x + (corners[1].x - corners[0].x) * f, corners[0].y + (corners[1].y - corners[0].y) * f)
                    ctx.lineTo(corners[3].x + (corners[2].x - corners[3].x) * f, corners[3].y + (corners[2].y - corners[3].y) * f)
                    ctx.stroke()
                    ctx.beginPath()
                    ctx.moveTo(corners[0].x + (corners[3].x - corners[0].x) * f, corners[0].y + (corners[3].y - corners[0].y) * f)
                    ctx.lineTo(corners[1].x + (corners[2].x - corners[1].x) * f, corners[1].y + (corners[2].y - corners[1].y) * f)
                    ctx.stroke()
                }
            }
        }

        // the frame (rotated): move inside, corners resize, the circle above rotates
        Item {
            id: frame
            x: cropTool.c.x - width / 2
            y: cropTool.c.y - height / 2
            width: Math.max(8, cropTool.fw * root.scale)
            height: Math.max(8, cropTool.fh * root.scale)
            rotation: cropTool.angle
            MouseArea {
                anchors.fill: parent
                cursorShape: Qt.SizeAllCursor
                property point start
                property real cx0
                property real cy0
                onPressed: function(m) { start = mapToItem(root, m.x, m.y); cx0 = cropTool.cx; cy0 = cropTool.cy }
                onPositionChanged: function(m) {
                    const p = mapToItem(root, m.x, m.y)
                    let r = cropTool.rect()
                    r.x = Math.max(0, Math.min(root.imgW, cx0 + (p.x - start.x) / root.scale))
                    r.y = Math.max(0, Math.min(root.imgH, cy0 + (p.y - start.y) / root.scale))
                    const v = CropMath.values(r, root.imgW, root.imgH, cropTool.inside)
                    root.set({ cx: v.cx, cy: v.cy })
                }
            }
            Repeater {
                model: [[-1, -1], [1, -1], [1, 1], [-1, 1]]
                delegate: Rectangle {
                    width: Files.mobile ? 20 : 14
                    height: width
                    radius: Files.mobile ? 5 : 2
                    color: "white"
                    border.color: "#555"
                    x: (modelData[0] < 0 ? 0 : frame.width) - width / 2
                    y: (modelData[1] < 0 ? 0 : frame.height) - height / 2
                    MouseArea {
                        anchors.fill: parent
                        anchors.margins: Files.mobile ? -14 : -6
                        cursorShape: Qt.SizeFDiagCursor
                        property point off  // from the finger to the corner
                        onPressed: function(m) {
                            const q = mapToItem(root, m.x, m.y), k = frame.mapToItem(root, parent.x + parent.width / 2, parent.y + parent.height / 2)
                            off = Qt.point(k.x - q.x, k.y - q.y)
                        }
                        onPositionChanged: function(m) {
                            const pi = mapToItem(root, m.x, m.y)
                            const P = root.toImage(pi.x + off.x, pi.y + off.y)
                            const t = cropTool.angle * Math.PI / 180
                            const u = { x: Math.cos(t), y: Math.sin(t) }, v = { x: -Math.sin(t), y: Math.cos(t) }
                            const su = modelData[0], sv = modelData[1]
                            // the opposite corner stays
                            const ox = cropTool.cx - su * cropTool.fw / 2 * u.x - sv * cropTool.fh / 2 * v.x
                            const oy = cropTool.cy - su * cropTool.fw / 2 * u.y - sv * cropTool.fh / 2 * v.y
                            const dx = P.x - ox, dy = P.y - oy
                            let w = Math.max(cropTool.least, su * (dx * u.x + dy * u.y))
                            let h = Math.max(cropTool.least, sv * (dx * v.x + dy * v.y))
                            const r = cropTool.ratio()
                            if (r > 0) { w = Math.max(w, cropTool.least * r); h = w / r }
                            const now = cropTool.rect()
                            const f = cropTool.inside ? CropMath.dragged(now, w, h, su, sv, r > 0, root.imgW, root.imgH)
                                                      : CropMath.resized(now, w, h, su, sv)
                            root.set(CropMath.values(f, root.imgW, root.imgH, false))
                        }
                    }
                }
            }
            RotationHandle {
                id: cropKnob
                size: Files.mobile ? 26 : 16
                center: cropTool.c
                angle: cropTool.angle
                step: 5
                onTurned: function(a) { root.set(CropMath.turned(cropTool.rect(), a, root.imgW, root.imgH, cropTool.inside)) }
            }
        }
        // the ratio of the frame in pixels (0: free)
        function ratio() { return CropMath.ratio(root.target.value(-1, "aspect"), root.imgW, root.imgH) }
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
