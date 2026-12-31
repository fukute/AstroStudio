import SwiftUI

struct ContentView: View {
    @EnvironmentObject var model: StudioModel
    #if os(iOS)
    @Environment(\.horizontalSizeClass) private var sizeClass
    // the widths chosen on iPad (0: the defaults)
    @AppStorage("AstroStudio.split.processing.left") private var flowWidth: Double = 0
    @AppStorage("AstroStudio.split.processing.right") private var settingsWidth: Double = 0
    #endif

    var body: some View {
        #if os(iOS)
        // iPhone (and iPad in a narrow window): the three columns one at a time
        if sizeClass == .compact {
            CompactProcessingView()
        } else {
            // iPad: the three columns of the Mac side by side (a split view hides two of them when upright)
            GeometryReader { geo in
                let narrow = geo.size.width < 1100
                let s = ColumnWidths(total: geo.size.width, left: flowWidth, right: settingsWidth,
                                     padLeft: narrow ? 250 : 280, padRight: narrow ? 370 : 460, minLeft: 220, minRight: 300)
                HStack(spacing: 0) {
                    PipelineSidebar()
                        .frame(width: s.left).clipped()
                    ColumnHandle(width: s.left, range: s.leftRange) { flowWidth = $0 }
                    StepInspectorView()
                        .frame(width: s.right).clipped()
                    ColumnHandle(width: s.right, range: s.rightRange) { settingsWidth = $0 }
                    PreviewPane()
                }
            }
        }
        #else
        columns
        #endif
    }

    private var columns: some View {
        splitView
        .navigationTitle("AstroStudio")
        .navigationSubtitleOnMac(model.statusText)
    }

    @ViewBuilder private var splitView: some View {
        #if os(macOS)
        if #available(macOS 13, *) {
            newSplitView
        } else {
            NavigationView {
                PipelineSidebar().frame(minWidth: 220, idealWidth: 250)
                StepInspectorView().frame(minWidth: 380, idealWidth: 460)
                PreviewPane()
            }
        }
        #else
        newSplitView
        #endif
    }

    @available(macOS 13, *)
    private var newSplitView: some View {
        NavigationSplitView {
            // processing sequence (boxes) + run panel
            PipelineSidebar()
                .navigationSplitViewColumnWidth(min: 220, ideal: 250, max: 380)
        } content: {
            StepInspectorView()
                .navigationSplitViewColumnWidth(min: 380, ideal: 460, max: 700)
        } detail: {
            PreviewPane()
        }
    }
}
