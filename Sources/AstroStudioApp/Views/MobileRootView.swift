// iPhone / iPad: the window of the app. The Mac's windows "AstroStudio" (画像処理) and "画像の調整" are tabs
// with the same views; the adjustment window of a step opens over the screen.
//  - iPad (and wide windows): the views as on the Mac (the three columns of the processing, the rail, the panel,
//    the image and the history of the adjustment)
//  - iPhone: the same parts one after the other (CompactProcessingView, WorkspaceView's phone layout)
#if os(iOS)
import SwiftUI

struct MobileRootView: View {
    @EnvironmentObject var model: StudioModel
    @EnvironmentObject var workspace: WorkspaceModel
    @ObservedObject private var screens = AppScreens.shared
    @State private var demoDone = false

    var body: some View {
        TabView(selection: $screens.screen) {
            ContentView()
                .tabItem { Label(L("画像処理"), systemImage: "square.stack.3d.down.right") }
                .tag(AppScreens.Screen.processing)
            WorkspaceView()
                .tabItem { Label(L("画像の調整"), systemImage: "wand.and.stars") }
                .tag(AppScreens.Screen.workspace)
        }
        .fullScreenCover(item: $screens.editor) { e in
            StepEditorScreen(stepID: e.id)
                .environmentObject(model)
                .environmentObject(workspace)
        }
        .onAppear {
            guard !demoDone else { return }
            demoDone = true
            DemoLaunch.run(model: model, workspace: workspace)
        }
    }
}

/// the adjustment window of a step, over the whole screen
private struct StepEditorScreen: View {
    let stepID: UUID
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        NavigationStack {
            StepEditorView(stepID: stepID)
                .navigationBarTitleDisplayMode(.inline)
                .toolbar {
                    ToolbarItem(placement: .confirmationAction) {
                        Button(L("閉じる")) { dismiss() }
                    }
                }
        }
    }
}

/// iPhone: the processing in three parts — the flow, the settings of the step, the preview and the log
struct CompactProcessingView: View {
    @EnvironmentObject var model: StudioModel
    @AppStorage("AstroStudio.phoneProcessingPart") private var part = 0

    var body: some View {
        VStack(spacing: 0) {
            Picker("", selection: $part) {
                Text(L("処理フロー")).tag(0)
                Text(L("設定")).tag(1)
                Text(L("プレビュー")).tag(2)
            }
            .pickerStyle(.segmented)
            .labelsHidden()
            .padding(.horizontal, 10)
            .padding(.vertical, 6)
            Divider()
            // the three parts side by side: a flick goes to the next one (the switch above follows)
            TabView(selection: $part) {
                PipelineSidebar().tag(0)
                StepInspectorView().tag(1)
                // the preview only while it is shown (it renders and works out previews: memory and time the
                // other parts would pay for)
                Group {
                    if part == 2 {
                        PreviewPane()
                    } else {
                        Color.clear.overlay(ProgressView())
                    }
                }
                .tag(2)
            }
            .tabViewStyle(.page(indexDisplayMode: .never))
            .animation(.easeInOut(duration: 0.25), value: part)
        }
        // a box chosen → its settings; a run → the preview and the log
        .onChange(of: model.selection) { _ in if part == 0 { part = 1 } }
        .onChange(of: model.isRunning) { running in if running { part = 2 } }
    }
}

/// The more menu of iPhone / iPad (the Mac has these in its menu bar): the language, the operation log
struct MobileMoreMenuItems: View {
    var body: some View {
        Menu("Language / 言語") { // i18n: key
            ForEach(AppLanguage.allCases) { l in
                Button((AppLanguage.choice == l ? "✓ " : "") + l.menuTitle) { AppLanguage.choose(l) }
            }
        }
        Button(L("操作ログを書き出す…")) { OpLog.reveal() }
    }
}

/// Launch arguments for the screenshots of CI (simulator): -AstroDemoOpen <file> opens it in 画像の調整,
/// -AstroDemoScreen workspace / processing, -AstroDemoPart 0…2 (iPhone: the part of 画像処理),
/// -AstroDemoPanel effects / masks / layers / library / <category> (the panel of 画像の調整),
/// -AstroDemoEditor 1 (the adjustment window of the selected step), -AstroDemoEffect <component id> (a function of
/// 画像の調整 chosen)
enum DemoLaunch {
    static func run(model: StudioModel, workspace: WorkspaceModel) {
        let d = UserDefaults.standard
        if let part = d.string(forKey: "AstroDemoPart"), let n = Int(part) {
            d.set(n, forKey: "AstroStudio.phoneProcessingPart")
        }
        if let path = d.string(forKey: "AstroDemoOpen") {
            workspace.open(path: path)
            if d.string(forKey: "AstroDemoPreview") != nil { model.show(.file(path)) }
        }
        switch d.string(forKey: "AstroDemoScreen") {
        case "workspace": AppScreens.shared.screen = .workspace
        case "processing": AppScreens.shared.screen = .processing
        default: break
        }
        if let panel = d.string(forKey: "AstroDemoPanel") {
            DispatchQueue.main.asyncAfter(deadline: .now() + 1.5) {
                switch panel {
                case "effects": workspace.panel = .effects
                case "masks": workspace.panel = .masks
                case "layers": workspace.panel = .layers
                case "library": workspace.panel = .library
                default:
                    if let g = WorkspaceCatalog.processGroups.first(where: { $0.category == panel }) {
                        workspace.panel = .category(g.category)
                    }
                }
            }
        }
        if let id = d.string(forKey: "AstroDemoEffect"), let desc = ComponentCatalog.find(id) {
            DispatchQueue.main.asyncAfter(deadline: .now() + 2.0) { workspace.select(desc) }
        }
        if d.string(forKey: "AstroDemoEditor") != nil, let id = model.selection {
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.5) { AppScreens.shared.editor = AppScreens.Editor(id: id) }
        }
    }
}
#endif
