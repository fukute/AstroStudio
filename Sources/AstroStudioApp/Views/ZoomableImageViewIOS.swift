// The zoomable image viewer on iPhone / iPad: the same view as the Mac's (ZoomableImageView.swift) with touch.
//
//  - two fingers zoom (pinch), one finger moves the picture; a double tap switches between the whole picture
//    and 100 %; a tap picks the pixel (and shows its values)
//  - the zoom bar, the overview and the full-resolution detail tiles, the compare modes (the white divider is
//    dragged with a finger), the mask overlay and the tools (mask shapes, brush, crop frame) work as on the Mac:
//    the tool gets the finger first; when it does not use the touch, the picture moves
//
// The pictures are layers inside the view that UIScrollView zooms (the GPU scales them, nothing is drawn
// per frame); the divider and the drawing of the tools are in a view on top, in image pixels like on the Mac.
#if os(iOS)
import SwiftUI
import UIKit

// MARK: - SwiftUI wrapper

struct ZoomableImageView: UIViewRepresentable {
    let content: ViewerContent
    var mode: CompareMode = .after
    var showOverlay = false
    let controller: ViewerController
    var detail: DetailProvider?
    var onPick: ((CGPoint) -> Void)?
    var onHover: ((CGPoint?) -> Void)?
    var tool: CanvasTool?

    func makeCoordinator() -> ViewerCoordinator { ViewerCoordinator(self) }

    func makeUIView(context: Context) -> ImageViewerView {
        let v = ImageViewerView()
        context.coordinator.attach(v)
        controller.coordinator = context.coordinator
        context.coordinator.update(from: self)
        return v
    }

    func updateUIView(_ uiView: ImageViewerView, context: Context) {
        context.coordinator.parent = self
        controller.coordinator = context.coordinator
        context.coordinator.update(from: self)
    }

    static func dismantleUIView(_ uiView: ImageViewerView, coordinator: ViewerCoordinator) {
        coordinator.detach()
    }
}

// MARK: - views

/// the scroll view (gestures, zoom) and, on top, the divider and the tool
final class ImageViewerView: UIView {
    let scrollView = UIScrollView()
    let target = UIView()           // zoomed by the scroll view; its bounds are the image pixels
    let overlay = ViewerOverlayView()
    var onLayout: (() -> Void)?
    private var lastSize: CGSize = .zero

    override init(frame: CGRect) {
        super.init(frame: frame)
        backgroundColor = .black
        clipsToBounds = true
        scrollView.frame = bounds
        scrollView.autoresizingMask = [.flexibleWidth, .flexibleHeight]
        scrollView.showsHorizontalScrollIndicator = true
        scrollView.showsVerticalScrollIndicator = true
        scrollView.bouncesZoom = true
        scrollView.contentInsetAdjustmentBehavior = .never
        scrollView.decelerationRate = .fast
        addSubview(scrollView)
        target.isUserInteractionEnabled = false
        scrollView.addSubview(target)
        overlay.frame = bounds
        overlay.autoresizingMask = [.flexibleWidth, .flexibleHeight]
        overlay.isUserInteractionEnabled = false
        overlay.backgroundColor = .clear
        overlay.isOpaque = false
        overlay.contentMode = .redraw
        addSubview(overlay)
    }

    required init?(coder: NSCoder) { fatalError("init(coder:) has not been implemented") }

    override func layoutSubviews() {
        super.layoutSubviews()
        if bounds.size != lastSize {
            lastSize = bounds.size
            onLayout?()
        }
    }
}

/// the divider of the compare mode and the drawing of the tool (image pixels, like the Mac's canvas)
final class ViewerOverlayView: UIView {
    weak var coordinator: ViewerCoordinator?

    override func draw(_ rect: CGRect) {
        guard let c = coordinator, let ctx = UIGraphicsGetCurrentContext() else { return }
        c.drawOverlay(ctx)
    }
}

// MARK: - coordinator

/// (the delegates of the scroll view and of the gestures: ZoomableImageViewIOSDelegates.swift)
final class ViewerCoordinator: NSObject {
    var parent: ZoomableImageView
    private weak var view: ImageViewerView?
    private var content: ViewerContent?
    private var tile: DetailTile?
    private var mode: CompareMode = .after
    private var showOverlay = false
    private var tool: CanvasTool?
    private var fitMode = true
    private var split: CGFloat = 0.5  // fraction of the visible width
    private var detailWork: DispatchWorkItem?
    private var requestSerial = 0
    private var lastPublished = (zoom: -1.0, fit: -1.0, isFit: false)

    // the pictures (image pixel coordinates inside `target`)
    private let beforeGroup = CALayer()
    private let afterGroup = CALayer()
    private let overlayGroup = CALayer()
    private let beforeOverview = CALayer(), beforeTile = CALayer()
    private let afterOverview = CALayer(), afterTile = CALayer()
    private let overlayOverview = CALayer(), overlayTile = CALayer()
    private let afterMask = CALayer(), overlayMask = CALayer()

    // a finger on the divider or used by the tool
    private enum Drag { case none, split, tool }
    private var drag: Drag = .none
    /// the last touch moved the divider or was used by the tool (then it is no tap)
    private var touchUsed = false

    init(_ parent: ZoomableImageView) {
        self.parent = parent
        super.init()
    }

    func attach(_ v: ImageViewerView) {
        view = v
        v.overlay.coordinator = self
        v.scrollView.delegate = self
        v.onLayout = { [weak self] in self?.sizeChanged() }
        for g in [beforeGroup, afterGroup, overlayGroup] {
            g.anchorPoint = .zero
            v.target.layer.addSublayer(g)
        }
        for (group, layers) in [(beforeGroup, [beforeOverview, beforeTile]), (afterGroup, [afterOverview, afterTile]),
                                (overlayGroup, [overlayOverview, overlayTile])] {
            for l in layers {
                l.anchorPoint = .zero
                l.contentsGravity = .resize
                group.addSublayer(l)
            }
        }
        for m in [afterMask, overlayMask] {
            m.anchorPoint = .zero
            m.backgroundColor = UIColor.black.cgColor
        }
        noAnimation {
            for l in [beforeGroup, afterGroup, overlayGroup, beforeOverview, beforeTile, afterOverview, afterTile,
                      overlayOverview, overlayTile, afterMask, overlayMask] {
                l.actions = ["contents": NSNull(), "bounds": NSNull(), "position": NSNull(), "hidden": NSNull()]
            }
        }

        // a tap picks, a double tap zooms; a finger on the divider / used by the tool does not move the picture
        let double = UITapGestureRecognizer(target: self, action: #selector(doubleTapped(_:)))
        double.numberOfTapsRequired = 2
        let single = UITapGestureRecognizer(target: self, action: #selector(tapped(_:)))
        single.require(toFail: double)
        let press = UILongPressGestureRecognizer(target: self, action: #selector(pressed(_:)))
        press.minimumPressDuration = 0
        press.allowableMovement = .greatestFiniteMagnitude
        press.cancelsTouchesInView = false
        press.delegate = self
        single.delegate = self
        double.delegate = self
        for g in [double, single, press] { v.scrollView.addGestureRecognizer(g) }
        // iPad with a trackpad or a mouse: the values under the pointer, the outline of the brush
        let hover = UIHoverGestureRecognizer(target: self, action: #selector(hovered(_:)))
        v.scrollView.addGestureRecognizer(hover)
    }

    func detach() {
        detailWork?.cancel()
    }

    private var scale: CGFloat { view?.scrollView.zoomScale ?? 1 }  // screen points per image pixel
    private var backing: CGFloat {
        let s = view?.traitCollection.displayScale ?? 0
        return s > 0 ? s : 2
    }
    var magnification: CGFloat { scale }
    var screenDensity: CGFloat { scale * backing }

    // MARK: content

    func update(from v: ZoomableImageView) {
        let new = v.content
        let oldSize = content?.imageSize ?? .zero
        let contentChanged = content?.id != new.id
        mode = v.mode
        showOverlay = v.showOverlay
        var refit = false
        if tool !== v.tool {
            refit = (tool?.fitMargin ?? 0) != (v.tool?.fitMargin ?? 0)
            tool = v.tool
            view?.overlay.setNeedsDisplay()
        }
        if let t = v.tool {
            t.imageSize = new.imageSize
            t.redraw = { [weak self] in self?.view?.overlay.setNeedsDisplay() }
        }
        if contentChanged || oldSize != new.imageSize {
            content = new
            if oldSize != new.imageSize {
                tile = nil
                resizeTarget(new.imageSize)
                if fitMode || oldSize == .zero { zoomToFit() }
            }
            scheduleDetail(delay: 0.05)
            publishZoom()
        }
        if refit && fitMode { zoomToFit() }
        refreshLayers()
    }

    private func resizeTarget(_ size: CGSize) {
        guard let v = view else { return }
        let sv = v.scrollView
        sv.zoomScale = 1
        v.target.frame = CGRect(origin: .zero, size: size)
        sv.contentSize = size
        noAnimation {
            for g in [beforeGroup, afterGroup, overlayGroup] { g.frame = CGRect(origin: .zero, size: size) }
        }
        updateZoomLimits()
    }

    /// the pictures, the modes and the divider into the layers
    private func refreshLayers() {
        guard let c = content else { return }
        let full = CGRect(origin: .zero, size: c.imageSize)
        noAnimation {
            beforeOverview.frame = full
            afterOverview.frame = full
            overlayOverview.frame = full
            afterOverview.contents = c.after ?? c.before
            beforeOverview.contents = c.before ?? c.after
            overlayOverview.contents = c.overlay
            let pixelated = tile.map { screenDensity / max(0.01, $0.density) >= 2 } ?? false
            for (l, img) in [(afterTile, tile.flatMap { $0.after ?? $0.before }),
                             (beforeTile, tile.flatMap { $0.before ?? $0.after }),
                             (overlayTile, tile?.overlay)] {
                l.contents = img
                l.isHidden = img == nil
                if let t = tile { l.frame = t.rect }
                l.magnificationFilter = pixelated ? .nearest : .linear
            }
            switch mode {
            case .after:
                beforeGroup.isHidden = true
                afterGroup.isHidden = false
                afterGroup.mask = nil
            case .before:
                beforeGroup.isHidden = false
                afterGroup.isHidden = true
                afterGroup.mask = nil
            case .split:
                beforeGroup.isHidden = false
                afterGroup.isHidden = false
                afterGroup.mask = afterMask
            }
            // the mask in red: on the processed side; when only one picture is shown (mode before), on it
            overlayGroup.isHidden = !showOverlay || c.overlay == nil && tile?.overlay == nil
            overlayGroup.mask = mode == .split ? overlayMask : nil
        }
        updateSplitMask()
        view?.overlay.setNeedsDisplay()
    }

    /// the image pixels visible in the view
    private var visibleRect: CGRect {
        guard let v = view else { return .zero }
        return v.scrollView.convert(v.scrollView.bounds, to: v.target)
    }

    private var splitX: CGFloat {
        let r = visibleRect
        return r.minX + r.width * split
    }

    private func updateSplitMask() {
        guard mode == .split else { return }
        let r = visibleRect, x = splitX
        let m = CGRect(x: x, y: r.minY - 1, width: max(0, r.maxX - x) + 1, height: r.height + 2)
        noAnimation {
            afterMask.frame = m
            overlayMask.frame = m
        }
    }

    // MARK: overlay drawing (divider, tool)

    func drawOverlay(_ ctx: CGContext) {
        guard let v = view, content != nil else { return }
        let origin = v.target.convert(CGPoint.zero, to: v.overlay)
        ctx.saveGState()
        ctx.translateBy(x: origin.x, y: origin.y)
        ctx.scaleBy(x: scale, y: scale)
        if mode == .split {
            let r = visibleRect, x = splitX
            let w = 2 / scale
            ctx.setFillColor(UIColor.white.withAlphaComponent(0.9).cgColor)
            ctx.fill(CGRect(x: x - w / 2, y: r.minY, width: w, height: r.height))
            let rad = 9 / scale
            ctx.fillEllipse(in: CGRect(x: x - rad, y: r.midY - rad, width: 2 * rad, height: 2 * rad))
        }
        if let tool {
            ctx.saveGState()
            tool.visible = visibleRect
            tool.draw(ctx, scale: scale)
            ctx.restoreGState()
        }
        ctx.restoreGState()
    }

    // MARK: zoom

    private var fitScale: CGFloat {
        guard let v = view, let c = content, c.imageSize.width > 0, c.imageSize.height > 0 else { return 1 }
        let area = v.scrollView.bounds.size
        guard area.width > 0, area.height > 0 else { return 1 }
        let m = 2 * min(tool?.fitMargin ?? 0, min(area.width, area.height) / 6)
        return min((area.width - m) / c.imageSize.width, (area.height - m) / c.imageSize.height)
    }

    private func updateZoomLimits() {
        guard let sv = view?.scrollView else { return }
        let b = backing
        sv.minimumZoomScale = max(0.0005, min(fitScale, 1 / b) * 0.5)
        sv.maximumZoomScale = CGFloat(ViewerController.maxPercent / 100) / b
    }

    /// keeps the picture in the middle when it is smaller than the view
    private func centre() {
        guard let sv = view?.scrollView else { return }
        let size = sv.contentSize, area = sv.bounds.size
        let x = max(0, (area.width - size.width) / 2), y = max(0, (area.height - size.height) / 2)
        let inset = UIEdgeInsets(top: y, left: x, bottom: y, right: x)
        if sv.contentInset != inset { sv.contentInset = inset }
    }

    func zoomToFit() {
        guard let sv = view?.scrollView else { return }
        fitMode = true
        updateZoomLimits()
        sv.setZoomScale(fitScale, animated: false)
        centre()
        sv.contentOffset = CGPoint(x: -sv.contentInset.left + max(0, (sv.contentSize.width - sv.bounds.width) / 2),
                                   y: -sv.contentInset.top + max(0, (sv.contentSize.height - sv.bounds.height) / 2))
        afterMove()
    }

    /// percent: 100 = 1 image pixel per screen pixel. point: image pixel kept in place (nil = the middle)
    func setPercent(_ percent: Double, at point: CGPoint?) {
        guard let v = view else { return }
        let sv = v.scrollView
        fitMode = false
        updateZoomLimits()
        let newScale = min(sv.maximumZoomScale, max(sv.minimumZoomScale, CGFloat(percent / 100) / backing))
        let r = visibleRect
        let p = point ?? CGPoint(x: r.midX, y: r.midY)
        // where that pixel is in the view now
        let onScreen = CGPoint(x: (p.x - r.minX) * scale, y: (p.y - r.minY) * scale)
        sv.setZoomScale(newScale, animated: false)
        centre()
        var o = CGPoint(x: p.x * newScale - onScreen.x, y: p.y * newScale - onScreen.y)
        let minX = -sv.contentInset.left, minY = -sv.contentInset.top
        let maxX = max(minX, sv.contentSize.width - sv.bounds.width + sv.contentInset.right)
        let maxY = max(minY, sv.contentSize.height - sv.bounds.height + sv.contentInset.bottom)
        o.x = min(maxX, max(minX, o.x))
        o.y = min(maxY, max(minY, o.y))
        sv.contentOffset = o
        afterMove()
    }

    func toggleZoom(at point: CGPoint) {
        if fitMode || abs(currentPercent - fitPercent) < 0.5 { setPercent(100, at: point) } else { zoomToFit() }
    }

    private var currentPercent: Double { Double(scale * backing * 100) }
    private var fitPercent: Double { Double(fitScale * backing * 100) }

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

    private func sizeChanged() {
        updateZoomLimits()
        if fitMode { zoomToFit() } else { centre(); afterMove() }
    }

    /// after the picture moved or was zoomed
    private func afterMove() {
        updateSplitMask()
        refreshTileFilter()
        view?.overlay.setNeedsDisplay()
        publishZoom()
        scheduleDetail()
    }

    private func refreshTileFilter() {
        guard let t = tile else { return }
        let f: CALayerContentsFilter = screenDensity / max(0.01, t.density) >= 2 ? .nearest : .linear
        if afterTile.magnificationFilter != f {
            noAnimation { for l in [afterTile, beforeTile, overlayTile] { l.magnificationFilter = f } }
        }
    }

    // MARK: the scroll view (its delegate calls these)

    var zoomTarget: UIView? { view?.target }

    func zoomingStarted() { fitMode = false }

    func zoomed() {
        centre()
        afterMove()
    }

    func scrolled(dragging: Bool) {
        if dragging { fitMode = false }
        afterMove()
    }

    // MARK: detail tiles

    private func scheduleDetail(delay: Double = 0.15) {
        detailWork?.cancel()
        let work = DispatchWorkItem { [weak self] in self?.requestDetail() }
        detailWork = work
        DispatchQueue.main.asyncAfter(deadline: .now() + delay, execute: work)
    }

    private func requestDetail() {
        guard let c = content else { return }
        let bounds = CGRect(origin: .zero, size: c.imageSize)
        let visible = visibleRect.intersection(bounds)
        guard let provider = parent.detail, !visible.isEmpty, screenDensity > c.overviewDensity * 1.2 else {
            if tile != nil {
                tile = nil
                refreshLayers()
            }
            return
        }
        var density = min(1, screenDensity)
        if let t = tile, t.contentID == c.id, t.rect.contains(visible), abs(t.density - density) < 0.01 { return }
        let rect = visible.insetBy(dx: -visible.width * 0.2, dy: -visible.height * 0.2).intersection(bounds).integral
            .intersection(bounds)
        // (less than on the Mac: a phone has less memory)
        let maxPixels: CGFloat = 8_000_000
        if rect.width * rect.height * density * density > maxPixels {
            density = (maxPixels / (rect.width * rect.height)).squareRoot()
        }
        requestSerial += 1
        let serial = requestSerial
        let controller = parent.controller
        controller.detailBusy = true
        let d = density
        provider(c.id, rect, d) { [weak self] tile in
            guard let self, serial == self.requestSerial else { return }
            controller.detailBusy = false
            guard var tile, tile.contentID == self.content?.id else {
                if let old = self.tile, old.contentID != self.content?.id {
                    self.tile = nil
                    self.refreshLayers()
                }
                return
            }
            tile.density = d
            self.tile = tile
            self.refreshLayers()
        }
    }

    // MARK: touches

    /// image pixel of a point of a gesture
    private func imagePoint(_ g: UIGestureRecognizer) -> CGPoint {
        guard let v = view else { return .zero }
        return g.location(in: v.target)
    }

    private func inside(_ p: CGPoint) -> Bool {
        guard let s = content?.imageSize else { return false }
        return p.x >= 0 && p.y >= 0 && p.x < s.width && p.y < s.height
    }

    /// the finger is on the divider or its handle (it has priority over the tools)
    private func onSplitLine(_ p: CGPoint) -> Bool {
        guard mode == .split else { return false }
        let x = splitX
        return abs(p.x - x) <= 22 / scale || hypot(p.x - x, p.y - visibleRect.midY) <= 30 / scale
    }

    /// the picture can be moved (it is larger than the view)
    private var canPan: Bool {
        guard let sv = view?.scrollView else { return false }
        return sv.contentSize.width > sv.bounds.width + 0.5 || sv.contentSize.height > sv.bounds.height + 0.5
    }

    @objc private func doubleTapped(_ g: UITapGestureRecognizer) {
        guard drag == .none, !touchUsed else { return }
        toggleZoom(at: imagePoint(g))
    }

    @objc private func tapped(_ g: UITapGestureRecognizer) {
        let p = imagePoint(g)
        guard inside(p), !onSplitLine(p), !touchUsed else { return }
        parent.onHover?(p)  // (no pointer: the values of the pixel tapped)
        parent.onPick?(p)
    }

    @objc private func pressed(_ g: UILongPressGestureRecognizer) {
        guard let v = view else { return }
        let p = imagePoint(g)
        let mods = PlatformModifiers(g.modifierFlags)
        switch g.state {
        case .began:
            drag = .none
            if mode == .split && (onSplitLine(p) || (tool == nil && !canPan)) {
                drag = .split
            } else if let tool, tool.mouseDown(at: p, scale: scale, modifiers: mods) {
                drag = .tool
            }
            touchUsed = drag != .none
            if drag != .none {
                // the picture stays where it is while the finger moves the divider / draws, and so do the
                // scroll views around it (the pages of 画像処理 on iPhone, a scrolling panel)
                var s: UIView? = v.scrollView
                while let cur = s {
                    if let sv = cur as? UIScrollView {
                        sv.panGestureRecognizer.isEnabled = false
                        sv.panGestureRecognizer.isEnabled = true
                    }
                    s = cur.superview
                }
            }
            if drag == .split { moveSplit(p) }
        case .changed:
            if g.numberOfTouches > 1 {  // a second finger: zooming, not drawing
                endDrag(p)
                return
            }
            switch drag {
            case .split: moveSplit(p)
            case .tool: tool?.mouseDragged(to: p, scale: scale, modifiers: mods)
            case .none: break
            }
        case .ended, .cancelled, .failed:
            endDrag(p)
        default:
            break
        }
    }

    private func endDrag(_ p: CGPoint) {
        if drag == .tool { tool?.mouseUp(at: p, scale: scale) }
        drag = .none
    }

    private func moveSplit(_ p: CGPoint) {
        let r = visibleRect
        split = min(0.98, max(0.02, (p.x - r.minX) / max(1, r.width)))
        updateSplitMask()
        view?.overlay.setNeedsDisplay()
    }

    @objc private func hovered(_ g: UIHoverGestureRecognizer) {
        let p = imagePoint(g)
        switch g.state {
        case .began, .changed:
            parent.onHover?(inside(p) ? p : nil)
            _ = tool?.hover(at: inside(p) && !onSplitLine(p) ? p : nil, scale: scale, modifiers: PlatformModifiers(g.modifierFlags))
        default:
            parent.onHover?(nil)
            _ = tool?.hover(at: nil, scale: scale, modifiers: [])
        }
    }

    private func noAnimation(_ body: () -> Void) {
        CATransaction.begin()
        CATransaction.setDisableActions(true)
        body()
        CATransaction.commit()
    }
}
#endif
