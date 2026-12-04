import AppKit
import Foundation
import SwiftUI
import UniformTypeIdentifiers

/// 月・惑星: a video (SER, AVI, MP4, MOV) or a burst of photos -> every frame graded -> the best frames
/// aligned (whole frame, then alignment points) and stacked -> RGB alignment and wavelets -> saved or
/// opened in 画像の調整.
/// (Sendable: the published state is changed on the main thread only; the background work hands its
/// results back with DispatchQueue.main.async)
final class PlanetaryModel: ObservableObject, @unchecked Sendable {
    enum Target: String, CaseIterable, Identifiable {
        case planet, surface
        var id: String { rawValue }
        var label: String { self == .planet ? L("惑星") : L("月・太陽") }
        var help: String {
            self == .planet ? L("暗い空の円盤（環のある惑星も）: 円盤に合わせ、そのまわりだけを重ねます")
                : L("月・太陽（全体や表面の拡大）: 画像全体を合わせます")
        }
    }

    enum ViewMode: String, CaseIterable, Identifiable {
        case frames, result
        var id: String { rawValue }
        var label: String { self == .frames ? L("フレーム") : L("結果") }
    }

    static let videoExtensions = ["ser", "avi"]
    static let movieExtensions = ["mp4", "mov", "m4v"]

    // the source
    @Published private(set) var session: LuckySession?
    @Published private(set) var sourceTitle = ""
    @Published private(set) var sourceInfo = ""
    @Published private(set) var isMonoSource = false
    @Published var bayer = 0 {
        didSet {
            guard bayer != oldValue, let s = session, s.bayer != bayer else { return }
            OpLog.write(L("月・惑星"), L("モザイク: %@", bayer))
            s.bayer = bayer
            resetAnalysis()
            showFrame()
            analyze()
        }
    }

    // grading
    @Published var target: Target = .planet {
        didSet { if target != oldValue, session != nil { analyze() } }
    }
    @Published private(set) var quality: [Double] = []
    @Published private(set) var ranking: [Int] = []
    /// frames found broken (torn by a transfer error …), left out
    @Published private(set) var damaged = 0
    @Published private(set) var analyzed = false

    // stacking
    @Published var keepPercent = 25.0
    @Published var apSize = 64
    @Published var searchRadius = 0
    @Published var localSelection = true
    @Published var scale = 1.0
    @Published var normalize = true
    @Published private(set) var stacked: AstroImage?
    @Published private(set) var points: [LuckySession.Point] = []
    @Published private(set) var place: LuckySession.StackPlace?
    @Published private(set) var stackMessage = ""
    @Published private(set) var stackSettings = ""  // what the current result was made with

    // finishing (on the stack)
    @Published var rgbAlign = false { didSet { if rgbAlign != oldValue { scheduleFinish() } } }
    @Published var waveletOn = true { didSet { if waveletOn != oldValue { scheduleFinish() } } }
    @Published var wavelet: [String: String] = PlanetaryModel.waveletDefaults { didSet { if wavelet != oldValue { scheduleFinish() } } }
    @Published private(set) var processed: AstroImage?

    // the viewer
    @Published var viewMode: ViewMode = .frames { didSet { refreshContent() } }
    @Published var frameIndex = 0 { didSet { if frameIndex != oldValue { showFrame() } } }
    @Published var compare: CompareMode = .after
    @Published var showPoints = true { didSet { refreshContent() } }
    /// how the frames and the result are shown (the data is not changed)
    @Published var display: PlanetaryDisplay = PlanetaryDisplay(rawValue: UserDefaults.standard.string(forKey: "AstroStudio.planetary.display") ?? "") ?? .asIs {
        didSet {
            UserDefaults.standard.set(display.rawValue, forKey: "AstroStudio.planetary.display")
            OpLog.change(L("月・惑星"), key: "display", L("表示: ") + display.label)
            refreshContent()
        }
    }
    @Published private(set) var content: ViewerContent?
    @Published private(set) var frameNote = ""

    // jobs
    @Published private(set) var busy = false
    @Published var progress: Double = 0
    @Published var status = "" { didSet { OpLog.status(L("月・惑星"), status) } }
    private var token: CancelToken?
    private var frameImage: AstroImage?
    /// an MP4 / MOV: the viewer's own reader (scrubbing does not disturb the one grading / stacking)
    private var viewerReader: VideoFrameReader?
    private var frameSerial = 0
    private var finishSerial = 0
    private var finishWork: DispatchWorkItem?
    private var contentSerial = 0
    private let queue = DispatchQueue(label: "AstroStudio.planetary", qos: .userInitiated)
    private let frameQueue = DispatchQueue(label: "AstroStudio.planetary.frame", qos: .userInitiated)

    static var waveletDescriptor: ComponentDescriptor? { ComponentCatalog.find("planetary.wavelet") }
    static var waveletDefaults: [String: String] {
        var p: [String: String] = [:]
        for s in waveletDescriptor?.params ?? [] { p[s.key] = s.defaultValue }
        return p
    }

    var hasSource: Bool { session != nil }
    var frameCount: Int { session?.count ?? 0 }
    /// frames a stack takes with the current setting
    var keepCount: Int { ranking.isEmpty ? 0 : max(1, min(ranking.count, Int((Double(ranking.count) * keepPercent / 100).rounded()))) }
    var result: AstroImage? { processed ?? stacked }

    // MARK: - opening

    func chooseSource() {
        let panel = NSOpenPanel()
        panel.title = L("月・惑星の動画・画像を開く")
        panel.message = L("動画（SER・AVI・MP4・MOV）1 つ、または連写した画像（複数）を選んでください")
        panel.allowsMultipleSelection = true
        panel.canChooseDirectories = false
        var types: [UTType] = [.movie, .mpeg4Movie, .quickTimeMovie, .image, .tiff, .png, .jpeg]
        for e in ["ser", "avi", "fits", "fit", "fts", "nef", "cr2", "cr3", "arw", "dng", "raf", "orf", "rw2"] {
            if let t = UTType(filenameExtension: e) { types.append(t) }
        }
        panel.allowedContentTypes = types
        guard panel.runModal() == .OK, !panel.urls.isEmpty else { return }
        open(urls: panel.urls)
    }

    func open(urls: [URL]) {
        guard !busy, let first = urls.first else { return }
        let ext = first.pathExtension.lowercased()
        OpLog.write(L("月・惑星"), L("開く: ") + urls.map(\.path).joined(separator: ", "))
        let movie = urls.count == 1 && !Self.videoExtensions.contains(ext)
            && (Self.movieExtensions.contains(ext) || UTType(filenameExtension: ext)?.conforms(to: .movie) == true)
        if movie {
            // MP4 / MOV: AVFoundation loads the track's details asynchronously
            busy = true
            progress = 0
            status = L("動画を開いています…")
            Task {
                do {
                    let r = try await VideoFrameReader.open(url: first)
                    let viewer = try? await VideoFrameReader.open(url: first)  // for scrubbing (does not disturb the grading)
                    DispatchQueue.main.async {
                        self.busy = false
                        let feed = LuckyFrameFeed(width: r.width, height: r.height) { [r] i in r.frame(i) }
                        guard let s = LuckySession.open(count: r.count, fps: r.fps, kind: r.kind, feed: feed) else {
                            self.status = L("開けません: 動画を開けません")
                            return
                        }
                        self.viewerReader = viewer
                        self.opened(s, urls: urls)
                        if !r.sizeNote.isEmpty {
                            self.sourceInfo += "  " + r.sizeNote
                            OpLog.write(L("月・惑星"), L("画素が正方形でない動画: ") + r.sizeNote)
                        }
                    }
                } catch {
                    let message = error.localizedDescription
                    DispatchQueue.main.async {
                        self.busy = false
                        self.status = L("開けません: %@", message)
                    }
                }
            }
            return
        }
        do {
            let s: LuckySession
            if urls.count == 1 && Self.videoExtensions.contains(ext) {
                s = try LuckySession.open(video: first.path)
            } else {
                s = try LuckySession.open(images: urls.map(\.path).sorted())
            }
            viewerReader = nil
            opened(s, urls: urls)
        } catch {
            status = L("開けません: %@", error.localizedDescription)
        }
    }

    /// a source opened: shown and graded
    private func opened(_ s: LuckySession, urls: [URL]) {
        guard let first = urls.first else { return }
        session = s
        sourceTitle = urls.count == 1 ? first.lastPathComponent : L("%@ ほか %@ 枚", first.lastPathComponent, urls.count - 1)
        sourceInfo = s.description
        isMonoSource = sourceInfo.contains(coreText("モノクロ")) || sourceInfo.contains(coreText("カラー（ベイヤー）")) // i18n: key
        bayer = s.bayer
        resetAnalysis()
        frameIndex = 0
        viewMode = .frames
        showFrame()
        analyze()
    }

    private func resetAnalysis() {
        quality = []
        ranking = []
        damaged = 0
        analyzed = false
        stacked = nil
        processed = nil
        points = []
        place = nil
        stackMessage = ""
        stackSettings = ""
    }

    // MARK: - grading, stacking

    func analyze() {
        guard let s = session, !busy else { return }
        let t = CancelToken()
        token = t
        busy = true
        progress = 0
        status = L("フレームを評価中…")
        let target = self.target
        OpLog.write(L("月・惑星"), L("評価: ") + target.label)
        let started = Date()
        queue.async {
            do {
                try s.analyze(options: ["target": target.rawValue], token: t) { f, m in
                    DispatchQueue.main.async { self.progress = f; self.status = m }
                }
                let q = s.qualities(), r = s.ranking(), broken = s.damagedCount
                DispatchQueue.main.async {
                    guard self.session === s else { return }
                    self.quality = q
                    self.ranking = r
                    self.damaged = broken
                    if broken > 0 { OpLog.write(L("月・惑星"), L("壊れたフレーム %@ 枚を除外（転送エラーなど）", broken)) }
                    self.analyzed = true
                    self.busy = false
                    self.progress = 0
                    let el = Date().timeIntervalSince(started)
                    self.status = String(format: L("評価しました: 使えるフレーム %d / %d 枚（%.1f 秒）。最も良いのは %d 番"), r.count, q.count, el,
                                         (r.first ?? 0) + 1) + (broken > 0 ? L("。壊れたフレーム %@ 枚（行のずれ・色の混ざり：転送エラー）は使いません", broken) : "")
                    if let best = r.first { self.frameIndex = best }
                    self.showFrame()
                }
            } catch {
                DispatchQueue.main.async {
                    self.busy = false
                    self.progress = 0
                    self.status = error.localizedDescription
                }
            }
        }
    }

    var stackOptions: [String: Any] {
        ["keepPercent": keepPercent, "apSize": apSize, "searchRadius": searchRadius, "localSelection": localSelection,
         "scale": scale, "normalize": normalize]
    }

    func stack() {
        guard let s = session, analyzed, !busy else { return }
        let t = CancelToken()
        token = t
        busy = true
        progress = 0
        status = L("重ね合わせ中…")
        let opts = stackOptions
        let settings = settingsText
        OpLog.write(L("月・惑星"), L("重ねる: ") + settings)
        let started = Date()
        queue.async {
            do {
                let img = try s.stack(options: opts, token: t) { f, m in
                    DispatchQueue.main.async { self.progress = f; self.status = m }
                }
                let msg = s.stackMessage, pts = s.points(), pl = s.stackPlace
                DispatchQueue.main.async {
                    guard self.session === s else { return }
                    self.stacked = img
                    self.processed = nil
                    self.points = pts
                    self.place = pl
                    self.stackMessage = msg
                    self.stackSettings = settings
                    self.busy = false
                    self.progress = 0
                    self.status = msg + String(format: L("（%.1f 秒）"), Date().timeIntervalSince(started))
                    self.viewMode = .result
                    self.finish()
                }
            } catch {
                DispatchQueue.main.async {
                    self.busy = false
                    self.progress = 0
                    self.status = error.localizedDescription
                }
            }
        }
    }

    var settingsText: String {
        var s = L("上位 %@%（%@ 枚）", Int(keepPercent.rounded()), keepCount)
        s += apSize > 0 ? L("・合わせる点 %@ px", apSize) + (localSelection ? L("（点ごとに選ぶ）") : "") : L("・全体だけで合わせる")
        if scale > 1 { s += String(format: L("・%.1f 倍"), scale) }
        return s
    }

    func cancel() {
        OpLog.write(L("月・惑星"), L("中止"))
        token?.cancel()
    }

    // MARK: - finishing (RGB alignment, wavelets)

    private func scheduleFinish() {
        finishWork?.cancel()
        let w = DispatchWorkItem { [weak self] in self?.finish() }
        finishWork = w
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.15, execute: w)
    }

    func finish() {
        guard let st = stacked else { return }
        finishSerial += 1
        let serial = finishSerial
        let align = rgbAlign, wave = waveletOn, params = wavelet
        queue.async {
            var img = st
            var note = ""
            do {
                if align && img.info.channels >= 3 {
                    img = try ComponentCatalog.apply("color.rgb_align", params: ["mode": "auto"], to: img)
                }
                if wave { img = try ComponentCatalog.apply("planetary.wavelet", params: params, to: img) }
            } catch {
                note = error.localizedDescription
            }
            DispatchQueue.main.async {
                guard serial == self.finishSerial, self.stacked === st else { return }
                self.processed = (align || wave) && note.isEmpty ? img : nil
                if !note.isEmpty { self.status = note }
                self.refreshContent()
            }
        }
    }

    func resetWavelet() {
        OpLog.write(L("月・惑星"), L("ウェーブレットを初期値に"))
        wavelet = Self.waveletDefaults
    }

    // MARK: - the viewer

    private func showFrame() {
        guard let s = session else {
            content = nil
            return
        }
        frameSerial += 1
        let serial = frameSerial, i = min(max(0, frameIndex), max(0, s.count - 1))
        frameNote = noteText(i)
        let vr = viewerReader
        frameQueue.async {
            let img: AstroImage?
            if let vr, let px = vr.frame(i) {
                img = AstroImage.fromRGB16(width: vr.width, height: vr.height, channels: 3, pixels: px, displayReferred: true)
            } else {
                img = s.frame(i)
            }
            DispatchQueue.main.async {
                guard serial == self.frameSerial else { return }
                self.frameImage = img
                if self.viewMode == .frames { self.refreshContent() }
            }
        }
    }

    private func noteText(_ i: Int) -> String {
        guard let s = session else { return "" }
        var t = "\(i + 1) / \(s.count)"
        if analyzed, i < quality.count {
            if let r = ranking.firstIndex(of: i) {
                t += String(format: L("　良さ %d 位（%.1f）"), r + 1, quality[i]) + (r < keepCount ? L("　重ねる") : "")
            } else {
                let n = s.note(i)
                t += L("　使いません") + (n.isEmpty ? "" : L("（%@）", n))
            }
        }
        return t
    }

    func refreshContent() {
        contentSerial += 1
        let serial = contentSerial
        let mode = viewMode
        let frame = frameImage, st = stacked, pr = processed, pts = showPoints ? points : [], sc = place?.scale ?? 1
        let shownAs = display
        frameNote = session.map { _ in noteText(min(max(0, frameIndex), max(0, frameCount - 1))) } ?? ""
        queue.async {
            var c: ViewerContent?
            if mode == .frames, let f = frame {
                let s = shownAs.stretch(for: f)
                c = ViewerContent(id: serial, imageSize: f.pixelSize, after: f.renderOverview(maxDimension: 4096, color: true, stretch: s),
                                  before: nil, overlay: nil)
            } else if mode == .result, let base = st {
                let shown = pr ?? base
                let s = shownAs.stretch(for: shown)
                let sb = shownAs.stretch(for: base)
                let size = base.pixelSize
                c = ViewerContent(id: serial, imageSize: size, after: shown.renderOverview(maxDimension: 4096, color: true, stretch: s),
                                  before: base.renderOverview(maxDimension: 4096, color: true, stretch: sb),
                                  overlay: pts.isEmpty ? nil : PlanetaryModel.pointsOverlay(pts, size: size, scale: sc))
            }
            DispatchQueue.main.async {
                guard serial == self.contentSerial else { return }
                self.content = c
            }
        }
    }

    /// the boxes of the alignment points (green: many frames there, yellow: few)
    static func pointsOverlay(_ pts: [LuckySession.Point], size: CGSize, scale: Double) -> CGImage? {
        let w = Int(size.width), h = Int(size.height)
        guard w > 0, h > 0, w * h < 40_000_000,
              let ctx = CGContext(data: nil, width: w, height: h, bitsPerComponent: 8, bytesPerRow: w * 4,
                                  space: CGColorSpaceCreateDeviceRGB(), bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)
        else { return nil }
        let maxFrames = max(1, pts.map(\.frames).max() ?? 1)
        ctx.setLineWidth(max(1, CGFloat(scale)))
        for p in pts {
            let s = p.size * scale * 0.5  // the box's core (the boxes overlap by half)
            let r = CGRect(x: p.center.x * scale - s / 2, y: Double(h) - p.center.y * scale - s / 2, width: s, height: s)
            let f = Double(p.frames) / Double(maxFrames)
            ctx.setStrokeColor(CGColor(red: 1 - f, green: 0.85, blue: 0.2, alpha: 0.75))
            ctx.stroke(r)
        }
        return ctx.makeImage()
    }

    // MARK: - saving

    func save() {
        guard let img = result else { return }
        let panel = NSSavePanel()
        panel.title = L("結果を保存")
        let base = (sourceTitle as NSString).deletingPathExtension
        panel.nameFieldStringValue = base + "_stack.tif"
        panel.allowedContentTypes = [.tiff, UTType(filenameExtension: "fits") ?? .data]
        panel.allowsOtherFileTypes = false
        guard panel.runModal() == .OK, let url = panel.url else { return }
        OpLog.write(L("月・惑星"), L("保存: %@", url.path))
        do {
            if ["fits", "fit", "fts"].contains(url.pathExtension.lowercased()) {
                try img.exportFITS(path: url.path, bitpix: -32, stretch: 0)
            } else {
                try img.saveTIFF(path: url.path, bits: 16, stretch: 0)
            }
            status = L("保存しました: %@", url.lastPathComponent)
        } catch {
            status = L("保存できません: %@", error.localizedDescription)
        }
    }

    /// the result into 画像の調整 (more processes, layers, masks)
    func openInWorkspace(_ ws: WorkspaceModel) {
        guard let img = result else { return }
        OpLog.write(L("月・惑星"), L("画像の調整で開く"))
        // a planetary stack is looked at as it is (not stretched like a deep sky image)
        img.setDisplayReferred(true)
        let base = (sourceTitle as NSString).deletingPathExtension
        ws.open(image: img, title: base + L("（%@ 枚を重ねた結果）", place?.frames ?? 0))
    }

    // MARK: - frames for the graph and the scrubber

    func step(_ d: Int) {
        guard frameCount > 0 else { return }
        frameIndex = min(frameCount - 1, max(0, frameIndex + d))
    }

    /// the next better / worse frame by rank
    func stepRank(_ d: Int) {
        guard !ranking.isEmpty else { return step(d) }
        let r = ranking.firstIndex(of: frameIndex) ?? 0
        frameIndex = ranking[min(ranking.count - 1, max(0, r + d))]
    }
}

/// how the moon and planets are shown: as they are (as a video player shows the frames), brightened (the
/// brightest part white, no curve), or stretched like a faint deep sky object
enum PlanetaryDisplay: String, CaseIterable, Identifiable {
    case asIs, brighten, stretch
    var id: String { rawValue }
    var label: String {
        switch self {
        case .asIs: return L("そのまま")
        case .brighten: return L("明るく")
        case .stretch: return L("引き伸ばす")
        }
    }
    var help: String {
        switch self {
        case .asIs: return L("撮った明るさのまま（動画のプレーヤーと同じ見え方）")
        case .brighten: return L("いちばん明るい所が白になるように、そのまま明るくします（暗く撮った動画に）")
        case .stretch: return L("淡い天体のように暗い所を持ち上げます（天王星・海王星の衛星など。惑星は白く飛びます）")
        }
    }

    func stretch(for img: AstroImage) -> ASDisplayStretch {
        switch self {
        case .asIs:
            return DisplayStretchDefaults.linear
        case .stretch:
            return img.displayStretch(color: true, stretch: .autoLinked)
        case .brighten:
            // the brightest colour's 99.9 % point to 95 % (a few hot pixels do not count)
            let h = img.histogram4(bins: 1024)
            var top = 0.0
            for ch in (h.isColor ? [h.r, h.g, h.b] : [h.l]) { top = max(top, Self.percentile(ch, 0.999)) }
            let k = 0.95 / max(0.02, top)
            var s = DisplayStretchDefaults.linear
            s.c0 = (0, 0, 0)
            s.scale = (k, k, k)
            s.mid = (0.5, 0.5, 0.5)  // (no curve)
            s.linear = 0
            return s
        }
    }

    /// the value below which the fraction q of the pixels lie (histogram of 0…1)
    static func percentile(_ h: [UInt32], _ q: Double) -> Double {
        let total = h.reduce(0) { $0 + UInt64($1) }
        guard total > 0, !h.isEmpty else { return 1 }
        let limit = UInt64(Double(total) * (1 - q))
        var acc: UInt64 = 0
        for i in stride(from: h.count - 1, through: 0, by: -1) {
            acc += UInt64(h[i])
            if acc > limit { return (Double(i) + 1) / Double(h.count) }
        }
        return 1
    }
}
