#if os(macOS)
#if os(macOS)
import AppKit
#endif
#endif
import Foundation
import SwiftUI
import UniformTypeIdentifiers

struct StepItem: Identifiable, Equatable {
    let id = UUID()
    var componentId: String
    var enabled: Bool
    var descriptor: ComponentDescriptor? { ComponentCatalog.find(componentId) }
}

struct LogLine: Identifiable {
    let id = UUID()
    let level: Int  // 0 info, 1 warning, 2 error
    let text: String
}

enum PreviewSource: Hashable {
    case file(String)
    case light(Int)
    case master(FrameRole)
    case result

    var title: String {
        switch self {
        case .file(let p): return (p as NSString).lastPathComponent
        case .light(let i): return L("処理後ライト #%@", i + 1)
        case .master(let r): return L("マスター%@", r.label)
        case .result: return L("結果画像")
        }
    }
}

/// Pixel values under the mouse in the main preview (separate object: hover updates do not
/// redraw the whole window)
final class HoverInfo: ObservableObject {
    @Published var text = ""
}

/// Input image of a step for its editor window
struct StepInputSnapshot {
    let image: AstroImage        // downscaled
    let mask: AstroImage?        // selection mask active at this step (downscaled)
    let fullSize: CGSize?        // the full-resolution input is available (detail view)
    let canReuseStack: Bool      // "run up to here" can reuse the stacked image
    let isFrame: Bool            // per-frame step: the image is the first light frame
}

/// UI state. Mutated on the main thread only; core work runs on `coreQueue`.
/// (Sendable: the published state is changed on the main thread only; the work on `coreQueue` hands its
/// results back with DispatchQueue.main.async)
final class StudioModel: ObservableObject, @unchecked Sendable {
    let core: CorePipeline
    /// all calls that touch pipeline results run here (never concurrently with run())
    private let coreQueue = DispatchQueue(label: "astrostudio.core", qos: .userInitiated)

    @Published var steps: [StepItem] = []
    @Published var selection: StepItem.ID?
    @Published private(set) var revision = 0  // bumped when parameters change

    @Published var isRunning = false
    @Published var progress = 0.0
    @Published var statusText = L("準備完了") { didSet { OpLog.status(L("処理"), statusText) } }
    @Published var log: [LogLine] = [] {
        didSet {
            guard log.count > oldValue.count else { return }
            for l in log[oldValue.count...] {
                OpLog.write(L("処理"), (l.level == 2 ? L("エラー: ") : l.level == 1 ? L("注意: ") : "") + l.text)
            }
        }
    }
    @Published var hasRunResults = false
    @Published var stepStatus: [StepItem.ID: StepRunStatus] = [:]
    /// step being executed (nil when idle)
    @Published var runningStepID: StepItem.ID?
    /// incremented after every run (editors reload their input image)
    @Published private(set) var runCounter = 0

    @Published var previewSource: PreviewSource?
    @Published var previewContent: ViewerContent?
    let hover = HoverInfo()
    private var previewAstro: AstroImage?  // full resolution image shown in the preview
    private var previewDisplay = DisplayStretchDefaults.linear
    private var previewColorMode = true
    /// renders zoomed parts of the preview (independent of runs)
    private let renderQueue = DispatchQueue(label: "astrostudio.render", qos: .userInitiated)
    @Published var previewInfo = ""
    @Published var previewStats = ""
    @Published var previewLoading = false
    @Published var colorPreview = true { didSet { refreshPreview() } }
    @Published var stretch: StretchMode = .automatic { didSet { refreshPreview() } }
    /// how the preview maps the values to the screen (shown under the preview)
    @Published var previewDisplayNote = ""
    /// histograms of the image in the preview (histogram panel)
    @Published var previewHistogram: HistogramData?

    @Published var headers: [String: ImageHeaderInfo] = [:]
    @Published var headerErrors: [String: String] = [:]

    private var cancelToken: CancelToken?
    /// name of the step before which the last run stopped ("run up to here"), nil = complete run
    private var partialRunBefore: String?
    private var previewGeneration = 0
    private static let defaultsKey = "AstroStudio.lastPipeline"

    init() {
        core = CorePipeline(defaultSteps: true)  // memory budget 0 = automatic
        if let json = UserDefaults.standard.string(forKey: Self.defaultsKey) {
            try? core.load(json: json)
        } else {
            _ = core.loadPreset("stack_color")  // first launch: full sequence
        }
        useMobileOutputDirectory()
        reloadSteps()
        selection = steps.first?.id
    }

    /// iPhone / iPad: the results go to the app's folder (Files app: このiPhone内 → AstroStudio → Processing);
    /// the folder of the app changes when it is installed again, so it is set at every start
    private func useMobileOutputDirectory() {
        #if os(iOS)
        let dir = FilePanel.documentsFolder.appendingPathComponent("Processing", isDirectory: true)
        try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        core.outputDirectory = dir.path
        #endif
    }

    // MARK: steps

    func reloadSteps() {
        steps = (0..<core.stepCount).map { StepItem(componentId: core.componentId(at: $0), enabled: core.isEnabled($0)) }
        revision += 1
    }

    func index(of id: StepItem.ID?) -> Int? { steps.firstIndex { $0.id == id } }

    var selectedStep: StepItem? { steps.first { $0.id == selection } }

    func addStep(_ componentId: String) {
        insertStep(componentId, at: index(of: selection).map { $0 + 1 } ?? steps.count)
    }

    /// Appends processes with their settings (from the image workspace) to the end of the sequence
    func appendSteps(_ list: [(String, [String: String])]) {
        guard !isRunning else { return }
        for (id, params) in list {
            let idx = core.addStep(id, at: nil)
            guard idx >= 0 else { continue }
            for (k, v) in params { core.setParam(idx, k, v) }
            let item = StepItem(componentId: id, enabled: true)
            steps.insert(item, at: min(idx, steps.count))
            selection = item.id
        }
        changed()
    }

    /// The image for the workspace: the image shown in the preview, otherwise the result
    func fetchImageForWorkspace(completion: @escaping (AstroImage?, String) -> Void) {
        if let img = previewAstro {
            completion(img, previewSource?.title ?? L("画像"))
            return
        }
        guard !isRunning else { completion(nil, ""); return }
        let core = self.core
        coreQueue.async {
            let img = try? core.image(target: resultTarget, index: 0)
            DispatchQueue.main.async { completion(img, L("結果画像")) }
        }
    }

    /// Insert a new step box at a position of the sequence (0 = first).
    func insertStep(_ componentId: String, at position: Int) {
        let pos = max(0, min(position, steps.count))
        let idx = core.addStep(componentId, at: pos < steps.count ? pos : nil)
        guard idx >= 0 else { return }
        let item = StepItem(componentId: componentId, enabled: true)
        steps.insert(item, at: idx)
        selection = item.id
        changed()
    }

    /// Drag & drop: move the step `id` so that it is placed before `target` (nil = to the end).
    func moveStep(_ id: StepItem.ID, before target: StepItem.ID?) {
        guard let from = index(of: id), id != target else { return }
        var to = target.flatMap { index(of: $0) } ?? steps.count
        if to > from { to -= 1 }
        to = max(0, min(to, steps.count - 1))
        guard to != from else { return }
        core.moveStep(from: from, to: to)
        let item = steps.remove(at: from)
        steps.insert(item, at: to)
        changed()
    }

    func moveStep(_ id: StepItem.ID, by delta: Int) {
        guard let from = index(of: id) else { return }
        let to = from + delta
        guard to >= 0, to < steps.count else { return }
        core.moveStep(from: from, to: to)
        steps.swapAt(from, to)
        changed()
    }

    /// Parameter access for the curve / levels editors
    func access(_ stepID: StepItem.ID) -> ParamAccess {
        ParamAccess(get: { [weak self] key in self?.value(stepID, key) ?? "" },
                    set: { [weak self] key, v in self?.setValue(stepID, key, v) })
    }

    /// One line describing the main settings of a step (shown in its box).
    func summary(_ step: StepItem) -> String {
        _ = revision
        guard let i = index(of: step.id), let d = step.descriptor else { return "" }
        if d.id == "input.files" {
            let parts = FrameRole.allCases.compactMap { r -> String? in
                let n = core.param(i, r.paramKey).split(separator: "\n").count
                return n > 0 ? "\(r.label) \(n)" : nil
            }
            return parts.isEmpty ? L("ファイル未指定") : parts.joined(separator: " / ")
        }
        var parts: [String] = []
        for spec in d.params.prefix(3) {
            let v = core.param(i, spec.key)
            switch spec.type {
            case .enumeration:
                if let o = spec.options.first(where: { $0.value == v }) { parts.append(o.label) }
            case .file:
                if !v.isEmpty { parts.append((v as NSString).lastPathComponent) }
            case .string:
                if !v.isEmpty && spec.key == "folder" { parts.append(v + "/") }
                if !v.isEmpty && spec.key == "fileName" { parts.append(v) }
            default:
                break
            }
        }
        return parts.joined(separator: " · ")
    }

    func removeSteps(at offsets: IndexSet) {
        for i in offsets.sorted(by: >) {
            core.removeStep(i)
            steps.remove(at: i)
        }
        changed()
    }

    func removeStep(_ id: StepItem.ID) {
        guard let i = index(of: id) else { return }
        removeSteps(at: IndexSet(integer: i))
    }

    func moveSteps(from source: IndexSet, to destination: Int) {
        // apply the same single moves to the core and the UI list
        var items = steps
        for from in source.sorted(by: >) {
            let to = destination > from ? destination - 1 : destination
            let item = items.remove(at: from)
            items.insert(item, at: to)
            core.moveStep(from: from, to: to)
            if source.count > 1 { break }  // List gives single moves in practice
        }
        steps = items
        changed()
    }

    func setEnabled(_ id: StepItem.ID, _ on: Bool) {
        guard let i = index(of: id) else { return }
        core.setEnabled(i, on)
        steps[i].enabled = on
        changed()
    }

    /// Replace the sequence with a preset, keeping the output folder and the selected files.
    func loadPreset(_ name: String) {
        OpLog.write(L("処理"), L("プリセット: %@", name))
        let out = core.outputDirectory
        var keep: [String: String] = [:]
        if let i = firstInputStepIndex {
            for r in FrameRole.allCases { keep[r.paramKey] = core.param(i, r.paramKey) }
        }
        let imagePath = steps.firstIndex { $0.componentId == "input.image" }.map { core.param($0, "path") }
        guard core.loadPreset(name) else { return }
        core.outputDirectory = out
        reloadSteps()
        if let i = firstInputStepIndex { for (k, v) in keep { core.setParam(i, k, v) } }
        if let p = imagePath, let i = steps.firstIndex(where: { $0.componentId == "input.image" }) {
            core.setParam(i, "path", p)
        }
        selection = steps.first?.id
        hasRunResults = false
        changed()
    }

    struct Preset: Identifiable {
        let id: String
        let title: String
    }

    static let presets: [Preset] = [
        Preset(id: "calibration", title: L("キャリブレーションのみ")),
        Preset(id: "stack_color", title: L("キャリブレーション＋位置合わせ＋スタック＋カラー現像")),
        Preset(id: "calibration_color", title: L("キャリブレーション＋カラー現像（各フレーム）")),
        Preset(id: "develop_image", title: L("1枚の画像をカラー現像（スタック済みベイヤー画像など）")),
        Preset(id: "finish_image", title: L("1枚の画像を仕上げる（ストレッチ・トーンカーブ・レベル）")),
    ]

    // MARK: parameters

    func value(_ stepID: StepItem.ID, _ key: String) -> String {
        _ = revision
        guard let i = index(of: stepID) else { return "" }
        return core.param(i, key)
    }

    func setValue(_ stepID: StepItem.ID, _ key: String, _ value: String) {
        guard let i = index(of: stepID), core.param(i, key) != value else { return }
        core.setParam(i, key, value)
        changed()
    }

    func binding(_ stepID: StepItem.ID, _ key: String) -> Binding<String> {
        Binding(get: { self.value(stepID, key) }, set: { self.setValue(stepID, key, $0) })
    }

    var outputDirectory: String {
        get { _ = revision; return core.outputDirectory }
        set { core.outputDirectory = newValue; changed() }
    }

    /// what to do with outputs that already exist: "number" / "ask" / "overwrite"
    var outputMode: String {
        get { _ = revision; return core.outputMode }
        set { core.outputMode = newValue; changed() }
    }

    struct OutputModeOption: Identifiable {
        let id: String
        let label: String
    }

    static let outputModes: [OutputModeOption] = [
        OutputModeOption(id: "number", label: L("連番を付ける（上書きしない）")),
        OutputModeOption(id: "ask", label: L("実行前に確認する")),
        OutputModeOption(id: "overwrite", label: L("上書きする")),
    ]

    var memoryBudgetMB: Int {
        get { _ = revision; return core.memoryBudgetMB }
        set { core.memoryBudgetMB = newValue; changed() }
    }

    private var firstInputStepIndex: Int? { steps.firstIndex { $0.componentId == "input.files" } }

    private func changed() {
        revision += 1
        if !stepStatus.isEmpty { stepStatus = [:] }  // settings changed: last run status no longer applies
        UserDefaults.standard.set(core.toJSON(), forKey: Self.defaultsKey)
    }

    // MARK: file lists

    func files(_ stepID: StepItem.ID, _ key: String) -> [String] {
        value(stepID, key).split(separator: "\n").map(String.init)
    }

    func addFiles(_ urls: [URL], to stepID: StepItem.ID, key: String) {
        var list = files(stepID, key)
        for path in Self.expand(urls) where !list.contains(path) { list.append(path) }
        setValue(stepID, key, list.joined(separator: "\n"))
        loadHeaders(list)
    }

    func removeFiles(_ paths: Set<String>, from stepID: StepItem.ID, key: String) {
        let list = files(stepID, key).filter { !paths.contains($0) }
        setValue(stepID, key, list.joined(separator: "\n"))
    }

    func clearFiles(_ stepID: StepItem.ID, key: String) { setValue(stepID, key, "") }

    /// Folders are expanded to the supported files they contain (sorted by name).
    static func expand(_ urls: [URL]) -> [String] {
        let exts = Set(ComponentCatalog.supportedExtensions)
        var out: [String] = []
        for url in urls {
            var isDir: ObjCBool = false
            guard FileManager.default.fileExists(atPath: url.path, isDirectory: &isDir) else { continue }
            if isDir.boolValue {
                let items = (try? FileManager.default.contentsOfDirectory(at: url, includingPropertiesForKeys: nil)) ?? []
                out += items.filter { exts.contains($0.pathExtension.lowercased()) }
                    .map(\.path).sorted { $0.localizedStandardCompare($1) == .orderedAscending }
            } else if exts.contains(url.pathExtension.lowercased()) {
                out.append(url.path)
            }
        }
        return out
    }

    func loadHeaders(_ paths: [String]) {
        let missing = paths.filter { headers[$0] == nil && headerErrors[$0] == nil }
        guard !missing.isEmpty else { return }
        DispatchQueue.global(qos: .utility).async {
            var ok: [String: ImageHeaderInfo] = [:]
            var bad: [String: String] = [:]
            for p in missing {
                switch ImageHeaderInfo.read(path: p) {
                case .success(let h): ok[p] = h
                case .failure(let e): bad[p] = e.message
                }
            }
            DispatchQueue.main.async {
                self.headers.merge(ok) { $1 }
                self.headerErrors.merge(bad) { $1 }
            }
        }
    }

    // MARK: run

    /// Runs the sequence. `until`: run only the steps before this step (its editor needs the input image).
    @MainActor
    func run(until stepID: StepItem.ID? = nil) {
        OpLog.write(L("処理"), L("実行"))
        guard !isRunning else { return }
        let stopIndex = stepID.flatMap { index(of: $0) }
        if core.outputDirectory.isEmpty {
            chooseOutputDirectory()
            if core.outputDirectory.isEmpty { return }
        }
        if core.outputMode == "ask" && !confirmOverwrite() { return }
        isRunning = true
        progress = 0
        statusText = L("実行中…")
        log.removeAll()
        stepStatus = [:]
        let token = CancelToken()
        cancelToken = token
        let core = self.core
        #if os(iOS)
        // files of iCloud Drive not on the device yet: fetched first (read as they are, they fail with an
        // input/output error)
        let files: [String] = steps.filter(\.enabled).flatMap { step -> [String] in
            (step.descriptor?.params ?? []).filter { $0.type == .fileList || $0.type == .file }.flatMap { spec in
                value(step.id, spec.key).split(separator: "\n").map { String($0).trimmingCharacters(in: .whitespaces) }
            }
        }.filter { !$0.isEmpty }
        #endif

        coreQueue.async {
            #if os(iOS)
            CloudFiles.download(files, cancelled: { token.isCancelled }) { done, count in
                DispatchQueue.main.async { self.statusText = L("iCloud からダウンロード中… %@ / %@", done, count) }
            }
            #endif
            // throttle UI updates from worker threads
            let lock = NSLock()
            var lastUpdate = Date.distantPast
            let outcome = core.run(token: token, stopBefore: stopIndex, progress: { fraction, message in
                lock.lock()
                let now = Date()
                let send = now.timeIntervalSince(lastUpdate) > 0.05 || fraction >= 1
                if send { lastUpdate = now }
                lock.unlock()
                guard send else { return }
                let statuses = core.stepStatuses()
                DispatchQueue.main.async {
                    self.progress = fraction
                    if !message.isEmpty { self.statusText = message }
                    self.applyStatuses(statuses)
                }
            }, log: { level, text in
                DispatchQueue.main.async { self.log.append(LogLine(level: level, text: text)) }
            })
            let finalStatuses = core.stepStatuses()
            DispatchQueue.main.async {
                self.isRunning = false
                self.cancelToken = nil
                self.hasRunResults = true
                self.runCounter += 1
                self.applyStatuses(finalStatuses)
                switch outcome {
                case .ok:
                    self.progress = 1
                    self.statusText = stopIndex == nil ? L("完了") : L("途中まで完了")
                    self.partialRunBefore = stopIndex.flatMap { i in
                        i < self.steps.count ? "\(i + 1). " + (self.steps[i].descriptor?.name ?? "") : nil
                    }
                    if self.previewSource == nil || self.previewIsFile {
                        self.previewSource = core.hasResult ? .result : (core.frameCount(.light) > 0 ? .light(0) : nil)
                    }
                case .cancelled:
                    self.statusText = L("キャンセルしました")
                case .failed(let msg):
                    self.statusText = L("エラー: %@", msg)
                }
                self.refreshPreview()
            }
        }
    }

    func cancel() {
        OpLog.write(L("処理"), L("中止"))
        cancelToken?.cancel()
    }

    /// "ask" mode: lists the outputs that already exist and lets the user choose. false = cancelled
    @MainActor
    private func confirmOverwrite() -> Bool {
        let existing = core.existingOutputs()
        guard !existing.isEmpty else { return true }
        let number = String(format: "%04d", core.nextRunNumber)
        #if os(iOS)
        // (no question that waits on iPhone / iPad: numbered, nothing is written over)
        core.setNextRunNaming("number")
        statusText = L("連番を付けて保存（_%@）", number)
        return true
        #else
        let alert = NSAlert()
        alert.messageText = L("出力フォルダに同じ名前のファイルがあります")
        var list = existing.prefix(8).map { L("・") + $0 }.joined(separator: "\n")
        if existing.count > 8 { list += L("\n…ほか %@ 件", existing.count - 8) }
        alert.informativeText = list + L("\n\n連番を付けると、今回の出力はすべて「_%@」付きの名前で保存されます。", number)
        alert.addButton(withTitle: L("連番を付けて保存（_%@）", number))
        alert.addButton(withTitle: L("上書き"))
        alert.addButton(withTitle: L("キャンセル"))
        alert.buttons.last?.keyEquivalent = "\u{1b}"
        switch alert.runModal() {
        case .alertFirstButtonReturn:
            core.setNextRunNaming("number")
            return true
        case .alertSecondButtonReturn:
            core.setNextRunNaming("overwrite")
            return true
        default:
            return false
        }
        #endif
    }

    // MARK: step editors

    /// Current parameter values of a step (all keys of its component)
    func paramValues(_ stepID: StepItem.ID) -> [String: String] {
        guard let i = index(of: stepID), let d = steps[i].descriptor else { return [:] }
        var out: [String: String] = [:]
        for spec in d.params { out[spec.key] = core.param(i, spec.key) }
        return out
    }

    func resetParams(_ stepID: StepItem.ID) {
        guard let i = index(of: stepID), let d = steps[i].descriptor else { return }
        for spec in d.params { core.setParam(i, spec.key, spec.defaultValue) }
        changed()
    }

    /// Input image of a step (downscaled) from the last run. Completion on the main thread.
    func fetchStepInput(_ stepID: StepItem.ID, completion: @escaping (StepInputSnapshot?) -> Void) {
        guard let i = index(of: stepID), !isRunning else { completion(nil); return }
        let core = self.core
        coreQueue.async {
            let snap = core.stepInput(i).map {
                StepInputSnapshot(image: $0, mask: core.stepMask(i), fullSize: core.stepFullSize(i),
                                  canReuseStack: core.canReuseStack(until: i), isFrame: core.stepInputIsFrame(i))
            }
            DispatchQueue.main.async { completion(snap) }
        }
    }

    /// While an editor window is open, the runs keep the full-resolution input of its step
    func setDetailInput(_ stepID: StepItem.ID, enabled: Bool) {
        guard let i = index(of: stepID) else { return }
        let core = self.core
        coreQueue.async { core.setKeepFullInput(i, enabled) }
    }

    /// Full-resolution crop of a step input (and its selection mask). Completion on a background thread.
    func fetchStepRegion(_ stepID: StepItem.ID, rect: CGRect,
                         completion: @escaping ((image: AstroImage, mask: AstroImage?, rect: CGRect)?) -> Void) {
        guard let i = index(of: stepID), !isRunning else { completion(nil); return }
        let core = self.core
        coreQueue.async { completion(core.stepInputRegion(i, rect)) }
    }

    private func applyStatuses(_ list: [StepRunStatus]) {
        var map: [StepItem.ID: StepRunStatus] = [:]
        for (i, st) in list.enumerated() where i < steps.count { map[steps[i].id] = st }
        if map != stepStatus { stepStatus = map }
        // the sequence view scrolls to the step that is running
        let running = list.enumerated().first { $0.element == .running && $0.offset < steps.count }
            .map { steps[$0.offset].id }
        if running != runningStepID { runningStepID = running }
    }

    @MainActor
    func chooseOutputDirectory() {
        #if os(iOS)
        useMobileOutputDirectory()  // (always the app's folder)
        changed()
        #else
        FilePanel.open(message: L("処理結果を保存するフォルダを選択してください"), files: false, directories: true,
                       createFolders: true, prompt: L("選択")) { urls in self.outputDirectory = urls[0].path }
        #endif
    }

    // MARK: pipeline files

    @MainActor
    func savePipeline() {
        OpLog.write(L("処理"), L("処理フローを保存…"))
        guard let target = FilePanel.save(name: L("処理フロー.astroflow.json"), types: [.json],
                                          message: "") else { return }
        let url = target.url
        do {
            try core.toJSON().write(to: url, atomically: true, encoding: .utf8)
            statusText = L("保存しました: %@", url.lastPathComponent)
            target.finish()
        } catch {
            statusText = L("保存できません: %@", error.localizedDescription)
        }
    }

    @MainActor
    func openPipeline() {
        OpLog.write(L("処理"), L("処理フローを開く…"))
        FilePanel.open(message: "", types: [.json]) { urls in self.openPipeline(urls[0]) }
    }

    @MainActor
    private func openPipeline(_ url: URL) {
        do {
            let json = try String(contentsOf: url, encoding: .utf8)
            try core.load(json: json)
            useMobileOutputDirectory()
            reloadSteps()
            selection = steps.first?.id
            hasRunResults = false
            changed()
            statusText = L("読み込みました: %@", url.lastPathComponent)
        } catch {
            statusText = L("読み込めません: %@", error.localizedDescription)
        }
    }

    // MARK: preview

    func show(_ source: PreviewSource) {
        previewSource = source
        refreshPreview()
    }

    func refreshPreview() {
        guard let source = previewSource else {
            previewContent = nil; previewAstro = nil; previewInfo = ""; previewStats = ""; hover.text = ""
            previewDisplayNote = ""
            previewHistogram = nil
            return
        }
        if case .file = source {} else if isRunning { return }
        previewGeneration += 1
        let generation = previewGeneration
        let color = colorPreview, stretch = stretch
        let core = self.core
        var partialName: String?
        if case .result = source { partialName = partialRunBefore }
        let partial = partialName
        previewLoading = true
        coreQueue.async {
            var loaded: AstroImage?
            var overview: CGImage?
            var display = DisplayStretchDefaults.linear
            var info = "", stats = "", note = ""
            var hist: HistogramData?
            do {
                let img: AstroImage
                switch source {
                case .file(let path): img = try AstroImage.load(path: path)
                case .light(let i): img = try core.image(target: FrameRole.light.rawValue, index: i)
                case .master(let r): img = try core.image(target: r.rawValue, index: 0)
                case .result: img = try core.image(target: resultTarget, index: 0)
                }
                let h = img.info
                info = h.summary
                if let partial { info = L("途中までの実行の画像（「%@」の手前）  ", partial) + info }
                stats = img.statistics().text(isCFA: h.cfa != "NONE")
                hist = img.histogram4(bins: 512)
                // one display stretch for the overview and every zoomed part
                display = img.displayStretch(color: color, stretch: stretch)
                if display.linear == 1 {
                    note = img.isDisplayReferred ? L("表示: 階調処理済みの値のまま（保存されるTIFFと同じ見え方）")
                                                 : L("表示: 値のまま（リニア画像は暗く見えます）")
                } else if display.camera == 1 {
                    note = L("表示: RAW をカメラの仕上がりに近い見え方で表示しています（値は変えていません）")
                } else {
                    note = img.isDisplayReferred
                        ? L("表示: 階調処理済みの画像をさらに表示用に引き伸ばしています（保存される画像より明るく見えます）")
                        : L("表示: リニア画像のため表示用に引き伸ばしています（値は変えていません）")
                    if stretch == .auto { note += L("・色ごと") }
                }
                overview = img.renderOverview(maxDimension: 2400, color: color, stretch: display)
                loaded = img
            } catch {
                info = error.localizedDescription
            }
            DispatchQueue.main.async {
                guard generation == self.previewGeneration else { return }
                self.previewAstro = loaded
                self.previewDisplay = display
                self.previewColorMode = color
                if let loaded, let overview {
                    self.previewContent = ViewerContent(id: generation, imageSize: loaded.pixelSize, after: overview)
                } else {
                    self.previewContent = nil
                }
                self.previewInfo = info
                self.previewStats = stats
                self.previewDisplayNote = note
                self.previewHistogram = hist
                self.previewLoading = false
            }
        }
    }

    /// Detail tile of the main preview: the visible part rendered from the full-resolution image
    func renderPreviewDetail(_ contentID: Int, _ rect: CGRect, _ density: CGFloat,
                             _ completion: @escaping (DetailTile?) -> Void) {
        guard let img = previewAstro, previewContent?.id == contentID else { completion(nil); return }
        let display = previewDisplay, color = previewColorMode
        renderQueue.async {
            let w = max(1, Int((rect.width * density).rounded(.up)))
            let h = max(1, Int((rect.height * density).rounded(.up)))
            let cg = img.renderRegion(rect, width: w, height: h, color: color, stretch: display)
            DispatchQueue.main.async {
                completion(cg.map { DetailTile(contentID: contentID, rect: rect, after: $0) })
            }
        }
    }

    /// Pixel values under the mouse (document coordinates = image pixels)
    func hoverPreview(_ p: CGPoint?) {
        guard let p, let img = previewAstro else {
            if !hover.text.isEmpty { hover.text = "" }
            return
        }
        hover.text = img.pixelText(x: Int(p.x), y: Int(p.y))
    }

    var previewIsFile: Bool {
        if case .file? = previewSource { return true }
        return false
    }

    var availablePreviewSources: [PreviewSource] {
        _ = revision
        guard hasRunResults, !isRunning else { return [] }
        var list: [PreviewSource] = []
        if core.hasResult { list.append(.result) }
        for r in [FrameRole.dark, .flat, .bias, .darkFlat] where core.hasMaster(r) { list.append(.master(r)) }
        return list
    }

    var processedLightCount: Int { hasRunResults && !isRunning ? core.frameCount(.light) : 0 }
}
