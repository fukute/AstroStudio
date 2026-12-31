import ImageIO
import SwiftUI
#if os(macOS)
import AppKit
#else
import UIKit
#endif
import UniformTypeIdentifiers

// MARK: - source files

enum TLSource {
    /// formats the core reads itself (RAW, FITS, TIFF)
    static let coreExtensions = Set(ComponentCatalog.supportedExtensions)
    /// decoded by the app (macOS ImageIO)
    static let imageExtensions: Set<String> = ["jpg", "jpeg", "png", "heic", "heif", "webp", "bmp"]

    static func isSupported(_ path: String) -> Bool {
        let e = (path as NSString).pathExtension.lowercased()
        return coreExtensions.contains(e) || imageExtensions.contains(e)
    }

    /// the file for the core: its path, or the image decoded by the app (JPEG, PNG, HEIC ...)
    static func load(_ path: String) throws -> (path: String?, image: AstroImage?) {
        let e = (path as NSString).pathExtension.lowercased()
        if coreExtensions.contains(e) { return (path, nil) }
        return (nil, try decode(path))
    }

    static func decode(_ path: String) throws -> AstroImage {
        guard let src = CGImageSourceCreateWithURL(URL(fileURLWithPath: path) as CFURL, nil),
              let cg = CGImageSourceCreateImageAtIndex(src, 0, nil) else {
            throw CoreError(message: L("画像を読めません: ") + (path as NSString).lastPathComponent)
        }
        let w = cg.width, h = cg.height
        var px = [UInt16](repeating: 0, count: w * h * 4)
        let space = CGColorSpace(name: CGColorSpace.sRGB)!
        let info = CGImageAlphaInfo.premultipliedLast.rawValue | CGBitmapInfo.byteOrder16Little.rawValue
        let ok = px.withUnsafeMutableBytes { buf -> Bool in
            guard let ctx = CGContext(data: buf.baseAddress, width: w, height: h, bitsPerComponent: 16, bytesPerRow: w * 8,
                                      space: space, bitmapInfo: info) else { return false }
            ctx.draw(cg, in: CGRect(x: 0, y: 0, width: w, height: h))
            return true
        }
        guard ok, let img = AstroImage.fromRGB16(width: w, height: h, channels: 4, pixels: px, displayReferred: true) else {
            throw CoreError(message: L("画像を読めません: ") + (path as NSString).lastPathComponent)
        }
        return img
    }

    private static func parseDate(_ text: String, subsec: String?) -> Date? {
        let f = DateFormatter()
        f.locale = Locale(identifier: "en_US_POSIX")
        f.timeZone = TimeZone.current
        for format in ["yyyy:MM:dd HH:mm:ss", "yyyy-MM-dd'T'HH:mm:ss.SSS", "yyyy-MM-dd'T'HH:mm:ss", "yyyy-MM-dd HH:mm:ss"] {
            f.dateFormat = format
            if let d = f.date(from: text.trimmingCharacters(in: .whitespaces)) {
                if let s = subsec, let v = Double("0." + s.trimmingCharacters(in: .whitespaces)) { return d.addingTimeInterval(v) }
                return d
            }
        }
        return nil
    }

    /// shooting data of a file (EXIF; FITS / RAW header from the core when missing)
    static func frame(index: Int, path: String) -> TLFrame {
        var f = TLFrame(id: index, path: path)
        if let src = CGImageSourceCreateWithURL(URL(fileURLWithPath: path) as CFURL, nil),
           let props = CGImageSourceCopyPropertiesAtIndex(src, 0, nil) as? [CFString: Any] {
            f.width = props[kCGImagePropertyPixelWidth] as? Int ?? 0
            f.height = props[kCGImagePropertyPixelHeight] as? Int ?? 0
            if let exif = props[kCGImagePropertyExifDictionary] as? [CFString: Any] {
                f.shutter = exif[kCGImagePropertyExifExposureTime] as? Double
                f.aperture = exif[kCGImagePropertyExifFNumber] as? Double
                if let isos = exif[kCGImagePropertyExifISOSpeedRatings] as? [NSNumber], let v = isos.first {
                    f.iso = v.doubleValue
                }
                if let d = exif[kCGImagePropertyExifDateTimeOriginal] as? String {
                    f.date = parseDate(d, subsec: exif[kCGImagePropertyExifSubsecTimeOriginal] as? String)
                }
            }
        }
        let e = (path as NSString).pathExtension.lowercased()
        if coreExtensions.contains(e), f.width == 0 || f.shutter == nil || f.date == nil || f.iso == nil,
           case .success(let h) = ImageHeaderInfo.read(path: path) {
            if f.width == 0 { f.width = h.width; f.height = h.height }
            if f.shutter == nil, h.exposure > 0 { f.shutter = h.exposure }
            if f.iso == nil, h.iso > 0 { f.iso = h.iso }
            if f.date == nil, !h.dateObs.isEmpty { f.date = parseDate(h.dateObs, subsec: nil) }
        }
        return f
    }
}

/// results of the brightness measurement, collected from several threads
private final class AnalysisState {
    private let lock = NSLock()
    private var done = 0
    private var failed = 0
    private var results: [String: Double] = [:]
    private var grids: [String: String] = [:]

    /// (frames done, the results so far every 16 frames)
    func add(_ name: String, _ v: Double?, _ grid: String?) -> (Int, ([String: Double], [String: String])?) {
        lock.lock()
        defer { lock.unlock() }
        done += 1
        if let v { results[name] = v } else { failed += 1 }
        if let grid { grids[name] = grid }
        return (done, done % 16 == 0 ? (results, grids) : nil)
    }

    func finish() -> ([String: Double], [String: String], Int) {
        lock.lock()
        defer { lock.unlock() }
        return (results, grids, failed)
    }

    // the whole-photo measurements of the adjustments, measured on the same small development
    private var adaptive: [String: TLAdaptive] = [:]
    func addAdaptive(_ name: String, _ a: TLAdaptive) {
        lock.lock()
        adaptive[name] = a
        lock.unlock()
    }
    func adaptiveResults() -> [String: TLAdaptive] {
        lock.lock()
        defer { lock.unlock() }
        return adaptive
    }
}

/// which adjustments measure every photo, and how many photos have usable measurements
struct TLAdaptiveSummary: Equatable {
    var steps: [String] = []          // names of the steps that measure the whole photo
    var unsmoothable: [String] = []   // … whose measurement cannot be smoothed
    var stepKeys: Set<String> = []    // TLStep.key of those steps
    var unsmoothableKeys: Set<String> = []
    var valid = 0                     // photos with usable measurements
    var total = 0
}

/// the latest request (set on the main thread, read by the background work)
private final class LatestRequest {
    private let lock = NSLock()
    private var current = -1
    var value: Int {
        get { lock.lock(); defer { lock.unlock() }; return current }
        set { lock.lock(); current = newValue; lock.unlock() }
    }
}

// MARK: - model

final class TimelapseModel: ObservableObject, CropHost, GroundHost {
    @Published var project = TLProject.standard() { didSet { projectChanged(from: oldValue) } }
    @Published private(set) var frames: [TLFrame] = []
    @Published var selection: Int? = nil { didSet { if selection != oldValue { selectionChanged() } } }
    /// the corrections as applied (preview, video preview and export use these)
    @Published private(set) var brightness = TLBrightness()
    /// the calculation with the current settings (applied with the 適用 buttons)
    @Published private(set) var pending = TLBrightness()
    @Published private(set) var transitionDirty = false
    @Published private(set) var deflickerDirty = false
    @Published var framing = false {
        didSet {
            guard framing != oldValue else { return }
            if framing { groundEditing = false }
            schedulePreview(0)
        }
    }
    /// tracing the ridge (地上マスク): the whole photo with the ground tool
    @Published var groundEditing = false {
        didSet {
            guard groundEditing != oldValue else { return }
            if groundEditing { framing = false }
            schedulePreview(0)
        }
    }
    /// the whole photo is shown (framing or tracing the ridge)
    var wholePhoto: Bool { framing || groundEditing }
    @Published private(set) var preview = ViewerContent(id: 0, imageSize: .zero, after: nil, before: nil, overlay: nil)
    @Published private(set) var previewBusy = false
    @Published private(set) var previewMessage = ""
    @Published private(set) var analyzing = false
    @Published private(set) var rendering = false
    @Published var progress: Double = 0 {
        didSet {
            let now = Date()
            if watchTimer != nil { pace = max(now.timeIntervalSince(lastAdvance), pace * 0.9) }
            lastAdvance = now
            stallCause = nil
            if !stallNote.isEmpty { stallNote = "" }
        }
    }
    @Published var status = "" { didSet { OpLog.status(L("タイムラプス"), status) } }
    /// a long job that does not move on: where its frames are (file, stage)
    @Published private(set) var stallNote = "" { didSet { logStall() } }
    private var lastStallLog: (head: String, at: Date)?
    private var lastAdvance = Date()
    /// about the longest time between two steps of the progress lately (s; 0: none yet): a slow job is not a stopped one
    private var pace = 0.0
    /// the longest work on one photo since the progress moved. (What the photos do at the moment of the warning is
    /// often not the reason: after a read of 20 s the next photos had been read for 0 s, and were blamed)
    private var stallCause: TLActivity?
    /// the hottest this device was during the job (iPhone / iPad: a hot one works slower)
    private var hottest = ProcessInfo.ThermalState.nominal
    private var watchTimer: Timer?
    /// the measurement in progress (中止 ends it at once; frames still in work are left behind)
    private var analysis: (token: CancelToken, state: AnalysisState)?
    @Published var buildingPreview = false
    /// time of the last export (where the time went)
    @Published var lastExportReport = ""
    /// after an export: iPhone / iPad offer the video (the share sheet: 「ビデオを保存」 into Photos …); nil: the Mac shows it in the Finder
    private var exportFinish: (() -> Void)?
    /// the same with the computer and what was exported (報告をコピー; also in the operation log)
    private(set) var lastExportLog = ""
    /// GPU (Metal) on / off, and what the core says about it (device, self test)
    @Published var useGPU = ComponentCatalog.gpuPreference {
        didSet {
            UserDefaults.standard.set(useGPU, forKey: "AstroStudio.gpu")
            OpLog.write(L("タイムラプス"), L("GPU（Metal）で処理する: ") + (useGPU ? L("オン") : L("オフ")))
            ComponentCatalog.setGPUEnabled(useGPU)
            refreshGPUStatus()
            base = nil   // the preview is developed again
            selectionChanged()
        }
    }
    @Published private(set) var gpuStatus = ""
    @Published private(set) var gpuActive = false

    /// the self test runs on the first use (compiling the GPU program): off the main thread
    func refreshGPUStatus() {
        DispatchQueue.global(qos: .utility).async {
            let active = ComponentCatalog.gpuEnabled
            let text = ComponentCatalog.gpuStatus
            DispatchQueue.main.async {
                self.gpuActive = active
                self.gpuStatus = text
                OpLog.write(L("タイムラプス"), "GPU: " + (active ? L("使う") : L("使わない")) + "  " + text)
            }
        }
    }
    /// 調整前と調整後の比較 (the selected photo)
    @Published var compare: CompareMode = .after
    /// histograms of the input of the tone curves, by the key of the step (behind the curve: they stay while the
    /// curve is changed)
    @Published private(set) var curveHistograms: [String: [[UInt32]]] = [:]
    /// what each of them was made of
    private var curveInputs: [String: String] = [:]
    /// the table of the photos shows the keyframes only
    @Published var keyframesOnly = false
    var listedFrames: [TLFrame] {
        keyframesOnly ? frames.filter { project.keyframeIndex(at: $0.id) != nil } : frames
    }
    /// histogram panel of the photo preview (after / before)
    @Published private(set) var afterHistogram: HistogramData?
    @Published private(set) var beforeHistogram: HistogramData?
    @Published private(set) var projectPath: String? = nil
    @Published var showRenderSheet = false
    @Published var showKeyframeWizard = false
    @Published var showCopySheet = false
    /// processes folded in the settings (kept while other parts of the screen are shown)
    @Published var foldedSteps = Set<UUID>()
    /// the copy sheet starts with only this process chosen (nil: all)
    var copyOnlyStep: String?

    let controller = ViewerController()
    let trailsMask = MaskDrawModel()
    let player = TLVideoPreview()
    var previewToken: CancelToken?
    private(set) lazy var cropTool = CropTool(model: self)
    private(set) lazy var groundTool = GroundTool(model: self)
    var cropBaseSize: CGSize?

    private let previewQueue = DispatchQueue(label: "AstroStudio.timelapse.preview", qos: .userInitiated)
    private var base: (index: Int, image: AstroImage)?
    private var baseLoading: Int?
    private let latestBase = LatestRequest()
    private var previewGeneration = 0
    private var previewWork: DispatchWorkItem?
    private var contentID = 0
    private var token: CancelToken?
    private var lastPreviewImage: AstroImage?
    private var before: (key: String, image: CGImage?, histogram: HistogramData?)?
    private var gridCache: [String: (text: String, values: [Double])] = [:]

    init() {
        trailsMask.load(json: ComponentCatalog.json(MaskDrawModel.skyDefaults))
        ComponentCatalog.setGPUEnabled(useGPU)
        refreshGPUStatus()
    }

    var hasFrames: Bool { !frames.isEmpty }
    var busy: Bool { analyzing || rendering || buildingPreview || measuringAdaptive }
    /// the whole-photo measurements of the adjustments are being measured (調整のちらつき防止)
    @Published private(set) var measuringAdaptive = false
    @Published private(set) var adaptiveSummary = TLAdaptiveSummary()
    private var adaptiveSummaryWork: DispatchWorkItem?

    // MARK: folder

    func chooseFolder() {
        // iPhone / iPad: a folder in the Files app (a card reader too), or photos chosen in the Photos library
        FilePanel.openFolder(message: L("タイムラプスの写真が入ったフォルダを選んでください（RAW・JPEG・TIFF・FITS など）"),
                             photos: true) { [weak self] url in
            self?.openFolder(url.path)
        }
    }

    func openFolder(_ folder: String, keepProject: Bool = false) {
        OpLog.write(L("タイムラプス"), L("フォルダを開く: %@", folder) + (keepProject ? L("（設定はそのまま）") : ""))
        let fm = FileManager.default
        guard let names = try? fm.contentsOfDirectory(atPath: folder) else {
            status = L("フォルダを読めません: ") + folder
            return
        }
        let files = names.filter { !$0.hasPrefix(".") && TLSource.isSupported($0) }
            .sorted { $0.localizedStandardCompare($1) == .orderedAscending }
            .map { (folder as NSString).appendingPathComponent($0) }
        guard !files.isEmpty else {
            status = L("このフォルダには読み込める画像がありません")
            return
        }
        // the most common format only (RAW + JPEG pairs: the RAW files)
        var byExt: [String: Int] = [:]
        for f in files { byExt[(f as NSString).pathExtension.lowercased(), default: 0] += 1 }
        let raw = byExt.keys.filter { TLSource.coreExtensions.contains($0) && !["tif", "tiff", "fits", "fit", "fts"].contains($0) }
        let pick = raw.max { byExt[$0]! < byExt[$1]! } ?? byExt.max { $0.value < $1.value }!.key
        let list = files.filter { ($0 as NSString).pathExtension.lowercased() == pick }
        if !keepProject {
            var p = TLProject.standard()
            p.output = project.output
            p.output.crop = [:]
            p.output.startFrame = 1
            p.output.endFrame = 0
            p.develop = project.develop
            project = p
            cropBaseSize = nil
        }
        project.folder = folder
        status = L("撮影データを読み込み中…")
        base = nil
        DispatchQueue.global(qos: .userInitiated).async {
            var read = [TLFrame](repeating: TLFrame(id: 0, path: ""), count: list.count)
            read.withUnsafeMutableBufferPointer { p in
                let buf = p
                DispatchQueue.concurrentPerform(iterations: list.count) { i in buf[i] = TLSource.frame(index: i, path: list[i]) }
            }
            let out = read
            DispatchQueue.main.async {
                self.frames = out
                self.status = L("%@ 枚（%@）", out.count, pick.uppercased())
                // the frame of the video follows its ratio
                if !keepProject || self.project.output.crop["aspect"] != self.outputAspectKey {
                    self.cropBaseSize = nil
                    self.setCropAspect(self.outputAspectKey)
                }
                self.updateBrightness()
                self.selection = 0
                self.selectionChanged()
            }
        }
    }

    // MARK: project file (.astrotl)

    func saveProject(saveAs: Bool = false) {
        OpLog.write(L("タイムラプス"), saveAs ? L("プロジェクトを別名で保存") : L("プロジェクトを保存"))
        var path = projectPath
        var finish: (() -> Void)?
        if path == nil || saveAs {
            let name = ((project.folder as NSString).lastPathComponent.isEmpty
                        ? "timelapse" : (project.folder as NSString).lastPathComponent) + ".astrotl"
            guard let target = FilePanel.save(name: name, types: [UTType(filenameExtension: "astrotl") ?? .json],
                                              message: L("プロジェクトを保存")) else { return }
            path = target.url.path
            finish = target.finish
        }
        guard let path else { return }
        do {
            let enc = JSONEncoder()
            enc.outputFormatting = [.prettyPrinted, .sortedKeys]
            var p = project
            p.trails.mask = trailsMask.json
            try enc.encode(p).write(to: URL(fileURLWithPath: path))
            projectPath = path
            status = L("保存しました: ") + (path as NSString).lastPathComponent
            finish?()
        } catch {
            status = L("保存できません: ") + error.localizedDescription
        }
    }

    func openProject() {
        OpLog.write(L("タイムラプス"), L("プロジェクトを開く…"))
        FilePanel.open(message: L("プロジェクトを開く"), types: [UTType(filenameExtension: "astrotl") ?? .json, .json]) { [weak self] urls in
            if let url = urls.first { self?.openProject(url) }
        }
    }

    func openProject(_ url: URL) {
        do {
            let p = try JSONDecoder().decode(TLProject.self, from: Data(contentsOf: url))
            project = p
            if !p.trails.mask.isEmpty { trailsMask.load(json: p.trails.mask) }
            projectPath = url.path
            cropBaseSize = nil
            openFolder(p.folder, keepProject: true)
        } catch {
            status = L("開けません: ") + error.localizedDescription
        }
    }

    // MARK: changes

    private func projectChanged(from old: TLProject) {
        if old.output != project.output {
            OpLog.change(L("タイムラプス"), key: "output", L("出力の設定: ") + OpLog.differences(old.output, project.output))
        }
        if old.develop != project.develop {
            base = nil
            selectionChanged()
        }
        if old.deflicker != project.deflicker || old.measured != project.measured || old.measuredGrid != project.measuredGrid
            || old.visual != project.visual || old.applied != project.applied || old.steps != project.steps || old.base != project.base
            || old.keyframes != project.keyframes || old.interpolation != project.interpolation {
            updateBrightness()
        }
        if old.ground != project.ground { groundTool.redraw?() }
        if !player.isEmpty { player.stale = lookSignature() != player.signature }
        refreshAdaptiveSummary()
        if old.steps != project.steps || old.base != project.base || old.keyframes != project.keyframes
            || old.interpolation != project.interpolation || old.adaptive != project.adaptive
            || old.deflicker.smoothAdjust != project.deflicker.smoothAdjust || old.deflicker.smoothWindow != project.deflicker.smoothWindow
            || old.output.crop != project.output.crop || old.ground != project.ground
            || old.output.aspect != project.output.aspect || old.output.resolution != project.output.resolution
            || old.output.customWidth != project.output.customWidth || old.output.customHeight != project.output.customHeight {
            schedulePreview(0.08)
        }
        if old.output.aspect != project.output.aspect || old.output.resolution != project.output.resolution
            || old.output.customWidth != project.output.customWidth || old.output.customHeight != project.output.customHeight {
            let key = outputAspectKey
            if value("aspect") != key { setCropAspect(key) }
        }
    }

    private func updateBrightness() {
        var grids: [[Double]?] = []
        if project.deflicker.division > 1 {
            grids = frames.map { f -> [Double]? in
                guard let text = project.measuredGrid[f.name] else { return nil }
                if let c = gridCache[f.name], c.text == text { return c.values }
                guard let v = TLGrid.decode(text) else { return nil }
                gridCache[f.name] = (text, v)
                return v
            }
        }
        let input = TLBrightness.Input(frames: frames, measured: frames.map { project.measured[$0.name] }, grids: grids,
                                       visual: frames.map { project.visual[$0.name] },
                                       exposure: project.recipeExposure(frames: frames.count),
                                       keyframes: project.keyframes.map(\.frame), interpolation: project.interpolation,
                                       settings: project.deflicker)
        let p = TLBrightness.compute(input)
        let e = TLBrightness.applying(project.applied, to: p, frames: frames)
        pending = p
        brightness = e
        transitionDirty = TLBrightness.difference(p.transition, e.transition) > 0.01
        deflickerDirty = TLBrightness.deflickerDiffers(p, e)
        if !player.isEmpty { player.stale = lookSignature() != player.signature }
        schedulePreview(0.05)
        refreshAdaptiveSummary()  // (the exposure offsets decide which measurements are still usable)
    }

    // MARK: applying Auto Transition / deflicker

    /// Auto Transition (and 明るさの変化を抑える) of the current calculation is applied to the photos
    func applyTransition() {
        OpLog.write(L("タイムラプス"), L("Auto Transition を適用"))
        var a = project.applied
        a.transition = [:]
        for (i, f) in frames.enumerated() where i < pending.transition.count && abs(pending.transition[i]) > 1e-5 {
            a.transition[f.name] = pending.transition[i]
        }
        a.transitionDate = Date()
        project.applied = a
        status = a.transition.isEmpty ? L("Auto Transition の補正はありません（キーフレーム・設定を確認してください）")
            : L("Auto Transition を適用しました（%@ 枚）— 写真のプレビューに反映。書き出しに使われます。動画プレビューは作り直すと反映", a.transition.count)
    }

    func clearTransition() {
        OpLog.write(L("タイムラプス"), L("Auto Transition を解除"))
        var a = project.applied
        a.transition = [:]
        a.transitionDate = nil
        project.applied = a
        status = L("Auto Transition の適用を解除しました")
    }

    /// deflicker (whole photo, areas, visual) of the current calculation is applied to the photos
    func applyDeflicker() {
        OpLog.write(L("タイムラプス"), L("デフリッカーを適用"))
        var a = project.applied
        a.deflicker = [:]
        a.visual = [:]
        a.areas = [:]
        a.areaDivision = pending.areas.isEmpty ? 1 : pending.areaDivision
        for (i, f) in frames.enumerated() {
            if i < pending.deflicker.count, abs(pending.deflicker[i]) > 1e-5 { a.deflicker[f.name] = pending.deflicker[i] }
            if i < pending.visual.count, abs(pending.visual[i]) > 1e-5 { a.visual[f.name] = pending.visual[i] }
            if a.areaDivision > 1, i < pending.areas.count, pending.areas[i].contains(where: { abs($0) > 1e-4 }) {
                a.areas[f.name] = TLGrid.encode(pending.areas[i])
            }
        }
        a.deflickerDate = Date()
        project.applied = a
        let parts = [a.deflicker.isEmpty ? nil : L("画面全体"), a.areas.isEmpty ? nil : L("%@×%@ 区画", a.areaDivision, a.areaDivision),
                     a.visual.isEmpty ? nil : L("見た目")].compactMap { $0 }
        status = parts.isEmpty ? L("デフリッカーの補正はありません（明るさの測定・設定を確認してください）")
            : L("デフリッカーを適用しました（") + parts.joined(separator: L("・")) + L("）— 写真のプレビューに反映。書き出しに使われます。動画プレビューは作り直すと反映")
    }

    func clearDeflicker() {
        OpLog.write(L("タイムラプス"), L("デフリッカーを解除"))
        var a = project.applied
        a.deflicker = [:]
        a.visual = [:]
        a.areas = [:]
        a.areaDivision = 1
        a.deflickerDate = nil
        project.applied = a
        status = L("デフリッカーの適用を解除しました")
    }

    /// the settings that change the video (for "the preview is old")
    func lookSignature() -> String {
        project.lookSignature + brightness.offset.map { String(format: "%.3f", $0) }.joined(separator: ",")
            + "\(brightness.areaDivision)" + String(brightness.areas.count) + "|adaptive \(project.adaptive.count)"
    }

    /// everything needed to render the frames (a snapshot, used on other threads)
    func renderPlan() -> TLRenderPlan {
        var p = project
        p.trails.mask = trailsMask.json
        return TLRenderPlan(project: p, frames: frames, brightness: brightness, crop: cropParams, videoSize: videoSize)
    }

    func offset(_ i: Int) -> Double { i < brightness.offset.count ? brightness.offset[i] : 0 }

    // MARK: the ground (地上マスク) — GroundHost

    /// the ridge in fractions of the photo (by x)
    var groundPoints: [CGPoint] {
        get { project.ground.compactMap { $0.count >= 2 ? CGPoint(x: $0[0], y: $0[1]) : nil } }
        set {
            let pts = newValue.sorted { $0.x < $1.x }.map { [Double(min(1, max(0, $0.x))), Double(min(1, max(0, $0.y)))] }
            if pts != project.ground { project.ground = pts }
        }
    }

    func clearGround() {
        OpLog.write(L("タイムラプス"), L("地上マスクを消す"))
        project.ground = []
    }

    // MARK: crop (video framing) — CropHost

    func value(_ key: String) -> String {
        if let v = project.output.crop[key] { return v }
        switch key {
        case "cx", "cy": return "0.5"
        case "w", "h": return "1"
        case "angle": return "0"
        case "inside": return "1"
        case "aspect": return "free"
        default: return ""
        }
    }

    func setValues(_ values: [String: String]) {
        OpLog.change(L("タイムラプス"), key: "values." + values.keys.sorted().joined(separator: ","), L("値: ") + values.sorted { $0.key < $1.key }.map { "\($0.key)=\($0.value)" }.joined(separator: " "))
        var c = project.output.crop
        for (k, v) in values { c[k] = v }
        project.output.crop = c
        cropTool.redraw?()
    }

    /// the photo in the preview pixels (what the crop tool edits)
    var cropFrameSize: CGSize {
        if let b = base?.image { return b.pixelSize }
        if let f = frames.first, f.width > 0 { return CGSize(width: f.width, height: f.height) }
        return CGSize(width: 1500, height: 1000)
    }

    /// size of the photos (pixels)
    var photoSize: CGSize {
        if let f = frames.first, f.width > 0 { return CGSize(width: f.width, height: f.height) }
        return cropFrameSize
    }

    /// ratio of the video as "w:h" (the crop follows it)
    var outputAspectKey: String {
        let o = project.output
        if o.resolution == "custom" { return "\(max(16, o.customWidth)):\(max(16, o.customHeight))" }
        if o.aspect == "original" {
            let z = photoSize
            return "\(Int(z.width)):\(Int(z.height))"
        }
        return o.aspect
    }

    /// pixels of the video
    var videoSize: CGSize {
        let z = photoSize, w = Double(value("w")) ?? 1, h = Double(value("h")) ?? 1
        return TLVideo.size(project.output, photo: z, cropSize: CGSize(width: z.width * w, height: z.height * h))
    }

    var cropParams: [String: String] {
        var c: [String: String] = [:]
        for k in ["cx", "cy", "w", "h", "angle"] { c[k] = value(k) }
        c["inside"] = "1"
        c["aspect"] = "free"
        return c
    }

    func resetCrop() {
        OpLog.write(L("タイムラプス"), L("切り抜きを戻す"))
        project.output.crop = [:]
        cropBaseSize = nil
        setCropAspect(outputAspectKey)
    }

    // MARK: selection and preview

    private func selectionChanged() {
        guard let i = selection, i < frames.count else { return }
        if base?.index == i { schedulePreview(0); return }
        loadBase(i)
    }

    private func loadBase(_ i: Int) {
        guard baseLoading != i else { return }
        baseLoading = i
        previewBusy = true
        let path = frames[i].path
        let options = developOptions(["maxDim": 1800, "linear": true])
        let latest = latestBase
        latest.value = i
        previewQueue.async {
            // moved on to another frame meanwhile (dragging over the graph): skip this one
            guard latest.value == i else {
                DispatchQueue.main.async { if self.baseLoading == i { self.baseLoading = nil } }
                return
            }
            var img: AstroImage?
            var msg = ""
            do {
                let src = try TLSource.load(path)
                img = try AstroImage.timelapseRender(path: src.path, input: src.image, stepsJSON: "[]", optionsJSON: options)
            } catch {
                msg = error.localizedDescription
            }
            DispatchQueue.main.async {
                if self.baseLoading == i { self.baseLoading = nil }
                guard self.selection == i else { return }
                if let img {
                    let firstSize = self.base == nil
                    self.base = (i, img)
                    if firstSize { self.cropTool.redraw?() }
                    self.renderPreview()
                } else {
                    self.previewBusy = false
                    self.previewMessage = msg
                }
            }
        }
    }

    func developOptions(_ extra: [String: Any] = [:]) -> String {
        var o: [String: Any] = ["debayer": project.develop.debayer, "wb": project.develop.wb, "matrix": project.develop.matrix,
                                "highlights": project.develop.highlights, "fast": project.develop.fast]
        for (k, v) in extra { o[k] = v }
        guard let data = try? JSONSerialization.data(withJSONObject: o), let s = String(data: data, encoding: .utf8) else { return "{}" }
        return s
    }

    func schedulePreview(_ delay: Double) {
        previewWork?.cancel()
        let w = DispatchWorkItem { [weak self] in self?.renderPreview() }
        previewWork = w
        DispatchQueue.main.asyncAfter(deadline: .now() + delay, execute: w)
    }

    private func renderPreview() {
        guard let i = selection, let b = base, b.index == i else { return }
        let steps = project.stepsJSON(at: i)
        let framing = self.wholePhoto
        var width = 0, height = 0
        if !framing {
            let v = videoSize
            let f = min(1.0, 1600 / max(1, max(v.width, v.height)))
            width = max(2, Int((v.width * f).rounded()))
            height = max(2, Int((v.height * f).rounded()))
        }
        var plan = renderPlan()
        // the whole-photo measurements of the adjustments smoothed over the neighbouring photos (as in the video)
        if !framing, let m = TLAdaptiveMeasures.smoothed(plan, at: i) {
            plan.measures = Array(repeating: nil, count: frames.count)
            plan.measures[i] = m
        }
        var wholeOptions: [String: Any] = ["ev": offset(i)]
        for (k, v) in project.groundOptions { wholeOptions[k] = v }
        var after = TLRenderPlan.json(wholeOptions)
        var beforeOptions = "{}"
        if !framing {
            after = plan.options(i, width: width, height: height)
            beforeOptions = plan.options(i, width: width, height: height, corrected: false)
        } else if let g = brightness.areaGrid(i) {
            var o: [String: Any] = ["ev": offset(i), "grid": ["cols": brightness.areaDivision, "rows": brightness.areaDivision,
                                                             "values": g] as [String: Any]]
            for (k, v) in project.groundOptions { o[k] = v }
            after = TLRenderPlan.json(o)
        }
        // 調整前 (developed only) changes only with the photo, the framing and the development
        let beforeKey = "\(i)|\(framing)|\(beforeOptions)"
        let cachedBefore = before?.key == beforeKey ? before?.image : nil
        let cachedBeforeHist = before?.key == beforeKey ? before?.histogram : nil
        let needBefore = before?.key != beforeKey
        // the input of the tone curves: the steps before each (kept while those do not change)
        var inputOptions = (try? JSONSerialization.jsonObject(with: Data(after.utf8))) as? [String: Any] ?? [:]
        inputOptions["linear"] = true  // (as the curve gets it)
        let inputText = TLRenderPlan.json(inputOptions)
        let source = ObjectIdentifier(b.image).hashValue
        let wantedInputs: [(key: String, steps: String, made: String)] = project.steps.enumerated().compactMap { k, s in
            guard descriptor(s)?.params.contains(where: { $0.type == .curve }) == true else { return nil }
            let before = project.stepsJSON(at: i, count: k)
            let made = "\(source)|\(before)|\(inputText)"
            return curveInputs[s.key] == made ? nil : (key: s.key, steps: before, made: made)
        }
        previewGeneration += 1
        let gen = previewGeneration
        previewBusy = true
        previewQueue.async {
            var img: AstroImage?
            var cg: CGImage?
            var beforeCG = cachedBefore
            var beforeHist = cachedBeforeHist
            var inputs: [String: [[UInt32]]] = [:]
            var hist4: HistogramData?
            var msg = ""
            do {
                img = try AstroImage.timelapseRender(path: nil, input: b.image, stepsJSON: steps, optionsJSON: after)
                cg = img?.displayCGImage()
                hist4 = img?.histogram4(bins: 256)
                if needBefore {
                    let bi = try AstroImage.timelapseRender(path: nil, input: b.image, stepsJSON: "[]", optionsJSON: beforeOptions)
                    beforeCG = bi.displayCGImage()
                    beforeHist = bi.histogram4(bins: 256)
                }
            } catch {
                msg = error.localizedDescription
            }
            for w in wantedInputs {
                if let input = try? AstroImage.timelapseRender(path: nil, input: b.image, stepsJSON: w.steps, optionsJSON: inputText) {
                    inputs[w.key] = input.histogram(bins: 256)
                }
            }
            let madeInputs = inputs
            let beforeImage = beforeCG
            let beforeHistogram = beforeHist
            let afterHistogram = hist4
            DispatchQueue.main.async {
                guard gen == self.previewGeneration else { return }
                self.previewBusy = false
                self.previewMessage = msg
                guard let img else { return }
                self.before = (beforeKey, beforeImage, beforeHistogram)
                self.afterHistogram = afterHistogram
                self.beforeHistogram = beforeHistogram
                self.contentID += 1
                self.preview = ViewerContent(id: self.contentID, imageSize: img.pixelSize, after: cg, before: beforeImage, overlay: nil)
                for w in wantedInputs {
                    if let h = madeInputs[w.key] {
                        self.curveHistograms[w.key] = h
                        self.curveInputs[w.key] = w.made
                    }
                }
                self.lastPreviewImage = img
                if !framing { self.trailsMask.showImage(img, picture: cg) }
            }
        }
    }

    // MARK: recipe

    func descriptor(_ step: TLStep) -> ComponentDescriptor? { ComponentCatalog.find(step.componentId) }

    /// value of a parameter at the selected frame (keyframes interpolated)
    func paramValue(_ step: TLStep, _ key: String) -> String {
        let f = selection ?? 0
        if let k = project.keyframeIndex(at: f), let v = project.keyframes[k].params[step.key]?[key] { return v }
        return project.params(at: f)[step.key]?[key] ?? ""
    }

    /// editing at the selected frame: without keyframes the whole sequence, otherwise the keyframe
    /// of this frame (made when it is not one yet)
    func setParam(_ step: TLStep, _ key: String, _ value: String) {
        OpLog.change(L("タイムラプス"), key: "param.\(step.key).\(key)", L("調整: %@  %@ = %@", stepName(step), key, OpLog.short(value)))
        let f = selection ?? 0
        if project.keyframes.isEmpty {
            project.base[step.key, default: [:]][key] = value
            return
        }
        let k = project.keyframeIndex(at: f) ?? addKeyframe(at: f)
        project.keyframes[k].params[step.key, default: [:]][key] = value
    }

    func binding(_ step: TLStep, _ key: String) -> Binding<String> {
        Binding(get: { self.paramValue(step, key) }, set: { self.setParam(step, key, $0) })
    }

    var editingKeyframe: Bool {
        guard let f = selection else { return false }
        return project.keyframeIndex(at: f) != nil
    }

    func addStep(_ id: String) {
        OpLog.write(L("タイムラプス"), L("調整を追加: ") + (ComponentCatalog.find(id)?.name ?? id))
        project.steps.append(TLStep(componentId: id))
    }

    func removeStep(_ step: TLStep) {
        OpLog.write(L("タイムラプス"), L("調整を削除: ") + stepName(step))
        project.steps.removeAll { $0.id == step.id }
        project.base[step.key] = nil
        for k in project.keyframes.indices { project.keyframes[k].params[step.key] = nil }
    }

    func moveSteps(from: IndexSet, to: Int) {
        OpLog.write(L("タイムラプス"), L("調整の順番を変更"))
        project.steps.move(fromOffsets: from, toOffset: to)
    }

    func resetStep(_ step: TLStep) {
        OpLog.write(L("タイムラプス"), L("調整を初期値に: ") + stepName(step))
        let f = selection ?? 0
        if project.keyframes.isEmpty {
            project.base[step.key] = nil
        } else if let k = project.keyframeIndex(at: f) {
            var p: [String: String] = [:]
            for spec in descriptor(step)?.params ?? [] { p[spec.key] = project.base[step.key]?[spec.key] ?? spec.defaultValue }
            project.keyframes[k].params[step.key] = p
        }
    }

    // MARK: keyframes

    /// a keyframe at a frame with the parameters it has now
    @discardableResult
    func addKeyframe(at frame: Int) -> Int {
        OpLog.write(L("タイムラプス"), L("キーフレームを追加: 写真 %@", frame + 1))
        if let k = project.keyframeIndex(at: frame) { return k }
        let p = project.params(at: frame)
        project.keyframes.append(TLKeyframe(frame: frame, params: p))
        project.keyframes.sort { $0.frame < $1.frame }
        return project.keyframeIndex(at: frame) ?? 0
    }

    func toggleKeyframe(_ frame: Int) {
        OpLog.write(L("タイムラプス"), L("キーフレームの切り替え: 写真 %@", frame + 1))
        if let k = project.keyframeIndex(at: frame) {
            removeKeyframe(k)
        } else {
            addKeyframe(at: frame)
        }
    }

    func removeKeyframe(_ k: Int) {
        OpLog.write(L("タイムラプス"), L("キーフレームを削除"))
        guard project.keyframes.indices.contains(k) else { return }
        if project.keyframes.count == 1 {
            // the last one: its values stay for the whole sequence
            project.base = project.keyframes[0].params
        }
        project.keyframes.remove(at: k)
    }

    // MARK: copying adjustments between keyframes

    /// an item to copy: "step id/parameter"
    static func copyItem(_ step: TLStep, _ key: String) -> String { step.key + "/" + key }

    /// the values at a frame: the keyframe's own values, or the interpolated ones
    func sourceParams(_ frame: Int) -> [String: [String: String]] {
        var p = project.params(at: frame)
        if let k = project.keyframeIndex(at: frame) {
            for (s, values) in project.keyframes[k].params {
                for (key, v) in values { p[s, default: [:]][key] = v }
            }
        }
        return p
    }

    /// keyframes the adjustments can be copied to (all but the source)
    func copyTargets(from frame: Int) -> [TLKeyframe] {
        project.sortedKeyframes.filter { $0.frame != frame }
    }

    /// Copies the chosen values of a frame to the chosen keyframes (one step of undo)
    func copyAdjustments(from frame: Int, items: Set<String>, to targets: Set<Int>, undo: UndoManager?) {
        OpLog.write(L("タイムラプス"), L("調整をコピー: 写真 %@ → %@ 個のキーフレーム（%@ 項目）", frame + 1, targets.count, items.count))
        let src = sourceParams(frame)
        let old = project.keyframes
        var keys = project.keyframes
        var changed = 0
        for k in keys.indices where targets.contains(keys[k].frame) && keys[k].frame != frame {
            for item in items {
                let parts = item.split(separator: "/", maxSplits: 1).map(String.init)
                guard parts.count == 2, let v = src[parts[0]]?[parts[1]] else { continue }
                keys[k].params[parts[0], default: [:]][parts[1]] = v
            }
            changed += 1
        }
        guard changed > 0 else { return }
        project.keyframes = keys
        registerKeyframeUndo(old, undo: undo, name: L("キーフレームへのコピー"))
        status = L("フレーム %@ の調整（%@ 項目）を %@ 個のキーフレームにコピーしました", frame + 1, items.count, changed)
    }

    /// one process (all its values) of the selected frame to every other keyframe
    func copyStepToAllKeyframes(_ step: TLStep, undo: UndoManager?) {
        OpLog.write(L("タイムラプス"), L("すべてのキーフレームにコピー: ") + stepName(step))
        guard let f = selection, let d = descriptor(step) else { return }
        let items = Set(d.params.map { TimelapseModel.copyItem(step, $0.key) })
        copyAdjustments(from: f, items: items, to: Set(copyTargets(from: f).map(\.frame)), undo: undo)
    }

    private func registerKeyframeUndo(_ old: [TLKeyframe], undo: UndoManager?, name: String) {
        guard let undo else { return }
        undo.registerUndo(withTarget: self) { m in
            let now = m.project.keyframes
            m.project.keyframes = old
            m.registerKeyframeUndo(now, undo: undo, name: name)  // redo
        }
        undo.setActionName(name)
    }

    func removeAllKeyframes() {
        OpLog.write(L("タイムラプス"), L("キーフレームをすべて削除"))
        if let f = project.sortedKeyframes.first { project.base = f.params }
        project.keyframes = []
    }

    /// keyframe wizard: evenly spaced, or at equal changes of brightness
    func makeKeyframes(count: Int, byBrightness: Bool) {
        OpLog.write(L("タイムラプス"), L("キーフレームを作る: %@ 個", count) + (byBrightness ? L("（明るさで）") : ""))
        let n = frames.count
        guard n > 0 else { return }
        let c = max(2, min(count, n))
        var at: [Int] = []
        if byBrightness, brightness.measured.compactMap({ $0 }).count >= 2 {
            // cumulative change of brightness (after Holy Grail): keyframes where it changes most
            var cum = [Double](repeating: 0, count: n)
            var prev: Double?
            for i in 0..<n {
                let v = brightness.measured[i].map { $0 + brightness.holyGrail[i] }
                cum[i] = (i > 0 ? cum[i - 1] : 0) + ((v != nil && prev != nil) ? abs(v! - prev!) : 0)
                if v != nil { prev = v }
            }
            let total = max(1e-9, cum[n - 1])
            for k in 0..<c {
                let goal = total * Double(k) / Double(c - 1)
                at.append(cum.firstIndex { $0 >= goal - 1e-9 } ?? n - 1)
            }
        } else {
            for k in 0..<c { at.append(Int((Double(k) * Double(n - 1) / Double(c - 1)).rounded())) }
        }
        let keep = project.keyframes
        let values = Dictionary(uniqueKeysWithValues: Set(at).map { ($0, project.params(at: $0)) })
        project.keyframes = Set(at).sorted().map { f in
            keep.first { $0.frame == f } ?? TLKeyframe(frame: f, params: values[f] ?? [:])
        }
    }

    func selectKeyframe(next: Bool) {
        let cur = selection ?? 0
        let ks = project.sortedKeyframes.map(\.frame)
        if let f = next ? ks.first(where: { $0 > cur }) : ks.last(where: { $0 < cur }) { selection = f }
    }

    // MARK: brightness analysis (deflicker)

    func analyze(all: Bool) {
        OpLog.write(L("タイムラプス"), all ? L("明るさの測定: すべて測り直す") : L("明るさの測定: 未測定のフレーム"))
        guard !frames.isEmpty, !busy else { return }
        let jobs = frames.filter { all || project.measured[$0.name] == nil }
        guard !jobs.isEmpty else { updateBrightness(); return }
        let t = CancelToken()
        token = t
        let state = AnalysisState()
        analysis = (t, state)
        analyzing = true
        progress = 0
        status = L("明るさを測定中…")
        watchProgress()
        let options = developOptions(["maxDim": 480, "linear": true])
        let trim = project.deflicker.trim / 100
        // the adjustments that measure the whole photo: measured on the same small development (no second reading)
        let plan = renderPlan()
        let measureAdjust = project.deflicker.smoothAdjust && !TLAdaptiveMeasures.measuringSteps(project).isEmpty
        let shared = TLAdaptiveMeasures.shared(plan.project, crop: plan.crop)
        let total = jobs.count
        let photo = Double(max(1, frames.first.map { $0.width * $0.height } ?? 24_000_000))
        let concurrency = TLParallel.concurrency(perItemMB: photo * 12 / 1_048_576 + 20, light: true)
        DispatchQueue.global(qos: .userInitiated).async {
            let sem = DispatchSemaphore(value: concurrency)
            let group = DispatchGroup()
            for f in jobs {
                if t.isCancelled { break }
                sem.wait()
                if t.isCancelled { sem.signal(); break }
                group.enter()
                DispatchQueue.global(qos: .userInitiated).async {
                    defer { sem.signal(); group.leave() }
                    if t.isCancelled { return }
                    var v: Double?
                    var grid: String?
                    if let src = try? TLSource.load(f.path),
                       let img = try? AstroImage.timelapseRender(path: src.path, input: src.image, stepsJSON: "[]", optionsJSON: options) {
                        v = log2(max(1e-7, img.timelapseLuminance(trim: trim)))
                        grid = TLGrid.encode(img.timelapseLuminanceGrid(trim: trim, cols: TLGrid.size, rows: TLGrid.size)
                            .map { log2(max(1e-7, $0)) })
                        if measureAdjust, !t.isCancelled,
                           (try? AstroImage.timelapseRender(path: nil, input: img, stepsJSON: plan.project.stepsJSON(at: f.id),
                                                            optionsJSON: plan.options(f.id, width: 0, height: 0, measure: true))) != nil {
                            state.addAdaptive(f.name, TLAdaptive(sig: TLAdaptiveMeasures.signature(plan.project, shared: shared, at: f.id),
                                                                 ev: plan.offset(f.id), values: AstroImage.lastTimelapseMeasures().values))
                        }
                    }
                    if t.isCancelled { return }  // 中止 meanwhile: not used
                    let (d, snapshot) = state.add(f.name, v, grid)
                    DispatchQueue.main.async {
                        guard self.analysis?.token === t else { return }
                        self.progress = Double(d) / Double(total)
                        if let snapshot {
                            var p = self.project   // one change (the brightness is computed once)
                            for (k, v) in snapshot.0 { p.measured[k] = v }
                            for (k, g) in snapshot.1 { p.measuredGrid[k] = g }
                            self.project = p
                        }
                    }
                }
            }
            group.wait()
            DispatchQueue.main.async {
                guard self.analysis?.token === t else { return }  // already ended by 中止
                self.finishAnalysis(cancelled: t.isCancelled)
            }
        }
    }

    /// the measured frames into the project (also after 中止: what was measured stays)
    private func finishAnalysis(cancelled: Bool) {
        guard let a = analysis else { return }
        analysis = nil
        let (results, grids, failed) = a.state.finish()
        var p = project
        for (k, v) in results { p.measured[k] = v }
        for (k, g) in grids { p.measuredGrid[k] = g }
        for (k, e) in a.state.adaptiveResults() { p.adaptive[k] = e }
        project = p
        analyzing = false
        progress = 0
        stallNote = ""
        status = cancelled ? L("測定を中止しました（測り終えた %@ 枚の結果は残しています）", results.count)
            : (failed > 0 ? L("明るさを測定しました（%@ 枚は読めませんでした）", failed) : L("明るさを測定しました"))
                + L(" — Auto Transition・デフリッカーは「適用」ボタンで写真に反映されます")
        updateBrightness()
    }

    // MARK: 調整のちらつき防止 (whole-photo measurements of the adjustments, smoothed over the photos)

    /// which steps measure the whole photo, how many photos have usable measurements (in the background)
    func refreshAdaptiveSummary() {
        adaptiveSummaryWork?.cancel()
        let w = DispatchWorkItem { [weak self] in
            guard let self else { return }
            let plan = self.renderPlan()
            DispatchQueue.global(qos: .utility).async { [weak self] in
                let steps = TLAdaptiveMeasures.measuringSteps(plan.project)
                let first = plan.project.params(at: 0)
                var summary = TLAdaptiveSummary()
                for s in steps {
                    let name = ComponentCatalog.find(s.componentId)?.name ?? s.componentId
                    summary.steps.append(name)
                    summary.stepKeys.insert(s.key)
                    if TLAdaptiveMeasures.probe(s.componentId, params: first[s.key] ?? [:]).unsmoothable > 0 {
                        summary.unsmoothable.append(name)
                        summary.unsmoothableKeys.insert(s.key)
                    }
                }
                // (the photos measured: every n-th)
                let targets = TLAdaptiveMeasures.thinned(Array(plan.frames.indices), every: TLAdaptiveMeasures.interval(plan.project))
                let usable = steps.isEmpty ? [] : TLAdaptiveMeasures.usable(plan)
                summary.valid = steps.isEmpty ? 0 : targets.filter { $0 < usable.count && usable[$0] != nil }.count
                summary.total = targets.count
                DispatchQueue.main.async {
                    if let self, self.adaptiveSummary != summary { self.adaptiveSummary = summary }
                }
            }
        }
        adaptiveSummaryWork = w
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.4, execute: w)
    }

    /// measures the whole-photo measurements of the adjustments: every photo, or those without usable ones
    func measureAdaptive(all: Bool) {
        OpLog.write(L("タイムラプス"), all ? L("調整のちらつき防止: すべて測り直す") : L("調整のちらつき防止: 未測定の写真を測る"))
        guard hasFrames, !busy else { return }
        let plan = renderPlan()
        let photos = TLAdaptiveMeasures.thinned(Array(frames.indices), every: TLAdaptiveMeasures.interval(plan.project))
        let need = all ? photos : TLAdaptiveMeasures.missing(plan, photos: photos)
        guard !need.isEmpty else {
            status = L("調整のちらつき防止：すべての写真を測定済みです")
            return
        }
        let t = CancelToken()
        token = t
        measuringAdaptive = true
        progress = 0
        status = L("調整のちらつき防止の測定中…")
        watchProgress()
        let started = Date()
        DispatchQueue.global(qos: .userInitiated).async {
            var result: [String: TLAdaptive] = [:]
            var message: String?
            do {
                let r = try TLAdaptiveMeasures.measure(plan, photos: need, token: t) { d, n in
                    DispatchQueue.main.async {
                        self.progress = Double(d) / Double(n)
                        self.status = L("調整のちらつき防止の測定中… %@ / %@", d, n)
                    }
                }
                result = r.values
                if r.cancelled { message = L("測定を中止しました（測り終えた %@ 枚は残しています）", result.count) }
            } catch {
                message = L("測定できません: ") + error.localizedDescription
            }
            DispatchQueue.main.async {
                self.measuringAdaptive = false
                self.progress = 0
                self.stallNote = ""
                if !result.isEmpty {
                    var p = self.project
                    for (k, v) in result { p.adaptive[k] = v }
                    self.project = p
                }
                self.status = message ?? String(format: L("調整のちらつき防止：%d 枚を測りました（%.0f 秒）"), result.count,
                                                 Date().timeIntervalSince(started))
            }
        }
    }

    func cancel() {
        OpLog.write(L("タイムラプス"), L("中止") + (analyzing ? L("（明るさの測定）") : "") + (measuringAdaptive ? L("（調整のちらつき防止の測定）") : "") + (buildingPreview ? L("（動画プレビュー）") : "") + (rendering ? L("（書き出し）") : ""))
        token?.cancel()
        previewToken?.cancel()
        // frames still waiting for the disk or the GPU give up (the core); frames being read are left
        // behind (their results are not used): 中止 works also when a file does not come
        AstroImage.cancelWaitingFrames()
        if analysis != nil { finishAnalysis(cancelled: true) }
    }

    /// a stop into the log with all frames in progress (again when it changes, or after 30 s)
    private func logStall() {
        guard !stallNote.isEmpty else { return }
        let list = TLActivity.current
        let head = list.max(by: { $0.stageSeconds < $1.stageSeconds }).map { $0.file + $0.stage } ?? ""
        if let l = lastStallLog, l.head == head, Date().timeIntervalSince(l.at) < 30 { return }
        lastStallLog = (head, Date())
        OpLog.write(L("タイムラプス"), "⚠︎ " + stallNote,
                    detail: list.map { L("%@  %@  %@ 秒", $0.file, TLActivity.stageName($0.stage), Int($0.stageSeconds)) })
    }

    private func stepName(_ step: TLStep) -> String { descriptor(step)?.name ?? step.componentId }

    /// While a long job runs: when no frame is finished for 20 s (and for longer than usual in this job) and one photo
    /// was held up somewhere, `stallNote` tells which one and where.
    func watchProgress() {
        lastAdvance = Date()
        pace = 0
        stallCause = nil
        hottest = ProcessInfo.processInfo.thermalState
        stallNote = ""
        watchTimer?.invalidate()
        let timer = Timer(timeInterval: 2, repeats: true) { [weak self] timer in
            guard let self, self.busy else {
                timer.invalidate()
                self?.watchTimer = nil
                self?.stallNote = ""
                return
            }
            let heat = ProcessInfo.processInfo.thermalState
            if heat.rawValue > self.hottest.rawValue {
                self.hottest = heat
                OpLog.write(L("タイムラプス"), L("本体の温度：%@", TLActivity.heatName(heat)))
            }
            let list = TLActivity.current
            for a in list where a.isWork && a.stageSeconds > (self.stallCause?.stageSeconds ?? 0) { self.stallCause = a }
            let quiet = Date().timeIntervalSince(self.lastAdvance)
            // (the first photo also waits for the GPU's program to be made)
            guard quiet >= (self.pace > 0 ? max(20, min(90, self.pace * 2)) : 40) else { return }
            if let c = self.stallCause, c.stageSeconds >= 10 {
                self.stallNote = TLActivity.describe(c, among: list, quiet: quiet, heat: heat)
            } else if list.isEmpty && quiet >= 60 {
                self.stallNote = TLActivity.describe(nil, among: list, quiet: quiet, heat: heat)
            }
        }
        RunLoop.main.add(timer, forMode: .common)
        watchTimer = timer
    }

    // MARK: render

    private static let logStamp: DateFormatter = {
        let f = DateFormatter()
        f.locale = Locale(identifier: "en_US_POSIX")
        f.dateFormat = "yyyy-MM-dd HH:mm:ss"
        return f
    }()

    /// the last report, with the computer and what was exported, to the clipboard
    func copyReport() {
        guard !lastExportReport.isEmpty else { return }
        Clipboard.copy(lastExportLog.isEmpty ? lastExportReport : lastExportLog)
    }

    func render(to url: URL) {
        OpLog.write(L("タイムラプス"), L("書き出し: %@", url.path))
        guard !frames.isEmpty, !busy else { return }
        let t = CancelToken()
        token = t
        rendering = true
        progress = 0
        status = L("書き出し中…")
        watchProgress()
        let job = TimelapseRenderJob(plan: renderPlan(), url: url)
        DispatchQueue.global(qos: .userInitiated).async {
            let result = job.run(token: t) { f, text in
                DispatchQueue.main.async {
                    self.progress = f
                    self.status = text
                }
            }
            DispatchQueue.main.async {
                self.rendering = false
                self.progress = 0
                if !job.newAdaptive.isEmpty {  // kept for the next export / the previews
                    var p = self.project
                    for (k, v) in job.newAdaptive { p.adaptive[k] = v }
                    self.project = p
                    OpLog.write(L("タイムラプス"), String(format: L("調整のちらつき防止: %d 枚を測りました（%.0f 秒）"), job.newAdaptive.count, job.adaptiveSeconds))
                }
                switch result {
                case .ok:
                    let fps = Double(job.times.frames) / max(0.001, job.seconds)
                    self.lastExportReport = String(format: L("%@：%d 枚を %.0f 秒（%.2f 枚/秒、%d 枚同時、%@）\n"), url.lastPathComponent,
                                                   job.times.frames, job.seconds, fps, job.threadsUsed,
                                                   job.times.gpuFrames > 0 ? L("GPU 使用") : L("CPU のみ")) + job.times.summary
                        + (job.smoothedPhotos > 0
                            ? String(format: L("\n調整のちらつき防止：%d 枚の写真で、フレームごとに測る調整の測定値を前後 %d 枚でなめらかに%@"), job.smoothedPhotos,
                                     self.project.deflicker.smoothWindow,
                                     job.newAdaptive.isEmpty ? "" : String(format: L("（書き出しの前に %d 枚を測定、%.0f 秒）"), job.newAdaptive.count, job.adaptiveSeconds))
                            : "")
                        + (job.memoryWatch.freeFirst > 0 || job.memoryWatch.appMost > 0
                            ? L("\nメモリ：空き %@ GB（始め）・%@ GB（いちばん少ない時）、このアプリ %@ GB（いちばん多い時）",
                                String(format: "%.1f", job.memoryWatch.freeFirst / 1024), String(format: "%.1f", job.memoryWatch.freeLowest / 1024),
                                String(format: "%.1f", job.memoryWatch.appMost / 1024))
                            : "")
                        + (job.memoryFailures > 0
                            ? L("\nメモリが足りなくなった写真：%@ 枚（ほかの写真が終わるのを待って 1 枚ずつやり直しました。これからは同時に %@ 枚まで。アプリを起動し直すと元に戻ります）",
                                job.memoryFailures, job.memoryAtATime)
                            : "")
                        + L("\n本体の温度：%@（いちばん熱い時）", TLActivity.heatName(self.hottest))
                    let info = ProcessInfo.processInfo
                    let os = info.operatingSystemVersion
                    let version = Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? "-"
                    #if os(macOS)
                    let system = "macOS"
                    #else
                    let system = UIDevice.current.systemName + " " + UIDevice.current.model
                    #endif
                    let head = String(format: "%@  %@ (app %@)  %@ %d.%d.%d  ", Self.logStamp.string(from: Date()), ComponentCatalog.version,
                                      version, system, os.majorVersion, os.minorVersion, os.patchVersion)
                        + L("CPU %@ コア  メモリ %@ GB", info.activeProcessorCount, info.physicalMemory >> 30)
                        + "\nGPU: " + (self.useGPU ? self.gpuStatus : L("オフ")) + "\n" + job.setup
                    self.lastExportLog = head + "\n" + self.lastExportReport
                    OpLog.write(L("タイムラプス"), L("書き出しの報告"), detail: self.lastExportLog.components(separatedBy: "\n"))
                    self.status = L("書き出しました: ") + url.lastPathComponent + String(format: L("（%.0f 秒）"), job.seconds)
                    if job.times.gpuMissed > 0 { self.refreshGPUStatus() }  // the problem shows in the GPU status
                    if let finish = self.exportFinish { finish() } else { FilePanel.reveal(url) }
                case .cancelled: self.status = L("書き出しを中止しました")
                case .failed(let m): self.status = L("書き出せません: ") + m
                }
            }
        }
    }

    func chooseOutputAndRender() {
        let fmt = TLVideo.formats.first { $0.id == project.output.format } ?? TLVideo.formats[0]
        let base = (project.folder as NSString).lastPathComponent.isEmpty ? "timelapse" : (project.folder as NSString).lastPathComponent
        #if os(macOS)
        let panel = NSSavePanel()
        if fmt.video {
            panel.allowedContentTypes = [UTType(filenameExtension: fmt.ext) ?? .movie]
            panel.nameFieldStringValue = base + "." + fmt.ext
            panel.message = L("動画の保存先")
        } else {
            panel.nameFieldStringValue = base
            panel.message = L("連番画像の名前（同じフォルダに 名前_00001.%@ … と書き出します）", fmt.ext)
        }
        guard panel.runModal() == .OK, let url = panel.url else { return }
        exportFinish = nil
        render(to: url)
        #else
        // iPhone / iPad: into the app's folder (このiPhone内 › AstroStudio › Timelapse); a video is then offered to
        // 「写真」 (the share sheet), numbered pictures go into a folder of their own
        let out = FilePanel.documentsFolder.appendingPathComponent("Timelapse", isDirectory: true)
        if fmt.video {
            let url = FilePanel.uniqueURL(in: out, name: base + "." + fmt.ext)
            exportFinish = { FilePanel.share(url) }
            render(to: url)
        } else {
            let folder = FilePanel.uniqueURL(in: out, name: base)
            try? FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
            exportFinish = {}
            render(to: folder.appendingPathComponent(base))
        }
        #endif
    }
}
