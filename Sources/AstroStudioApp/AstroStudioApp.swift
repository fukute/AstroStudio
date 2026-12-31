import SwiftUI

#if SWIFT_PACKAGE && !os(macOS)
#error("Package.swift は Mac 用です。iPhone・iPad は AstroStudio.xcodeproj を開き、スキーム「AstroStudio iOS」でビルドしてください（Package.swift is for the Mac: open AstroStudio.xcodeproj and build the scheme \"AstroStudio iOS\")")
#endif

#if os(macOS)
import AppKit

final class AppDelegate: NSObject, NSApplicationDelegate {
    func applicationDidFinishLaunching(_ notification: Notification) {
        OpLog.startSession()
        // needed when launched as a SwiftPM executable (no app bundle)
        NSApp.setActivationPolicy(.regular)
        NSApp.activate(ignoringOtherApps: true)
        // RAW shown with the camera white balance (setting of the image adjustment window)
        ComponentCatalog.setDisplayCameraWhiteBalance(UserDefaults.standard.object(forKey: "AstroStudio.cameraWBDisplay") as? Bool ?? true)
        // GPU (Metal) on / off (the time-lapse 出力 tab)
        ComponentCatalog.setGPUEnabled(ComponentCatalog.gpuPreference)
    }

    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool { true }

    func applicationWillTerminate(_ notification: Notification) {
        OpLog.write(L("アプリ"), L("終了"))
        OpLog.flush()
    }
}

/// The app's models, held without being observed: a change of one of them (a progress, a thumbnail, a status)
/// would otherwise work out the scenes again, and with them every window or tab, each time. Each view observes the
/// models it shows (@EnvironmentObject, @ObservedObject).
final class AppModels {
    static let shared = AppModels()
    let model = StudioModel()
    let workspace = WorkspaceModel()
    let timelapse = TimelapseModel()
    let planetary = PlanetaryModel()
    let liveStack = LiveStackModel()
    let polar = PolarAlignModel()
}

/// 処理 → 実行 / 中止 (observes the processing: enabled while it runs or not)
struct RunMenuItems: View {
    @ObservedObject var model: StudioModel

    var body: some View {
        Button(L("実行")) { model.run() }
            .keyboardShortcut("r")
            .disabled(model.isRunning)
        Button(L("中止")) { model.cancel() }
            .keyboardShortcut(".")
            .disabled(!model.isRunning)
    }
}

/// What each window shows, its title and its size. (macOS 12 opens the windows itself: MacOS12.swift)
enum AppPages {
    struct Page {
        let title: String
        let size: CGSize
        let view: AnyView
    }

    static func workspace() -> some View {
        WorkspaceView()
            .environmentObject(AppModels.shared.model)
            .environmentObject(AppModels.shared.workspace)
            .frame(minWidth: 1000, minHeight: 640)
    }
    static func timelapse() -> some View {
        TimelapseView()
            .environmentObject(AppModels.shared.timelapse)
            .frame(minWidth: 1200, minHeight: 680)
    }
    static func planetary() -> some View {
        PlanetaryView()
            .environmentObject(AppModels.shared.planetary)
            .environmentObject(AppModels.shared.workspace)
            .frame(minWidth: 1100, minHeight: 680)
    }
    static func polar() -> some View {
        PolarAlignView()
            .environmentObject(AppModels.shared.polar)
            .frame(minWidth: 1180, minHeight: 680)
    }
    static func liveStack() -> some View {
        LiveStackView()
            .environmentObject(AppModels.shared.liveStack)
            .environmentObject(AppModels.shared.workspace)
            .frame(minWidth: 1180, minHeight: 680)
    }
    static func stepEditor(_ id: UUID) -> some View {
        StepEditorView(stepID: id)
            .environmentObject(AppModels.shared.model)
            .environmentObject(AppModels.shared.workspace)
            .frame(minWidth: 860, minHeight: 500)
    }

    static let workspaceSize = CGSize(width: 1440, height: 880)
    static let timelapseSize = CGSize(width: 1560, height: 920)
    static let planetarySize = CGSize(width: 1440, height: 900)
    static let polarSize = CGSize(width: 1460, height: 900)
    static let liveStackSize = CGSize(width: 1500, height: 900)
    static let stepEditorSize = CGSize(width: 1180, height: 740)

    static func page(_ id: String, _ value: UUID?) -> Page? {
        switch id {
        case "workspace": return Page(title: L("画像の調整"), size: workspaceSize, view: AnyView(workspace()))
        case "timelapse": return Page(title: L("タイムラプス"), size: timelapseSize, view: AnyView(timelapse()))
        case "planetary": return Page(title: L("月・惑星"), size: planetarySize, view: AnyView(planetary()))
        case "polar": return Page(title: L("極軸合わせ"), size: polarSize, view: AnyView(polar()))
        case "livestack": return Page(title: L("ライブスタック"), size: liveStackSize, view: AnyView(liveStack()))
        case "step-editor":
            guard let value else { return nil }
            return Page(title: L("処理の調整"), size: stepEditorSize, view: AnyView(stepEditor(value)))
        default: return nil
        }
    }
}

@main
enum AppStart {
    @MainActor static func main() {
        AppLanguage.start()  // the core's language, before the core is used
        if #available(macOS 13, *) { AstroStudioApp.main() } else { AstroStudioOldMacApp.main() }
    }
}

@available(macOS 13, *)
struct AstroStudioApp: App {
    @NSApplicationDelegateAdaptor(AppDelegate.self) private var appDelegate

    var body: some Scene {
        WindowGroup("AstroStudio") {
            ContentView()
                .environmentObject(AppModels.shared.model)
                .environmentObject(AppModels.shared.workspace)
                .frame(minWidth: 1180, minHeight: 720)
        }
        // image workspace: adjust one image with any process (single window)
        Window(L("画像の調整"), id: "workspace") { AppPages.workspace() }
            .defaultSize(AppPages.workspaceSize)
        // time-lapse: a folder of photos -> video (deflicker, keyframes, light trails)
        Window(L("タイムラプス"), id: "timelapse") { AppPages.timelapse() }
            .defaultSize(AppPages.timelapseSize)
        // 月・惑星: lucky imaging of a video or a burst (grading, stacking, wavelets)
        Window(L("月・惑星"), id: "planetary") { AppPages.planetary() }
            .defaultSize(AppPages.planetarySize)
        // 極軸合わせ: a polar camera's frames plate solved near the pole; the reticle; the drift method
        Window(L("極軸合わせ"), id: "polar") { AppPages.polar() }
            .defaultSize(AppPages.polarSize)
        // ライブスタック: frames from a camera or saved into a folder, stacked as they arrive
        Window(L("ライブスタック"), id: "livestack") { AppPages.liveStack() }
            .defaultSize(AppPages.liveStackSize)
        // one adjustment window per step (several can be open at the same time)
        WindowGroup(L("処理の調整"), id: "step-editor", for: UUID.self) { $stepID in
            if let id = stepID { AppPages.stepEditor(id) }
        }
        .defaultSize(AppPages.stepEditorSize)
        .commands { AstroCommands() }
    }
}

/// macOS 12: the main window here, the others by OldMacWindows
struct AstroStudioOldMacApp: App {
    @NSApplicationDelegateAdaptor(AppDelegate.self) private var appDelegate

    var body: some Scene {
        WindowGroup("AstroStudio") {
            ContentView()
                .environmentObject(AppModels.shared.model)
                .environmentObject(AppModels.shared.workspace)
                .frame(minWidth: 1180, minHeight: 720)
        }
        .commands { AstroCommands() }
    }
}

struct AstroCommands: Commands {
    private var model: StudioModel { AppModels.shared.model }
    private var workspace: WorkspaceModel { AppModels.shared.workspace }
    private var timelapse: TimelapseModel { AppModels.shared.timelapse }
    private var planetary: PlanetaryModel { AppModels.shared.planetary }

    var body: some Commands {
        CommandGroup(replacing: .newItem) {
            Button(L("処理フローを開く…")) { model.openPipeline() }
                .keyboardShortcut("o")
            Button(L("処理フローを保存…")) { model.savePipeline() }
                .keyboardShortcut("s")
            Divider()
            Menu(L("プリセットに置き換える")) {
                ForEach(StudioModel.presets) { p in
                    Button(p.title) { model.loadPreset(p.id) }
                }
            }
        }
        CommandMenu(L("画像処理")) {
            ProcessMenuItems(workspace: workspace, model: model)
        }
        CommandMenu(L("タイムラプス")) {
            TimelapseMenuItems(timelapse: timelapse)
        }
        CommandMenu(L("月・惑星")) {
            PlanetaryMenuItems(planetary: planetary)
        }
        CommandMenu(L("撮影")) {
            CaptureMenuItems()
        }
        CommandGroup(after: .appSettings) {
            Menu("Language / 言語") { // i18n: key
                ForEach(AppLanguage.allCases) { l in
                    Button((AppLanguage.choice == l ? "✓ " : "") + l.menuTitle) { AppLanguage.choose(l) }
                }
            }
        }
        CommandGroup(after: .help) {
            Divider()
            Button(L("操作ログを表示")) { OpLog.reveal() }
            Button(L("操作ログを開く")) { OpLog.open() }
        }
        CommandMenu(L("処理")) {
            RunMenuItems(model: model)
        }
    }
}
#else
import UIKit

// iPhone / iPad: the same views in one window — the screens of the Mac's windows ("画像処理",
// "画像の調整") are tabs, the adjustment window of a step is a sheet (MobileRootView)
final class AppDelegate: NSObject, UIApplicationDelegate {
    func application(_ application: UIApplication,
                     didFinishLaunchingWithOptions launchOptions: [UIApplication.LaunchOptionsKey: Any]? = nil) -> Bool {
        OpLog.startSession()
        ComponentCatalog.setDisplayCameraWhiteBalance(UserDefaults.standard.object(forKey: "AstroStudio.cameraWBDisplay") as? Bool ?? true)
        // the GPU's buffers count in the app's share of the memory: with a small share (about 2 GB on a 4 GB
        // iPhone) the CPU does the work (slower, but the memory goes further)
        let gpuOn = ComponentCatalog.gpuPreference
        ComponentCatalog.setGPUEnabled(gpuOn)
        OpLog.write(L("アプリ"), L("GPU（Metal）で処理する: ") + (gpuOn ? L("オン") : L("オフ")))
        return true
    }

    func applicationWillTerminate(_ application: UIApplication) {
        OpLog.write(L("アプリ"), L("終了"))
        OpLog.flush()
    }
}

/// The app's models, held without being observed: a change of one of them (a progress, a thumbnail, a status)
/// would otherwise work out the scenes again, and with them every window or tab, each time. Each view observes the
/// models it shows (@EnvironmentObject, @ObservedObject).
final class AppModels {
    static let shared = AppModels()
    let model = StudioModel()
    let workspace = WorkspaceModel()
    let timelapse = TimelapseModel()
    let planetary = PlanetaryModel()
    let liveStack = LiveStackModel()
    let polar = PolarAlignModel()
}

/// 処理 → 実行 / 中止 (observes the processing: enabled while it runs or not)
struct RunMenuItems: View {
    @ObservedObject var model: StudioModel

    var body: some View {
        Button(L("実行")) { model.run() }
            .keyboardShortcut("r")
            .disabled(model.isRunning)
        Button(L("中止")) { model.cancel() }
            .keyboardShortcut(".")
            .disabled(!model.isRunning)
    }
}

@main
struct AstroStudioApp: App {
    @UIApplicationDelegateAdaptor(AppDelegate.self) private var appDelegate
    // (made when the scene is first worked out, after the language and the files below)
    private var model: StudioModel { AppModels.shared.model }
    private var workspace: WorkspaceModel { AppModels.shared.workspace }
    private var timelapse: TimelapseModel { AppModels.shared.timelapse }
    private var planetary: PlanetaryModel { AppModels.shared.planetary }
    private var liveStack: LiveStackModel { AppModels.shared.liveStack }
    private var polar: PolarAlignModel { AppModels.shared.polar }

    init() {
        AppLanguage.start()  // the core's language, before the core is used
        SecurityScopes.restore()  // the files and folders chosen before (a saved processing flow reads them)
    }

    var body: some Scene {
        WindowGroup {
            MobileRootView()
                .environmentObject(model)
                .environmentObject(workspace)
                .environmentObject(timelapse)
                .environmentObject(planetary)
                .environmentObject(liveStack)
                .environmentObject(polar)
                // the system warns before it stops an app that uses too much: what can be made again goes
                .onReceive(NotificationCenter.default.publisher(for: UIApplication.didReceiveMemoryWarningNotification)) { _ in
                    OpLog.write(L("アプリ"), L("メモリの警告（使っているメモリを減らします）"))
                    workspace.memoryWarning()
                    ThumbnailCache.shared.removeAll()
                }
        }
        .commands {
            // (iPad with a keyboard: the same shortcuts as the Mac)
            CommandGroup(replacing: .newItem) {
                Button(L("処理フローを開く…")) { model.openPipeline() }
                    .keyboardShortcut("o")
                Button(L("処理フローを保存…")) { model.savePipeline() }
                    .keyboardShortcut("s")
            }
            CommandMenu(L("処理")) {
                RunMenuItems(model: model)
            }
        }
    }
}
#endif
