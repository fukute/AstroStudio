import Combine
import CoreGraphics
import Foundation
import ImageIO
import UniformTypeIdentifiers

// Rendering the frames of a time-lapse on several threads:
//  - TLParallel.ordered: several photos are developed at the same time (RAW decoding is single
//    threaded, so the frames themselves are spread over the cores), the results are handed over in
//    order (light trails, the video writer and the cross-fades need them in order)
//  - TLRenderPlan: a snapshot of everything needed to render a frame (thread-safe)
//  - TLVideoPreview: the small video preview (before / after) and its player

// MARK: - parallel work in order

enum TLParallel {
    /// how many frames at the same time. Decoding a RAW runs on one thread per file and is the
    /// longest part with big RAW files (45 MP: about 0.5 s, the development on the GPU less than
    /// 0.1 s), so up to one frame per core, as far as the memory allows (swapping slows everything
    /// down). The heavy parts of each frame use all the cores anyway. (`light`: kept for the callers.)
    static func concurrency(perItemMB: Double, light: Bool = false) -> Int {
        let cores = ProcessInfo.processInfo.activeProcessorCount
        #if os(iOS)
        // iPhone / iPad: the app's share of the memory counts (the system stops an app that goes beyond it, about
        // half of the memory), and what the share has left now: a frame at a time on a 4 GB iPhone with big RAWs
        let left = Double(ComponentCatalog.memoryForWorkMB)
        let fits = Int(left * 0.45 / max(30, perItemMB))
        return max(1, min(min(max(2, cores), 4), fits))
        #else
        let memMB = Double(ProcessInfo.processInfo.physicalMemory) / 1_048_576
        // what is free now counts too: other windows (a big stack in 画像の調整, a video in 月・惑星) and other
        // apps may hold much of it, and frames beyond that are swapped (the export slowed down to half)
        var budget = memMB * 0.35
        if let free = availableMemoryMB() { budget = min(budget, max(memMB * 0.12, free * 0.7)) }
        let byMemory = Int(budget / max(30, perItemMB))
        let limit = min(max(2, cores), 8)
        return max(1, min(limit, byMemory))
        #endif
    }

    /// memory the system can give without swapping (free, inactive, purgeable, speculative pages), MB
    static func availableMemoryMB() -> Double? {
        var stats = vm_statistics64()
        var count = mach_msg_type_number_t(MemoryLayout<vm_statistics64_data_t>.stride / MemoryLayout<integer_t>.stride)
        let result = withUnsafeMutablePointer(to: &stats) { p in
            p.withMemoryRebound(to: integer_t.self, capacity: Int(count)) { host_statistics64(mach_host_self(), HOST_VM_INFO64, $0, &count) }
        }
        guard result == KERN_SUCCESS else { return nil }
        let pages = Double(stats.free_count) + Double(stats.inactive_count) + Double(stats.purgeable_count) + Double(stats.speculative_count)
        return pages * Double(vm_kernel_page_size) / 1_048_576
    }

    /// produce(i) runs on several threads (at most `concurrency` frames in work or waiting);
    /// consume(i, result) is called on the calling thread in the order 0, 1, 2 ...
    static func ordered<T>(count: Int, concurrency: Int, token: CancelToken,
                           produce: @escaping (Int) throws -> T,
                           consume: (Int, T) throws -> Void) throws {
        guard count > 0 else { return }
        let buffer = OrderedBuffer<T>(limit: concurrency)
        let feeder = Thread {
            for i in 0..<count {
                guard buffer.acquire(), !token.isCancelled else { break }
                DispatchQueue.global(qos: .userInitiated).async {
                    buffer.put(i, Result { try produce(i) })
                }
            }
        }
        feeder.start()
        defer { buffer.stop() }
        for i in 0..<count {
            let r = buffer.take(i, token: token)
            try consume(i, try r.get())
        }
    }
}

private final class OrderedBuffer<T> {
    private let cond = NSCondition()
    private var items: [Int: Result<T, Error>] = [:]
    private var inWork = 0
    private var stopped = false
    private let limit: Int

    init(limit: Int) { self.limit = max(1, limit) }

    /// the feeder waits for a free place; false: stop
    func acquire() -> Bool {
        cond.lock()
        defer { cond.unlock() }
        while inWork >= limit && !stopped { cond.wait() }
        if stopped { return false }
        inWork += 1
        return true
    }

    func put(_ i: Int, _ r: Result<T, Error>) {
        cond.lock()
        items[i] = r
        cond.broadcast()
        cond.unlock()
    }

    /// the result of item i (waits for it)
    func take(_ i: Int, token: CancelToken) -> Result<T, Error> {
        cond.lock()
        defer { cond.unlock() }
        while items[i] == nil {
            if token.isCancelled { return .failure(CancellationError()) }
            _ = cond.wait(until: Date().addingTimeInterval(0.2))
        }
        inWork -= 1
        cond.broadcast()
        return items.removeValue(forKey: i) ?? .failure(CancellationError())
    }

    func stop() {
        cond.lock()
        stopped = true
        cond.broadcast()
        cond.unlock()
    }
}

// MARK: - what is needed to render the frames

struct TLRenderPlan {
    var project: TLProject
    let frames: [TLFrame]
    let brightness: TLBrightness
    let crop: [String: String]
    let videoSize: CGSize
    /// the smoothed whole-photo measurements of the adjustments by photo (TLAdaptiveMeasures; empty: none)
    var measures: [[String: [Double]]?] = []

    /// the exposure offset of photo i (deflicker, Auto Transition, Holy Grail)
    func offset(_ i: Int) -> Double { i < brightness.offset.count ? brightness.offset[i] : 0 }

    static func json(_ o: [String: Any]) -> String {
        guard let data = try? JSONSerialization.data(withJSONObject: o), let s = String(data: data, encoding: .utf8) else { return "{}" }
        return s
    }

    private var developDict: [String: Any] {
        ["debayer": project.develop.debayer, "wb": project.develop.wb, "matrix": project.develop.matrix,
         "highlights": project.develop.highlights, "fast": project.develop.fast]
    }

    /// options of photo i: corrections (exposure offset, areas), crop, size; the smoothed measurements of
    /// the adjustments (measure: measure them anyway, for lastTimelapseMeasures)
    func options(_ i: Int, width: Int, height: Int, corrected: Bool = true, measure: Bool = false,
                 extra: [String: Any] = [:]) -> String {
        var o = developDict
        // the memory of one frame: the core starts a frame when the memory can take it (as_tl_render)
        o["memoryMB"] = width >= Int(videoSize.width) && width > 0 ? frameMB() : frameMB(previewSide: max(width, height, 640))
        if corrected {
            o["ev"] = offset(i)
            if let g = brightness.areaGrid(i) {
                o["grid"] = ["cols": brightness.areaDivision, "rows": brightness.areaDivision, "values": g] as [String: Any]
            }
            if !measure, i < measures.count, let m = measures[i], !m.isEmpty { o["measures"] = m }
        }
        o["recordMeasures"] = measure
        o["crop"] = crop
        for (k, v) in project.groundOptions { o[k] = v }
        o["width"] = width
        o["height"] = height
        for (k, v) in extra { o[k] = v }
        return TLRenderPlan.json(o)
    }

    /// the whole-photo measurements of the adjustments of photo i (rendered small, measured anew)
    func renderMeasure(_ i: Int, side: Int = 640) throws -> [String: [Double]] {
        let src = try TLSource.load(frames[i].path)
        let cw = Double(crop["w"] ?? "1") ?? 1, ch = Double(crop["h"] ?? "1") ?? 1
        let maxDim = max(400, Int((Double(side) * 1.25 / max(0.05, min(cw, ch))).rounded()))
        _ = try AstroImage.timelapseRender(path: src.path, input: src.image, stepsJSON: project.stepsJSON(at: i),
                                           optionsJSON: options(i, width: 0, height: 0, measure: true, extra: ["maxDim": maxDim]))
        return AstroImage.lastTimelapseMeasures().values
    }

    /// photos needed for the video (with light trails every photo of the range)
    func neededPhotos(_ timing: TLTiming) -> [Int] {
        if project.trails.mode != "none" { return timing.photos }
        var set = Set<Int>()
        for v in 0..<timing.videoFrames {
            let s = timing.source(v)
            set.insert(s.a)
            set.insert(s.b)
        }
        return set.sorted()
    }

    /// the video needs at most half of the photo: the core develops with super pixels (2 x 2)
    var quickDevelopment: Bool {
        guard project.develop.fast, let f = frames.first, f.width > 0, f.height > 0 else { return false }
        let cw = Double(crop["w"] ?? "1") ?? 1, ch = Double(crop["h"] ?? "1") ?? 1
        let required = max(Double(videoSize.width) / max(1, cw * Double(f.width)),
                           Double(videoSize.height) / max(1, ch * Double(f.height)))
        return required <= 0.5
    }

    /// memory of one frame in work (MB)
    func frameMB(previewSide: Int? = nil) -> Double {
        let photo = Double(max(1, frames.first.map { $0.width * $0.height } ?? 24_000_000))
        if let side = previewSide {
            // a draft development (half size) + small pictures
            return photo * 12 / 1_048_576 + Double(side * side) * 40 / 1_048_576
        }
        // the photo while it is read and developed: the file, 16 bit, float and the development
        // (super pixels: a quarter of the pixels; full colour development: several full planes; on the CPU in
        // bands of rows: hardly more than the RAW itself), then the video frame through the recipe
        let perPixel = ComponentCatalog.gpuPreference ? (quickDevelopment ? 18.0 : 56.0) : 12.0
        // (next to the photo as it was read; the two are not at their most at the same time)
        return max(photo * perPixel, photo * 4 + Double(videoSize.width * videoSize.height) * 60) / 1_048_576
    }

    /// the frame of the video (full quality) and the seconds spent (TLTimes)
    func render(_ i: Int) throws -> (image: AstroImage, times: TLTimes) {
        let t0 = Date()
        let src = try TLSource.load(frames[i].path)
        let decode = Date().timeIntervalSince(t0)   // JPEG / PNG decoded by the app
        let img = try AstroImage.timelapseRender(path: src.path, input: src.image, stepsJSON: project.stepsJSON(at: i),
                                                 optionsJSON: options(i, width: Int(videoSize.width), height: Int(videoSize.height)))
        var t = TLTimes(AstroImage.lastTimelapseTimings(), steps: AstroImage.lastTimelapseSteps(),
                        gpu: AstroImage.lastTimelapseOnGPU, gpuProblem: AstroImage.lastTimelapseGPUProblem)
        t.load += decode
        return (img, t)
    }

    /// small pictures for the video preview: developed once (quick), then after / before
    func renderPreview(_ i: Int, width: Int, height: Int) throws -> (after: AstroImage, before: AstroImage) {
        let src = try TLSource.load(frames[i].path)
        let cw = Double(crop["w"] ?? "1") ?? 1, ch = Double(crop["h"] ?? "1") ?? 1
        let need = Double(max(width, height)) * 1.6 / max(0.05, min(cw, ch))
        var d = developDict
        d["linear"] = true
        d["maxDim"] = max(400, Int(need.rounded()))
        let base = try AstroImage.timelapseRender(path: src.path, input: src.image, stepsJSON: "[]", optionsJSON: TLRenderPlan.json(d))
        let after = try AstroImage.timelapseRender(path: nil, input: base, stepsJSON: project.stepsJSON(at: i),
                                                   optionsJSON: options(i, width: width, height: height))
        let before = try AstroImage.timelapseRender(path: nil, input: base, stepsJSON: "[]",
                                                    optionsJSON: options(i, width: width, height: height, corrected: false))
        return (after, before)
    }

    /// light trails of the settings (nil: none)
    func makeTrails() -> TrailsAccumulator? {
        let t = project.trails
        switch t.mode {
        case "accumulate": return TrailsAccumulator(mode: .accumulate, length: t.length, decay: t.decay / 100)
        case "window": return TrailsAccumulator(mode: .window, length: t.length, decay: t.decay / 100)
        case "decay": return TrailsAccumulator(mode: .decay, length: t.length, decay: t.decay / 100)
        default: return nil
        }
    }

    /// mask of the trails for a frame of this size (nil: everywhere)
    func trailsMask(like frame: AstroImage) -> AstroImage? {
        guard project.trails.useMask, !project.trails.mask.isEmpty else { return nil }
        return try? ComponentCatalog.makeMask("mask.shape", params: TimelapseRenderJob.params(project.trails.mask), from: frame)
    }
}

extension AstroImage {
    /// JPEG of the image as it is shown
    func jpegData(quality: Double) -> Data? {
        guard let cg = displayCGImage() else { return nil }
        let out = NSMutableData()
        guard let dest = CGImageDestinationCreateWithData(out as CFMutableData, UTType.jpeg.identifier as CFString, 1, nil) else {
            return nil
        }
        CGImageDestinationAddImage(dest, cg, [kCGImageDestinationLossyCompressionQuality: quality] as CFDictionary)
        return CGImageDestinationFinalize(dest) ? out as Data : nil
    }
}

// MARK: - video preview

final class TLVideoPreview: ObservableObject {
    enum Compare: String, CaseIterable, Identifiable {
        case after, before, split, side
        var id: String { rawValue }
        var label: String {
            switch self {
            case .after: return L("調整後")
            case .before: return L("調整前")
            case .split: return L("左右で比較")
            case .side: return L("並べて表示")
            }
        }
    }

    @Published var compare: Compare = .split
    @Published var split: CGFloat = 0.5
    @Published var position = 0
    @Published private(set) var playing = false
    @Published var loop = true
    @Published var maxSide = 640
    @Published fileprivate(set) var building = false
    @Published fileprivate(set) var progress = 0.0
    @Published private(set) var count = 0
    @Published var stale = false
    var signature = ""

    private var store: [Int: (after: Data, before: Data)] = [:]
    private var histograms: [Int: (after: HistogramData?, before: HistogramData?)] = [:]
    private var cache: [String: CGImage] = [:]
    private var cacheOrder: [String] = []
    private var timer: Timer?
    /// set by the window: video frames and frame rate of the current settings
    var videoFrames = 0
    var fps = 30.0

    var isEmpty: Bool { store.isEmpty }

    func begin(signature: String) {
        pause()
        store = [:]
        histograms = [:]
        cache = [:]
        cacheOrder = []
        count = 0
        position = 0
        self.signature = signature
        stale = false
        building = true
        progress = 0
    }

    func put(_ photo: Int, after: Data, before: Data, afterHistogram: HistogramData?, beforeHistogram: HistogramData?) {
        store[photo] = (after, before)
        histograms[photo] = (afterHistogram, beforeHistogram)
        count = store.count
    }

    func histogram(_ photo: Int, before: Bool) -> HistogramData? {
        before ? histograms[photo]?.before : histograms[photo]?.after
    }

    func has(_ photo: Int) -> Bool { store[photo] != nil }

    func image(_ photo: Int, before: Bool) -> CGImage? {
        let key = "\(photo)\(before ? "b" : "a")"
        if let c = cache[key] { return c }
        guard let entry = store[photo] else { return nil }
        let data = before ? entry.before : entry.after
        guard let src = CGImageSourceCreateWithData(data as CFData, nil),
              let cg = CGImageSourceCreateImageAtIndex(src, 0, nil) else { return nil }
        cache[key] = cg
        cacheOrder.append(key)
        if cacheOrder.count > 32 { cache[cacheOrder.removeFirst()] = nil }
        return cg
    }

    // MARK: playback

    func togglePlay() { playing ? pause() : play() }

    func play() {
        guard videoFrames > 0, !store.isEmpty else { return }
        if position >= videoFrames - 1 { position = 0 }
        timer?.invalidate()
        let t = Timer(timeInterval: 1 / max(1, fps), repeats: true) { [weak self] _ in self?.tick() }
        RunLoop.main.add(t, forMode: .common)
        timer = t
        playing = true
    }

    func pause() {
        timer?.invalidate()
        timer = nil
        playing = false
    }

    func step(_ d: Int) {
        pause()
        position = min(max(0, position + d), max(0, videoFrames - 1))
    }

    private func tick() {
        if position + 1 >= videoFrames {
            if loop { position = 0 } else { pause() }
        } else {
            position += 1
        }
    }
}

extension TimelapseModel {
    /// Makes the small video preview (before / after) on several threads; also measures the brightness
    /// of the finished frames for the visual deflicker.
    func makeVideoPreview() {
        OpLog.write(L("タイムラプス"), L("動画プレビューを作成"))
        guard hasFrames, !busy else { return }
        let player = self.player
        let basePlan = renderPlan()
        let timing = TLTiming(output: project.output, frames: frames)
        let photos = basePlan.neededPhotos(timing)
        guard !photos.isEmpty else { return }
        let v = videoSize
        let f = min(1.0, Double(player.maxSide) / Double(max(v.width, v.height)))
        let w = TLVideo.even(Double(v.width) * f), h = TLVideo.even(Double(v.height) * f)
        player.begin(signature: lookSignature())
        buildingPreview = true
        let t = CancelToken()
        previewToken = t
        status = L("動画プレビューを作成中…")
        watchProgress()
        let trim = project.deflicker.trim / 100
        let total = photos.count
        let concurrency = TLParallel.concurrency(perItemMB: basePlan.frameMB(previewSide: player.maxSide), light: true)
        let started = Date()
        DispatchQueue.global(qos: .userInitiated).async {
            // 調整のちらつき防止: photos without the whole-photo measurements of the adjustments are measured first
            let prepared = TLAdaptiveMeasures.prepare(basePlan, photos: photos, token: t) { d, n in
                DispatchQueue.main.async {
                    self.progress = Double(d) / Double(n)
                    self.status = L("動画プレビュー：調整のちらつき防止の測定中… %@ / %@", d, n)
                }
            }
            let plan = prepared.plan
            if !prepared.fresh.isEmpty {
                let fresh = prepared.fresh
                DispatchQueue.main.async {
                    var p = self.project
                    for (k, v) in fresh { p.adaptive[k] = v }
                    self.project = p
                    player.signature = self.lookSignature()  // (the preview is made with them: not old)
                    player.stale = false
                }
            }
            let trails = plan.makeTrails()
            var mask: AstroImage?
            var visual: [String: Double] = [:]
            var failure: String?
            do {
                try TLParallel.ordered(count: total, concurrency: concurrency, token: t, produce: { k -> TLPreviewPiece in
                    let p = photos[k]
                    let r = try plan.renderPreview(p, width: w, height: h)
                    let lum = r.after.timelapseLuminance(trim: trim)
                    return TLPreviewPiece(photo: p, after: r.after, afterJPEG: trails == nil ? r.after.jpegData(quality: 0.8) : nil,
                                          beforeJPEG: r.before.jpegData(quality: 0.8) ?? Data(), luminance: lum,
                                          afterHistogram: trails == nil ? r.after.histogram4(bins: 256) : nil,
                                          beforeHistogram: r.before.histogram4(bins: 256))
                }, consume: { k, piece in
                    var a = piece.afterJPEG
                    var ah = piece.afterHistogram
                    if let trails {
                        if mask == nil { mask = plan.trailsMask(like: piece.after) }
                        let withTrails = trails.add(piece.after, mask: mask) ?? piece.after
                        a = withTrails.jpegData(quality: 0.8)
                        ah = withTrails.histogram4(bins: 256)
                    }
                    let p = piece.photo
                    if piece.luminance > 0 {
                        let e = p < plan.brightness.exposure.count ? plan.brightness.exposure[p] : 0
                        let o = p < plan.brightness.offset.count ? plan.brightness.offset[p] : 0
                        visual[plan.frames[p].name] = log2(piece.luminance) - o - e
                    }
                    let after = a ?? Data(), before = piece.beforeJPEG
                    let afterHist = ah, beforeHist = piece.beforeHistogram
                    let done = Double(k + 1) / Double(total)
                    let elapsed = Date().timeIntervalSince(started)
                    DispatchQueue.main.async {
                        player.put(p, after: after, before: before, afterHistogram: afterHist, beforeHistogram: beforeHist)
                        player.progress = done
                        self.progress = done
                        let left = done > 0.03 ? elapsed / done * (1 - done) : 0
                        self.status = L("動画プレビューを作成中… %@ / %@", k + 1, total)
                            + (left > 1 ? String(format: L("（残り約 %d 分 %02d 秒）"), Int(left) / 60, Int(left) % 60) : "")
                    }
                })
            } catch is CancellationError {
                failure = L("動画プレビューの作成を中止しました")
            } catch {
                failure = L("動画プレビューを作れません: ") + error.localizedDescription
            }
            let measured = visual
            let message = failure
            DispatchQueue.main.async {
                player.building = false
                self.buildingPreview = false
                self.progress = 0
                if !measured.isEmpty {
                    var p = self.project   // one change (the brightness is computed once)
                    for (k, v) in measured { p.visual[k] = v }
                    self.project = p
                }
                self.status = message ?? String(format: L("動画プレビューを作りました（%d 枚、%d×%d、%.0f 秒）"), total, w, h,
                                                 Date().timeIntervalSince(started))
                if message == nil { player.play() }
            }
        }
    }

    func cancelVideoPreview() {
        OpLog.write(L("タイムラプス"), L("動画プレビューを中止"))
        previewToken?.cancel()
        AstroImage.cancelWaitingFrames()
    }
}

/// a frame in progress in the core: shown when a long job (measurement, video preview, export)
/// does not move on, so a file that does not come is visible instead of a silent stop
struct TLActivity {
    let file: String
    let stage: String
    let stageSeconds: Double

    static var current: [TLActivity] {
        AstroImage.frameActivityText.split(separator: "\n").compactMap { line in
            let f = line.split(separator: "\t", omittingEmptySubsequences: false)
            guard f.count >= 3, let s = Double(f[2]) else { return nil }
            return TLActivity(file: String(f[0]), stage: String(f[1]), stageSeconds: s)
        }
    }

    static func stageName(_ s: String) -> String {
        switch s {
        case "disk": return L("ディスクの順番待ち")
        case "read": return L("ファイルの読み込み")
        case "decode": return L("RAW の展開")
        case "develop": return L("現像・調整")
        case "gpu-wait": return L("GPU の順番待ち")
        case "gpu": return L("GPU での処理")
        default: return L("準備")
        }
    }

    /// the photo itself is worked on (not waiting for its turn)
    var isWork: Bool { stage != "disk" && stage != "gpu-wait" }

    static func heatName(_ h: ProcessInfo.ThermalState) -> String {
        switch h {
        case .nominal: return L("ふつう")
        case .fair: return L("やや高い")
        case .serious: return L("高い（システムが処理を遅くします）")
        case .critical: return L("とても高い（システムが処理を大きく遅くします）")
        @unknown default: return "?"
        }
    }

    /// "40 秒進んでいません — IMG_0012.NEF：ファイルの読み込みに 38 秒（ほかに待っている写真 3 枚）。…"
    /// cause: the longest work on one photo since the progress stopped (it may have ended just now)
    static func describe(_ cause: TLActivity?, among list: [TLActivity], quiet: Double, heat: ProcessInfo.ThermalState) -> String {
        var text = L("%@ 秒進んでいません", Int(quiet))
        guard let c = cause else { return text + L("（処理中のフレームはありません）") }
        text += " — " + c.file + L("：") + stageName(c.stage) + L("に %@ 秒", Int(c.stageSeconds))
        let waiting = list.filter { $0.file != c.file }.count
        if waiting > 0 { text += L("（ほかに待っている写真 %@ 枚）", waiting) }
        switch c.stage {
        case "read":
            #if os(iOS)
            text += L("。写真のある場所（外付けのディスク・カードリーダー・iCloud など）からの読み込みが遅くなっています。書き出しは続いています")
            #else
            text += L("。写真のあるディスクからの読み込みが遅くなっています（外付けディスクの発熱・スリープ・接続、iCloud Drive、ネットワークのフォルダなど）。処理は続いています")
            #endif
        case "gpu":
            text += L("。GPU での処理に時間がかかっています：続くときは、設定の「出力」の「GPU（Metal）で処理する」をオフにして試してください")
        case "decode":
            text += c.stageSeconds >= 30 ? L("。RAW の展開で止まっています（このファイルが壊れていないか確認してください）") : ""
        default:
            break
        }
        if heat.rawValue >= ProcessInfo.ThermalState.serious.rawValue {
            text += L("。本体が熱くなっているため、処理が遅くなっています（冷えると速さが戻ります）")
        }
        return text
    }
}

/// where the time of a frame goes (seconds)
/// one part of the render of a frame (from the core)
struct TLStepTime {
    let id: String
    let seconds: Double
    let gpu: Bool
    var amount = 0.0   // load.read: bytes
}

struct TLTimes {
    var load = 0.0, develop = 0.0, adjust = 0.0, finish = 0.0, write = 0.0
    var quick = 0
    var frames = 0
    var gpuFrames = 0
    /// frames the GPU (on) could not do, and why (the last one)
    var gpuMissed = 0
    var gpuProblem = ""
    /// photos whose file took 5 s or longer to read, and those seconds together
    var slowReads = 0
    var slowReadSeconds = 0.0
    /// each part (id): seconds summed over the frames, frames that had it, of them on the GPU; in order
    /// gpuSeconds: of the frames done on the GPU
    var parts: [String: (seconds: Double, count: Int, gpu: Int, amount: Double, gpuSeconds: Double)] = [:]
    var order: [String] = []

    init() {}

    init(_ core: [Double], steps: [TLStepTime] = [], gpu: Bool = false, gpuProblem: String = "") {
        if core.count >= 5 {
            load = core[0]
            develop = core[1]
            adjust = core[2]
            finish = core[3]
            quick = core[4] > 0.5 ? 1 : 0
        }
        frames = 1
        gpuFrames = gpu ? 1 : 0
        self.gpuProblem = gpuProblem
        gpuMissed = gpuProblem.isEmpty ? 0 : 1
        for s in steps {
            if s.id == "load.read", s.seconds >= 5 {
                slowReads += 1
                slowReadSeconds += s.seconds
            }
            addPart(s.id, seconds: s.seconds, count: 1, gpu: s.gpu ? 1 : 0, amount: s.amount, gpuSeconds: s.gpu ? s.seconds : 0)
        }
    }

    private mutating func addPart(_ id: String, seconds: Double, count: Int, gpu: Int, amount: Double, gpuSeconds: Double) {
        if let p = parts[id] {
            parts[id] = (p.seconds + seconds, p.count + count, p.gpu + gpu, p.amount + amount, p.gpuSeconds + gpuSeconds)
        } else {
            parts[id] = (seconds, count, gpu, amount, gpuSeconds)
            order.append(id)
        }
    }

    mutating func add(_ o: TLTimes) {
        load += o.load
        develop += o.develop
        adjust += o.adjust
        finish += o.finish
        write += o.write
        quick += o.quick
        frames += o.frames
        gpuFrames += o.gpuFrames
        gpuMissed += o.gpuMissed
        slowReads += o.slowReads
        slowReadSeconds += o.slowReadSeconds
        if !o.gpuProblem.isEmpty { gpuProblem = o.gpuProblem }
        for id in o.order {
            if let p = o.parts[id] {
                addPart(id, seconds: p.seconds, count: p.count, gpu: p.gpu, amount: p.amount, gpuSeconds: p.gpuSeconds)
            }
        }
    }

    /// the name of a part for the report
    static func partName(_ id: String) -> String {
        switch id {
        case "develop.levels": return L("黒・白レベルとWB")
        case "develop.demosaic": return L("色の補間")
        case "develop.copy": return L("画像の準備")
        case "develop.resize": return L("縮小")
        case "develop.calm": return L("カラーノイズの低減")
        case "develop.matrix": return L("カラーマトリクス")
        case "develop.exposure": return L("露出補正")
        case "develop.crop": return L("切り抜き")
        case "finish.resize": return L("動画の大きさへ")
        case "finish.display": return L("表示用の階調")
        case "gpu.download": return L("GPU から受け取り")
        case "gpu.upload": return L("GPU へ送り直し")
        case "gpu.wait": return L("GPU の順番待ち")
        case "load.read", "load.file": return L("ファイルの読み込み")
        case "load.wait": return L("ディスクの順番待ち")
        case "load.streams": return L("同時に読むファイル")
        case "load.unpack": return L("RAW の展開（LibRaw）")
        case "load.convert": return L("RAW の変換")
        case "memory.wait": return L("メモリの空き待ち")
        case "memory.retry": return L("メモリ不足でやり直し")
        default: return ComponentCatalog.all.first { $0.id == id }?.name ?? id
        }
    }

    /// "読み込み 0.40・現像 0.30 …秒（1 枚あたり）" and, on a second line, each part
    var summary: String {
        guard frames > 0 else { return "" }
        let n = Double(frames)
        var s = String(format: L("1 枚あたり：RAW の読み込み %.2f・現像 %.2f・調整 %.2f・仕上げ %.2f・書き込み %.3f 秒"),
                       load / n, develop / n, adjust / n, finish / n, write / n)
        if quick > 0 { s += L("（%@ 高速現像）", quick == frames ? L("すべて") : L("%@ 枚", quick)) }
        if gpuFrames > 0 && gpuFrames < frames { s += L("（GPU %@ 枚・CPU %@ 枚）", gpuFrames, frames - gpuFrames) }
        if !order.isEmpty {
            let items = order.compactMap { id -> String? in
                guard id != "load.streams", let p = parts[id], p.count > 0 else { return nil }
                let place = p.gpu == p.count ? "GPU" : (p.gpu == 0 ? "CPU" : "GPU/CPU")
                var item = String(format: "%@ %.3f", TLTimes.partName(id), p.seconds / n) + " " + place
                if p.gpu > 0, p.gpu < p.count {  // some frames on each: how many, how long each takes
                    item += L("（GPU %@ 枚 %@・CPU %@ 枚 %@）", p.gpu, String(format: "%.3f", p.gpuSeconds / Double(p.gpu)), p.count - p.gpu,
                              String(format: "%.3f", (p.seconds - p.gpuSeconds) / Double(p.count - p.gpu)))
                }
                if id == "load.read", p.amount > 0, p.seconds > 0 {
                    // the speed of the disk while it reads (the waiting is not in it)
                    item += String(format: L("（%.0f MB・1 ファイル %.0f MB/秒"), p.amount / Double(p.count) / 1_000_000,
                                   p.amount / p.seconds / 1_000_000)
                    if let st = parts["load.streams"], st.count > 0 {
                        // several files at a time: the disk delivers this speed for each, times the number
                        item += String(format: L("・同時に %.1f ファイル"), st.amount / Double(st.count))
                    }
                    item += L("）")
                }
                return item
            }
            s += L("\n内訳（秒・1 枚あたり）：") + items.joined(separator: L("・"))
        }
        if slowReads > 0 {
            s += L("\nファイルの読み込みに 5 秒以上かかった写真：%@ 枚（合わせて %@ 秒）", slowReads, Int(slowReadSeconds))
        }
        if gpuMissed > 0 {
            s += L("\nGPU で処理できず CPU で処理した %@ 枚：%@", gpuMissed, gpuProblem)
            if gpuProblem.contains("-4") || gpuProblem.contains(L("GPU のメモリが足りません")) {
                s += L("（画面やほかのアプリも GPU のメモリを使います。ブラウザーなど GPU を使うアプリを閉じると、GPU で処理できることがあります）")
            }
        }
        return s
    }
}

struct TLPreviewPiece {
    let photo: Int
    let after: AstroImage
    let afterJPEG: Data?
    let beforeJPEG: Data
    let luminance: Double
    let afterHistogram: HistogramData?
    let beforeHistogram: HistogramData?
}
