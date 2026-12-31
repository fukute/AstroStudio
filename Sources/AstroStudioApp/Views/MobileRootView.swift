// iPhone / iPad: the window of the app. The Mac's windows "AstroStudio" (画像処理), "画像の調整", "タイムラプス",
// "月・惑星", "ライブスタック" and "極軸合わせ" are tabs with the same views (iPhone: the last ones under "その他");
// the adjustment window of a step opens over the screen.
//  - iPad (and wide windows): the views as on the Mac (the three columns of the processing, the rail, the panel,
//    the image and the history of the adjustment)
//  - iPhone: the same parts one after the other (CompactProcessingView, WorkspaceView's phone layout)
#if os(iOS)
import SwiftUI

struct MobileRootView: View {
    // (the models are not observed here: a change of one would work out all the tabs again; each tab observes its own)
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
            TimelapseView()
                .tabItem { Label(L("タイムラプス"), systemImage: "timelapse") }
                .tag(AppScreens.Screen.timelapse)
            PlanetaryView()
                .tabItem { Label(L("月・惑星"), systemImage: "moon.stars") }
                .tag(AppScreens.Screen.planetary)
            LiveStackView()
                .tabItem { Label(L("ライブスタック"), systemImage: "sparkles.rectangle.stack") }
                .tag(AppScreens.Screen.livestack)
            PolarAlignView()
                .tabItem { Label(L("極軸合わせ"), systemImage: "scope") }
                .tag(AppScreens.Screen.polar)
        }
        .fullScreenCover(item: $screens.editor) { e in
            StepEditorScreen(stepID: e.id)
                .environmentObject(AppModels.shared.model)
                .environmentObject(AppModels.shared.workspace)
        }
        .onAppear {
            guard !demoDone else { return }
            demoDone = true
            let m = AppModels.shared
            DemoLaunch.run(model: m.model, workspace: m.workspace)
            DemoLaunch.tools(timelapse: m.timelapse, planetary: m.planetary, live: m.liveStack, polar: m.polar)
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
        case "timelapse": AppScreens.shared.screen = .timelapse
        case "planetary": AppScreens.shared.screen = .planetary
        case "livestack": AppScreens.shared.screen = .livestack
        case "polar": AppScreens.shared.screen = .polar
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

    /// -AstroDemoToolPart 0…2 (iPhone: the column of the tool screens), -AstroDemoTimelapse <folder>,
    /// -AstroDemoPlanetary <folder> (its pictures as a burst), -AstroDemoLive 1 (the simulator's camera takes frames
    /// and they are stacked), -AstroDemoPolar 1 (the polar alignment with the simulator)
    static func tools(timelapse: TimelapseModel, planetary: PlanetaryModel, live: LiveStackModel, polar: PolarAlignModel) {
        let d = UserDefaults.standard
        if let part = d.string(forKey: "AstroDemoToolPart"), let n = Int(part) {
            for k in ["AstroStudio.live.part", "AstroStudio.polar.part", "AstroStudio.tl.part", "AstroStudio.planetary.part"] {
                d.set(n, forKey: k)
            }
        }
        if let folder = d.string(forKey: "AstroDemoTimelapse") {
            timelapse.openFolder(folder)
            // -AstroDemoSheet keyframes / copy
            switch d.string(forKey: "AstroDemoSheet") {
            case "keyframes": DispatchQueue.main.asyncAfter(deadline: .now() + 6) { timelapse.showKeyframeWizard = true }
            case "copy": DispatchQueue.main.asyncAfter(deadline: .now() + 6) {
                timelapse.makeKeyframes(count: 3, byBrightness: false)
                timelapse.showCopySheet = true
            }
            default: break
            }
        }
        if let folder = d.string(forKey: "AstroDemoPlanetary"),
           let names = try? FileManager.default.contentsOfDirectory(atPath: folder) {
            let urls = names.filter { !$0.hasPrefix(".") }.sorted()
                .map { URL(fileURLWithPath: (folder as NSString).appendingPathComponent($0)) }
            if !urls.isEmpty { planetary.open(urls: urls) }
            // -AstroDemoStack 1: stacked once graded
            if d.string(forKey: "AstroDemoStack") != nil {
                DispatchQueue.main.asyncAfter(deadline: .now() + 7) {
                    planetary.stack()
                    planetary.compare = .split
                }
            }
        }
        if d.string(forKey: "AstroDemoLive") != nil {
            live.source = .camera
            live.saveFrames = false
            live.exposureSeconds = 1
            live.cameraID = "sim:color"
            live.refreshCameras()
            DispatchQueue.main.asyncAfter(deadline: .now() + 2) {
                live.cameraID = "sim:color"
                live.connect()
            }
            DispatchQueue.main.asyncAfter(deadline: .now() + 5) { live.startCapture() }
        }
        if d.string(forKey: "AstroDemoPolar") != nil {
            polar.link.cameraID = "sim:polar"
            polar.link.refresh()
            DispatchQueue.main.asyncAfter(deadline: .now() + 2) {
                polar.link.cameraID = "sim:polar"
                polar.link.connect { polar.link.start() }
            }
        }
    }
}
#endif
