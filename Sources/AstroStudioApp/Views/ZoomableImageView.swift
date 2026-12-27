// Zoomable image viewer shared by the main preview and the step editors.
//
//  - zoom: pinch, ⌘ / ⌥ + scroll wheel, the zoom bar (fit, 100 %, −/+, slider), double click
//  - move: drag the image, scroll bars, scroll wheel / trackpad
//  - the overview (downscaled whole image) is shown immediately; when zoomed in beyond its
//    resolution, a detail tile of the visible area is requested from the `detail` provider
//    (full-resolution pixels, rendered with the same display stretch as the overview)
//  - compare modes for the editors: before / after / split (drag the white line)
//  - optional translucent overlay (selection masks)
//  - optional interactive tool drawn over the image (mask shapes, brush, crop frame): the tool gets
//    the mouse first; when it does not use a click, the image is moved as usual
//
// Coordinates: the document view is flipped and 1 point = 1 image pixel at magnification 1.
// "100 %" means 1 image pixel = 1 screen pixel (magnification = 1 / backingScaleFactor).
#if os(macOS)
import AppKit
#endif
import SwiftUI

enum CompareMode: String, CaseIterable, Identifiable {
    case split, after, before
    var id: String { rawValue }
    var label: String {
        switch self {
        case .split: return L("比較")
        case .after: return L("調整後")
        case .before: return L("調整前")
        }
    }
}

/// What the viewer shows. `id` must change whenever the pictures change.
struct ViewerContent {
    var id: Int
    var imageSize: CGSize      // full-resolution pixels (document size)
    var after: CGImage?        // overview of the image (the processed one in editors)
    var before: CGImage?       // overview of the unprocessed image (compare modes)
    var overlay: CGImage?      // overview of the mask overlay

    /// overview pixels per image pixel
    var overviewDensity: CGFloat {
        guard let img = after ?? before, imageSize.width > 0 else { return 1 }
        return CGFloat(img.width) / imageSize.width
    }
}

/// Full-resolution pictures of a part of the image (image pixel rect)
struct DetailTile {
    var contentID: Int
    var rect: CGRect
    var after: CGImage?
    var before: CGImage?
    var overlay: CGImage?
    var density: CGFloat = 1  // tile pixels per image pixel
}

/// (contentID, image rect, tile pixels per image pixel, completion on the main thread)
typealias DetailProvider = (Int, CGRect, CGFloat, @escaping (DetailTile?) -> Void) -> Void

/// Interactive editing over the image. All coordinates are image pixels (the document coordinates
/// of the viewer); `scale` is screen points per image pixel (use 1 / scale for constant line widths).
class CanvasTool {
    /// called by the tool when its drawing changed
    var redraw: (() -> Void)?
    /// size of the image in pixels (set by the viewer)
    var imageSize: CGSize = .zero
    /// iPhone / iPad: points left around the picture when it fits the view (handles at its corners need room)
    var fitMargin: CGFloat { 0 }
    /// iPhone / iPad: the part of the image on the screen (it can go past the image), set before drawing
    var visible: CGRect?

    func draw(_ ctx: CGContext, scale: CGFloat) {}
    /// true: the tool handles this drag (otherwise the image is moved)
    func mouseDown(at p: CGPoint, scale: CGFloat, modifiers: PlatformModifiers) -> Bool { false }
    func mouseDragged(to p: CGPoint, scale: CGFloat, modifiers: PlatformModifiers) {}
    func mouseUp(at p: CGPoint, scale: CGFloat) {}
    /// mouse over the image (nil: outside); returns the cursor to show
    func hover(at p: CGPoint?, scale: CGFloat, modifiers: PlatformModifiers) -> PlatformCursor? { nil }
}

// MARK: - controller (zoom bar <-> viewer)

final class ViewerController: ObservableObject {
    @Published var zoomPercent: Double = 100
    @Published var fitPercent: Double = 100
    @Published var isFit = true
    @Published var detailBusy = false
    weak var coordinator: ViewerCoordinator?

    static let maxPercent: Double = 3200
    static let stops: [Double] = [3.125, 6.25, 12.5, 25, 50, 100, 200, 400, 800, 1600, 3200]

    var minPercent: Double { max(1, min(fitPercent, 100) * 0.5) }

    var zoomText: String {
        zoomPercent < 10 ? String(format: "%.1f%%", zoomPercent) : String(format: "%.0f%%", zoomPercent)
    }

    func zoomToFit() { coordinator?.zoomToFit() }
    func zoomActual() { coordinator?.setPercent(100, at: nil) }
    func setZoom(percent: Double) { coordinator?.setPercent(percent, at: nil) }
    func zoomIn() {
        let next = Self.stops.first { $0 > zoomPercent * 1.01 } ?? Self.maxPercent
        coordinator?.setPercent(next, at: nil)
    }
    func zoomOut() {
        let prev = Self.stops.last { $0 < zoomPercent / 1.01 } ?? minPercent
        if prev <= fitPercent && fitPercent < zoomPercent { coordinator?.zoomToFit() } else {
            coordinator?.setPercent(max(prev, minPercent), at: nil)
        }
    }
}

/// Zoom buttons and slider
struct ViewerZoomBar: View {
    @ObservedObject var controller: ViewerController
    /// narrow toolbars: without the slider
    var compact = false

    var body: some View {
        HStack(spacing: 6) {
            Button { controller.zoomToFit() } label: {
                Image(systemName: "arrow.up.left.and.down.right.magnifyingglass")
            }
            .help(L("全体を表示（ダブルクリックでも切り替え）"))
            Button("100%") { controller.zoomActual() }
                .help(L("等倍表示（画像の1画素＝画面の1画素）"))
            Button { controller.zoomOut() } label: { Image(systemName: "minus.magnifyingglass") }
                .help(L("縮小（⌘＋スクロールでも拡大縮小できます）"))
            if !compact {
                Slider(value: Binding(get: { log2(max(controller.minPercent, controller.zoomPercent)) },
                                      set: { controller.setZoom(percent: pow(2, $0)) }),
                       in: log2(controller.minPercent)...log2(ViewerController.maxPercent))
                    .frame(width: 120)
                    .help(L("表示倍率"))
            }
            Button { controller.zoomIn() } label: { Image(systemName: "plus.magnifyingglass") }
                .help(L("拡大"))
            Text(controller.zoomText)
                .font(.caption.monospacedDigit())
                .frame(width: 50, alignment: .trailing)
            ProgressView()
                .controlSize(.small)
                .opacity(controller.detailBusy ? 1 : 0)
                .help(L("拡大部分をフル解像度で描画しています"))
        }
        .buttonStyle(.borderless)
    }
}

// MARK: - SwiftUI wrapper (the Mac; iPhone / iPad: ZoomableImageViewIOS.swift)

#if os(macOS)
struct ZoomableImageView: NSViewRepresentable {
    let content: ViewerContent
    var mode: CompareMode = .after
    var showOverlay = false
    let controller: ViewerController
    var detail: DetailProvider?
    var onPick: ((CGPoint) -> Void)?
    var onHover: ((CGPoint?) -> Void)?
    var tool: CanvasTool?

    func makeCoordinator() -> ViewerCoordinator { ViewerCoordinator(self) }

    func makeNSView(context: Context) -> ImageScrollView {
        let sv = ImageScrollView()
        context.coordinator.attach(sv)
        controller.coordinator = context.coordinator
        context.coordinator.update(from: self)
        return sv
    }

    func updateNSView(_ nsView: ImageScrollView, context: Context) {
        context.coordinator.parent = self
        controller.coordinator = context.coordinator
        context.coordinator.update(from: self)
    }

    static func dismantleNSView(_ nsView: ImageScrollView, coordinator: ViewerCoordinator) {
        coordinator.detach()
    }
}

// MARK: - coordinator

final class ViewerCoordinator: NSObject {
    var parent: ZoomableImageView
    private weak var scrollView: ImageScrollView?
    let canvas = ImageCanvasView()
    private var fitMode = true
    private var detailWork: DispatchWorkItem?
    private var requestSerial = 0
    private var lastPublished = (zoom: -1.0, fit: -1.0, isFit: false)

    init(_ parent: ZoomableImageView) {
        self.parent = parent
        super.init()
    }

    func attach(_ sv: ImageScrollView) {
        scrollView = sv
        sv.contentView = CenteringClipView()
        sv.documentView = canvas
        sv.hasHorizontalScroller = true
        sv.hasVerticalScroller = true
        sv.autohidesScrollers = false
        sv.scrollerStyle = .legacy
        sv.allowsMagnification = true
        sv.drawsBackground = true
        sv.backgroundColor = .underPageBackgroundColor
        sv.contentView.postsBoundsChangedNotifications = true
        sv.postsFrameChangedNotifications = true
        sv.onZoom = { [weak self] factor, point in self?.zoom(by: factor, at: point) }
        canvas.coordinator = self
        let nc = NotificationCenter.default
        nc.addObserver(self, selector: #selector(boundsChanged), name: NSView.boundsDidChangeNotification,
                       object: sv.contentView)
        nc.addObserver(self, selector: #selector(frameChanged), name: NSView.frameDidChangeNotification, object: sv)
        nc.addObserver(self, selector: #selector(liveMagnifyStarted),
                       name: NSScrollView.willStartLiveMagnifyNotification, object: sv)
    }

    func detach() {
        NotificationCenter.default.removeObserver(self)
        detailWork?.cancel()
    }

    deinit { NotificationCenter.default.removeObserver(self) }

    private var backing: CGFloat {
        scrollView?.window?.backingScaleFactor ?? NSScreen.main?.backingScaleFactor ?? 2
    }

    // MARK: content

    func update(from view: ZoomableImageView) {
        let content = view.content
        let oldSize = canvas.frame.size
        let contentChanged = canvas.content?.id != content.id
        canvas.mode = view.mode
        canvas.showOverlay = view.showOverlay
        if canvas.tool !== view.tool {
            canvas.tool = view.tool
            canvas.needsDisplay = true
        }
        if let tool = view.tool {
            tool.imageSize = content.imageSize
            let cv = canvas
            tool.redraw = { [weak cv] in cv?.needsDisplay = true }
        }
        guard contentChanged || oldSize != content.imageSize else { return }  // e.g. hover updates
        canvas.content = content
        // an outdated tile stays visible (sharp) until the new one arrives, unless the image size changed
        if oldSize != content.imageSize {
            canvas.tile = nil
            canvas.frame = CGRect(origin: .zero, size: content.imageSize)
            updateMagnificationLimits()
            if fitMode || oldSize == .zero { zoomToFit() }
        }
        canvas.needsDisplay = true
        scheduleDetail(delay: 0.05)
        publishZoom()
    }

    // MARK: zoom

    private var fitMagnification: CGFloat {
        guard let sv = scrollView, canvas.frame.width > 0, canvas.frame.height > 0 else { return 1 }
        let area = sv.contentSize
        guard area.width > 0, area.height > 0 else { return 1 }
        return min(area.width / canvas.frame.width, area.height / canvas.frame.height)
    }

    private func updateMagnificationLimits() {
        guard let sv = scrollView else { return }
        let b = backing
        sv.minMagnification = max(0.0005, min(fitMagnification, 1 / b) * 0.5)
        sv.maxMagnification = CGFloat(ViewerController.maxPercent / 100) / b
    }

    func zoomToFit() {
        guard let sv = scrollView else { return }
        fitMode = true
        updateMagnificationLimits()
        sv.magnification = fitMagnification
        let doc = canvas.frame
        sv.contentView.scroll(to: sv.contentView.constrainBoundsRect(
            NSRect(x: doc.midX - sv.contentView.bounds.width / 2, y: doc.midY - sv.contentView.bounds.height / 2,
                   width: sv.contentView.bounds.width, height: sv.contentView.bounds.height)).origin)
        sv.reflectScrolledClipView(sv.contentView)
        publishZoom()
        scheduleDetail()
    }

    /// percent: 100 = 1 image pixel per screen pixel. point: document coordinates kept in place (nil = centre)
    func setPercent(_ percent: Double, at point: CGPoint?) {
        guard let sv = scrollView else { return }
        fitMode = false
        updateMagnificationLimits()
        let mag = min(sv.maxMagnification, max(sv.minMagnification, CGFloat(percent / 100) / backing))
        let visible = sv.contentView.bounds
        sv.setMagnification(mag, centeredAt: point ?? CGPoint(x: visible.midX, y: visible.midY))
        publishZoom()
        scheduleDetail()
    }

    private func zoom(by factor: CGFloat, at point: CGPoint) {
        guard let sv = scrollView else { return }
        fitMode = false
        updateMagnificationLimits()
        let mag = min(sv.maxMagnification, max(sv.minMagnification, sv.magnification * factor))
        sv.setMagnification(mag, centeredAt: point)
        publishZoom()
        scheduleDetail()
    }

    func toggleZoom(at point: CGPoint) {
        if fitMode || abs(currentPercent - fitPercent) < 0.5 { setPercent(100, at: point) } else { zoomToFit() }
    }

    private var currentPercent: Double { Double((scrollView?.magnification ?? 1) * backing * 100) }
    private var fitPercent: Double { Double(fitMagnification * backing * 100) }

    private func publishZoom() {
        let zoom = currentPercent, fit = fitPercent, isFit = fitMode
        if abs(zoom - lastPublished.zoom) < 0.05 && abs(fit - lastPublished.fit) < 0.05 && isFit == lastPublished.isFit {
            return
        }
        lastPublished = (zoom, fit, isFit)
        let controller = parent.controller
        DispatchQueue.main.async {
            controller.zoomPercent = zoom
            controller.fitPercent = fit
            controller.isFit = isFit
        }
    }

    // MARK: notifications

    @objc private func boundsChanged(_ note: Notification) {
        if canvas.mode == .split { canvas.needsDisplay = true }  // the split line follows the view
        publishZoom()
        scheduleDetail()
    }

    @objc private func frameChanged(_ note: Notification) {
        updateMagnificationLimits()
        if fitMode {
            zoomToFit()
        } else {
            publishZoom()
            scheduleDetail()
        }
    }

    @objc private func liveMagnifyStarted(_ note: Notification) { fitMode = false }

    // MARK: detail tiles

    private func scheduleDetail(delay: Double = 0.15) {
        detailWork?.cancel()
        let work = DispatchWorkItem { [weak self] in self?.requestDetail() }
        detailWork = work
        DispatchQueue.main.asyncAfter(deadline: .now() + delay, execute: work)
    }

    private func requestDetail() {
        guard let sv = scrollView, let content = canvas.content else { return }
        let screenDensity = sv.magnification * backing  // screen pixels per image pixel
        let bounds = CGRect(origin: .zero, size: content.imageSize)
        let visible = canvas.visibleRect.intersection(bounds)
        guard let provider = parent.detail, !visible.isEmpty,
              screenDensity > content.overviewDensity * 1.2 else {
            if canvas.tile != nil {
                canvas.tile = nil
                canvas.needsDisplay = true
            }
            return
        }
        var density = min(1, screenDensity)
        if let t = canvas.tile, t.contentID == content.id, t.rect.contains(visible), abs(t.density - density) < 0.01 {
            return  // the current tile covers the view
        }
        // a little more than the visible area, so that small moves need no new tile
        let rect = visible.insetBy(dx: -visible.width * 0.2, dy: -visible.height * 0.2).intersection(bounds).integral
            .intersection(bounds)
        let maxPixels: CGFloat = 12_000_000
        if rect.width * rect.height * density * density > maxPixels {
            density = (maxPixels / (rect.width * rect.height)).squareRoot()
        }
        requestSerial += 1
        let serial = requestSerial
        let controller = parent.controller
        controller.detailBusy = true
        let contentID = content.id
        let d = density
        provider(contentID, rect, d) { [weak self] tile in
            guard let self, serial == self.requestSerial else { return }
            controller.detailBusy = false
            guard var tile, tile.contentID == self.canvas.content?.id else {
                if let old = self.canvas.tile, old.contentID != self.canvas.content?.id {
                    self.canvas.tile = nil  // no detail for the new content: do not keep showing the old one
                    self.canvas.needsDisplay = true
                }
                return
            }
            tile.density = d
            self.canvas.tile = tile
            self.canvas.needsDisplay = true
        }
    }

    // MARK: events from the canvas

    func picked(_ p: CGPoint) { parent.onPick?(p) }
    func hovered(_ p: CGPoint?) { parent.onHover?(p) }
    var magnification: CGFloat { scrollView?.magnification ?? 1 }
    var screenDensity: CGFloat { magnification * backing }
}

// MARK: - scroll view / clip view

final class ImageScrollView: NSScrollView {
    var onZoom: ((CGFloat, CGPoint) -> Void)?

    override func scrollWheel(with event: NSEvent) {
        let flags = event.modifierFlags
        if (flags.contains(.command) || flags.contains(.option)), let doc = documentView {
            let p = doc.convert(event.locationInWindow, from: nil)
            let delta = event.hasPreciseScrollingDeltas ? event.scrollingDeltaY : event.scrollingDeltaY * 10
            onZoom?(pow(1.01, delta), p)
            return
        }
        super.scrollWheel(with: event)
    }
}

/// Keeps the image centred when it is smaller than the view
final class CenteringClipView: NSClipView {
    override func constrainBoundsRect(_ proposedBounds: NSRect) -> NSRect {
        var r = super.constrainBoundsRect(proposedBounds)
        guard let doc = documentView else { return r }
        let f = doc.frame
        if r.width > f.width { r.origin.x = f.minX - (r.width - f.width) / 2 }
        if r.height > f.height { r.origin.y = f.minY - (r.height - f.height) / 2 }
        return r
    }
}

// MARK: - canvas (document view)

final class ImageCanvasView: NSView {
    weak var coordinator: ViewerCoordinator?
    var content: ViewerContent?
    var tile: DetailTile?
    var mode: CompareMode = .after { didSet { if mode != oldValue { needsDisplay = true } } }
    var showOverlay = false { didSet { if showOverlay != oldValue { needsDisplay = true } } }
    var tool: CanvasTool?
    private var toolDragging = false
    private var split: CGFloat = 0.5  // fraction of the visible width
    private var dragStart: NSPoint?
    private var dragOrigin: NSPoint?
    private var dragging = false
    private var draggingSplit = false
    private var tracking: NSTrackingArea?

    override var isFlipped: Bool { true }
    override var isOpaque: Bool { true }
    override func acceptsFirstMouse(for event: NSEvent?) -> Bool { true }

    private var splitX: CGFloat {
        let v = visibleRect
        return v.minX + v.width * split
    }

    // MARK: drawing

    override func draw(_ dirtyRect: NSRect) {
        guard let ctx = NSGraphicsContext.current?.cgContext else { return }
        PlatformColor.black.setFill()
        dirtyRect.fill()
        guard let content else { return }
        let full = CGRect(origin: .zero, size: content.imageSize)
        switch mode {
        case .after:
            drawSide(ctx, content, full, after: true, clip: nil)
        case .before:
            drawSide(ctx, content, full, after: false, clip: nil)
        case .split:
            let v = visibleRect
            let x = splitX
            drawSide(ctx, content, full, after: true,
                     clip: CGRect(x: x, y: v.minY - 1, width: max(0, v.maxX - x) + 1, height: v.height + 2))
            drawSide(ctx, content, full, after: false,
                     clip: CGRect(x: v.minX - 1, y: v.minY - 1, width: max(0, x - v.minX) + 1, height: v.height + 2))
            // split line (2 screen points wide) with a handle
            let mag = coordinator?.magnification ?? 1
            let w = 2 / mag
            ctx.setFillColor(PlatformColor.white.withAlphaComponent(0.9).cgColor)
            ctx.fill(CGRect(x: x - w / 2, y: v.minY, width: w, height: v.height))
            let r = 7 / mag
            ctx.fillEllipse(in: CGRect(x: x - r, y: v.midY - r, width: 2 * r, height: 2 * r))
        }
        if let tool {
            ctx.saveGState()
            tool.draw(ctx, scale: coordinator?.magnification ?? 1)
            ctx.restoreGState()
        }
    }

    private func drawSide(_ ctx: CGContext, _ content: ViewerContent, _ full: CGRect, after: Bool, clip: CGRect?) {
        ctx.saveGState()
        if let clip { ctx.clip(to: clip) }
        let overview = after ? (content.after ?? content.before) : (content.before ?? content.after)
        if let overview { drawImage(ctx, overview, in: full, pixelated: false) }
        let screen = coordinator?.screenDensity ?? 1
        if let t = tile, let img = after ? (t.after ?? t.before) : (t.before ?? t.after) {
            drawImage(ctx, img, in: t.rect, pixelated: screen / max(0.01, t.density) >= 2)
        }
        // the mask in red: on the processed side; when only one picture is shown (a mask being
        // edited shows the picture "before"), on it
        if showOverlay && (after || mode == .before) {
            if let o = content.overlay { drawImage(ctx, o, in: full, pixelated: false) }
            if let t = tile, let o = t.overlay {
                drawImage(ctx, o, in: t.rect, pixelated: screen / max(0.01, t.density) >= 2)
            }
        }
        ctx.restoreGState()
    }

    /// CGImage into a rect of this flipped view (top row at the top)
    private func drawImage(_ ctx: CGContext, _ img: CGImage, in rect: CGRect, pixelated: Bool) {
        ctx.saveGState()
        ctx.interpolationQuality = pixelated ? .none : .high
        ctx.translateBy(x: rect.minX, y: rect.maxY)
        ctx.scaleBy(x: 1, y: -1)
        ctx.draw(img, in: CGRect(origin: .zero, size: rect.size))
        ctx.restoreGState()
    }

    // MARK: mouse

    /// the mouse is on the before / after divider or its handle (it has priority over the tools)
    private func onSplitLine(_ p: CGPoint) -> Bool {
        guard mode == .split else { return false }
        let mag = coordinator?.magnification ?? 1
        return abs(p.x - splitX) <= 12 / mag || hypot(p.x - splitX, p.y - visibleRect.midY) <= 18 / mag
    }

    /// the picture can be moved (it is larger than the view)
    private var canPan: Bool {
        guard let sv = enclosingScrollView else { return false }
        let b = sv.contentView.bounds
        return b.width < frame.width - 0.5 || b.height < frame.height - 0.5
    }

    /// a drag from here moves the divider: on it; anywhere when the picture cannot be moved (it fits) or with ⌥
    /// (without that, a drag beside the line moved the picture under the line, which stays put in the view: the
    /// divider seemed stuck)
    private func grabsSplit(_ p: CGPoint, _ flags: PlatformModifiers) -> Bool {
        guard mode == .split else { return false }
        if onSplitLine(p) { return true }
        return tool == nil && (!canPan || flags.contains(.option))
    }

    override func mouseDown(with event: NSEvent) {
        let mag = coordinator?.magnification ?? 1
        let down = convert(event.locationInWindow, from: nil)
        if let tool, event.clickCount == 1, !onSplitLine(down),
           tool.mouseDown(at: down, scale: mag, modifiers: event.modifierFlags) {
            toolDragging = true
            dragStart = nil
            return
        }
        dragStart = event.locationInWindow
        dragOrigin = enclosingScrollView?.contentView.bounds.origin
        dragging = false
        let p = convert(event.locationInWindow, from: nil)
        draggingSplit = grabsSplit(p, event.modifierFlags)
    }

    override func mouseDragged(with event: NSEvent) {
        if toolDragging, let tool {
            tool.mouseDragged(to: convert(event.locationInWindow, from: nil), scale: coordinator?.magnification ?? 1,
                              modifiers: event.modifierFlags)
            autoscroll(with: event)
            return
        }
        guard let start = dragStart else { return }
        let dx = event.locationInWindow.x - start.x, dy = event.locationInWindow.y - start.y
        if !dragging {
            guard hypot(dx, dy) >= 3 else { return }
            dragging = true
            (draggingSplit ? PlatformCursor.resizeLeftRight : PlatformCursor.closedHand).push()
        }
        if draggingSplit {
            let p = convert(event.locationInWindow, from: nil)
            let v = visibleRect
            split = min(0.98, max(0.02, (p.x - v.minX) / max(1, v.width)))
            needsDisplay = true
            return
        }
        guard let sv = enclosingScrollView, let origin = dragOrigin else { return }
        let mag = sv.magnification
        let clip = sv.contentView
        var o = origin
        o.x -= dx / mag
        o.y += dy / mag  // flipped document: moving the mouse up shows the lower part
        clip.scroll(to: clip.constrainBoundsRect(NSRect(origin: o, size: clip.bounds.size)).origin)
        sv.reflectScrolledClipView(clip)
    }

    override func mouseUp(with event: NSEvent) {
        if toolDragging {
            toolDragging = false
            tool?.mouseUp(at: convert(event.locationInWindow, from: nil), scale: coordinator?.magnification ?? 1)
            return
        }
        if dragging {
            PlatformCursor.pop()
        } else {
            let p = convert(event.locationInWindow, from: nil)
            if event.clickCount == 2 {
                coordinator?.toggleZoom(at: p)
            } else if !onSplitLine(p), let size = content?.imageSize,
                      p.x >= 0, p.y >= 0, p.x < size.width, p.y < size.height {
                coordinator?.picked(p)
            }
        }
        dragging = false
        draggingSplit = false
        dragStart = nil
    }

    override func updateTrackingAreas() {
        super.updateTrackingAreas()
        if let tracking { removeTrackingArea(tracking) }
        let t = NSTrackingArea(rect: .zero, options: [.mouseMoved, .mouseEnteredAndExited, .activeInKeyWindow, .inVisibleRect],
                               owner: self, userInfo: nil)
        addTrackingArea(t)
        tracking = t
    }

    override func mouseMoved(with event: NSEvent) {
        let p = convert(event.locationInWindow, from: nil)
        let inside: Bool
        if let size = content?.imageSize, p.x >= 0, p.y >= 0, p.x < size.width, p.y < size.height {
            coordinator?.hovered(p)
            inside = true
        } else {
            coordinator?.hovered(nil)
            inside = false
        }
        if let tool {
            if onSplitLine(p) {
                // the divider can be moved here: no brush outline, a resize cursor
                _ = tool.hover(at: nil, scale: coordinator?.magnification ?? 1, modifiers: event.modifierFlags)
                PlatformCursor.resizeLeftRight.set()
            } else {
                let cursor = tool.hover(at: p, scale: coordinator?.magnification ?? 1, modifiers: event.modifierFlags)
                if cursor != nil || inside { (cursor ?? PlatformCursor.arrow).set() }
            }
        } else if grabsSplit(p, event.modifierFlags) {
            PlatformCursor.resizeLeftRight.set()
        } else {
            PlatformCursor.arrow.set()
        }
    }

    override func flagsChanged(with event: NSEvent) {
        // e.g. ⌥ switches the brush to erasing: update the cursor outline
        if let tool, let w = window {
            let p = convert(w.mouseLocationOutsideOfEventStream, from: nil)
            tool.hover(at: p, scale: coordinator?.magnification ?? 1, modifiers: event.modifierFlags)?.set()
        } else if mode == .split, let w = window {
            // ⌥: the divider can be dragged from anywhere
            let p = convert(w.mouseLocationOutsideOfEventStream, from: nil)
            if visibleRect.contains(p) { (grabsSplit(p, event.modifierFlags) ? PlatformCursor.resizeLeftRight : PlatformCursor.arrow).set() }
        }
        super.flagsChanged(with: event)
    }

    override func mouseExited(with event: NSEvent) {
        coordinator?.hovered(nil)
        if let tool {
            _ = tool.hover(at: nil, scale: coordinator?.magnification ?? 1, modifiers: event.modifierFlags)
            PlatformCursor.arrow.set()
        }
    }
}
#endif
