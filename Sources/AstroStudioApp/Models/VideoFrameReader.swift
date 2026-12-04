#if canImport(AstroCore)
import AstroCore  // Swift Package build (Xcode: the bridging header)
#endif
import AVFoundation
import Foundation

/// The frames of an MP4 / MOV (any video AVFoundation decodes) for lucky imaging, decoded when the core
/// asks for them. The core asks mostly in order (grading: all frames; stacking: the chosen ones, in
/// order), from several threads: one reader runs forward and keeps the last frames; a frame behind it
/// (or far ahead) starts a new reader near that frame.
/// (Sendable: everything after opening is behind `lock`)
/// Videos with pixels that are not square (anamorphic: DV / DVD 720×480 with 40:33, 16:9 recorded as 4:3 …)
/// are resampled to square pixels as a player shows them (wider, never smaller), so the moon stays round.
final class VideoFrameReader: @unchecked Sendable {
    let url: URL
    let count: Int
    let width: Int    // the frames given (square pixels)
    let height: Int
    let fps: Double
    /// width / height of a stored pixel (1: square)
    let pixelAspect: Double
    private let storedWidth: Int
    private let storedHeight: Int

    private let asset: AVURLAsset
    private let track: AVAssetTrack
    private let start: Double
    private let lock = NSLock()
    private var reader: AVAssetReader?
    private var output: AVAssetReaderTrackOutput?
    private var nextIndex = Int.max
    private var cache: [Int: [UInt16]] = [:]
    private var order: [Int] = []
    private let cacheLimit: Int

    /// opens the video: the track, its size, frame rate and length are loaded first (asynchronously)
    static func open(url: URL) async throws -> VideoFrameReader {
        let asset = AVURLAsset(url: url, options: [AVURLAssetPreferPreciseDurationAndTimingKey: true])
        guard let t = try await asset.loadTracks(withMediaType: .video).first else {
            throw CoreError(message: L("映像が入っていません（またはこの形式は読めません）"))
        }
        let (size, rate, range, descriptions) = try await t.load(.naturalSize, .nominalFrameRate, .timeRange, .formatDescriptions)
        // the shape of a pixel (the format's pixel aspect ratio; the stored size is the encoded one)
        var aspect = 1.0
        if let d = descriptions.first {
            let shown = CMVideoFormatDescriptionGetPresentationDimensions(d, usePixelAspectRatio: true, useCleanAperture: false)
            let coded = CMVideoFormatDescriptionGetPresentationDimensions(d, usePixelAspectRatio: false, useCleanAperture: false)
            if coded.width > 0, coded.height > 0, shown.width > 0, shown.height > 0 {
                let a = Double(shown.width / coded.width) / Double(shown.height / coded.height)
                if a.isFinite, a > 0.2, a < 5, abs(a - 1) > 0.002 { aspect = a }
            }
        }
        return try VideoFrameReader(url: url, asset: asset, track: t, size: size, rate: rate, range: range, aspect: aspect)
    }

    private init(url: URL, asset: AVURLAsset, track t: AVAssetTrack, size: CGSize, rate: Float, range: CMTimeRange, aspect: Double) throws {
        self.url = url
        self.asset = asset
        track = t
        storedWidth = Int(abs(size.width).rounded())
        storedHeight = Int(abs(size.height).rounded())
        guard storedWidth > 0, storedHeight > 0 else { throw CoreError(message: L("映像の大きさが分かりません")) }
        pixelAspect = aspect
        // wider pixels: more columns; taller pixels: more rows (no detail is thrown away)
        width = aspect > 1 ? Int((Double(storedWidth) * aspect).rounded()) : storedWidth
        height = aspect < 1 ? Int((Double(storedHeight) / aspect).rounded()) : storedHeight
        fps = rate > 0 ? Double(rate) : 30
        start = CMTimeGetSeconds(range.start)
        let seconds = CMTimeGetSeconds(range.duration)
        count = max(1, Int((seconds * fps).rounded()))
        // the frames the core may ask for at the same time (twice its threads) and some more
        let bytes = max(width * height, storedWidth * storedHeight) * 3 * 2
        cacheLimit = max(12, min(64, 700_000_000 / max(1, bytes)))
    }

    var kind: String { url.pathExtension.uppercased() }

    /// e.g. "720×480 → 873×480（画素の縦横比 1.212）" when resampled
    var sizeNote: String {
        pixelAspect == 1 ? "" : String(format: L("%d×%d → %d×%d（画素の縦横比 %.3f を正方形に）"), storedWidth, storedHeight, width, height, pixelAspect)
    }

    /// 16-bit RGB (interleaved) of frame `index`; nil when it cannot be decoded
    func frame(_ index: Int) -> [UInt16]? {
        lock.lock()
        defer { lock.unlock() }
        if let px = cache[index] { return px }
        if reader == nil || index < nextIndex - 1 || index > nextIndex + cacheLimit + Int(fps.rounded()) {
            restart(at: index)
        }
        var last: Int?
        while let out = output, reader?.status == .reading {
            guard let sb = out.copyNextSampleBuffer() else { break }
            let pts = CMTimeGetSeconds(CMSampleBufferGetPresentationTimeStamp(sb))
            let i = max(0, Int(((pts - start) * fps).rounded()))
            nextIndex = i + 1
            if i + cacheLimit < index { continue }  // only decoded to get there
            if let px = convert(sb) { store(i, px) }
            last = i
            if i >= index { break }
        }
        if let px = cache[index] { return px }
        // a frame rate that is not even: the nearest frame
        if let l = last, let px = cache[l] { return px }
        return nil
    }

    private func store(_ i: Int, _ px: [UInt16]) {
        if cache[i] == nil { order.append(i) }
        cache[i] = px
        while order.count > cacheLimit { cache[order.removeFirst()] = nil }
    }

    private func restart(at index: Int) {
        reader?.cancelReading()
        reader = nil
        output = nil
        guard let r = try? AVAssetReader(asset: asset) else { return }
        let o = AVAssetReaderTrackOutput(track: track, outputSettings: [
            kCVPixelBufferPixelFormatTypeKey as String: kCVPixelFormatType_32BGRA,
        ])
        o.alwaysCopiesSampleData = false
        guard r.canAdd(o) else { return }
        r.add(o)
        let t0 = max(0, start + Double(index) / fps - 0.5 / fps)
        r.timeRange = CMTimeRange(start: CMTime(seconds: t0, preferredTimescale: 600_000), duration: .positiveInfinity)
        guard r.startReading() else { return }
        reader = r
        output = o
        nextIndex = index
    }

    private func convert(_ sb: CMSampleBuffer) -> [UInt16]? {
        guard let pb = CMSampleBufferGetImageBuffer(sb) else { return nil }
        CVPixelBufferLockBaseAddress(pb, .readOnly)
        defer { CVPixelBufferUnlockBaseAddress(pb, .readOnly) }
        guard let base = CVPixelBufferGetBaseAddress(pb) else { return nil }
        let w = min(storedWidth, CVPixelBufferGetWidth(pb)), h = min(storedHeight, CVPixelBufferGetHeight(pb))
        let stride = CVPixelBufferGetBytesPerRow(pb)
        // in the core (optimized C++ even in a Debug build): BGRA 8 bit -> RGB 16 bit, made square
        var px = [UInt16](repeating: 0, count: width * height * 3)
        px.withUnsafeMutableBufferPointer { dst in
            as_video_bgra_to_rgb16(base.assumingMemoryBound(to: UInt8.self), Int32(w), Int32(h), Int32(stride),
                                   Int32(width), Int32(height), dst.baseAddress)
        }
        return px
    }
}
