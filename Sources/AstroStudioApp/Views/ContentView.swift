import SwiftUI

struct ContentView: View {
    @EnvironmentObject var model: StudioModel
    #if os(iOS)
    @Environment(\.horizontalSizeClass) private var sizeClass
    #endif

    var body: some View {
        #if os(iOS)
        // iPhone (and iPad in a narrow window): the three columns one at a time
        if sizeClass == .compact {
            CompactProcessingView()
        } else {
            columns
                .navigationSplitViewStyle(.balanced)
        }
        #else
        columns
        #endif
    }

    private var columns: some View {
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
        .navigationTitle("AstroStudio")
        .navigationSubtitleOnMac(model.statusText)
    }
}
