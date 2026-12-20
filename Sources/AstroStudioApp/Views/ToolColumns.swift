import SwiftUI

/// A column of a tool screen (ライブスタック, 極軸合わせ, タイムラプス, 月・惑星): its name (the switch of iPhone)
/// and its widths.
///  - the Mac: a column of the split view (min, ideal, max)
///  - iPad: the width beside the others (pad), smaller on a narrower screen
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
    #endif

    init(left: ToolPart, center: ToolPart, right: ToolPart?, part: Binding<Int>,
         @ViewBuilder leftView: () -> Left, @ViewBuilder centerView: () -> Center,
         @ViewBuilder rightView: () -> Right) {
        self.left = left
        self.center = center
        self.right = right
        _part = part
        self.leftView = leftView()
        self.centerView = centerView()
        self.rightView = rightView()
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
            let scale: CGFloat = w < 1150 ? 0.86 : 1
            let lw = (left.pad * scale).rounded(), rw = ((right?.pad ?? 0) * scale).rounded()
            let centerMin: CGFloat = 360
            if sizeClass == .compact || w < lw + centerMin {
                paged(first: 0)
            } else if right != nil && w < lw + rw + centerMin {
                // iPad upright: the first column, then the others switched
                HStack(spacing: 0) {
                    leftView.frame(width: lw)
                    Divider()
                    paged(first: 1)
                }
            } else {
                HStack(spacing: 0) {
                    leftView.frame(width: lw)
                    Divider()
                    centerView.frame(maxWidth: .infinity)
                    if right != nil {
                        Divider()
                        rightView.frame(width: rw)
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
    init(left: ToolPart, center: ToolPart, part: Binding<Int>,
         @ViewBuilder leftView: () -> Left, @ViewBuilder centerView: () -> Center) {
        self.init(left: left, center: center, right: nil, part: part, leftView: leftView, centerView: centerView,
                  rightView: { EmptyView() })
    }
}
