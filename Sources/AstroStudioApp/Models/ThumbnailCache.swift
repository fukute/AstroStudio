#if os(macOS)
import AppKit
#endif
import ImageIO
import SwiftUI

/// small pictures of photo files for lists: RAW = the JPEG the camera stored in the file (fast, no developing),
/// JPEG / TIFF / HEIC = ImageIO, FITS = developed by the core. The most recently asked for are made first
/// (the rows on screen when scrolling through a long list).
final class ThumbnailCache {
    static let shared = ThumbnailCache()

    static let rawExtensions: Set<String> = Set(ComponentCatalog.supportedExtensions.map { $0.lowercased() })
        .subtracting(["fits", "fit", "fts", "tif", "tiff", "jpg", "jpeg", "jpe", "png"])
    private static let fitsExtensions: Set<String> = ["fits", "fit", "fts"]

    private let cache = NSCache<NSString, CGImage>()
    private let lock = NSLock()
    private var pending: [String: [CheckedContinuation<CGImage?, Never>]] = [:]
    private var stack: [(key: String, path: String, size: Int)] = []
    private var running = 0
    private let maxRunning = 3
    private let work = DispatchQueue(label: "AstroStudio.thumbnails", qos: .utility, attributes: .concurrent)

    init() { cache.countLimit = 4000 }

    private func key(_ path: String, _ size: Int) -> String { "\(size)|\(path)" }

    /// all of them (they are made again when shown)
    func removeAll() { cache.removeAllObjects() }

    func cached(_ path: String, size: Int) -> CGImage? { cache.object(forKey: key(path, size) as NSString) }

    func image(for path: String, size: Int) async -> CGImage? {
        let k = key(path, size)
        if let c = cache.object(forKey: k as NSString) { return c }
        return await withCheckedContinuation { cont in
            lock.lock()
            if pending[k] != nil {
                pending[k]?.append(cont)
                if let i = stack.firstIndex(where: { $0.key == k }) { stack.append(stack.remove(at: i)) }  // asked again: sooner
                lock.unlock()
                return
            }
            pending[k] = [cont]
            stack.append((k, path, size))
            lock.unlock()
            startWorkers()
        }
    }

    private func startWorkers() {
        lock.lock()
        var jobs: [(key: String, path: String, size: Int)] = []
        while running < maxRunning, let job = stack.popLast() {
            running += 1
            jobs.append(job)
        }
        lock.unlock()
        for job in jobs { work.async { self.run(job) } }
    }

    private func run(_ job: (key: String, path: String, size: Int)) {
        let img = autoreleasepool { Self.make(path: job.path, size: job.size) }
        if let img { cache.setObject(img, forKey: job.key as NSString) }
        lock.lock()
        let waiters = pending.removeValue(forKey: job.key) ?? []
        running -= 1
        lock.unlock()
        waiters.forEach { $0.resume(returning: img) }
        startWorkers()
    }

    // MARK: making one

    static func make(path: String, size: Int) -> CGImage? {
        let ext = (path as NSString).pathExtension.lowercased()
        if rawExtensions.contains(ext), let r = RawPreview.read(path: path, minSize: size), let img = decode(r, size: size) {
            return img
        }
        if !fitsExtensions.contains(ext), let src = CGImageSourceCreateWithURL(URL(fileURLWithPath: path) as CFURL, nil),
           let img = CGImageSourceCreateThumbnailAtIndex(src, 0, [
               kCGImageSourceCreateThumbnailFromImageIfAbsent: true,
               kCGImageSourceCreateThumbnailWithTransform: true,
               kCGImageSourceThumbnailMaxPixelSize: size,
               kCGImageSourceShouldCacheImmediately: true,
           ] as CFDictionary) {
            return img
        }
        // FITS (and what ImageIO cannot read): developed by the core
        guard let a = try? AstroImage.load(path: path, fetch: false) else { return nil }
        return a.renderOverview(maxDimension: size, color: true, stretch: a.displayStretch(color: true, stretch: .automatic))
    }

    static func decode(_ r: RawPreview.Result, size: Int) -> CGImage? {
        if r.jpeg {
            guard let src = CGImageSourceCreateWithData(r.data as CFData, nil) else { return nil }
            let props = CGImageSourceCopyPropertiesAtIndex(src, 0, nil) as? [CFString: Any]
            let hasOrientation = props?[kCGImagePropertyOrientation] != nil
            guard let img = CGImageSourceCreateThumbnailAtIndex(src, 0, [
                kCGImageSourceCreateThumbnailFromImageAlways: true,
                kCGImageSourceCreateThumbnailWithTransform: true,
                kCGImageSourceThumbnailMaxPixelSize: size,
            ] as CFDictionary) else { return nil }
            // the JPEG's own orientation (ImageIO applied it), else the RAW's
            return hasOrientation ? img : rotated(img, flip: r.flip)
        }
        guard r.width > 0, r.height > 0, r.data.count >= r.width * r.height * 3,
              let provider = CGDataProvider(data: r.data as CFData),
              let full = CGImage(width: r.width, height: r.height, bitsPerComponent: 8, bitsPerPixel: 24, bytesPerRow: r.width * 3,
                                 space: CGColorSpace(name: CGColorSpace.sRGB)!, bitmapInfo: CGBitmapInfo(rawValue: 0),
                                 provider: provider, decode: nil, shouldInterpolate: true, intent: .defaultIntent)
        else { return nil }
        let f = min(1, Double(size) / Double(max(r.width, r.height)))
        let w = max(1, Int(Double(r.width) * f)), h = max(1, Int(Double(r.height) * f))
        guard let ctx = CGContext(data: nil, width: w, height: h, bitsPerComponent: 8, bytesPerRow: 0,
                                  space: CGColorSpace(name: CGColorSpace.sRGB)!,
                                  bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue) else { return nil }
        ctx.interpolationQuality = .medium
        ctx.draw(full, in: CGRect(x: 0, y: 0, width: w, height: h))
        return ctx.makeImage().map { rotated($0, flip: r.flip) }
    }

    /// LibRaw's orientation applied (3: 180°, 5: 90° counter-clockwise, 6: 90° clockwise)
    static func rotated(_ img: CGImage, flip: Int) -> CGImage {
        let quarter = flip == 6 ? 1 : flip == 3 ? 2 : flip == 5 ? 3 : 0  // clockwise quarter turns
        guard quarter != 0 else { return img }
        let w = img.width, h = img.height
        let (ow, oh) = quarter % 2 == 1 ? (h, w) : (w, h)
        guard let ctx = CGContext(data: nil, width: ow, height: oh, bitsPerComponent: 8, bytesPerRow: 0,
                                  space: CGColorSpace(name: CGColorSpace.sRGB)!,
                                  bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue) else { return img }
        switch quarter {
        case 1:  // clockwise: the top left corner goes to the top right
            ctx.translateBy(x: 0, y: CGFloat(oh))
            ctx.rotate(by: -.pi / 2)
        case 2:
            ctx.translateBy(x: CGFloat(ow), y: CGFloat(oh))
            ctx.rotate(by: .pi)
        default:  // counter-clockwise
            ctx.translateBy(x: CGFloat(ow), y: 0)
            ctx.rotate(by: .pi / 2)
        }
        ctx.draw(img, in: CGRect(x: 0, y: 0, width: w, height: h))
        return ctx.makeImage() ?? img
    }
}

/// the small picture of a photo file (made in the background, kept for the session)
struct FileThumbnail: View {
    let path: String
    var width: CGFloat = 40
    var height: CGFloat = 27
    var pixels = 160

    @State private var image: CGImage?
    @State private var shownPath = ""

    var body: some View {
        ZStack {
            if let image {
                Image(decorative: image, scale: 1)
                    .resizable()
                    .interpolation(.medium)
                    .aspectRatio(contentMode: .fit)
            } else {
                RoundedRectangle(cornerRadius: 2).fill(Color.secondary.opacity(0.12))
            }
        }
        .frame(width: width, height: height)
        .task(id: path) {
            if shownPath != path { image = ThumbnailCache.shared.cached(path, size: pixels) }
            shownPath = path
            if image == nil { image = await ThumbnailCache.shared.image(for: path, size: pixels) }
        }
    }
}
