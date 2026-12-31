import SwiftUI

/// A column of a tool screen (ライブスタック, 極軸合わせ, タイムラプス, 月・惑星): its name (the switch of iPhone)
/// and its widths.
///  - the Mac: a column of the split view (min, ideal, max)
///  - iPad: the width beside the others (pad) until it is changed by dragging the line between the columns
struct ToolPart {
    let title: String
    var minWidth: CGFloat
    var idealWidth: CGFloat? = nil
    var maxWidth: CGFloat? = nil
    var pad: CGFloat = 0
}

/// The columns of a tool screen: side by side on the Mac (split view) and on a wide iPad; on an iPad upright
/// the first column stays and the others are switched; on iPhone one column at a time — a switch on top, and
/// a flick goes to the next one. `part` (iPhone, iPad upright): the column shown, so the model can show the
/// picture when a capture begins.
struct ToolColumns<Left: View, Center: View, Right: View>: View {
    let left: ToolPart
    let center: ToolPart
    let right: ToolPart?
    @Binding var part: Int
    let leftView: Left
    let centerView: Center
    let rightView: Right
    /// iPhone: the picture small above the settings, and what stands in the line below it (smallPreview())
    private var smallPicture: AnyView?
    private var smallControls: AnyView?
    private let name: String
    #if os(iOS)
    @Environment(\.horizontalSizeClass) private var sizeClass
    /// the widths chosen on iPad (0: ToolPart.pad)
    @AppStorage private var leftWidth: Double
    @AppStorage private var rightWidth: Double
    #endif

    /// `split`: the name the widths chosen on iPad are kept under
    init(split: String, left: ToolPart, center: ToolPart, right: ToolPart?, part: Binding<Int>,
         @ViewBuilder leftView: () -> Left, @ViewBuilder centerView: () -> Center,
         @ViewBuilder rightView: () -> Right) {
        self.left = left
        self.center = center
        self.right = right
        _part = part
        self.leftView = leftView()
        self.centerView = centerView()
        self.rightView = rightView()
        name = split
        #if os(iOS)
        _leftWidth = AppStorage(wrappedValue: 0, "AstroStudio.split.\(split).left")
        _rightWidth = AppStorage(wrappedValue: 0, "AstroStudio.split.\(split).right")
        #endif
    }

    var body: some View {
        #if os(macOS)
        HSplitView {
            leftView
                .frame(minWidth: left.minWidth, idealWidth: left.idealWidth, maxWidth: left.maxWidth)
            centerView
                .frame(minWidth: center.minWidth, idealWidth: center.idealWidth, maxWidth: center.maxWidth)
            if let right {
                rightView
                    .frame(minWidth: right.minWidth, idealWidth: right.idealWidth, maxWidth: right.maxWidth)
            }
        }
        #else
        GeometryReader { geo in
            let w = geo.size.width
            let lw = left.pad, rw = right?.pad ?? 0
            let centerMin: CGFloat = 360
            if sizeClass == .compact || w < lw + centerMin {
                paged(first: 0)
            } else if right != nil && w < lw + rw + centerMin {
                // iPad upright: the first column, then the others switched
                let s = ColumnWidths(total: w, left: leftWidth, right: 0, padLeft: lw, padRight: 0)
                HStack(spacing: 0) {
                    leftView.frame(width: s.left).clipped()
                    ColumnHandle(width: s.left, range: s.leftRange) { leftWidth = $0 }
                    paged(first: 1)
                }
            } else {
                let s = ColumnWidths(total: w, left: leftWidth, right: rightWidth, padLeft: lw, padRight: rw)
                HStack(spacing: 0) {
                    leftView.frame(width: s.left).clipped()
                    ColumnHandle(width: s.left, range: s.leftRange) { leftWidth = $0 }
                    centerView.frame(maxWidth: .infinity).clipped()
                    if right != nil {
                        ColumnHandle(width: s.right, range: s.rightRange, growsLeft: true) { rightWidth = $0 }
                        rightView.frame(width: s.right).clipped()
                    }
                }
            }
        }
        #endif
    }

    /// iPhone, iPad upright: the settings are changed with the picture in sight (as in タイムラプス)
    func smallPreview<P: View, C: View>(@ViewBuilder picture: () -> P, @ViewBuilder controls: () -> C) -> ToolColumns {
        var c = self
        c.smallPicture = AnyView(picture())
        c.smallControls = AnyView(controls())
        return c
    }

    #if os(iOS)
    private var titles: [String] { [left.title, center.title] + (right.map { [$0.title] } ?? []) }

    /// the columns from `first` one at a time (a switch on top; a flick goes to the next one). Only the column
    /// shown is made (the picture of the others costs memory and time).
    @ViewBuilder private func paged(first: Int) -> some View {
        let shown = max(first, min(part, titles.count - 1))
        VStack(spacing: 0) {
            Picker("", selection: Binding(get: { shown }, set: { part = $0 })) {
                ForEach(first..<titles.count, id: \.self) { i in Text(titles[i]).tag(i) }
            }
            .pickerStyle(.segmented)
            .labelsHidden()
            .padding(.horizontal, 10)
            .padding(.vertical, 6)
            Divider()
            TabView(selection: Binding(get: { shown }, set: { part = $0 })) {
                if first == 0 {
                    page(0, shown) { withPicture { leftView } }
                }
                page(1, shown) { centerView }
                if right != nil {
                    page(2, shown) { withPicture { rightView } }
                }
            }
            .tabViewStyle(.page(indexDisplayMode: .never))
            .animation(.easeInOut(duration: 0.25), value: shown)
        }
    }

    @ViewBuilder private func withPicture<V: View>(@ViewBuilder _ content: () -> V) -> some View {
        if let smallPicture {
            SmallPreview(name: name, picture: smallPicture, controls: smallControls ?? AnyView(EmptyView()), settings: AnyView(content()))
        } else {
            content()
        }
    }

    @ViewBuilder private func page<V: View>(_ i: Int, _ shown: Int, @ViewBuilder _ content: () -> V) -> some View {
        Group {
            if shown == i {
                content()
            } else {
                Color.clear
            }
        }
        .tag(i)
    }
    #endif
}

extension ToolColumns where Right == EmptyView {
    /// two columns
    init(split: String, left: ToolPart, center: ToolPart, part: Binding<Int>,
         @ViewBuilder leftView: () -> Left, @ViewBuilder centerView: () -> Center) {
        self.init(split: split, left: left, center: center, right: nil, part: part, leftView: leftView, centerView: centerView,
                  rightView: { EmptyView() })
    }
}

#if os(iOS)
/// iPhone: a small picture that stays in sight while the settings are changed — above them (upright; its height is
/// dragged at the grip) or at their left (on its side). "⌃" hides it.
struct SmallPreview: View {
    let picture: AnyView
    let controls: AnyView
    let settings: AnyView
    @AppStorage private var shown: Bool
    @AppStorage private var height: Double
    @State private var dragStart: Double?
    @Environment(\.verticalSizeClass) private var heightClass

    init(name: String, picture: AnyView, controls: AnyView, settings: AnyView) {
        self.picture = picture
        self.controls = controls
        self.settings = settings
        _shown = AppStorage(wrappedValue: true, Self.key(name))
        _height = AppStorage(wrappedValue: 200, Self.key(name) + ".height")
    }

    private static func key(_ name: String) -> String { "AstroStudio.smallPreview.\(name)" }

    /// not hidden: the screen need not change to the picture by itself
    static func isShown(_ name: String) -> Bool { UserDefaults.standard.object(forKey: key(name)) as? Bool ?? true }

    var body: some View {
        GeometryReader { geo in
            let above = heightClass != .compact
            let tallest = max(110, Double(geo.size.height) * 0.55)
            let layout = above ? AnyLayout(VStackLayout(spacing: 0)) : AnyLayout(HStackLayout(spacing: 0))
            layout {
                VStack(spacing: 0) {
                    if shown {
                        picture
                            .frame(maxWidth: .infinity, maxHeight: .infinity)
                            .frame(height: above ? CGFloat(min(tallest, max(100, height))) : nil)
                            .background(Color.black)
                            .clipped()
                        if above { grip(tallest) }
                    }
                    bar
                    if above { Divider() } else if !shown { Spacer(minLength: 0) }
                }
                .frame(width: above ? nil : (shown ? geo.size.width * 0.45 : 130))
                settings
            }
        }
    }

    private func grip(_ tallest: Double) -> some View {
        Capsule().fill(Color.secondary.opacity(dragStart == nil ? 0.5 : 0.9))
            .frame(width: 44, height: 5)
            .frame(maxWidth: .infinity)
            .frame(height: 18)
            .contentShape(Rectangle())
            .highPriorityGesture(
                DragGesture(minimumDistance: 1, coordinateSpace: .global)
                    .onChanged { g in
                        let from = dragStart ?? min(tallest, max(100, height))
                        dragStart = from
                        height = min(tallest, max(100, from + Double(g.translation.height)))
                    }
                    .onEnded { _ in dragStart = nil }
            )
            .accessibilityLabel(L("プレビューの大きさ"))
    }

    private var bar: some View {
        HStack(spacing: 8) {
            if shown { controls } else { Text(L("プレビュー")).font(.caption).foregroundStyle(.secondary) }
            Spacer(minLength: 4)
            Button { withAnimation(.easeInOut(duration: 0.2)) { shown.toggle() } } label: {
                Image(systemName: shown ? "chevron.up" : "photo").frame(width: 34, height: 30).contentShape(Rectangle())
            }
            .buttonStyle(.borderless)
            .accessibilityLabel(shown ? L("プレビューを隠す") : L("プレビューを表示"))
        }
        .padding(.horizontal, 8)
        .padding(.vertical, 2)
    }
}

/// iPhone: 全体表示 and the magnification (a pinch zooms)
struct ZoomFitButton: View {
    @ObservedObject var controller: ViewerController

    var body: some View {
        Button { controller.zoomToFit() } label: {
            HStack(spacing: 4) {
                Image(systemName: "arrow.up.left.and.down.right.magnifyingglass")
                Text(controller.zoomText).font(.caption.monospacedDigit()).lineLimit(1)
            }
        }
        .buttonStyle(.borderless)
        .accessibilityLabel(L("全体を表示（ダブルクリックでも切り替え）"))
    }
}

/// The widths of the outer columns on iPad: the chosen ones (0: the defaults), kept so that every column stays
/// usable (after a turn of the iPad, in a narrower window)
struct ColumnWidths {
    let left: CGFloat
    let right: CGFloat
    let leftRange: ClosedRange<CGFloat>
    let rightRange: ClosedRange<CGFloat>

    /// padRight 0: no third column
    init(total: CGFloat, left: Double, right: Double, padLeft: CGFloat, padRight: CGFloat,
         minLeft: CGFloat = 260, minRight: CGFloat = 290, minCenter: CGFloat = 300) {
        let lo = min(minLeft, padLeft), ro = min(minRight, padRight)
        let handles = ColumnHandle.thickness * (padRight > 0 ? 2 : 1)
        let room = total - minCenter - handles
        let l = max(lo, min(left > 0 ? CGFloat(left) : padLeft, room - ro))
        let r = padRight > 0 ? max(ro, min(right > 0 ? CGFloat(right) : padRight, room - l)) : 0
        self.left = l
        self.right = r
        leftRange = lo...max(lo, room - r)
        rightRange = ro...max(ro, room - l)
    }
}

/// The line between two columns on iPad, with a grip: dragged with a finger it changes the width of the column
/// beside it. A guide follows the finger and the columns change when it is let go (laying out the table and the
/// picture for every movement is too slow on old iPads). A double tap: the default width.
struct ColumnHandle: View {
    static let thickness: CGFloat = 16
    let width: CGFloat
    let range: ClosedRange<CGFloat>
    /// the column is on the right of the line
    var growsLeft = false
    /// the width chosen (0: the default)
    let set: (Double) -> Void
    @GestureState private var drag: CGFloat?

    private func chosen(_ dx: CGFloat) -> CGFloat {
        min(range.upperBound, max(range.lowerBound, width + (growsLeft ? -dx : dx)))
    }

    var body: some View {
        ZStack {
            Color.astroControlBackground
            Rectangle().fill(Color.astroSeparator).frame(width: 1)
            Capsule().fill(Color.secondary.opacity(drag == nil ? 0.55 : 0.9)).frame(width: 5, height: 44)
        }
        .frame(width: Self.thickness)
        .frame(maxHeight: .infinity)
        .overlay {
            if let drag {
                Rectangle().fill(Color.accentColor).frame(width: 3)
                    .offset(x: (chosen(drag) - width) * (growsLeft ? -1 : 1))
                    .allowsHitTesting(false)
            }
        }
        .contentShape(Rectangle())
        .highPriorityGesture(
            DragGesture(minimumDistance: 2, coordinateSpace: .global)
                .updating($drag) { v, s, _ in s = v.translation.width }
                .onEnded { v in set(Double(chosen(v.translation.width))) }
        )
        .onTapGesture(count: 2) { set(0) }
        .zIndex(1)  // the guide over the columns
    }
}
#endif

/// A faint dotted line between the groups of a panel (月・惑星, ライブスタック, 極軸合わせ)
struct DottedLine: View {
    var vertical = false

    private struct Line: Shape {
        let vertical: Bool
        func path(in r: CGRect) -> Path {
            Path { p in
                p.move(to: vertical ? CGPoint(x: r.midX, y: r.minY) : CGPoint(x: r.minX, y: r.midY))
                p.addLine(to: vertical ? CGPoint(x: r.midX, y: r.maxY) : CGPoint(x: r.maxX, y: r.midY))
            }
        }
    }

    var body: some View {
        Line(vertical: vertical)
            .stroke(Color.secondary.opacity(0.5), style: StrokeStyle(lineWidth: 1, dash: [2, 3]))
            .frame(width: vertical ? 1 : nil, height: vertical ? nil : 1)
            .accessibilityHidden(true)
    }
}
