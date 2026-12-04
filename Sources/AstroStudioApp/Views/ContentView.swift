import SwiftUI

struct ContentView: View {
    @EnvironmentObject var model: StudioModel

    var body: some View {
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
        .navigationSubtitle(model.statusText)
    }
}
