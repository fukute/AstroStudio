// macOS 12 (Monterey): the parts of SwiftUI that came with macOS 13. Declared here with the names of SwiftUI (a
// declaration of the app comes before one of a framework), so the views are written once: on macOS 13 and later
// each of these is SwiftUI's own, on macOS 12 something plain that does the same. iPhone / iPad (iOS 16): SwiftUI's.
import SwiftUI
import UniformTypeIdentifiers

// MARK: - opening windows

/// SwiftUI's openWindow, or the app's own windows on macOS 12
struct WindowAction {
    fileprivate let open: (String, UUID?) -> Void
    func callAsFunction(id: String) { open(id, nil) }
    func callAsFunction(id: String, value: UUID) { open(id, value) }
}

extension EnvironmentValues {
    var astroOpenWindow: WindowAction {
        #if os(macOS)
        guard #available(macOS 13, *) else { return WindowAction { id, value in OldMacWindows.open(id, value) } }
        #endif
        let action = openWindow
        return WindowAction { id, value in
            if let value { action(id: id, value: value) } else { action(id: id) }
        }
    }
}

// MARK: - modifiers

extension View {
    /// .formStyle(.grouped)
    @ViewBuilder func groupedFormStyle() -> some View {
        #if os(macOS)
        if #available(macOS 13, *) { formStyle(.grouped) } else { padding(12) }
        #else
        formStyle(.grouped)
        #endif
    }

    /// .scrollIndicators(.visible)
    @ViewBuilder func visibleScrollIndicators() -> some View {
        #if os(macOS)
        if #available(macOS 13, *) { scrollIndicators(.visible) } else { self }
        #else
        scrollIndicators(.visible)
        #endif
    }

    /// .draggable of a text
    @ViewBuilder func textDraggable(_ text: String) -> some View {
        #if os(macOS)
        if #available(macOS 13, *) { draggable(text) } else { onDrag { NSItemProvider(object: text as NSString) } }
        #else
        draggable(text)
        #endif
    }

    /// .dropDestination(for: String.self)
    @ViewBuilder func textDropDestination(action: @escaping ([String], CGPoint) -> Bool,
                                          isTargeted: @escaping (Bool) -> Void) -> some View {
        #if os(macOS)
        if #available(macOS 13, *) {
            dropDestination(for: String.self, action: action, isTargeted: isTargeted)
        } else {
            onDrop(of: [UTType.plainText], isTargeted: Binding(get: { false }, set: { isTargeted($0) })) { providers, at in
                guard let p = providers.first(where: { $0.canLoadObject(ofClass: NSString.self) }) else { return false }
                _ = p.loadObject(ofClass: NSString.self) { text, _ in
                    guard let text = text as? String else { return }
                    DispatchQueue.main.async { _ = action([text], at) }
                }
                return true
            }
        }
        #else
        dropDestination(for: String.self, action: action, isTargeted: isTargeted)
        #endif
    }

    /// where the pointer is over the view (nil: not over it); macOS 12 does not tell
    @ViewBuilder func onPointer(_ moved: @escaping (CGPoint?) -> Void) -> some View {
        #if os(macOS)
        if #available(macOS 13, *) {
            onContinuousHover { phase in
                switch phase {
                case .active(let p): moved(p)
                case .ended: moved(nil)
                }
            }
        } else {
            self
        }
        #else
        onContinuousHover { phase in
            switch phase {
            case .active(let p): moved(p)
            case .ended: moved(nil)
            }
        }
        #endif
    }

    /// a click or tap and where it was
    @ViewBuilder func onTap(at place: @escaping (CGPoint) -> Void) -> some View {
        #if os(macOS)
        if #available(macOS 13, *) {
            gesture(SpatialTapGesture().onEnded { place($0.location) })
        } else {
            gesture(DragGesture(minimumDistance: 0).onEnded { v in
                if hypot(v.translation.width, v.translation.height) < 5 { place(v.location) }
            })
        }
        #else
        gesture(SpatialTapGesture().onEnded { place($0.location) })
        #endif
    }
}

/// a text field that grows with its text
struct GrowingTextField: View {
    let title: String
    @Binding var text: String

    var body: some View {
        #if os(macOS)
        if #available(macOS 13, *) { TextField(title, text: $text, axis: .vertical) } else { TextField(title, text: $text) }
        #else
        TextField(title, text: $text, axis: .vertical)
        #endif
    }
}

#if os(macOS)
import AppKit

// MARK: - layout

/// a name and its value in a row
struct LabeledContent<Value: View>: View {
    private let title: String
    private let value: Value

    init(_ title: String, @ViewBuilder content: () -> Value) {
        self.title = title
        value = content()
    }

    var body: some View {
        if #available(macOS 13, *) {
            SwiftUI.LabeledContent(title) { value }
        } else {
            HStack {
                Text(title)
                Spacer(minLength: 8)
                value
            }
        }
    }
}

extension LabeledContent where Value == Text {
    init(_ title: String, value: String) {
        self.init(title) { Text(value) }
    }
}

/// the first view when there is room for it, else the second (macOS 12: always the second, the smaller one)
struct ViewThatFits<Large: View, Small: View>: View {
    private let axes: Axis.Set
    private let views: TupleView<(Large, Small)>

    init(in axes: Axis.Set = [.horizontal, .vertical], @ViewBuilder content: () -> TupleView<(Large, Small)>) {
        self.axes = axes
        views = content()
    }

    var body: some View {
        if #available(macOS 13, *) {
            SwiftUI.ViewThatFits(in: axes) {
                views.value.0
                views.value.1
            }
        } else {
            views.value.1
        }
    }
}

/// the views of a row of a Grid, one by one
@resultBuilder
enum GridCells {
    static func buildExpression<V: View>(_ view: V) -> [AnyView] { [AnyView(view)] }
    static func buildBlock(_ parts: [AnyView]...) -> [AnyView] { parts.flatMap { $0 } }
    static func buildOptional(_ part: [AnyView]?) -> [AnyView] { part ?? [] }
    static func buildEither(first: [AnyView]) -> [AnyView] { first }
    static func buildEither(second: [AnyView]) -> [AnyView] { second }
}

struct GridRow {
    let cells: [AnyView]
    init(@GridCells content: () -> [AnyView]) { cells = content() }
}

@resultBuilder
enum GridRows {
    static func buildExpression(_ row: GridRow) -> [GridRow] { [row] }
    static func buildBlock(_ parts: [GridRow]...) -> [GridRow] { parts.flatMap { $0 } }
    static func buildOptional(_ part: [GridRow]?) -> [GridRow] { part ?? [] }
}

/// rows with columns of the same width (macOS 12: the columns side by side)
struct Grid: View {
    private let alignment: Alignment
    private let horizontalSpacing: CGFloat?
    private let verticalSpacing: CGFloat?
    private let rows: [GridRow]

    init(alignment: Alignment = .center, horizontalSpacing: CGFloat? = nil, verticalSpacing: CGFloat? = nil,
         @GridRows content: () -> [GridRow]) {
        self.alignment = alignment
        self.horizontalSpacing = horizontalSpacing
        self.verticalSpacing = verticalSpacing
        rows = content()
    }

    var body: some View {
        if #available(macOS 13, *) {
            SwiftUI.Grid(alignment: alignment, horizontalSpacing: horizontalSpacing, verticalSpacing: verticalSpacing) {
                ForEach(rows.indices, id: \.self) { r in
                    SwiftUI.GridRow {
                        ForEach(rows[r].cells.indices, id: \.self) { c in rows[r].cells[c] }
                    }
                }
            }
        } else {
            HStack(alignment: .top, spacing: horizontalSpacing) {
                ForEach(0..<(rows.map(\.cells.count).max() ?? 0), id: \.self) { c in
                    VStack(alignment: alignment.horizontal, spacing: verticalSpacing) {
                        ForEach(rows.indices, id: \.self) { r in
                            // (all rows of the same height, so that the columns stay in line)
                            Group {
                                if c < rows[r].cells.count { rows[r].cells[c] } else { Color.clear.frame(width: 1) }
                            }
                            .frame(height: 24)
                        }
                    }
                }
            }
        }
    }
}

// MARK: - the windows on macOS 12

/// The windows beside the main one. (Scenes that can be opened by name came with macOS 13.)
enum OldMacWindows {
    private static var windows: [String: NSWindow] = [:]

    static func open(_ id: String, _ value: UUID?) {
        let key = id + (value?.uuidString ?? "")
        if let w = windows[key] {
            w.makeKeyAndOrderFront(nil)
            return
        }
        guard let page = AppPages.page(id, value) else { return }
        let w = NSWindow(contentRect: NSRect(origin: .zero, size: page.size),
                         styleMask: [.titled, .closable, .miniaturizable, .resizable], backing: .buffered, defer: false)
        w.title = page.title
        w.contentViewController = NSHostingController(rootView: page.view)
        w.setContentSize(page.size)
        w.isReleasedWhenClosed = false
        w.center()
        if value == nil { w.setFrameAutosaveName("AstroStudio." + id) }
        windows[key] = w
        var watch: NSObjectProtocol?
        watch = NotificationCenter.default.addObserver(forName: NSWindow.willCloseNotification, object: w, queue: .main) { _ in
            if let watch { NotificationCenter.default.removeObserver(watch) }
            // (after the closing; the page and what it runs end with the window)
            DispatchQueue.main.async {
                windows[key]?.contentViewController = nil
                windows[key] = nil
            }
        }
        w.makeKeyAndOrderFront(nil)
    }
}
#endif
