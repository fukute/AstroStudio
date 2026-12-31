import Foundation
import ImageIO
import SwiftUI
import UniformTypeIdentifiers
#if canImport(AstroCore)
import AstroCore  // Swift Package build (Xcode: the bridging header)
#endif

/// how the live stack is shown: black / mid / white levels (all colours or each), a tone curve (the data is not changed)
struct LiveDisplay: Codable, Equatable {
    struct Channel: Codable, Equatable {
        var black = 0.0   // added to the black level (data units)
        var mid = 1.0     // the midtone multiplied
        var white = 1.0   // the white level multiplied
    }
    var auto = true       // the levels follow the stack (automatic stretch)
    var black = 0.0       // data units (0..1)
    var mid = 0.25        // midtone (0..1, smaller = brighter)
    var white = 1.0
    var r = Channel(), g = Channel(), b = Channel()
    var curves: [String: String] = [:]  // "curve", "curveR", "curveG", "curveB": "x,y;x,y…"

    func channel(_ c: Int) -> Channel { c == 0 ? r : c == 1 ? g : b }
    var hasCurve: Bool {
        curves.values.contains { CurveMath.parse($0).count > 2 || CurveMath.parse($0).contains { abs($0.x - $0.y) > 1e-4 } }
    }
}

/// a camera the live stack can take frames with (CameraDevice: the core's drivers)
protocol LiveCamera: AnyObject, Sendable {
    var item: CameraListing.Item { get }
    func controls() -> [CameraControl]
    func set(_ control: String, _ value: Double) throws
    func capture(seconds: Double, dark: Bool, cancelled: () -> Bool, progress: (Double) -> Void) throws -> AstroImage
}
extension CameraDevice: LiveCamera {}

/// a flag the capture thread reads
private final class CaptureFlags: @unchecked Sendable {
    private let lock = NSLock()
    private var cancel = false, pause = false, backlog = 0
    var cancelled: Bool { lock.lock(); defer { lock.unlock() }; return cancel }
    var paused: Bool { lock.lock(); defer { lock.unlock() }; return pause }
    var waiting: Int { lock.lock(); defer { lock.unlock() }; return backlog }
    func setCancelled(_ v: Bool) { lock.lock(); cancel = v; lock.unlock() }
    func setPaused(_ v: Bool) { lock.lock(); pause = v; lock.unlock() }
    func setWaiting(_ v: Int) { lock.lock(); backlog = v; lock.unlock() }
}

/// ライブスタック (like SharpCap): frames from a camera (ZWO, INDI, the simulator) or saved into a folder by a
/// capture program are calibrated, aligned on the stars of the first one and added to the stack, shown as it grows.
final class LiveStackModel: ObservableObject, @unchecked Sendable {
    enum Source: String, CaseIterable, Identifiable {
        case camera, folder
        var id: String { rawValue }
        var label: String { self == .camera ? L("カメラで撮る") : L("フォルダを見る") }
    }

    enum MasterKind: String, CaseIterable, Identifiable {
        case dark, flat, bias
        var id: String { rawValue }
        var label: String { self == .dark ? L("ダーク") : self == .flat ? L("フラット") : L("バイアス") }
        var fitsType: String { self == .dark ? "DARK" : self == .flat ? "FLAT" : "BIAS" }
    }
    enum ViewMode: String, CaseIterable, Identifiable {
        case stack, frame
        var id: String { rawValue }
        var label: String { self == .stack ? L("重ねた像") : L("最後のフレーム") }
    }

    struct Entry: Identifiable, Hashable {
        enum State: Hashable { case waiting, working, done }
        let id: Int
        let url: URL
        let arrived: Date
        var state: State
        var report: LiveStacker.Report?
        var name: String { url.lastPathComponent }
    }

    static let extensions = Set(ComponentCatalog.supportedExtensions.map { $0.lowercased() })
    static let outputFolderName = "LiveStack"

    @Published var source: Source = Source(rawValue: UserDefaults.standard.string(forKey: "AstroStudio.live.source") ?? "") ?? .camera {
        didSet { UserDefaults.standard.set(source.rawValue, forKey: "AstroStudio.live.source") }
    }

    // the camera
    @Published private(set) var cameraList = CameraListing()
    @Published private(set) var listing = false
    @Published var cameraID = UserDefaults.standard.string(forKey: "AstroStudio.live.camera") ?? "" {
        didSet { UserDefaults.standard.set(cameraID, forKey: "AstroStudio.live.camera") }
    }
    @Published private(set) var camera: LiveCamera?
    @Published private(set) var connecting = false
    @Published private(set) var controls: [CameraControl] = []
    @Published var exposureSeconds = UserDefaults.standard.object(forKey: "AstroStudio.live.exposure") as? Double ?? 5 {
        didSet { UserDefaults.standard.set(exposureSeconds, forKey: "AstroStudio.live.exposure") }
    }
    @Published var frameLimit = 0          // 0: until stopped
    @Published var saveFrames = true
    @Published var objectName = UserDefaults.standard.string(forKey: "AstroStudio.live.object") ?? "" {
        didSet { UserDefaults.standard.set(objectName, forKey: "AstroStudio.live.object") }
    }
    @Published var captureFolder: URL? = (UserDefaults.standard.string(forKey: "AstroStudio.live.captureFolder")).map { URL(fileURLWithPath: $0) } {
        didSet { UserDefaults.standard.set(captureFolder?.path, forKey: "AstroStudio.live.captureFolder") }
    }
    @Published private(set) var capturing = false
    @Published private(set) var exposureProgress = 0.0
    @Published private(set) var captureNote = ""
    @Published private(set) var sessionFolder: URL?
    @Published var indiEnabled = UserDefaults.standard.bool(forKey: "AstroStudio.indi.enabled") {
        didSet { UserDefaults.standard.set(indiEnabled, forKey: "AstroStudio.indi.enabled") }
    }
    @Published var indiHost = UserDefaults.standard.string(forKey: "AstroStudio.indi.host") ?? "localhost" {
        didSet { UserDefaults.standard.set(indiHost, forKey: "AstroStudio.indi.host") }
    }
    @Published var indiPort = UserDefaults.standard.object(forKey: "AstroStudio.indi.port") as? Int ?? 7624 {
        didSet { UserDefaults.standard.set(indiPort, forKey: "AstroStudio.indi.port") }
    }
    @Published var zwoLibrary = UserDefaults.standard.string(forKey: "AstroStudio.zwo.library") ?? "" {
        didSet { UserDefaults.standard.set(zwoLibrary, forKey: "AstroStudio.zwo.library") }
    }
    @Published var sdkFolder = UserDefaults.standard.string(forKey: "AstroStudio.sdk.folder") ?? "" {
        didSet { UserDefaults.standard.set(sdkFolder, forKey: "AstroStudio.sdk.folder") }
    }
    @Published var alpacaEnabled = UserDefaults.standard.bool(forKey: "AstroStudio.alpaca.enabled") {
        didSet { UserDefaults.standard.set(alpacaEnabled, forKey: "AstroStudio.alpaca.enabled") }
    }
    @Published var alpacaHost = UserDefaults.standard.string(forKey: "AstroStudio.alpaca.host") ?? "" {
        didSet { UserDefaults.standard.set(alpacaHost, forKey: "AstroStudio.alpaca.host") }
    }
    @Published var alpacaPort = UserDefaults.standard.object(forKey: "AstroStudio.alpaca.port") as? Int ?? 11111 {
        didSet { UserDefaults.standard.set(alpacaPort, forKey: "AstroStudio.alpaca.port") }
    }
    // masters taken with the camera
    @Published var masterCount = 20
    @Published var flatExposure = 0.1      // seconds (自動: found by test frames)
    @Published var flatAuto = true
    @Published private(set) var makingMaster: MasterKind?
    @Published var bias: URL? { didSet { optionsChanged() } }

    // the folder
    @Published var folder: URL?
    @Published var includeExisting = false
    @Published var includeSubfolders = false
    @Published private(set) var watching = false
    @Published var paused = false {
        didSet {
            flags.setPaused(paused)
            if !paused { pump() }
        }
    }

    // processing (applied by 始める / リセット)
    @Published var align = true { didSet { optionsChanged() } }
    @Published var rotation = true { didSet { optionsChanged() } }
    @Published var sigmaClip = true { didSet { optionsChanged() } }
    @Published var kappa = 2.5 { didSet { optionsChanged() } }
    @Published var filterFwhm = true { didSet { optionsChanged() } }
    @Published var maxFwhmRatio = 1.6 { didSet { optionsChanged() } }
    @Published var filterStars = true { didSet { optionsChanged() } }
    @Published var minStarsRatio = 0.4 { didSet { optionsChanged() } }
    @Published var matchBackground = true { didSet { optionsChanged() } }
    @Published var hotPixels = true { didSet { optionsChanged() } }
    @Published var dark: URL? { didSet { optionsChanged() } }
    @Published var flat: URL? { didSet { optionsChanged() } }
    @Published private(set) var optionsPending = false
    @Published var autoSave = true

    // the view
    @Published var viewMode: ViewMode = .stack { didSet { refreshContent() } }
    @Published var stretchMode: StretchMode = .automatic { didSet { refreshContent() } }
    @Published var display: LiveDisplay = {
        if let d = UserDefaults.standard.data(forKey: "AstroStudio.live.display"), let v = try? JSONDecoder().decode(LiveDisplay.self, from: d) {
            return v
        }
        return LiveDisplay()
    }() {
        didSet {
            if let d = try? JSONEncoder().encode(display) { UserDefaults.standard.set(d, forKey: "AstroStudio.live.display") }
            if !settingAuto { scheduleRefresh() }
        }
    }
    @Published private(set) var content: ViewerContent?
    @Published private(set) var histogram: HistogramData?
    /// the histograms of the shown picture before the tone curve (L, R, G, B; the curve editor)
    @Published private(set) var displayHistogram: [[UInt32]] = []

    // results
    @Published private(set) var entries: [Entry] = []
    @Published private(set) var stacked = 0
    @Published private(set) var rejected = 0
    @Published private(set) var exposure = 0.0
    @Published private(set) var working = false
    @Published private(set) var startedAt: Date?
    @Published var status = "" {
        didSet { if !status.isEmpty && status != oldValue { OpLog.write(L("ライブスタック"), status) } }
    }
    @Published var selection: Entry.ID?

    private var stacker: LiveStacker?
    private var stackImage: AstroImage?
    private var frameImage: AstroImage?
    private var pendingImages: [Int: AstroImage] = [:]  // camera frames waiting to be stacked (entry id)
    private let flags = CaptureFlags()
    private let cameraQueue = DispatchQueue(label: "AstroStudio.live.camera", qos: .userInitiated)
    private var frameNumber = 0
    private var settingAuto = false
    private var controlTimer: Timer?
    private var timer: Timer?
    private var scanning = false
    private var autoSavePending = false  // saved once the frames still waiting are stacked
    private var sizes: [String: (size: Int64, date: Date, since: Date)] = [:]  // files not yet stable
    private var seen = Set<String>()
    private var waiting: [Int] = []  // entry ids
    private var nextID = 0
    private var contentSerial = 0
    private var generation = 0  // + 1 by リセット: a frame finishing afterwards is not shown
    private var refreshWork: DispatchWorkItem?
    private let work = DispatchQueue(label: "AstroStudio.live.stack", qos: .userInitiated)
    private let scan = DispatchQueue(label: "AstroStudio.live.scan", qos: .utility)
    private let render = DispatchQueue(label: "AstroStudio.live.render", qos: .userInitiated)

    var hasStack: Bool { stackImage != nil }
    /// the camera is taking frames (lights or masters)
    var cameraBusy: Bool { capturing || makingMaster != nil }
    /// controls shown in the camera panel (the exposure has its own field; the simulator's are grouped)
    var cameraControls: [CameraControl] { controls.filter { $0.id != "exposure" && !$0.id.hasPrefix("sim_") } }
    var simulatorControls: [CameraControl] { controls.filter { $0.id.hasPrefix("sim_") } }
    var queued: Int { waiting.count }

    var exposureText: String {
        let s = Int(exposure.rounded())
        if s <= 0 { return "—" }
        let h = s / 3600, m = (s % 3600) / 60, sec = s % 60
        return h > 0 ? String(format: L("%d 時間 %02d 分 %02d 秒"), h, m, sec) : m > 0 ? String(format: L("%d 分 %02d 秒"), m, sec) : L("%@ 秒", sec)
    }

    private func optionsChanged() {
        if stacker != nil { optionsPending = true }
    }

    private var options: [String: Any] {
        var o: [String: Any] = [
            "align": align ? 1 : 0, "rotation": rotation ? 1 : 0, "sigmaClip": sigmaClip ? 1 : 0, "kappa": kappa,
            "maxFwhmRatio": filterFwhm ? maxFwhmRatio : 0, "minStarsRatio": filterStars ? minStarsRatio : 0,
            "matchBackground": matchBackground ? 1 : 0, "hotPixels": hotPixels ? 1 : 0,
        ]
        if let dark { o["dark"] = dark.path }
        if let flat { o["flat"] = flat.path }
        if let bias, flat != nil { o["bias"] = bias.path }
        return o
    }

    // MARK: - choosing

    /// then: called once a folder was chosen
    func chooseFolder(then: (() -> Void)? = nil) {
        FilePanel.openFolder(message: L("撮影したフレームが保存されるフォルダ"), directory: folder) { [weak self] url in
            guard let self else { return }
            if self.watching { self.stop() }
            self.folder = url
            self.status = L("フォルダ: %@", url.shownPath)
            then?()
        }
    }

    func chooseMaster(_ kind: MasterKind) {
        FilePanel.open(message: kind.label + L("（マスター）")) { [weak self] urls in
            guard let self, let url = urls.first else { return }
            switch kind {
            case .dark: self.dark = url
            case .flat: self.flat = url
            case .bias: self.bias = url
            }
        }
    }

    // MARK: - running

    /// watching the folder begins; the first good frame becomes the reference
    func start() {
        guard let folder else { chooseFolder { [weak self] in self?.start() }; return }
        if stacker == nil {  // changed settings apply at リセット (the stack so far is kept)
            guard makeStacker() else { return }
        }
        // the files already there: stacked too, or left alone
        let existing = listFiles(in: folder)
        sizes = [:]
        if includeExisting {
            let sorted = existing.sorted { ($0.date, $0.url.path) < ($1.date, $1.url.path) }
            for f in sorted where !seen.contains(f.url.path) { enqueue(f.url) }
        } else {
            for f in existing { seen.insert(f.url.path) }
        }
        watching = true
        paused = false
        if startedAt == nil { startedAt = Date() }
        timer?.invalidate()
        timer = Timer.scheduledTimer(withTimeInterval: 1.0, repeats: true) { [weak self] _ in self?.poll() }
        status = includeExisting && !waiting.isEmpty ? L("フォルダを見ています（今ある %@ 枚から重ねます）", waiting.count)
            : L("フォルダを見ています。新しいフレームを待っています…")
        pump()
    }

    func stop() {
        timer?.invalidate()
        timer = nil
        watching = false
        status = L("止めました（%@ 枚を重ねた像はそのままです）", stacked)
        if autoSave { autoSaveWhenDone() }
    }

    /// the auto save after the frames still waiting are stacked
    private func autoSaveWhenDone() {
        if working || !waiting.isEmpty {
            autoSavePending = true
            return
        }
        autoSavePending = false
        if stacked > 0 { autoSaveStack() }
    }

    /// the stack cleared; the next good frame becomes the new reference (and changed settings apply)
    func reset() {
        let wasWatching = watching || capturing
        if optionsPending || stacker == nil {
            guard makeStacker() else { return }
        } else {
            let s = stacker
            work.async { s?.reset() }  // after the frame in progress (which the core drops)
        }
        generation += 1
        autoSavePending = false
        stackImage = nil
        frameImage = nil
        content = nil
        histogram = nil
        entries.removeAll { $0.state == .done }
        stacked = 0
        rejected = 0
        exposure = 0
        startedAt = wasWatching ? Date() : nil
        status = wasWatching ? L("リセットしました。次のフレームが新しい基準になります") : L("リセットしました")
    }

    private func makeStacker() -> Bool {
        do {
            let s = try LiveStacker(options: options)
            stacker = s  // a frame still in progress on the old one is ignored when it finishes
            optionsPending = false
            stackImage = nil
            stacked = 0
            rejected = 0
            exposure = 0
            return true
        } catch {
            status = L("始められません: %@", error.localizedDescription)
            return false
        }
    }

    /// files dropped onto the window: stacked in the order given (without watching)
    func add(urls: [URL]) {
        if stacker == nil { guard makeStacker() else { return } }
        let files = urls.filter { Self.extensions.contains($0.pathExtension.lowercased()) }
        for u in files where !seen.contains(u.path) { enqueue(u) }
        if files.isEmpty { status = L("重ねられるファイルがありません（FITS・TIFF・RAW など）") }
        pump()
    }

    private func enqueue(_ url: URL) {
        seen.insert(url.path)
        nextID += 1
        entries.append(Entry(id: nextID, url: url, arrived: Date(), state: .waiting, report: nil))
        waiting.append(nextID)
    }

    // MARK: - the folder

    private struct Listed { let url: URL; let size: Int64; let date: Date }

    private func listFiles(in folder: URL) -> [Listed] { Self.listFiles(in: folder, subfolders: includeSubfolders) }

    private static func listFiles(in folder: URL, subfolders includeSubfolders: Bool) -> [Listed] {
        let keys: [URLResourceKey] = [.fileSizeKey, .contentModificationDateKey, .isRegularFileKey, .isDirectoryKey]
        let fm = FileManager.default
        var out: [Listed] = []
        func take(_ u: URL) {
            guard Self.extensions.contains(u.pathExtension.lowercased()),
                  let v = try? u.resourceValues(forKeys: Set(keys)), v.isRegularFile == true else { return }
            out.append(Listed(url: u, size: Int64(v.fileSize ?? 0), date: v.contentModificationDate ?? .distantPast))
        }
        if includeSubfolders {
            guard let en = fm.enumerator(at: folder, includingPropertiesForKeys: keys, options: [.skipsHiddenFiles]) else { return [] }
            for case let u as URL in en {
                if u.lastPathComponent == Self.outputFolderName { en.skipDescendants(); continue }
                if en.level > 4 { en.skipDescendants(); continue }
                take(u)
            }
        } else {
            let items = (try? fm.contentsOfDirectory(at: folder, includingPropertiesForKeys: keys, options: [.skipsHiddenFiles])) ?? []
            items.forEach(take)
        }
        return out
    }

    /// new files are taken once their size has not changed for a while (the capture program has finished writing)
    private func poll() {
        guard watching, !scanning, let folder else { return }
        scanning = true
        let seenNow = seen
        let sub = includeSubfolders
        scan.async {
            let files = Self.listFiles(in: folder, subfolders: sub).filter { !seenNow.contains($0.url.path) }
            DispatchQueue.main.async {
                self.scanning = false
                guard self.watching else { return }
                let now = Date()
                var ready: [Listed] = []
                var next: [String: (size: Int64, date: Date, since: Date)] = [:]
                for f in files {
                    let key = f.url.path
                    if let old = self.sizes[key], old.size == f.size, old.date == f.date, f.size > 0 {
                        if now.timeIntervalSince(old.since) >= 1.5 { ready.append(f); continue }
                        next[key] = old
                    } else {
                        next[key] = (f.size, f.date, now)
                    }
                }
                self.sizes = next
                for f in ready.sorted(by: { ($0.date, $0.url.path) < ($1.date, $1.url.path) }) { self.enqueue(f.url) }
                if !ready.isEmpty { self.pump() }
            }
        }
    }

    // MARK: - stacking

    private func pump() {
        guard !working, !paused, let s = stacker, let id = waiting.first,
              let i = entries.firstIndex(where: { $0.id == id }) else { return }
        waiting.removeFirst()
        working = true
        entries[i].state = .working
        let url = entries[i].url
        let image = pendingImages.removeValue(forKey: id)  // a camera frame (in memory)
        flags.setWaiting(waiting.count + 1)
        let wantFrame = viewMode == .frame
        let gen = generation
        work.async {
            let r = image.map { s.add($0, name: url.lastPathComponent) } ?? s.addFile(url.path)
            let snap = r.accepted ? s.snapshot() : nil
            var loaded = image
            if loaded == nil, wantFrame { loaded = try? AstroImage.load(path: url.path) }
            let frame = loaded
            let counts = (s.stacked, s.rejected, s.exposure)
            DispatchQueue.main.async {
                self.working = false
                self.flags.setWaiting(self.waiting.count)
                if let k = self.entries.firstIndex(where: { $0.id == id }) {
                    self.entries[k].state = .done
                    self.entries[k].report = r
                }
                guard s === self.stacker, gen == self.generation else {
                    if let k = self.entries.firstIndex(where: { $0.id == id }) { self.entries.remove(at: k) }
                    self.pump()
                    return
                }
                (self.stacked, self.rejected, self.exposure) = counts
                if r.accepted {
                    self.status = L("%@: 重ねました（%@ 枚目、%@ 秒）", r.name, counts.0, String(format: "%.1f", r.seconds))
                } else {
                    self.status = L("%@: 外しました — %@", r.name, r.reason)
                }
                if let snap { self.stackImage = snap }
                if let frame { self.frameImage = frame }
                self.refreshContent()
                self.pump()
                if self.autoSavePending, !self.working, self.waiting.isEmpty { self.autoSaveWhenDone() }
            }
        }
    }

    // MARK: - the view

    private func scheduleRefresh() {
        refreshWork?.cancel()
        let w = DispatchWorkItem { [weak self] in self?.refreshContent() }
        refreshWork = w
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.08, execute: w)
    }

    /// the levels of the display: automatic (from the picture) or as set, and the adjustments of each colour
    private static func stretch(for img: AstroImage, mode: StretchMode, display d: LiveDisplay) -> (ASDisplayStretch, LiveDisplay) {
        var s = img.displayStretch(color: true, stretch: mode)
        var shown = d
        if d.auto {
            // the main levels shown: those of green (the middle colour)
            shown.black = s.c0.1
            shown.white = s.c0.1 + 1 / max(1e-9, s.scale.1)
            shown.mid = s.mid.1
        } else {
            let c0 = d.black, sc = 1 / max(1e-6, d.white - d.black), mid = min(0.999, max(1e-5, d.mid))
            s.c0 = (c0, c0, c0)
            s.scale = (sc, sc, sc)
            s.mid = (mid, mid, mid)
        }
        func adjust(_ c0: Double, _ scale: Double, _ mid: Double, _ ch: LiveDisplay.Channel) -> (Double, Double, Double) {
            let black = c0 + ch.black
            let white = max(black + 1e-6, (c0 + 1 / max(1e-9, scale)) * ch.white)
            return (black, 1 / (white - black), min(0.999, max(1e-5, mid * ch.mid)))
        }
        let r = adjust(s.c0.0, s.scale.0, s.mid.0, d.r), g = adjust(s.c0.1, s.scale.1, s.mid.1, d.g), b = adjust(s.c0.2, s.scale.2, s.mid.2, d.b)
        s.c0 = (r.0, g.0, b.0)
        s.scale = (r.1, g.1, b.1)
        s.mid = (r.2, g.2, b.2)
        s.linear = 0
        return (s, shown)
    }

    private func stretch(for img: AstroImage) -> ASDisplayStretch {
        Self.stretch(for: img, mode: stretchMode, display: display).0
    }

    /// the tone curve on a shown picture (8 bit), and the histograms before it (L, R, G, B)
    static func applyCurves(_ cg: CGImage, _ curves: [String: String]) -> (CGImage, [[UInt32]]) {
        let w = cg.width, h = cg.height
        guard let ctx = CGContext(data: nil, width: w, height: h, bitsPerComponent: 8, bytesPerRow: w * 4,
                                  space: CGColorSpace(name: CGColorSpace.sRGB)!, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue),
              let data = ctx.data else { return (cg, []) }
        ctx.draw(cg, in: CGRect(x: 0, y: 0, width: w, height: h))
        let px = data.bindMemory(to: UInt8.self, capacity: w * h * 4)
        var hist = [[UInt32]](repeating: [UInt32](repeating: 0, count: 256), count: 4)
        func lut(_ key: String) -> [UInt8]? {
            guard let t = curves[key] else { return nil }
            let p = CurveMath.parse(t)
            if p.count <= 2 && !p.contains(where: { abs($0.x - $0.y) > 1e-4 }) { return nil }
            return (0..<256).map { UInt8(max(0, min(255, (CurveMath.evaluate(p, CGFloat($0) / 255) * 255).rounded()))) }
        }
        let all = lut("curve"), each = [lut("curveR"), lut("curveG"), lut("curveB")]
        let identity = all == nil && each.allSatisfy { $0 == nil }
        for i in 0..<(w * h) {
            let o = i * 4
            let r = px[o], g = px[o + 1], b = px[o + 2]
            hist[1][Int(r)] += 1
            hist[2][Int(g)] += 1
            hist[3][Int(b)] += 1
            hist[0][(Int(r) * 54 + Int(g) * 183 + Int(b) * 19) >> 8] += 1
            if identity { continue }
            var v = [r, g, b]
            for c in 0..<3 {
                if let a = all { v[c] = a[Int(v[c])] }
                if let e = each[c] { v[c] = e[Int(v[c])] }
            }
            px[o] = v[0]
            px[o + 1] = v[1]
            px[o + 2] = v[2]
        }
        return (identity ? cg : (ctx.makeImage() ?? cg), hist)
    }

    func refreshContent() {
        contentSerial += 1
        let serial = contentSerial
        let img = viewMode == .stack ? stackImage : (frameImage ?? stackImage)
        guard let img else { content = nil; histogram = nil; return }
        let mode = stretchMode, d = display
        let needHistogram = viewMode == .stack
        render.async {
            let (s, shown) = Self.stretch(for: img, mode: mode, display: d)
            var cg = img.renderOverview(maxDimension: 4096, color: true, stretch: s)
            var dh: [[UInt32]] = []
            if let c = cg {
                let r = Self.applyCurves(c, d.curves)
                cg = r.0
                dh = r.1
            }
            let h = needHistogram ? img.histogram4(bins: 256) : nil
            DispatchQueue.main.async {
                guard serial == self.contentSerial else { return }
                self.content = ViewerContent(id: serial, imageSize: img.pixelSize, after: cg, before: nil, overlay: nil)
                if needHistogram { self.histogram = h }
                self.displayHistogram = dh
                // the automatic levels shown on the sliders (without drawing again)
                if d.auto, self.display.auto, shown.black != self.display.black || shown.white != self.display.white || shown.mid != self.display.mid {
                    self.settingAuto = true
                    self.display.black = shown.black
                    self.display.white = shown.white
                    self.display.mid = shown.mid
                    self.settingAuto = false
                }
            }
        }
    }

    /// the curve editor's access to the display's tone curves
    var curveAccess: ParamAccess {
        ParamAccess(get: { [weak self] k in self?.display.curves[k] ?? "0,0;1,1" },
                    set: { [weak self] k, v in self?.display.curves[k] = v })
    }

    /// a level set by hand: the automatic levels stop (from where they are)
    func setLevel(_ key: WritableKeyPath<LiveDisplay, Double>, _ v: Double) {
        var d = display
        d.auto = false
        d[keyPath: key] = v
        display = d
    }

    func resetDisplay() {
        let curves = display.curves
        display = LiveDisplay()
        display.curves = curves.mapValues { _ in "0,0;1,1" }
    }

    /// the last frame shown (loads it if needed)
    func showFrame(_ e: Entry) {
        selection = e.id
        viewMode = .frame
        render.async {
            let f = try? AstroImage.load(path: e.url.path)
            DispatchQueue.main.async {
                guard self.selection == e.id else { return }
                self.frameImage = f ?? self.frameImage  // a camera frame not saved: the last one stays
                self.refreshContent()
            }
        }
    }

    // MARK: - saving

    private var baseName: String {
        let f = DateFormatter()
        f.dateFormat = "yyyyMMdd_HHmmss"
        return L("LiveStack_%@_%@枚", f.string(from: startedAt ?? Date()), stacked)
    }

    func save() {
        guard let img = stackImage else { return }
        guard let target = FilePanel.save(name: baseName + ".fits",
                                          types: [UTType(filenameExtension: "fits") ?? .data, .tiff, .png, .jpeg],
                                          message: L("重ねた像を保存"), directory: folder) else { return }
        let url = target.url
        do {
            try write(img, to: url)
            status = L("保存しました: %@", url.lastPathComponent)
            target.finish()
        } catch {
            status = L("保存できません: %@", error.localizedDescription)
        }
    }

    /// FITS / TIFF: the linear stack (for later processing); PNG / JPEG: as it is shown
    private func write(_ img: AstroImage, to url: URL) throws {
        switch url.pathExtension.lowercased() {
        case "fits", "fit", "fts":
            try img.exportFITS(path: url.path, bitpix: -32, stretch: 0)
        case "tif", "tiff":
            try img.saveTIFF(path: url.path, bits: 16, stretch: 0)
        default:
            let size = img.pixelSize
            guard let cg = img.renderRegion(CGRect(origin: .zero, size: size), width: Int(size.width), height: Int(size.height),
                                            color: true, stretch: stretch(for: img)).map({ Self.applyCurves($0, display.curves).0 }),
                  let type = UTType(filenameExtension: url.pathExtension),
                  let dest = CGImageDestinationCreateWithURL(url as CFURL, type.identifier as CFString, 1, nil)
            else { throw CoreError(message: L("画像を作れません")) }
            CGImageDestinationAddImage(dest, cg, [kCGImageDestinationLossyCompressionQuality: 0.92] as CFDictionary)
            guard CGImageDestinationFinalize(dest) else { throw CoreError(message: L("書き込めません")) }
        }
    }

    /// when watching stops: the stack as FITS into <folder>/LiveStack
    private func autoSaveStack() {
        guard let img = stackImage, let folder = sessionFolder ?? folder else { return }
        let dir = folder.appendingPathComponent(Self.outputFolderName, isDirectory: true)
        let url = dir.appendingPathComponent(baseName + ".fits")
        do {
            try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
            try write(img, to: url)
            status = L("止めました。%@ 枚を重ねた像を保存しました: %@/%@", stacked, Self.outputFolderName, url.lastPathComponent)
        } catch {
            status = L("止めました（自動保存できません: %@）", error.localizedDescription)
        }
    }

    // MARK: - the camera

    func refreshCameras() {
        guard !listing else { return }
        listing = true
        CameraDevice.configure()
        OpLog.write(L("ライブスタック"), L("カメラを探す"))
        DispatchQueue.global(qos: .userInitiated).async {
            let l = CameraDevice.list()
            DispatchQueue.main.async {
                self.listing = false
                self.cameraList = l
                if !l.cameras.contains(where: { $0.id == self.cameraID }) { self.cameraID = l.cameras.first?.id ?? "" }
                self.status = L("カメラ %@ 台", l.cameras.count) + (l.notes.isEmpty ? "" : L("（") + l.notes.joined(separator: " / ") + L("）"))
            }
        }
    }

    var selectedCamera: CameraListing.Item? { cameraList.cameras.first { $0.id == cameraID } }

    func control(_ id: String) -> CameraControl? { controls.first { $0.id == id } }

    func connect() {
        guard let item = selectedCamera, !connecting else { return }
        disconnect()
        connecting = true
        status = L("%@ につないでいます…", item.name)
        CameraDevice.configure()
        cameraQueue.async {
            do {
                let d = try CameraDevice.open(item)
                let c = d.controls()
                DispatchQueue.main.async {
                    self.connecting = false
                    self.camera = d
                    self.controls = c
                    if let e = c.first(where: { $0.id == "exposure" }), self.exposureSeconds < e.min { self.exposureSeconds = e.min }
                    self.status = L("%@ につなぎました（%@×%@・", d.item.name, d.item.width, d.item.height) + (d.item.color ? L("カラー") : L("モノクロ")) + L("）")
                    self.controlTimer?.invalidate()
                    self.controlTimer = Timer.scheduledTimer(withTimeInterval: 5, repeats: true) { [weak self] _ in self?.refreshControls() }
                }
            } catch {
                DispatchQueue.main.async {
                    self.connecting = false
                    self.status = L("つなげません: %@", error.localizedDescription)
                }
            }
        }
    }

    func disconnect() {
        stopCapture()
        controlTimer?.invalidate()
        controlTimer = nil
        guard let c = camera else { return }
        camera = nil
        controls = []
        cameraQueue.async { withExtendedLifetime(c) {} }  // closed after a frame in progress
        status = L("%@ を切り離しました", c.item.name)
    }

    /// the current values (sensor temperature, cooler power …)
    func refreshControls() {
        guard let c = camera else { return }
        DispatchQueue.global(qos: .utility).async {
            let v = c.controls()
            DispatchQueue.main.async { if self.camera === c { self.controls = v } }
        }
    }

    func setControl(_ id: String, _ value: Double) {
        guard let c = camera else { return }
        if let i = controls.firstIndex(where: { $0.id == id }) { controls[i].value = value }  // shown at once
        OpLog.change(L("ライブスタック"), key: "camera." + id, L("カメラ: %@ = %@", id, value))
        DispatchQueue.global(qos: .userInitiated).async {
            var message: String?
            do { try c.set(id, value) } catch { message = L("設定できません: %@", error.localizedDescription) }
            let v = c.controls()
            DispatchQueue.main.async {
                if let message { self.status = message }
                if self.camera === c { self.controls = v }
            }
        }
    }

    /// the Mac: the folder chosen now (nil: cancelled). iPhone / iPad: chosen later (the picker), nil now.
    @discardableResult
    func chooseCaptureFolder() -> URL? {
        var chosen: URL?
        FilePanel.open(message: L("撮影したフレームを保存するフォルダ"), files: false, directories: true, createFolders: true,
                       prompt: L("選択")) { [weak self] urls in
            guard let url = urls.first else { return }
            chosen = url
            self?.captureFolder = url
        }
        return chosen
    }

    /// where the frames and masters go: the folder chosen. The Mac asks when none was chosen; iPhone / iPad use
    /// the app's folder (the Files app: このiPhone内 › AstroStudio › Captures).
    private func captureBase() -> URL? {
        #if os(macOS)
        return captureFolder ?? chooseCaptureFolder()
        #else
        if let f = captureFolder, FileManager.default.fileExists(atPath: f.path) { return f }
        return FilePanel.documentsFolder.appendingPathComponent("Captures", isDirectory: true)
        #endif
    }

    var captureFolderText: String {
        #if os(macOS)
        return captureFolder?.path ?? L("保存先：未設定")
        #else
        if let f = captureFolder, FileManager.default.fileExists(atPath: f.path) { return f.shownPath }
        return FilePanel.documentsFolder.appendingPathComponent("Captures", isDirectory: true).shownPath
        #endif
    }

    private static func timeStamp() -> String {
        let f = DateFormatter()
        f.dateFormat = "yyyyMMdd_HHmmss"
        return f.string(from: Date())
    }

    private static func secondsText(_ s: Double) -> String {
        s >= 10 ? String(format: "%.0f", s) : s >= 1 ? String(format: "%.1f", s) : String(format: "%.3f", s)
    }

    /// FITS keywords of a frame: the object, the site, the pixel size, the offset
    private static func annotate(_ img: AstroImage, object: String, site: ObservingSite, camera: CameraListing.Item, controls: [CameraControl]) {
        if !object.isEmpty { CameraDevice.setFitsCard(img, "OBJECT", object) }
        CameraDevice.setFitsCard(img, "SITENAME", site.name)
        CameraDevice.setFitsCard(img, "SITELAT", String(format: "%.6f", site.latitude))
        CameraDevice.setFitsCard(img, "SITELONG", String(format: "%.6f", site.longitude))
        if camera.pixelSize > 0 {
            CameraDevice.setFitsCard(img, "XPIXSZ", String(format: "%.3f", camera.pixelSize))
            CameraDevice.setFitsCard(img, "YPIXSZ", String(format: "%.3f", camera.pixelSize))
        }
        if let o = controls.first(where: { $0.id == "offset" }) { CameraDevice.setFitsCard(img, "OFFSET", String(format: "%.0f", o.value)) }
        if let iso = controls.first(where: { $0.id == "iso" }), Int(iso.value) < iso.choices.count {
            CameraDevice.setFitsCard(img, "ISOSPEED", iso.choices[Int(iso.value)])
        }
        CameraDevice.setFitsCard(img, "SWCREATE", "AstroStudio")
    }

    /// frames are taken one after another, saved (FITS) and stacked while the next one is exposed
    func startCapture() {
        guard let cam = camera, !capturing, makingMaster == nil else { return }
        if stacker == nil { guard makeStacker() else { return } }
        var folder: URL?
        if saveFrames {
            guard let base = captureBase() else { return }
            let name = (objectName.isEmpty ? "LiveStack" : objectName.replacingOccurrences(of: "/", with: "-")) + "_" + Self.timeStamp()
            let f = base.appendingPathComponent(name, isDirectory: true)
            do {
                try FileManager.default.createDirectory(at: f, withIntermediateDirectories: true)
            } catch {
                status = L("保存先を作れません: %@", error.localizedDescription)
                return
            }
            folder = f
            frameNumber = 0  // Light_0001 … in the new folder
        }
        sessionFolder = folder
        if startedAt == nil { startedAt = Date() }
        flags.setCancelled(false)
        flags.setPaused(paused)
        capturing = true
        let seconds = exposureSeconds, limit = frameLimit, object = objectName
        let site = ObservingSites.shared.current
        let ctl = controls
        let first = frameNumber
        OpLog.write(L("ライブスタック"), L("撮影開始: %@  %@ 秒", cam.item.name, Self.secondsText(seconds)) + (folder.map { L("  保存: ") + $0.path } ?? ""))
        status = L("撮影を始めました（%@ 秒ずつ）", Self.secondsText(seconds))
        let flags = self.flags
        cameraQueue.async {
            var n = 0
            var message: String?
            while !flags.cancelled && (limit == 0 || n < limit) {
                if flags.paused {
                    Thread.sleep(forTimeInterval: 0.2)
                    continue
                }
                do {
                    let img = try cam.capture(seconds: seconds, dark: false, cancelled: { flags.cancelled }) { p in
                        DispatchQueue.main.async {
                            self.exposureProgress = p
                            self.captureNote = String(format: L("露出中 %@ / %@ 秒"), Self.secondsText(p * seconds), Self.secondsText(seconds))
                        }
                    }
                    n += 1
                    let name = String(format: "Light_%04d", first + n)
                    Self.annotate(img, object: object, site: site, camera: cam.item, controls: ctl)
                    var url: URL?
                    if let folder {
                        let u = folder.appendingPathComponent(name + ".fits")
                        try img.exportFITS(path: u.path, bitpix: 16, stretch: 0)
                        url = u
                    }
                    DispatchQueue.main.async {
                        self.frameNumber = max(self.frameNumber, first + n)
                        self.stackCameraFrame(img, name: name, url: url)
                    }
                    // the stacking keeps up (at most two frames waiting)
                    while flags.waiting > 2 && !flags.cancelled { Thread.sleep(forTimeInterval: 0.1) }
                } catch is CancellationError {
                    break
                } catch {
                    message = L("撮影を止めました: ") + error.localizedDescription
                    break
                }
            }
            DispatchQueue.main.async {
                self.capturing = false
                self.exposureProgress = 0
                self.captureNote = ""
                self.status = message ?? L("撮影を止めました（%@ 枚）", n)
                if self.autoSave, self.sessionFolder != nil { self.autoSaveWhenDone() }
            }
        }
    }

    func stopCapture() {
        flags.setCancelled(true)
    }

    private func stackCameraFrame(_ img: AstroImage, name: String, url: URL?) {
        nextID += 1
        let u = url ?? URL(fileURLWithPath: "/" + name + ".fits")
        entries.append(Entry(id: nextID, url: u, arrived: Date(), state: .waiting, report: nil))
        pendingImages[nextID] = img
        waiting.append(nextID)
        flags.setWaiting(waiting.count)
        pump()
    }

    /// dark / flat / bias frames taken with the camera and averaged into a master (used at once)
    func captureMaster(_ kind: MasterKind) {
        guard let cam = camera, !capturing, makingMaster == nil else { return }
        guard let base = captureBase() else { return }
        let folder = base.appendingPathComponent("Masters", isDirectory: true)
        try? FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        makingMaster = kind
        flags.setCancelled(false)
        let count = max(1, masterCount)
        let darkSeconds = exposureSeconds
        let minSeconds = max(0.0001, control("exposure")?.min ?? 0.001)
        let flatStart = flatExposure, flatAuto = self.flatAuto
        let gain = control("gain")?.value
        let flags = self.flags
        OpLog.write(L("ライブスタック"), L("%@を撮る: %@ 枚", kind.label, count))
        status = L("%@を撮影中…", kind.label)
        cameraQueue.async {
            var message = ""
            var saved: URL?
            var usedSeconds = 0.0
            do {
                let seconds: Double
                switch kind {
                case .dark: seconds = darkSeconds
                case .bias: seconds = minSeconds
                case .flat:
                    if flatAuto {
                        seconds = try Self.flatExposure(cam, start: flatStart, minimum: minSeconds, cancelled: { flags.cancelled }) { note in
                            DispatchQueue.main.async { self.status = note }
                        }
                    } else {
                        seconds = flatStart
                    }
                }
                usedSeconds = seconds
                let st = try LiveStacker(options: ["master": 1, "kappa": 3])
                for k in 1...count {
                    if flags.cancelled { throw CancellationError() }
                    let img = try cam.capture(seconds: seconds, dark: kind != .flat, cancelled: { flags.cancelled }) { p in
                        DispatchQueue.main.async { self.exposureProgress = p }
                    }
                    _ = st.add(img, name: "\(kind.rawValue)\(k)")
                    DispatchQueue.main.async { self.status = L("%@を撮影中… %@ / %@", kind.label, k, count) }
                }
                guard let m = st.snapshot() else { throw CoreError(message: L("マスターを作れません")) }
                CameraDevice.setFitsCard(m, "IMAGETYP", "MASTER " + kind.fitsType)
                let name = "Master_\(kind.fitsType)_\(Self.secondsText(seconds))s" + (gain.map { "_g\(Int($0))" } ?? "") + "_\(Self.timeStamp()).fits"
                let url = folder.appendingPathComponent(name)
                try m.exportFITS(path: url.path, bitpix: -32, stretch: 0)
                saved = url
                message = L("%@のマスターを作りました（%@ 枚・%@ 秒）: %@", kind.label, count, Self.secondsText(seconds), name)
            } catch is CancellationError {
                message = L("%@の撮影を中止しました", kind.label)
            } catch {
                message = L("%@を作れません: %@", kind.label, error.localizedDescription)
            }
            DispatchQueue.main.async {
                self.makingMaster = nil
                self.exposureProgress = 0
                self.status = message
                if let saved {
                    switch kind {
                    case .dark: self.dark = saved
                    case .flat:
                        self.flat = saved
                        self.flatExposure = usedSeconds
                    case .bias: self.bias = saved
                    }
                }
            }
        }
    }

    func cancelMaster() { flags.setCancelled(true) }

    /// the flat exposure that fills the sensor about half (test frames)
    private static func flatExposure(_ cam: LiveCamera, start: Double, minimum: Double, cancelled: () -> Bool,
                                     note: (String) -> Void) throws -> Double {
        var t = max(minimum, start)
        for _ in 0..<7 {
            let img = try cam.capture(seconds: t, dark: false, cancelled: cancelled) { _ in }
            let h = img.histogram4(bins: 1024).l
            let total = h.reduce(0) { $0 + UInt64($1) }
            var acc: UInt64 = 0, median = 0.5
            for (i, v) in h.enumerated() {
                acc += UInt64(v)
                if acc * 2 >= total {
                    median = (Double(i) + 0.5) / Double(h.count)
                    break
                }
            }
            note(String(format: L("フラットの露出を合わせています：%@ 秒で %.0f%%"), secondsText(t), median * 100))
            if median > 0.35 && median < 0.6 { return t }
            t = median > 0.95 ? t / 4 : t * 0.45 / max(0.005, median)
            t = min(60, max(minimum, t))
        }
        return t
    }

    func openInWorkspace(_ ws: WorkspaceModel) {
        guard let img = stackImage else { return }
        OpLog.write(L("ライブスタック"), L("画像の調整で開く"))
        ws.open(image: img, title: L("ライブスタック（%@ 枚、%@）", stacked, exposureText))
    }
}
