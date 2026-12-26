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
                    page(0, shown) { leftView }
                }
                page(1, shown) { centerView }
                if right != nil {
                    page(2, shown) { rightView }
                }
            }
            .tabViewStyle(.page(indexDisplayMode: .never))
            .animation(.easeInOut(duration: 0.25), value: shown)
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

/// A faint dotted line between the entries of a menu, a tool bar or the icon rail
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
