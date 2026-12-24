import AVFoundation
import CoreVideo
import Foundation
import ImageIO
import VideoToolbox
import UniformTypeIdentifiers
#if canImport(AstroCore)
import AstroCore  // Swift Package build (Xcode: the bridging header)
#endif

// Renders the time-lapse: every photo through the recipe (its keyframe-interpolated parameters and
// exposure offset / area map), cropped and resized to the video, light trails over the photos, then
// written as a video (AVAssetWriter: H.264 / HEVC / ProRes) or as numbered images (TIFF 16 bit /
// PNG / JPEG). The photos are developed on several threads at the same time (TLParallel).

final class TimelapseRenderJob {
    private let plan: TLRenderPlan
    private let url: URL
    private let timing: TLTiming

    init(plan: TLRenderPlan, url: URL) {
        self.plan = plan
        self.url = url
        self.timing = TLTiming(output: plan.project.output, frames: plan.frames)
    }

    private var project: TLProject { plan.project }
    private var size: CGSize { plan.videoSize }

    private var format: (id: String, label: String, ext: String, video: Bool) {
        TLVideo.formats.first { $0.id == project.output.format } ?? TLVideo.formats[0]
    }

    // MARK: run

    /// Several photos are developed at the same time (TLParallel); the trails, cross-fades and the
    /// writer take them in order.
    /// where the time went (shown after the export)
    private(set) var times = TLTimes()
    private(set) var threadsUsed = 0
    /// the photos, the video and the recipe (for the log)
    private(set) var setup = ""
    /// photos that ran out of memory during the export (done again alone) and the photos at a time after it
    private(set) var memoryFailures = 0
    private(set) var memoryAtATime = 0
    /// the memory during the export (MB, 0 = not known): free at the start and at its lowest, the most this app used
    private(set) var memoryWatch = (freeFirst: 0.0, freeLowest: 0.0, appMost: 0.0)
    private(set) var seconds = 0.0
    /// whole-photo measurements of the adjustments made for this export (for the project)
    private(set) var newAdaptive: [String: TLAdaptive] = [:]
    /// seconds spent measuring them first
    private(set) var adaptiveSeconds = 0.0
    /// photos rendered with smoothed measurements
    private(set) var smoothedPhotos = 0

    func run(token: CancelToken, progress: @escaping (Double, String) -> Void) -> RunOutcome {
        guard timing.videoFrames > 0 else { return .failed(L("書き出すフレームがありません")) }
        var failures0: Int32 = 0
        as_tl_memory_state(&failures0, nil, nil)
        as_tl_memory_watch(1, nil, nil, nil)
        defer {
            var failures: Int32 = 0, atATime: Int32 = 0
            as_tl_memory_state(&failures, nil, &atATime)
            memoryFailures = Int(failures - failures0)
            memoryAtATime = Int(atATime)
            var first = 0.0, lowest = 0.0, most = 0.0
            as_tl_memory_watch(0, &first, &lowest, &most)
            memoryWatch = (first, lowest, most)
        }
        let photos = plan.neededPhotos(timing)
        // 調整のちらつき防止: the whole-photo measurements of the adjustments, smoothed over the photos
        // (photos without usable ones are measured first, small)
        let m0 = Date()
        let prepared = TLAdaptiveMeasures.prepare(plan, photos: photos, token: token) { d, n in
            progress(0, L("調整のちらつき防止の測定中… %@ / %@（書き出しの前に、小さく現像して測ります）", d, n))
        }
        newAdaptive = prepared.fresh
        smoothedPhotos = photos.filter { $0 < prepared.plan.measures.count && prepared.plan.measures[$0] != nil }.count
        adaptiveSeconds = prepared.fresh.isEmpty ? 0 : Date().timeIntervalSince(m0)
        if token.isCancelled { return .cancelled }
        let trails = plan.makeTrails()
        var trailMask: AstroImage?
        var ready: [Int: AstroImage] = [:]   // photo -> the picture for the video (with the trails)
        var v = 0

        let writer: FrameWriter
        do {
            if format.video {
                writer = try VideoFrameWriter(url: url, size: size, output: project.output, codec: format.id)
            } else {
                writer = ImageSequenceWriter(url: url, format: format.id, quality: project.output.quality / 100)
            }
        } catch {
            return .failed(error.localizedDescription)
        }

        let started = Date()
        let threads = TLParallel.concurrency(perItemMB: plan.frameMB())
        threadsUsed = threads
        do {  // for the log: what was exported
            let first = photos.first ?? 0
            let steps = (try? JSONSerialization.jsonObject(with: Data(project.stepsJSON(at: first).utf8))) as? [[String: Any]] ?? []
            let ids = steps.compactMap { $0["id"] as? String }
            let f0 = first < plan.frames.count ? plan.frames[first] : nil
            let photoSize = (f0?.width ?? 0) > 0 ? "\(f0!.width)×\(f0!.height)" : "—"
            setup = L("写真 %@ 枚（%@）→ %@ %@×%@・%@ フレーム、%@ 枚同時（1 枚 %@ MB の見積もり）", photos.count, photoSize,
                      url.lastPathComponent, Int(size.width), Int(size.height), timing.videoFrames, threads, Int(plan.frameMB()))
                + L("\n調整：") + (ids.isEmpty ? L("なし") : ids.joined(separator: ", "))
        }
        var times = TLTimes()
        defer {
            self.times = times
            self.seconds = Date().timeIntervalSince(started)
        }
        let snapshot = prepared.plan
        let total = timing.videoFrames
        do {
            try TLParallel.ordered(count: photos.count, concurrency: threads, token: token, produce: { k in
                try snapshot.render(photos[k])
            }, consume: { k, rendered in
                let img = rendered.image
                times.add(rendered.times)
                var out = img
                if let trails {
                    if trailMask == nil { trailMask = snapshot.trailsMask(like: img) }
                    out = trails.add(img, mask: trailMask) ?? img
                }
                ready[photos[k]] = out
                // every video frame whose photos are ready
                while v < total {
                    if token.isCancelled { throw CancellationError() }
                    let s = timing.source(v)
                    guard let a = ready[s.a], let b = ready[s.b] else { break }
                    var frame = a
                    if s.b != s.a, let m = a.mixed(with: b, t: s.t) { frame = m }
                    let w0 = Date()
                    try writer.append(frame, index: v, timing: project.output)
                    times.write += Date().timeIntervalSince(w0)
                    v += 1
                    ready = ready.filter { $0.key >= s.a }
                    let done = Double(v) / Double(total)
                    let elapsed = Date().timeIntervalSince(started)
                    let left = done > 0.02 ? elapsed / done * (1 - done) : 0
                    let rate = Double(v) / max(0.001, elapsed)
                    progress(done, String(format: L("書き出し中… %d / %d フレーム（%d 枚同時、%.2f フレーム/秒）"), v, total, threads, rate)
                             + (left > 1 ? String(format: L("　残り約 %d 分 %02d 秒"), Int(left) / 60, Int(left) % 60) : ""))
                }
            })
            guard v == total else { throw CoreError(message: L("書き出せなかったフレームがあります（%@ / %@）", v, total)) }
            try writer.finish()
        } catch is CancellationError {
            writer.cancel()
            return .cancelled
        } catch {
            writer.cancel()
            return .failed(error.localizedDescription)
        }
        return .ok
    }

    static func params(_ json: String) -> [String: String] {
        guard let data = json.data(using: .utf8), let o = try? JSONSerialization.jsonObject(with: data) as? [String: Any] else {
            return [:]
        }
        var p: [String: String] = [:]
        for (k, v) in o { p[k] = "\(v)" }
        return p
    }
}

// MARK: - writers

protocol FrameWriter: AnyObject {
    func append(_ image: AstroImage, index: Int, timing: TLOutput) throws
    func finish() throws
    func cancel()
}

final class VideoFrameWriter: FrameWriter {
    private let writer: AVAssetWriter
    private let input: AVAssetWriterInput
    private let adaptor: AVAssetWriterInputPixelBufferAdaptor
    private let size: CGSize
    private let scale: Int32
    private let duration: Int64
    /// what the frames are handed over as: 8 bit BGRA (H.264 / HEVC), 16 bit ARGB (ProRes: 10 / 12 bit),
    /// 10 bit 4:2:0 Y'CbCr (HEVC Main 10)
    private enum Pixels { case bgra8, argb16, yuv10 }
    private let pixels: Pixels

    init(url: URL, size: CGSize, output o: TLOutput, codec: String) throws {
        try? FileManager.default.removeItem(at: url)
        let mov = codec.hasPrefix("prores") || codec.hasSuffix("mov")
        writer = try AVAssetWriter(outputURL: url, fileType: mov ? .mov : .mp4)
        self.size = size
        let r = TLVideo.rate(o)
        scale = r.scale
        duration = r.duration
        let w = Int(size.width), h = Int(size.height)
        var settings: [String: Any] = [AVVideoWidthKey: w, AVVideoHeightKey: h]
        // star fields: no B frames and a key frame every 2 seconds. With B frames (IBBBP …) and a key frame each
        // second, the stars changed size and shape from frame to frame in the encoded video (sharper, longer in
        // the key frames, softer in the B frames: they seemed to stretch and shrink); all-intra ProRes does not
        let gop = max(1, Int((r.fps * 2).rounded()))
        var pixels = Pixels.bgra8
        switch codec {
        case "h264":
            if w > 4096 || h > 4096 {
                throw CoreError(message: L("H.264 は 4096 ピクセルまでです。8K などは HEVC か ProRes を選んでください"))
            }
            settings[AVVideoCodecKey] = AVVideoCodecType.h264
            settings[AVVideoCompressionPropertiesKey] = [
                AVVideoAverageBitRateKey: VideoFrameWriter.bitrate(o, w, h, r.fps, efficiency: 1.0),
                AVVideoProfileLevelKey: AVVideoProfileLevelH264HighAutoLevel,
                AVVideoH264EntropyModeKey: AVVideoH264EntropyModeCABAC,
                AVVideoMaxKeyFrameIntervalKey: gop,
                AVVideoMaxKeyFrameIntervalDurationKey: 2.0,
                AVVideoAllowFrameReorderingKey: false,
            ]
        case "hevc", "hevcmov":
            settings[AVVideoCodecKey] = AVVideoCodecType.hevc
            settings[AVVideoCompressionPropertiesKey] = [
                AVVideoAverageBitRateKey: VideoFrameWriter.bitrate(o, w, h, r.fps, efficiency: 0.6),
                AVVideoMaxKeyFrameIntervalKey: gop,
                AVVideoMaxKeyFrameIntervalDurationKey: 2.0,
                AVVideoAllowFrameReorderingKey: false,
            ]
        case "hevc10", "hevc10mov":
            settings[AVVideoCodecKey] = AVVideoCodecType.hevc
            settings[AVVideoCompressionPropertiesKey] = [
                AVVideoAverageBitRateKey: VideoFrameWriter.bitrate(o, w, h, r.fps, efficiency: 0.6),
                AVVideoMaxKeyFrameIntervalKey: gop,
                AVVideoMaxKeyFrameIntervalDurationKey: 2.0,
                AVVideoAllowFrameReorderingKey: false,
                AVVideoProfileLevelKey: kVTProfileLevel_HEVC_Main10_AutoLevel as String,
            ]
            pixels = .yuv10
        case "prores422":
            settings[AVVideoCodecKey] = AVVideoCodecType.proRes422
            pixels = .argb16
        case "prores4444":
            settings[AVVideoCodecKey] = AVVideoCodecType.proRes4444
            pixels = .argb16
        default:
            settings[AVVideoCodecKey] = AVVideoCodecType.proRes422HQ
            pixels = .argb16
        }
        self.pixels = pixels
        settings[AVVideoColorPropertiesKey] = [
            AVVideoColorPrimariesKey: AVVideoColorPrimaries_ITU_R_709_2,
            AVVideoTransferFunctionKey: AVVideoTransferFunction_ITU_R_709_2,
            AVVideoYCbCrMatrixKey: AVVideoYCbCrMatrix_ITU_R_709_2,
        ]
        guard writer.canApply(outputSettings: settings, forMediaType: .video) else {
            if pixels == .yuv10 {
                #if os(macOS)
                throw CoreError(message: L("この Mac では HEVC 10 bit の動画を作れません（%@×%@）。ProRes 422 なら 10 bit で書き出せます", w, h))
                #else
                throw CoreError(message: L("この iPhone・iPad では HEVC 10 bit の動画を作れません（%@×%@）。HEVC（8 bit）を選んでください", w, h))
                #endif
            }
            #if os(iOS)
            if codec.hasPrefix("prores") {
                throw CoreError(message: L("この iPhone・iPad では ProRes の動画を作れません。HEVC を選んでください"))
            }
            #endif
            throw CoreError(message: L("この形式・サイズの動画は作れません（%@×%@）", w, h))
        }
        input = AVAssetWriterInput(mediaType: .video, outputSettings: settings)
        input.expectsMediaDataInRealTime = false
        input.mediaTimeScale = r.scale
        let format: OSType
        switch pixels {
        case .bgra8: format = kCVPixelFormatType_32BGRA
        case .argb16: format = kCVPixelFormatType_64ARGB
        case .yuv10: format = kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange
        }
        adaptor = AVAssetWriterInputPixelBufferAdaptor(assetWriterInput: input, sourcePixelBufferAttributes: [
            kCVPixelBufferPixelFormatTypeKey as String: format,
            kCVPixelBufferWidthKey as String: w,
            kCVPixelBufferHeightKey as String: h,
        ])
        guard writer.canAdd(input) else { throw CoreError(message: L("動画を作れません")) }
        writer.add(input)
        writer.movieTimeScale = r.scale
        guard writer.startWriting() else {
            let why = writer.error?.localizedDescription ?? L("動画を書き始められません")
            throw CoreError(message: pixels == .yuv10 ? why + L("（HEVC 10 bit に対応していない Mac かもしれません。ProRes 422 なら 10 bit で書き出せます）") : why)
        }
        writer.startSession(atSourceTime: .zero)
    }

    /// bits per second: from the setting, or from the quality (bits per pixel)
    static func bitrate(_ o: TLOutput, _ w: Int, _ h: Int, _ fps: Double, efficiency: Double) -> Int {
        if o.bitrate > 0 { return Int(o.bitrate * 1_000_000) }
        let q = min(1, max(0, o.quality / 100))
        // (more than for ordinary video: countless small stars and noise, and no B frames)
        let bpp = (0.05 + 0.34 * q * q) * efficiency
        return max(1_000_000, Int(Double(w * h) * fps * bpp))
    }

    func append(_ image: AstroImage, index: Int, timing: TLOutput) throws {
        let z = image.pixelSize
        guard Int(z.width) == Int(size.width), Int(z.height) == Int(size.height) else {
            throw CoreError(message: L("フレームの大きさが動画と違います"))
        }
        guard let pool = adaptor.pixelBufferPool else {
            throw CoreError(message: writer.error?.localizedDescription ?? L("動画のバッファを作れません"))
        }
        var pb: CVPixelBuffer?
        guard CVPixelBufferPoolCreatePixelBuffer(nil, pool, &pb) == kCVReturnSuccess, let buffer = pb else {
            throw CoreError(message: L("動画のバッファを作れません"))
        }
        CVPixelBufferLockBaseAddress(buffer, [])
        let ok: Bool
        switch pixels {
        case .bgra8:
            ok = CVPixelBufferGetBaseAddress(buffer).map {
                image.bgra8(into: $0, bytesPerRow: CVPixelBufferGetBytesPerRow(buffer))
            } ?? false
        case .argb16:
            ok = CVPixelBufferGetBaseAddress(buffer).map {
                image.argb64be(into: $0, bytesPerRow: CVPixelBufferGetBytesPerRow(buffer))
            } ?? false
        case .yuv10:
            if CVPixelBufferGetPlaneCount(buffer) == 2, let y = CVPixelBufferGetBaseAddressOfPlane(buffer, 0),
               let uv = CVPixelBufferGetBaseAddressOfPlane(buffer, 1) {
                ok = image.yuv420p10(y: y, yBytesPerRow: CVPixelBufferGetBytesPerRowOfPlane(buffer, 0),
                                     uv: uv, uvBytesPerRow: CVPixelBufferGetBytesPerRowOfPlane(buffer, 1), fullRange: false)
                // the values are BT.709 (the encoder must not assume another matrix)
                CVBufferSetAttachment(buffer, kCVImageBufferYCbCrMatrixKey, kCVImageBufferYCbCrMatrix_ITU_R_709_2, .shouldPropagate)
                CVBufferSetAttachment(buffer, kCVImageBufferColorPrimariesKey, kCVImageBufferColorPrimaries_ITU_R_709_2, .shouldPropagate)
                CVBufferSetAttachment(buffer, kCVImageBufferTransferFunctionKey, kCVImageBufferTransferFunction_ITU_R_709_2, .shouldPropagate)
            } else {
                ok = false
            }
        }
        CVPixelBufferUnlockBaseAddress(buffer, [])
        guard ok else { throw CoreError(message: L("フレームを書き込めません")) }
        while !input.isReadyForMoreMediaData {
            if writer.status == .failed { break }
            Thread.sleep(forTimeInterval: 0.003)
        }
        let t = CMTime(value: Int64(index) * duration, timescale: scale)
        guard adaptor.append(buffer, withPresentationTime: t) else {
            throw CoreError(message: writer.error?.localizedDescription ?? L("フレームを書き込めません"))
        }
    }

    func finish() throws {
        input.markAsFinished()
        let done = DispatchSemaphore(value: 0)
        writer.finishWriting { done.signal() }
        done.wait()
        if writer.status != .completed {
            throw CoreError(message: writer.error?.localizedDescription ?? L("動画を完成できませんでした"))
        }
    }

    func cancel() {
        if writer.status == .writing { writer.cancelWriting() }
    }
}

final class ImageSequenceWriter: FrameWriter {
    private let folder: URL
    private let name: String
    private let format: String
    private let quality: Double

    init(url: URL, format: String, quality: Double) {
        folder = url.deletingLastPathComponent()
        name = url.deletingPathExtension().lastPathComponent
        self.format = format
        self.quality = quality
    }

    func append(_ image: AstroImage, index: Int, timing: TLOutput) throws {
        let ext = format == "tiff16" ? "tif" : format == "png" ? "png" : "jpg"
        let file = folder.appendingPathComponent(String(format: "%@_%05d.%@", name, index + 1, ext))
        if format == "tiff16" {
            // values as they are: the frames are already for display (sRGB)
            try image.saveTIFF(path: file.path, bits: 16, stretch: 0)
            return
        }
        guard let cg = image.displayCGImage() else { throw CoreError(message: L("画像を作れません")) }
        let type = (format == "png" ? UTType.png : UTType.jpeg).identifier as CFString
        guard let dest = CGImageDestinationCreateWithURL(file as CFURL, type, 1, nil) else {
            throw CoreError(message: L("書き込めません: ") + file.path)
        }
        var props: [CFString: Any] = [:]
        if format == "jpeg" { props[kCGImageDestinationLossyCompressionQuality] = quality }
        CGImageDestinationAddImage(dest, cg, props as CFDictionary)
        guard CGImageDestinationFinalize(dest) else { throw CoreError(message: L("書き込めません: ") + file.path) }
    }

    func finish() throws {}
    func cancel() {}
}
