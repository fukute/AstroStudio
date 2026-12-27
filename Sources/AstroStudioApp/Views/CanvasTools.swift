#if os(macOS)
import AppKit
#endif
import SwiftUI

// Tools drawn over the image in the workspace:
//  - MaskShapeTool: ellipse / rectangle (move, size, rotate), linear gradient (start / end), brush
//  - CropTool: crop frame (move, resize, rotate outside the frame, aspect ratio, keep inside the image)
//  - GroundTool: the ridge of a landscape (time-lapse 地上マスク): points along it, the ground below shaded
// Shapes are stored in the parameters as fractions of the image width / height, so the same mask
// fits the preview, the full image and the zoomed detail tiles.

/// how near a handle has to be touched / clicked (points): a finger needs more than the pointer
private let grabRadius: CGFloat = isMobilePlatform ? 30 : 9
/// the handles are drawn larger on a touch screen
private let handleScale: CGFloat = isMobilePlatform ? 1.6 : 1

/// 水平に保つ: the rectangle / ellipse is not turned and the lines of the linear mask stay level while they are
/// dragged. For the masks being drawn now (not kept).
final class MaskLevel: ObservableObject {
    static let shared = MaskLevel()
    @Published var on = false
}

/// an angle written over the picture, upright, the same size at every zoom
private func angleLabel(_ ctx: CGContext, _ degrees: Double, at p: CGPoint, scale: CGFloat) {
    let v = abs(degrees) < 0.05 ? 0 : degrees
    let text = NSAttributedString(string: String(format: "%.1f°", v), attributes: [
        .font: PlatformFont.monospacedDigitSystemFont(ofSize: isMobilePlatform ? 15 : 12, weight: .semibold),
        .foregroundColor: v == 0 ? PlatformColor.systemGreen : PlatformColor.white,
    ])
    let z = text.size()
    ctx.saveGState()
    ctx.translateBy(x: p.x, y: p.y)
    ctx.scaleBy(x: 1 / scale, y: 1 / scale)
    let box = CGRect(x: -z.width / 2 - 7, y: -z.height / 2 - 3, width: z.width + 14, height: z.height + 6)
    ctx.addPath(CGPath(roundedRect: box, cornerWidth: 6, cornerHeight: 6, transform: nil))
    ctx.setFillColor(PlatformColor.black.withAlphaComponent(0.65).cgColor)
    ctx.fillPath()
    let at = CGPoint(x: -z.width / 2, y: -z.height / 2)
    #if os(macOS)
    NSGraphicsContext.saveGraphicsState()
    NSGraphicsContext.current = NSGraphicsContext(cgContext: ctx, flipped: true)
    text.draw(at: at)
    NSGraphicsContext.restoreGraphicsState()
    #else
    UIGraphicsPushContext(ctx)
    text.draw(at: at)
    UIGraphicsPopContext()
    #endif
    ctx.restoreGState()
}

/// the handle nearest to a point, near enough to be meant
private func nearest(_ p: CGPoint, _ handles: [CGPoint], within r: CGFloat) -> Int? {
    let d = handles.map { dist(p, $0) }
    guard let i = d.indices.min(by: { d[$0] < d[$1] }), d[i] <= r else { return nil }
    return i
}

private func strokePath(_ ctx: CGContext, _ path: CGPath, scale: CGFloat, dashed: Bool = false, width: CGFloat = 1.5) {
    ctx.saveGState()
    ctx.addPath(path)
    ctx.setLineWidth((width + 1.6) / scale)
    ctx.setStrokeColor(PlatformColor.black.withAlphaComponent(0.55).cgColor)
    ctx.strokePath()
    ctx.addPath(path)
    ctx.setLineWidth(width / scale)
    ctx.setStrokeColor(PlatformColor.white.withAlphaComponent(0.95).cgColor)
    if dashed { ctx.setLineDash(phase: 0, lengths: [5 / scale, 4 / scale]) }
    ctx.strokePath()
    ctx.restoreGState()
}

private func handle(_ ctx: CGContext, _ p: CGPoint, scale: CGFloat, filled: Bool = true, size: CGFloat = 5) {
    let r = size * handleScale / scale
    let rect = CGRect(x: p.x - r, y: p.y - r, width: 2 * r, height: 2 * r)
    ctx.saveGState()
    ctx.setFillColor((filled ? PlatformColor.white : PlatformColor.black.withAlphaComponent(0.4)).cgColor)
    ctx.fillEllipse(in: rect)
    ctx.setStrokeColor(filled ? PlatformColor.black.withAlphaComponent(0.7).cgColor : PlatformColor.white.cgColor)
    ctx.setLineWidth(1.5 / scale)
    ctx.strokeEllipse(in: rect)
    ctx.restoreGState()
}

private func dist(_ a: CGPoint, _ b: CGPoint) -> CGFloat { hypot(a.x - b.x, a.y - b.y) }

// MARK: - masks

/// What the mask tool edits: the parameters of a mask.shape (workspace, composite area, time-lapse trails)
protocol MaskHost: AnyObject {
    func value(_ key: String) -> String
    func setValues(_ values: [String: String])
    var maskOperation: MaskOperation { get }
    /// draw the painted strokes over the image (スマート補修: the places being repaired)
    var showStrokes: Bool { get }
}

extension MaskHost {
    var showStrokes: Bool { true }

    private func param(_ k: String, _ d: Double) -> Double { Double(value(k)) ?? d }

    /// how much the lines of the linear mask lean (degrees, clockwise; 0: level), in an image of this size
    func linearTilt(in z: CGSize) -> Double {
        let dx = (param("x2", 0.5) - param("x1", 0.5)) * Double(z.width)
        let dy = (param("y2", 0.7) - param("y1", 0.3)) * Double(z.height)
        guard hypot(dx, dy) > 1e-9 else { return 0 }
        var t = atan2(dy, dx) * 180 / .pi - 90
        while t > 90 { t -= 180 }
        while t <= -90 { t += 180 }
        return t
    }

    /// turns the linear mask about its middle
    func setLinearTilt(_ deg: Double, in z: CGSize) {
        guard z.width > 0, z.height > 0 else { return }
        let W = Double(z.width), H = Double(z.height)
        let x1 = param("x1", 0.5) * W, y1 = param("y1", 0.3) * H, x2 = param("x2", 0.5) * W, y2 = param("y2", 0.7) * H
        let a = (deg - linearTilt(in: z)) * .pi / 180
        let mx = (x1 + x2) / 2, my = (y1 + y2) / 2, hx = (x2 - x1) / 2, hy = (y2 - y1) / 2
        let rx = hx * cos(a) - hy * sin(a), ry = hx * sin(a) + hy * cos(a)
        func f(_ v: Double) -> String { String(format: "%.5f", v) }
        setValues(["x1": f((mx - rx) / W), "y1": f((my - ry) / H), "x2": f((mx + rx) / W), "y2": f((my + ry) / H)])
    }

    /// the lean of the shape being edited (nil: the brush has none)
    func maskTilt(in z: CGSize) -> Double? {
        switch value("shape") {
        case "brush": return nil
        case "linear": return linearTilt(in: z)
        default: return param("angle", 0)
        }
    }

    func levelMask(in z: CGSize) {
        if value("shape") == "linear" { setLinearTilt(0, in: z) } else { setValues(["angle": "0.00"]) }
    }
}

extension WorkspaceModel: MaskHost {
    var showStrokes: Bool { showRepairStrokes }
}

final class MaskShapeTool: CanvasTool {
    private weak var model: (any MaskHost)?
    private enum Drag {
        case center(dx: CGFloat, dy: CGFloat)
        case edgeX, edgeY, rotate
        case p1, p2
        case gradient(start: CGPoint, a: CGPoint, b: CGPoint)
        case brush
    }
    private var drag: Drag?
    /// from the handle to where it was grabbed (the handle does not jump under the finger)
    private var grab = CGVector.zero
    private var level: Bool { MaskLevel.shared.on }
    private var hoverPoint: CGPoint?
    private var stroke: [CGPoint] = []
    private var strokeBase = ""
    private var strokeErase = false
    /// only painting (スマート補修): the painted strokes are drawn over the image
    private let brushOnly: Bool

    init(model: any MaskHost, brushOnly: Bool = false) {
        self.model = model
        self.brushOnly = brushOnly
    }

    private var W: CGFloat { max(1, imageSize.width) }
    private var H: CGFloat { max(1, imageSize.height) }
    private func num(_ k: String, _ d: Double) -> CGFloat { CGFloat(Double(model?.value(k) ?? "") ?? d) }
    private var shape: String { model?.value("shape") ?? "ellipse" }
    private var center: CGPoint { CGPoint(x: num("cx", 0.5) * W, y: num("cy", 0.5) * H) }
    private var radii: CGSize { CGSize(width: max(1, num("rx", 0.25) * W), height: max(1, num("ry", 0.25) * H)) }
    private var theta: CGFloat { num("angle", 0) * .pi / 180 }
    private var p1: CGPoint { CGPoint(x: num("x1", 0.5) * W, y: num("y1", 0.3) * H) }
    private var p2: CGPoint { CGPoint(x: num("x2", 0.5) * W, y: num("y2", 0.7) * H) }
    private var brushRadius: CGFloat { max(0.5, num("brushSize", 4) / 100 * min(W, H)) }

    private func world(_ lx: CGFloat, _ ly: CGFloat) -> CGPoint {
        let c = center, t = theta
        return CGPoint(x: c.x + lx * cos(t) - ly * sin(t), y: c.y + lx * sin(t) + ly * cos(t))
    }

    private func local(_ p: CGPoint) -> CGPoint {
        let c = center, t = theta
        let dx = p.x - c.x, dy = p.y - c.y
        return CGPoint(x: dx * cos(t) + dy * sin(t), y: -dx * sin(t) + dy * cos(t))
    }

    private func painting(_ modifiers: PlatformModifiers) -> (on: Bool, erase: Bool) {
        let op = model?.maskOperation ?? .shape
        let alt = modifiers.contains(.option)
        if brushOnly || shape == "brush" { return (true, (op == .erase) != alt) }
        switch op {
        case .shape: return (false, false)
        case .paint: return (true, alt)
        case .erase: return (true, !alt)
        }
    }

    private static func fmt(_ v: CGFloat) -> String { String(format: "%.5f", Double(v)) }

    // MARK: drawing

    override func draw(_ ctx: CGContext, scale: CGFloat) {
        guard model != nil else { return }
        let paintMode = painting([]).on
        if brushOnly && (model?.showStrokes ?? true) { drawStrokes(ctx) }
        switch brushOnly ? "brush" : shape {
        case "linear":
            drawLinear(ctx, scale: scale)
        case "brush":
            break
        default:
            drawShape(ctx, scale: scale, rect: shape == "rect", handles: !paintMode)
        }
        // the stroke being painted (the mask itself follows in the overlay)
        if stroke.count > 0 {
            let path = CGMutablePath()
            path.move(to: stroke[0])
            for p in stroke.dropFirst() { path.addLine(to: p) }
            if stroke.count == 1 { path.addLine(to: CGPoint(x: stroke[0].x + 0.01, y: stroke[0].y)) }
            ctx.saveGState()
            ctx.addPath(path)
            ctx.setLineCap(.round)
            ctx.setLineJoin(.round)
            ctx.setLineWidth(2 * brushRadius)
            ctx.setStrokeColor((strokeErase ? PlatformColor.black : PlatformColor.systemRed).withAlphaComponent(0.25).cgColor)
            ctx.strokePath()
            ctx.restoreGState()
        }
        // brush outline under the mouse
        if paintMode || shape == "brush" || brushOnly, let h = hoverPoint {
            let r = brushRadius
            strokePath(ctx, CGPath(ellipseIn: CGRect(x: h.x - r, y: h.y - r, width: 2 * r, height: 2 * r), transform: nil),
                       scale: scale)
            let inner = r * (1 - min(1, max(0, num("brushFeather", 50) / 100)))
            if inner > 1 / scale {
                strokePath(ctx, CGPath(ellipseIn: CGRect(x: h.x - inner, y: h.y - inner, width: 2 * inner, height: 2 * inner),
                                       transform: nil), scale: scale, dashed: true, width: 1)
            }
        }
    }

    private func drawShape(_ ctx: CGContext, scale: CGFloat, rect: Bool, handles: Bool) {
        let a = radii.width, b = radii.height, c = center
        var t = CGAffineTransform(translationX: c.x, y: c.y).rotated(by: theta)
        let outline = rect ? CGPath(rect: CGRect(x: -a, y: -b, width: 2 * a, height: 2 * b), transform: &t)
            : CGPath(ellipseIn: CGRect(x: -a, y: -b, width: 2 * a, height: 2 * b), transform: &t)
        strokePath(ctx, outline, scale: scale)
        // feather: where the full effect ends
        let f = min(1, max(0, num("feather", 30) / 100))
        if f > 0.01 {
            let inner: CGPath
            if rect {
                let d = f * min(a, b)
                inner = CGPath(rect: CGRect(x: -a + d, y: -b + d, width: max(0, 2 * (a - d)), height: max(0, 2 * (b - d))),
                               transform: &t)
            } else {
                let k = max(0, 1 - f)
                inner = CGPath(ellipseIn: CGRect(x: -a * k, y: -b * k, width: 2 * a * k, height: 2 * b * k), transform: &t)
            }
            strokePath(ctx, inner, scale: scale, dashed: true, width: 1)
        }
        guard handles else { return }
        let rot = rotateHandle(scale)
        if !level {
            let line = CGMutablePath()
            line.move(to: world(0, -b))
            line.addLine(to: rot)
            strokePath(ctx, line, scale: scale, width: 1)
        }
        for p in [world(a, 0), world(-a, 0), world(0, b), world(0, -b)] { handle(ctx, p, scale: scale) }
        if !level { handle(ctx, rot, scale: scale, filled: false) }
        handle(ctx, c, scale: scale, size: 4)
        angleLabel(ctx, Double(num("angle", 0)), at: CGPoint(x: c.x, y: c.y + 24 / scale), scale: scale)
    }

    private func rotateHandle(_ scale: CGFloat) -> CGPoint { world(0, -radii.height - (isMobilePlatform ? 38 : 26) / scale) }

    private func drawLinear(_ ctx: CGContext, scale: CGFloat) {
        let a = p1, b = p2
        let dx = b.x - a.x, dy = b.y - a.y
        let len = max(1e-6, hypot(dx, dy))
        let nx = -dy / len, ny = dx / len
        let span = hypot(W, H)
        for (p, dashed) in [(a, false), (b, true)] {
            let l = CGMutablePath()
            l.move(to: CGPoint(x: p.x - nx * span, y: p.y - ny * span))
            l.addLine(to: CGPoint(x: p.x + nx * span, y: p.y + ny * span))
            strokePath(ctx, l, scale: scale, dashed: dashed)
        }
        let mid = CGMutablePath()
        mid.move(to: a)
        mid.addLine(to: b)
        strokePath(ctx, mid, scale: scale, dashed: true, width: 1)
        guard !painting([]).on else { return }
        handle(ctx, a, scale: scale, size: 6)
        handle(ctx, b, scale: scale, filled: false, size: 6)
        handle(ctx, CGPoint(x: (a.x + b.x) / 2, y: (a.y + b.y) / 2), scale: scale, size: 4)
        if let model {
            angleLabel(ctx, model.linearTilt(in: imageSize), at: CGPoint(x: (a.x + b.x) / 2 + 48 / scale, y: (a.y + b.y) / 2), scale: scale)
        }
    }

    // MARK: mouse

    override func mouseDown(at p: CGPoint, scale: CGFloat, modifiers: PlatformModifiers) -> Bool {
        guard let model else { return false }
        let paint = painting(modifiers)
        if paint.on {
            stroke = [p]
            strokeErase = paint.erase
            strokeBase = model.value("strokes")
            drag = .brush
            commitStroke()
            return true
        }
        let hit = grabRadius / scale
        if shape == "linear" {
            let a = p1, b = p2, m = CGPoint(x: (a.x + b.x) / 2, y: (a.y + b.y) / 2)
            let points = [a, b, m]
            guard let i = nearest(p, points, within: hit) else { return false }
            grab = CGVector(dx: p.x - points[i].x, dy: p.y - points[i].y)
            drag = i == 0 ? .p1 : i == 1 ? .p2 : .gradient(start: p, a: a, b: b)
            return true
        }
        let a = radii.width, b = radii.height
        let l = local(p)
        // (a small shape: its middle still moves it)
        let edgeHit = l.x * l.x / (a * a) + l.y * l.y / (b * b) < 0.25 ? min(hit, 9 / scale) : hit
        let points = [world(a, 0), world(-a, 0), world(0, b), world(0, -b)] + (level ? [] : [rotateHandle(scale)])
        if let i = nearest(p, points, within: edgeHit) {
            grab = CGVector(dx: p.x - points[i].x, dy: p.y - points[i].y)
            drag = i < 2 ? .edgeX : i < 4 ? .edgeY : .rotate
            return true
        }
        let inside = shape == "rect" ? (abs(l.x) <= a && abs(l.y) <= b) : (pow(l.x / a, 2) + pow(l.y / b, 2) <= 1)
        if inside || dist(p, center) <= hit {
            drag = .center(dx: p.x - center.x, dy: p.y - center.y)
            return true
        }
        return false
    }

    override func mouseDragged(to finger: CGPoint, scale: CGFloat, modifiers: PlatformModifiers) {
        guard let model, let drag else { return }
        let f = MaskShapeTool.fmt
        var p = finger
        switch drag {
        case .edgeX, .edgeY, .rotate, .p1, .p2: p = CGPoint(x: finger.x - grab.dx, y: finger.y - grab.dy)
        default: break
        }
        switch drag {
        case .brush:
            if let last = stroke.last, dist(p, last) < max(0.75, brushRadius * 0.15) { return }
            stroke.append(p)
            commitStroke()
        case .center(let dx, let dy):
            model.setValues(["cx": f((p.x - dx) / W), "cy": f((p.y - dy) / H)])
        case .edgeX:
            let a = max(2, abs(local(p).x))
            var v = ["rx": f(a / W)]
            if modifiers.contains(.shift) { v["ry"] = f(a / H) }  // ⇧: circle / square
            model.setValues(v)
        case .edgeY:
            let b = max(2, abs(local(p).y))
            var v = ["ry": f(b / H)]
            if modifiers.contains(.shift) { v["rx"] = f(b / W) }
            model.setValues(v)
        case .rotate:
            let c = center
            var deg = Double(atan2(p.y - c.y, p.x - c.x) * 180 / .pi) + 90
            if deg > 180 { deg -= 360 }
            // a finger: level and upright are easy to hit
            if isMobilePlatform, abs(deg - (deg / 90).rounded() * 90) < 2 { deg = (deg / 90).rounded() * 90 }
            if modifiers.contains(.shift) { deg = (deg / 15).rounded() * 15 }
            model.setValues(["angle": String(format: "%.2f", deg)])
        case .p1:
            if level {
                model.setValues(["x1": f(p.x / W), "y1": f(p.y / H), "x2": f(p.x / W)])
            } else {
                model.setValues(["x1": f(snapped(p, to: p2).x / W), "y1": f(p.y / H)])
            }
        case .p2:
            if level {
                model.setValues(["x2": f(p.x / W), "y2": f(p.y / H), "x1": f(p.x / W)])
            } else {
                model.setValues(["x2": f(snapped(p, to: p1).x / W), "y2": f(p.y / H)])
            }
        case .gradient(let start, let a, let b):
            let dx = p.x - start.x, dy = p.y - start.y
            model.setValues(["x1": f((a.x + dx) / W), "y1": f((a.y + dy) / H),
                             "x2": f((b.x + dx) / W), "y2": f((b.y + dy) / H)])
        }
    }

    override func mouseUp(at p: CGPoint, scale: CGFloat) {
        if case .brush = drag {
            commitStroke()
            stroke = []
            redraw?()
        }
        drag = nil
    }

    override func hover(at p: CGPoint?, scale: CGFloat, modifiers: PlatformModifiers) -> PlatformCursor? {
        let paint = painting(modifiers)
        if paint.on || shape == "brush" || brushOnly {
            hoverPoint = p
            redraw?()
            return p == nil ? nil : PlatformCursor.crosshair
        }
        if hoverPoint != nil { hoverPoint = nil; redraw?() }
        guard let p else { return nil }
        let hit = 8 / scale
        if shape == "linear" {
            return dist(p, p1) <= hit || dist(p, p2) <= hit ? PlatformCursor.pointingHand
                : (dist(p, CGPoint(x: (p1.x + p2.x) / 2, y: (p1.y + p2.y) / 2)) <= hit * 1.5 ? PlatformCursor.openHand : nil)
        }
        let a = radii.width, b = radii.height
        if !level, dist(p, rotateHandle(scale)) <= hit { return PlatformCursor.pointingHand }
        if dist(p, world(a, 0)) <= hit || dist(p, world(-a, 0)) <= hit || dist(p, world(0, b)) <= hit
            || dist(p, world(0, -b)) <= hit {
            return PlatformCursor.crosshair
        }
        let l = local(p)
        let inside = shape == "rect" ? (abs(l.x) <= a && abs(l.y) <= b) : (pow(l.x / a, 2) + pow(l.y / b, 2) <= 1)
        return inside ? PlatformCursor.openHand : nil
    }

    /// a finger: an end of the linear mask within 2° of level is put level
    private func snapped(_ p: CGPoint, to other: CGPoint) -> CGPoint {
        guard isMobilePlatform, abs(p.x - other.x) < abs(p.y - other.y) * tan(2 * .pi / 180) else { return p }
        return CGPoint(x: other.x, y: p.y)
    }

    /// the painted area (スマート補修): earlier strokes, light red (erased parts dark)
    private func drawStrokes(_ ctx: CGContext) {
        guard let text = model?.value("strokes"), !text.isEmpty else { return }
        let short = min(W, H)
        for item in text.split(separator: "|") {
            guard let colon = item.firstIndex(of: ":") else { continue }
            let head = item[item.index(after: item.startIndex)..<colon].split(separator: ",")
            guard let r = head.first.flatMap({ Double($0) }) else { continue }
            let pts = item[item.index(after: colon)...].split(separator: ";").compactMap { pair -> CGPoint? in
                let xy = pair.split(separator: " ").compactMap { Double($0) }
                return xy.count == 2 ? CGPoint(x: CGFloat(xy[0]) * W, y: CGFloat(xy[1]) * H) : nil
            }
            guard let first = pts.first else { continue }
            let path = CGMutablePath()
            path.move(to: first)
            for p in pts.dropFirst() { path.addLine(to: p) }
            if pts.count == 1 { path.addLine(to: CGPoint(x: first.x + 0.01, y: first.y)) }
            ctx.saveGState()
            ctx.addPath(path)
            ctx.setLineCap(.round)
            ctx.setLineJoin(.round)
            ctx.setLineWidth(2 * CGFloat(r) * short)
            let erase = item.first == "-"
            ctx.setStrokeColor((erase ? PlatformColor.black : PlatformColor.systemRed).withAlphaComponent(erase ? 0.25 : 0.22).cgColor)
            ctx.strokePath()
            ctx.restoreGState()
        }
    }

    /// strokes parameter = earlier strokes + the stroke being painted
    private func commitStroke() {
        guard let model, !stroke.isEmpty else { return }
        let r = num("brushSize", 4) / 100
        let feather = min(1, max(0, num("brushFeather", 50) / 100))
        let flow = min(1, max(0.01, num("brushFlow", 100) / 100))
        var text = (strokeErase ? "-" : "+") + String(format: "%.5f,%.3f,%.3f:", Double(r), Double(feather), Double(flow))
        text += stroke.map { MaskShapeTool.fmt($0.x / W) + " " + MaskShapeTool.fmt($0.y / H) }.joined(separator: ";")
        model.setValues(["strokes": strokeBase.isEmpty ? text : strokeBase + "|" + text])
        redraw?()
    }
}

extension WorkspaceModel {
    /// removes the last brush stroke of the mask being edited
    func undoLastStroke() {
        let s = value("strokes")
        guard !s.isEmpty else { return }
        if let r = s.range(of: "|", options: .backwards) { setValue("strokes", String(s[..<r.lowerBound])) } else { setValue("strokes", "") }
    }
}

// MARK: - crop

/// crop rectangle in pixels of the image it is applied to
struct CropRect {
    var center: CGPoint
    var size: CGSize
    var angle: Double   // degrees, clockwise

    /// half extents of the rotated rectangle's bounding box
    var extent: CGSize {
        let t = angle * .pi / 180
        let c = abs(cos(t)), s = abs(sin(t))
        return CGSize(width: (size.width * c + size.height * s) / 2, height: (size.width * s + size.height * c) / 2)
    }

    /// keeps the rectangle inside the image: shrinks it (keeping the aspect ratio) and moves it
    func fitted(in image: CGSize) -> CropRect {
        var r = self
        var e = r.extent
        if 2 * e.width > image.width || 2 * e.height > image.height {
            let k = min(image.width / max(1e-6, 2 * e.width), image.height / max(1e-6, 2 * e.height))
            r.size = CGSize(width: r.size.width * k, height: r.size.height * k)
            e = r.extent
        }
        r.center.x = min(max(r.center.x, e.width), image.width - e.width)
        r.center.y = min(max(r.center.y, e.height), image.height - e.height)
        return r
    }

    /// the whole rectangle is on the image (up to the rounding of the stored values)
    func isInside(_ image: CGSize) -> Bool {
        let e = extent
        return center.x - e.width >= -1 && center.y - e.height >= -1
            && center.x + e.width <= image.width + 1 && center.y + e.height <= image.height + 1
    }

    /// the same rectangle with another size, the point at (ax, ay) of it (-1 … 1: sides, 0: middle) staying in place
    func resized(_ w: CGFloat, _ h: CGFloat, anchor ax: CGFloat, _ ay: CGFloat) -> CropRect {
        var r = self
        let fixed = world(CGPoint(x: ax * size.width / 2, y: ay * size.height / 2))
        r.size = CGSize(width: w, height: h)
        let now = r.world(CGPoint(x: ax * w / 2, y: ay * h / 2))
        r.center = CGPoint(x: center.x + fixed.x - now.x, y: center.y + fixed.y - now.y)
        return r
    }

    /// resized while a corner or a side is dragged: it stops at the edge of the image. (fitted() would make the whole
    /// frame smaller there.) `locked`: width and height go together (an aspect ratio)
    func dragged(to w: CGFloat, _ h: CGFloat, anchor ax: CGFloat, _ ay: CGFloat, locked: Bool, in image: CGSize?) -> CropRect {
        let want = resized(w, h, anchor: ax, ay)
        guard let image, !want.isInside(image) else { return want }
        guard isInside(image) else { return want.fitted(in: image) }  // (it was over the edge before)
        let w0 = size.width, h0 = size.height
        /// the largest step from `a` (inside) towards `b` that is inside
        func reach(_ make: (CGFloat) -> CropRect) -> CropRect {
            if make(1).isInside(image) { return make(1) }
            var lo: CGFloat = 0, hi: CGFloat = 1
            for _ in 0..<24 {
                let m = (lo + hi) / 2
                if make(m).isInside(image) { lo = m } else { hi = m }
            }
            return make(lo)
        }
        if locked { return reach { t in resized(w0 + (w - w0) * t, h0 + (h - h0) * t, anchor: ax, ay) } }
        // one side after the other, so that the frame still follows along the edge; what gets smaller goes first
        let first = resized(min(w, w0), min(h, h0), anchor: ax, ay)
        let w1 = first.size.width, h1 = first.size.height
        let wide = reach { t in first.resized(w1 + (w - w1) * t, h1, anchor: ax, ay) }
        return reach { t in wide.resized(wide.size.width, h1 + (h - h1) * t, anchor: ax, ay) }
    }

    func corner(_ sx: CGFloat, _ sy: CGFloat) -> CGPoint {
        let t = CGFloat(angle * .pi / 180)
        let lx = sx * size.width / 2, ly = sy * size.height / 2
        return CGPoint(x: center.x + lx * cos(t) - ly * sin(t), y: center.y + lx * sin(t) + ly * cos(t))
    }

    func local(_ p: CGPoint) -> CGPoint {
        let t = CGFloat(angle * .pi / 180)
        let dx = p.x - center.x, dy = p.y - center.y
        return CGPoint(x: dx * cos(t) + dy * sin(t), y: -dx * sin(t) + dy * cos(t))
    }

    func world(_ l: CGPoint) -> CGPoint {
        let t = CGFloat(angle * .pi / 180)
        return CGPoint(x: center.x + l.x * cos(t) - l.y * sin(t), y: center.y + l.x * sin(t) + l.y * cos(t))
    }
}

/// Something whose parameters hold a crop (the workspace, or a step editor of the sequence)
protocol CropHost: AnyObject {
    func value(_ key: String) -> String
    func setValues(_ values: [String: String])
    /// pixels of the image being cropped
    var cropFrameSize: CGSize { get }
    /// crop size before rotating (rotation shrinks / regrows from it)
    var cropBaseSize: CGSize? { get set }
}

extension WorkspaceModel: CropHost {
    var cropFrameSize: CGSize { baseSize }

    func resetCrop() {
        let keepAspect = value("aspect")
        resetParams()
        if keepAspect != "free" { setCropAspect(keepAspect) }
    }
}

extension CropHost {
    var cropRect: CropRect {
        let z = cropFrameSize
        func n(_ k: String, _ d: Double) -> CGFloat { CGFloat(Double(value(k)) ?? d) }
        return CropRect(center: CGPoint(x: n("cx", 0.5) * z.width, y: n("cy", 0.5) * z.height),
                        size: CGSize(width: n("w", 1) * z.width, height: n("h", 1) * z.height),
                        angle: Double(value("angle")) ?? 0)
    }

    var cropInside: Bool { value("inside") != "0" && value("inside") != "false" }

    /// target ratio width / height of the crop (nil: free)
    var cropAspect: CGFloat? {
        let z = cropFrameSize
        switch value("aspect") {
        case "original": return z.height > 0 ? z.width / z.height : nil
        case "free", "": return nil
        default:
            let parts = value("aspect").split(separator: ":").compactMap { Double($0) }
            return parts.count == 2 && parts[1] > 0 ? CGFloat(parts[0] / parts[1]) : nil
        }
    }

    func setCropRect(_ r: CropRect, fit: Bool = true) {
        let z = cropFrameSize
        guard z.width > 0, z.height > 0 else { return }
        let f = fit && cropInside ? r.fitted(in: z) : r
        var a = f.angle
        while a > 180 { a -= 360 }
        while a <= -180 { a += 360 }
        setValues(["cx": String(format: "%.6f", Double(f.center.x / z.width)),
                   "cy": String(format: "%.6f", Double(f.center.y / z.height)),
                   "w": String(format: "%.6f", Double(max(1, f.size.width) / z.width)),
                   "h": String(format: "%.6f", Double(max(1, f.size.height) / z.height)),
                   "angle": String(format: "%.2f", a)])
    }

    /// straighten: the rectangle keeps the size it had before rotating and shrinks only as needed
    func setCropAngle(_ deg: Double) {
        var r = cropRect
        if cropBaseSize == nil { cropBaseSize = r.size }
        r.size = cropBaseSize ?? r.size
        r.angle = deg
        setCropRect(r)
    }

    func cropRotate90(clockwise: Bool) {
        var r = cropRect
        // the content turns clockwise when the frame turns counter-clockwise
        r.angle += clockwise ? -90 : 90
        r.size = CGSize(width: r.size.height, height: r.size.width)
        cropBaseSize = nil
        setCropRect(r)
    }

    func setCropAspect(_ aspect: String) {
        setValues(["aspect": aspect])
        guard let ratio = cropAspect else { return }
        var r = cropRect
        let area = r.size.width * r.size.height
        r.size = CGSize(width: (area * ratio).squareRoot(), height: (area / ratio).squareRoot())
        cropBaseSize = nil
        setCropRect(r)
    }

    /// pixel size of the result
    var cropOutputSize: CGSize {
        let r = cropRect
        return CGSize(width: max(1, r.size.width.rounded()), height: max(1, r.size.height.rounded()))
    }
}

final class CropTool: CanvasTool {
    private weak var model: CropHost?
    private enum Drag {
        case move(dx: CGFloat, dy: CGFloat)
        case corner(sx: CGFloat, sy: CGFloat)
        case edge(axis: Int, sign: CGFloat)   // axis 0: x (left / right), 1: y (top / bottom)
        case rotate(start: Double, angle0: Double)
    }
    private var drag: Drag?
    private var grab = CGVector.zero
    override var fitMargin: CGFloat { isMobilePlatform ? 12 : 0 }
    /// the curved arrows at the corners: how far from the corner (points)
    private static let rotateDistance: CGFloat = isMobilePlatform ? 34 : 24
    private static let rotateDistanceInside: CGFloat = 48
    private static let corners: [(CGFloat, CGFloat)] = [(-1, -1), (1, -1), (1, 1), (-1, 1)]

    /// outside the corner; inside where there is no room for it on the screen (so the picture need not get smaller).
    /// A small frame: always outside.
    private func arrowInside(_ r: CropRect, _ sx: CGFloat, _ sy: CGFloat, _ scale: CGFloat) -> Bool {
        guard let visible, min(r.size.width, r.size.height) * scale > 150 else { return false }
        let d = Self.rotateDistance / scale / 2.squareRoot()
        let p = r.world(CGPoint(x: sx * (r.size.width / 2 + d), y: sy * (r.size.height / 2 + d)))
        return !visible.insetBy(dx: 9 / scale, dy: 9 / scale).contains(p)
    }

    private func rotateHandle(_ r: CropRect, _ sx: CGFloat, _ sy: CGFloat, _ scale: CGFloat) -> CGPoint {
        let d = (arrowInside(r, sx, sy, scale) ? -Self.rotateDistanceInside : Self.rotateDistance) / scale / 2.squareRoot()
        return r.world(CGPoint(x: sx * (r.size.width / 2 + d), y: sy * (r.size.height / 2 + d)))
    }

    /// a curved arrow with a head at both ends, around the corner
    private func drawRotateHandle(_ ctx: CGContext, _ r: CropRect, _ sx: CGFloat, _ sy: CGFloat, _ scale: CGFloat) {
        let inside = arrowInside(r, sx, sy, scale)
        let c = r.corner(sx, sy), radius = (inside ? Self.rotateDistanceInside : Self.rotateDistance) / scale
        let mid = atan2(sy, sx) + CGFloat(r.angle * .pi / 180) + (inside ? .pi : 0), half: CGFloat = inside ? 0.38 : 0.5
        let head = (isMobilePlatform ? 10 : 7) / scale
        let shape = CGMutablePath()
        shape.addArc(center: c, radius: radius, startAngle: mid - half, endAngle: mid + half, clockwise: false)
        for side: CGFloat in [-1, 1] {
            let a = mid + side * half
            let tip = CGPoint(x: c.x + radius * cos(a), y: c.y + radius * sin(a))
            let back = a - side * .pi / 2  // against the direction of the arrow
            for spread: CGFloat in [-0.6, 0.6] {
                shape.move(to: tip)
                shape.addLine(to: CGPoint(x: tip.x + head * cos(back + spread), y: tip.y + head * sin(back + spread)))
            }
        }
        ctx.saveGState()
        ctx.setLineCap(.round)
        ctx.setLineJoin(.round)
        strokePath(ctx, shape, scale: scale, width: isMobilePlatform ? 3 : 2)
        ctx.restoreGState()
    }

    init(model: CropHost) {
        self.model = model
    }

    override func draw(_ ctx: CGContext, scale: CGFloat) {
        guard let model else { return }
        let r = model.cropRect
        let img = CGRect(origin: .zero, size: imageSize)
        let corners = [r.corner(-1, -1), r.corner(1, -1), r.corner(1, 1), r.corner(-1, 1)]
        let frame = CGMutablePath()
        frame.addLines(between: corners)
        frame.closeSubpath()
        // darken outside the frame
        let shade = CGMutablePath()
        shade.addRect(img.insetBy(dx: -imageSize.width, dy: -imageSize.height))
        shade.addPath(frame)
        ctx.saveGState()
        ctx.addPath(shade)
        ctx.setFillColor(PlatformColor.black.withAlphaComponent(0.55).cgColor)
        ctx.fillPath(using: .evenOdd)
        ctx.restoreGState()
        // rule of thirds
        let grid = CGMutablePath()
        for k: CGFloat in [-1.0 / 3.0, 1.0 / 3.0] {
            grid.move(to: r.world(CGPoint(x: k * r.size.width, y: -r.size.height / 2)))
            grid.addLine(to: r.world(CGPoint(x: k * r.size.width, y: r.size.height / 2)))
            grid.move(to: r.world(CGPoint(x: -r.size.width / 2, y: k * r.size.height)))
            grid.addLine(to: r.world(CGPoint(x: r.size.width / 2, y: k * r.size.height)))
        }
        ctx.saveGState()
        ctx.addPath(grid)
        ctx.setLineWidth(0.8 / scale)
        ctx.setStrokeColor(PlatformColor.white.withAlphaComponent(0.55).cgColor)
        ctx.strokePath()
        ctx.restoreGState()
        strokePath(ctx, frame, scale: scale, width: 1.5)
        // handles: corners and edges
        for (sx, sy) in [(-1.0, -1.0), (1.0, -1.0), (1.0, 1.0), (-1.0, 1.0)] {
            handle(ctx, r.corner(CGFloat(sx), CGFloat(sy)), scale: scale, size: 5.5)
        }
        for (sx, sy) in [(0.0, -1.0), (1.0, 0.0), (0.0, 1.0), (-1.0, 0.0)] {
            handle(ctx, r.corner(CGFloat(sx), CGFloat(sy)), scale: scale, size: 4)
        }
        for (sx, sy) in Self.corners { drawRotateHandle(ctx, r, sx, sy, scale) }
        // the lean (from the nearest quarter turn, as in the settings), inside the frame below its upper side
        let lean = r.angle - (r.angle / 90).rounded() * 90
        let down = min(26 / scale, r.size.height / 2)
        angleLabel(ctx, lean, at: r.world(CGPoint(x: 0, y: -r.size.height / 2 + down)), scale: scale)
    }

    override func mouseDown(at p: CGPoint, scale: CGFloat, modifiers: PlatformModifiers) -> Bool {
        guard let model else { return false }
        let r = model.cropRect
        let l = r.local(p)
        // corners, then the middles of the sides (a small frame: its middle still moves it)
        let central = abs(l.x) < r.size.width / 4 && abs(l.y) < r.size.height / 4
        let signs: [(CGFloat, CGFloat)] = [(-1, -1), (1, -1), (1, 1), (-1, 1), (0, -1), (1, 0), (0, 1), (-1, 0)]
        let points = signs.map { r.corner($0.0, $0.1) } + Self.corners.map { rotateHandle(r, $0.0, $0.1, scale) }
        if let i = nearest(p, points, within: (central ? 9 : grabRadius) / scale) {
            if i >= signs.count {
                drag = .rotate(start: Double(atan2(p.y - r.center.y, p.x - r.center.x)), angle0: r.angle)
                if model.cropBaseSize == nil { model.cropBaseSize = r.size }
                return true
            }
            let (sx, sy) = signs[i]
            grab = CGVector(dx: p.x - points[i].x, dy: p.y - points[i].y)
            drag = i < 4 ? .corner(sx: sx, sy: sy) : sx == 0 ? .edge(axis: 1, sign: sy) : .edge(axis: 0, sign: sx)
            model.cropBaseSize = nil
            return true
        }
        if abs(l.x) <= r.size.width / 2 && abs(l.y) <= r.size.height / 2 {
            drag = .move(dx: p.x - r.center.x, dy: p.y - r.center.y)
            return true
        }
        // outside the frame (on the image): rotate (a finger: only the curved arrows)
        if !isMobilePlatform, p.x >= 0, p.y >= 0, p.x <= imageSize.width, p.y <= imageSize.height {
            drag = .rotate(start: Double(atan2(p.y - r.center.y, p.x - r.center.x)), angle0: r.angle)
            if model.cropBaseSize == nil { model.cropBaseSize = r.size }
            return true
        }
        return false
    }

    override func mouseDragged(to finger: CGPoint, scale: CGFloat, modifiers: PlatformModifiers) {
        guard let model, let drag else { return }
        var p = finger
        switch drag {
        case .corner, .edge: p = CGPoint(x: finger.x - grab.dx, y: finger.y - grab.dy)
        default: break
        }
        var r = model.cropRect
        let minSize: CGFloat = 16
        let ratio = model.cropAspect
        let bounds = model.cropInside ? model.cropFrameSize : nil
        switch drag {
        case .move(let dx, let dy):
            r.center = CGPoint(x: p.x - dx, y: p.y - dy)
        case .corner(let sx, let sy):
            // the opposite corner stays in place
            let fixed = CGPoint(x: -sx * r.size.width / 2, y: -sy * r.size.height / 2)
            let l = r.local(p)
            var w = max(minSize, (l.x - fixed.x) * sx), h = max(minSize, (l.y - fixed.y) * sy)
            if let ratio {
                if w / h > ratio { h = w / ratio } else { w = h * ratio }
            }
            model.setCropRect(r.dragged(to: w, h, anchor: -sx, -sy, locked: ratio != nil, in: bounds), fit: false)
            return
        case .edge(let axis, let sign):
            let l = r.local(p)
            if axis == 0 {
                let fixed = -sign * r.size.width / 2
                let w = max(minSize, (l.x - fixed) * sign)
                r = r.dragged(to: w, ratio.map { w / $0 } ?? r.size.height, anchor: -sign, 0, locked: ratio != nil, in: bounds)
            } else {
                let fixed = -sign * r.size.height / 2
                let h = max(minSize, (l.y - fixed) * sign)
                r = r.dragged(to: ratio.map { h * $0 } ?? r.size.width, h, anchor: 0, -sign, locked: ratio != nil, in: bounds)
            }
            model.setCropRect(r, fit: false)
            return
        case .rotate(let start, let angle0):
            let now = Double(atan2(p.y - r.center.y, p.x - r.center.x))
            var deg = angle0 + (now - start) * 180 / .pi
            if isMobilePlatform, abs(deg - (deg / 90).rounded() * 90) < 0.4 { deg = (deg / 90).rounded() * 90 }
            if modifiers.contains(.shift) { deg = (deg / 5).rounded() * 5 }
            r.angle = deg
            if let base = model.cropBaseSize { r.size = base }
        }
        model.setCropRect(r)
    }

    override func mouseUp(at p: CGPoint, scale: CGFloat) {
        drag = nil
    }

    override func hover(at p: CGPoint?, scale: CGFloat, modifiers: PlatformModifiers) -> PlatformCursor? {
        guard let model, let p else { return nil }
        let r = model.cropRect
        let hit = 9 / scale
        for (sx, sy) in [(-1.0, -1.0), (1.0, -1.0), (1.0, 1.0), (-1.0, 1.0)] where dist(p, r.corner(CGFloat(sx), CGFloat(sy))) <= hit {
            return PlatformCursor.crosshair
        }
        for (sx, sy) in [(0.0, -1.0), (1.0, 0.0), (0.0, 1.0), (-1.0, 0.0)] where dist(p, r.corner(CGFloat(sx), CGFloat(sy))) <= hit {
            return sx == 0 ? PlatformCursor.resizeUpDown : PlatformCursor.resizeLeftRight
        }
        let l = r.local(p)
        if abs(l.x) <= r.size.width / 2 && abs(l.y) <= r.size.height / 2 { return PlatformCursor.openHand }
        return PlatformCursor.pointingHand  // rotate
    }
}

// MARK: - the ground of a landscape (time-lapse 地上マスク)

/// What the ground tool edits: the ridge as points in fractions of the photo
protocol GroundHost: AnyObject {
    var groundPoints: [CGPoint] { get set }
}

/// Click to add a point on the ridge, drag a point to move it, ⌥-click a point to remove it. The line goes on
/// level from the first and the last point to the edges of the photo; the ground below it is shaded.
final class GroundTool: CanvasTool {
    private weak var model: GroundHost?
    private var dragging: Int?

    init(model: GroundHost) {
        self.model = model
    }

    private var W: CGFloat { max(1, imageSize.width) }
    private var H: CGFloat { max(1, imageSize.height) }
    private func pixels(_ p: CGPoint) -> CGPoint { CGPoint(x: p.x * W, y: p.y * H) }
    private func fraction(_ p: CGPoint) -> CGPoint { CGPoint(x: min(1, max(0, p.x / W)), y: min(1, max(0, p.y / H))) }

    /// the ridge in pixels, from the left edge to the right edge
    private func line(_ pts: [CGPoint]) -> [CGPoint] {
        guard let first = pts.first, let last = pts.last else { return [] }
        return [CGPoint(x: 0, y: first.y)] + pts + [CGPoint(x: W, y: last.y)]
    }

    override func draw(_ ctx: CGContext, scale: CGFloat) {
        guard let model else { return }
        let pts = model.groundPoints.map(pixels)
        if pts.count >= 2 {
            let ridge = line(pts)
            // the ground: shaded
            let ground = CGMutablePath()
            ground.addLines(between: ridge)
            ground.addLine(to: CGPoint(x: W, y: H))
            ground.addLine(to: CGPoint(x: 0, y: H))
            ground.closeSubpath()
            ctx.saveGState()
            ctx.addPath(ground)
            ctx.setFillColor(PlatformColor.systemOrange.withAlphaComponent(0.28).cgColor)
            ctx.fillPath()
            ctx.restoreGState()
            let path = CGMutablePath()
            path.addLines(between: ridge)
            strokePath(ctx, path, scale: scale, width: 1.8)
        }
        for (k, p) in pts.enumerated() { handle(ctx, p, scale: scale, filled: k != dragging, size: 5) }
    }

    private func hit(_ p: CGPoint, scale: CGFloat) -> Int? {
        guard let model else { return nil }
        let pts = model.groundPoints.map(pixels)
        var best: (Int, CGFloat)?
        for (k, q) in pts.enumerated() {
            let d = dist(p, q)
            if d <= 9 / scale, d < (best?.1 ?? .infinity) { best = (k, d) }
        }
        return best?.0
    }

    override func mouseDown(at p: CGPoint, scale: CGFloat, modifiers: PlatformModifiers) -> Bool {
        guard let model else { return false }
        var pts = model.groundPoints
        if let k = hit(p, scale: scale) {
            if modifiers.contains(.option) {
                pts.remove(at: k)
                model.groundPoints = pts
                redraw?()
                return true
            }
            dragging = k
            redraw?()
            return true
        }
        // a new point on the ridge (kept in order from left to right)
        let f = fraction(p)
        let k = pts.firstIndex { $0.x > f.x } ?? pts.count
        pts.insert(f, at: k)
        model.groundPoints = pts
        dragging = k
        redraw?()
        return true
    }

    override func mouseDragged(to p: CGPoint, scale: CGFloat, modifiers: PlatformModifiers) {
        guard let model, let k = dragging else { return }
        var pts = model.groundPoints
        guard k < pts.count else { return }
        var f = fraction(p)
        // stays between its neighbours (the order from left to right)
        let lo = k > 0 ? pts[k - 1].x + 0.0005 : 0, hi = k + 1 < pts.count ? pts[k + 1].x - 0.0005 : 1
        f.x = min(max(f.x, lo), max(lo, hi))
        pts[k] = f
        model.groundPoints = pts
        redraw?()
    }

    override func mouseUp(at p: CGPoint, scale: CGFloat) {
        dragging = nil
        redraw?()
    }

    override func hover(at p: CGPoint?, scale: CGFloat, modifiers: PlatformModifiers) -> PlatformCursor? {
        guard let p else { return nil }
        if hit(p, scale: scale) != nil { return modifiers.contains(.option) ? .disappearingItem : .openHand }
        return .crosshair
    }
}

// MARK: - the lean of a mask in the settings

/// 角度 of the mask being drawn (the linear mask: a slider; the others have theirs) and 水平に保つ
struct MaskTiltRows<Host: MaskHost & ObservableObject>: View {
    @ObservedObject var host: Host
    let imageSize: CGSize
    @ObservedObject private var level = MaskLevel.shared

    var body: some View {
        if let tilt = host.maskTilt(in: imageSize) {
            VStack(alignment: .leading, spacing: 6) {
                if host.value("shape") == "linear" {
                    HStack {
                        Text(L("傾き"))
                        Spacer()
                        Text(String(format: "%.1f°", abs(tilt) < 0.05 ? 0 : tilt)).monospacedDigit()
                    }
                    ParamSlider(value: Binding(get: { tilt }, set: { host.setLinearTilt(min(89.9, max(-89.9, $0)), in: imageSize) }), in: -90...90)
                        .disabled(level.on)
                }
                Toggle(L("水平に保つ"), isOn: Binding(get: { level.on }, set: { on in
                    level.on = on
                    if on { host.levelMask(in: imageSize) }
                }))
            }
            // a mask that leans was opened: it is left as it is
            .onAppear { if abs(tilt) > 0.05 { level.on = false } }
        }
    }
}
