import SwiftUI

// Controls inside panels that scroll, on iPhone and iPad: a finger that moves up or down scrolls the panel and
// changes nothing; a slider follows only a finger that moves sideways. The Mac keeps its own controls.

/// A slider of a setting. The Mac: Slider. iPhone / iPad: moved sideways from anywhere on the line, by as much as
/// the finger moves (the value does not jump to where it is touched).
struct ParamSlider: View {
    @Binding var value: Double
    let range: ClosedRange<Double>
    let step: Double?
    /// true when it begins to be moved, false when it is let go
    let onEditingChanged: (Bool) -> Void

    init(value: Binding<Double>, in range: ClosedRange<Double>, step: Double? = nil,
         onEditingChanged: @escaping (Bool) -> Void = { _ in }) {
        _value = value
        self.range = range
        self.step = step
        self.onEditingChanged = onEditingChanged
    }

    var body: some View {
        #if os(macOS)
        if let step {
            Slider(value: $value, in: range, step: step, onEditingChanged: onEditingChanged)
        } else {
            Slider(value: $value, in: range, onEditingChanged: onEditingChanged)
        }
        #else
        TouchSlider(value: $value, range: range, step: step, onEditingChanged: onEditingChanged)
        #endif
    }
}

#if os(iOS)
/// The slider of iPhone / iPad (ParamSlider, GradientSlider)
struct TouchSlider: View {
    @Binding var value: Double
    let range: ClosedRange<Double>
    var step: Double?
    /// a coloured line (white balance …) and the mark of the default; a double tap goes back to it
    var gradient: Gradient?
    var defaultValue: Double?
    var onEditingChanged: (Bool) -> Void = { _ in }
    @State private var start: Double?
    @Environment(\.isEnabled) private var isEnabled

    private let thumb: CGFloat = 24
    private var span: Double { max(1e-12, range.upperBound - range.lowerBound) }

    private func set(_ v: Double) {
        // steps finer than a finger moves (a white balance: 10 K, as with the mouse)
        let st = step ?? (gradient != nil ? ParamGradients.step(for: span) : pow(10, floor(log10(span)) - 3))
        let r = range.lowerBound + ((v - range.lowerBound) / st).rounded() * st
        // (without the noise of the division: 0.30000000000000004)
        let digits = 1 / min(1, st) * 100
        let n = min(range.upperBound, max(range.lowerBound, (r * digits).rounded() / digits))
        if n != value { value = n }
    }

    private func at(_ v: Double) -> CGFloat { CGFloat(min(1, max(0, (v - range.lowerBound) / span))) }

    var body: some View {
        GeometryReader { geo in
            let w = max(1, geo.size.width - thumb)
            let x = at(value) * w
            ZStack(alignment: .leading) {
                if let gradient {
                    Capsule()
                        .fill(LinearGradient(gradient: gradient, startPoint: .leading, endPoint: .trailing))
                        .frame(height: 7)
                        .overlay(Capsule().stroke(Color.primary.opacity(0.25), lineWidth: 0.5))
                        .padding(.horizontal, thumb / 2 - 3)
                } else {
                    Capsule().fill(Color.secondary.opacity(0.3)).frame(height: 4).padding(.horizontal, 2)
                    Capsule().fill(Color.accentColor).frame(width: max(4, x + thumb / 2 - 2), height: 4).padding(.leading, 2)
                }
                if let defaultValue {
                    Rectangle()
                        .fill(Color.primary.opacity(0.45))
                        .frame(width: 1, height: 13)
                        .offset(x: thumb / 2 + at(defaultValue) * w - 0.5)
                }
                Circle()
                    .fill(Color.white)
                    .overlay(Circle().stroke(Color.black.opacity(0.25), lineWidth: 0.5))
                    .shadow(color: .black.opacity(0.3), radius: 1, y: 0.5)
                    .frame(width: thumb, height: thumb)
                    .scaleEffect(start == nil ? 1 : 1.15)
                    .offset(x: x)
            }
            .frame(width: geo.size.width, height: geo.size.height)
            .opacity(isEnabled ? 1 : 0.4)
            .overlay {
                TouchPad(sideways: true,
                         began: { _ in
                             start = value
                             onEditingChanged(true)
                         },
                         moved: { from, to in
                             if let start { set(start + Double((to.x - from.x) / w) * span) }
                         },
                         ended: {
                             start = nil
                             onEditingChanged(false)
                         },
                         doubleTapped: defaultValue == nil ? nil : { value = defaultValue ?? value })
            }
        }
        .frame(height: 32)
        .accessibilityElement()
        .accessibilityValue(String(format: "%g", (value * 1000).rounded() / 1000))
        .accessibilityAdjustableAction { d in set(value + (d == .increment ? 1.0 : -1.0) * max(step ?? 0, span / 50)) }
    }
}

/// Touches for controls in panels that scroll. The scrolling waits only until this decides:
///  - sideways: a finger that begins to move sideways is followed; up or down is left to the panel
///  - grabs: a finger put down where this says yes (near a point of a curve) is followed at once in any direction
///  - tapped / doubleTapped
struct TouchPad: UIViewRepresentable {
    var sideways = false
    var grabs: ((CGPoint, CGSize) -> Bool)?
    /// where the finger was put down
    var began: (CGPoint) -> Void = { _ in }
    /// from where it began to be followed, and now
    var moved: (CGPoint, CGPoint) -> Void = { _, _ in }
    var ended: () -> Void = {}
    var tapped: ((CGPoint) -> Void)?
    var doubleTapped: (() -> Void)?

    func makeCoordinator() -> Coordinator { Coordinator(self) }

    func makeUIView(context: Context) -> UIView {
        let v = UIView()
        v.backgroundColor = .clear
        let c = context.coordinator
        if sideways {
            let pan = UIPanGestureRecognizer(target: c, action: #selector(Coordinator.follow(_:)))
            pan.maximumNumberOfTouches = 1
            pan.delegate = c
            v.addGestureRecognizer(pan)
        }
        if grabs != nil {
            let press = UILongPressGestureRecognizer(target: c, action: #selector(Coordinator.follow(_:)))
            press.minimumPressDuration = 0
            press.delegate = c
            v.addGestureRecognizer(press)
        }
        if tapped != nil {
            let tap = UITapGestureRecognizer(target: c, action: #selector(Coordinator.tap(_:)))
            tap.delegate = c
            v.addGestureRecognizer(tap)
        }
        if doubleTapped != nil {
            let tap = UITapGestureRecognizer(target: c, action: #selector(Coordinator.doubleTap(_:)))
            tap.numberOfTapsRequired = 2
            v.addGestureRecognizer(tap)
        }
        return v
    }

    func updateUIView(_ v: UIView, context: Context) {
        context.coordinator.pad = self
        v.isUserInteractionEnabled = context.environment.isEnabled
    }

    final class Coordinator: NSObject, UIGestureRecognizerDelegate {
        var pad: TouchPad
        private var from = CGPoint.zero
        /// where the finger was put down (a pan begins some points later)
        private var down = CGPoint.zero

        init(_ pad: TouchPad) { self.pad = pad }

        func gestureRecognizer(_ g: UIGestureRecognizer, shouldReceive touch: UITouch) -> Bool {
            guard let v = g.view else { return false }
            let p = touch.location(in: v)
            down = p
            if let grabs = pad.grabs {
                let near = grabs(p, v.bounds.size)
                if g is UILongPressGestureRecognizer { return near }
                if g is UITapGestureRecognizer { return !near }
            }
            return true
        }

        func gestureRecognizerShouldBegin(_ g: UIGestureRecognizer) -> Bool {
            guard let pan = g as? UIPanGestureRecognizer else { return true }
            let t = pan.translation(in: pan.view), v = pan.velocity(in: pan.view)
            return abs(t.x) > abs(t.y) || (t == .zero && abs(v.x) > abs(v.y))
        }

        /// the scrolling of the panel (and the flick to the next part) waits until the slider's own has decided
        func gestureRecognizer(_ g: UIGestureRecognizer, shouldBeRequiredToFailBy other: UIGestureRecognizer) -> Bool {
            g is UIPanGestureRecognizer && other is UIPanGestureRecognizer && other.view is UIScrollView
        }

        @objc func follow(_ g: UIGestureRecognizer) {
            let p = g.location(in: g.view)
            switch g.state {
            case .began:
                from = p
                pad.began(down)
            case .changed: pad.moved(from, p)
            case .ended, .cancelled, .failed: pad.ended()
            default: break
            }
        }

        @objc func tap(_ g: UITapGestureRecognizer) { pad.tapped?(g.location(in: g.view)) }
        @objc func doubleTap(_ g: UITapGestureRecognizer) { pad.doubleTapped?() }
    }
}

/// How far each panel was scrolled, for as long as the app runs: a panel that is made again (the parts of a tool
/// screen on iPhone, the tabs of the settings) comes back where it was.
private struct ScrollKeeper: UIViewRepresentable {
    let key: String

    func makeUIView(context: Context) -> Probe {
        let v = Probe()
        v.isUserInteractionEnabled = false
        v.key = key
        return v
    }

    func updateUIView(_ v: Probe, context: Context) { v.key = key }

    final class Probe: UIView {
        private static var kept: [String: CGFloat] = [:]
        private weak var scroll: UIScrollView?
        private var watch: NSKeyValueObservation?
        private var turn = 0
        var key = "" {
            didSet { if key != oldValue && !oldValue.isEmpty && window != nil { begin() } }
        }

        override func didMoveToWindow() {
            super.didMoveToWindow()
            if window == nil {
                watch = nil
                scroll = nil
                turn += 1
            } else {
                begin()
            }
        }

        private func begin() {
            watch = nil
            turn += 1
            let t = turn
            DispatchQueue.main.async { [weak self] in self?.restore(t, attempt: 0) }
        }

        /// (a list knows its height only after its rows were laid out: tried again a few times)
        private func restore(_ t: Int, attempt: Int) {
            guard t == turn, window != nil else { return }
            if scroll == nil { scroll = find() }
            let again = { [weak self] in
                DispatchQueue.main.asyncAfter(deadline: .now() + 0.04) { self?.restore(t, attempt: attempt + 1) }
            }
            guard let s = scroll else {
                if attempt < 15 { again() }
                return
            }
            if let y = Self.kept[key], !s.isTracking, !s.isDecelerating {
                let top = -s.adjustedContentInset.top
                let end = max(top, s.contentSize.height + s.adjustedContentInset.bottom - s.bounds.height)
                s.setContentOffset(CGPoint(x: s.contentOffset.x, y: min(end, max(top, y))), animated: false)
                if attempt < 3 || (end < y - 1 && attempt < 15) {
                    again()
                    return
                }
            }
            let k = key
            watch = s.observe(\.contentOffset) { s, _ in
                if s.window != nil && s.contentSize.height > 0 { Self.kept[k] = s.contentOffset.y }
            }
        }

        /// the scroll view this is the background of: beside it in the tree, at the same place
        private func find() -> UIScrollView? {
            let me = convert(bounds, to: nil)
            guard me.width > 1, me.height > 1 else { return nil }
            func search(_ v: UIView) -> UIScrollView? {
                if let s = v as? UIScrollView, !isDescendant(of: s) {
                    let f = s.convert(s.bounds, to: nil)
                    if abs(f.width - me.width) < 3, f.intersection(me).height > 0.6 * me.height { return s }
                }
                for c in v.subviews { if let s = search(c) { return s } }
                return nil
            }
            var a = superview
            for _ in 0..<8 {
                guard let v = a else { return nil }
                if let s = search(v) { return s }
                a = v.superview
            }
            return nil
        }
    }
}
#endif

extension View {
    /// iPhone / iPad: this scrolling view (Form, ScrollView) comes back where it was scrolled to
    @ViewBuilder func keepsScroll(_ key: String) -> some View {
        #if os(iOS)
        background(ScrollKeeper(key: key))
        #else
        self
        #endif
    }
}
