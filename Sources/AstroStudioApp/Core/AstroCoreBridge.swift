// Swift wrappers around the C API of the processing core (AstroCore.h).
#if canImport(AstroCore)
import AstroCore  // Swift Package build (Package.swift)
#endif
// Xcode project build: AstroCore.h comes in via Config/AstroStudio-Bridging-Header.h
import CoreGraphics
import Foundation

// MARK: - helpers

/// Calls a C function following the (buf, len) -> needed-size convention.
func coreString(_ body: (UnsafeMutablePointer<CChar>?, Int32) -> Int32) -> String? {
    let needed = body(nil, 0)
    guard needed > 0 else { return nil }
    var buffer = [CChar](repeating: 0, count: Int(needed))
    _ = buffer.withUnsafeMutableBufferPointer { body($0.baseAddress, needed) }
    return String(decoding: buffer.prefix { $0 != 0 }.map { UInt8(bitPattern: $0) }, as: UTF8.self)
}

/// Fixed size C char arrays are imported as tuples.
func tupleString<T>(_ tuple: T) -> String {
    withUnsafeBytes(of: tuple) { raw in
        String(decoding: raw.prefix { $0 != 0 }, as: UTF8.self)
    }
}

private func cstr(_ p: UnsafePointer<CChar>?) -> String { p.map { String(cString: $0) } ?? "" }

struct CoreError: LocalizedError {
    let message: String
    var errorDescription: String? { message }
}

private func withErrorBuffer<R>(_ body: (UnsafeMutablePointer<CChar>, Int32) -> R) -> (R, String) {
    var err = [CChar](repeating: 0, count: 4096)  // (Japanese: 3 bytes a character; the advice after an error)
    let r = err.withUnsafeMutableBufferPointer { body($0.baseAddress!, Int32($0.count)) }
    let msg = String(decoding: err.prefix { $0 != 0 }.map { UInt8(bitPattern: $0) }, as: UTF8.self)
    return (r, msg)
}

// MARK: - enums mirroring AstroCore.h

enum ParamType: Int32 {
    case bool = 0, int, float, enumeration, string, directory, file, fileList, curve
}

enum FrameRole: Int32, CaseIterable, Identifiable {
    case light = 0, dark, flat, bias, darkFlat
    var id: Int32 { rawValue }
    var label: String {
        switch self {
        case .light: return L("ライト")
        case .dark: return L("ダーク")
        case .flat: return L("フラット")
        case .bias: return L("バイアス")
        case .darkFlat: return L("ダークフラット")
        }
    }
    /// parameter key of the input.files component
    var paramKey: String {
        switch self {
        case .light: return "lights"
        case .dark: return "darks"
        case .flat: return "flats"
        case .bias: return "bias"
        case .darkFlat: return "darkflats"
        }
    }
}

enum StretchMode: Int32, CaseIterable, Identifiable {
    // order = menu order
    case automatic = 3, autoLinked = 1, auto = 0, linear = 2
    var id: Int32 { rawValue }
    var label: String {
        switch self {
        case .automatic: return L("自動")
        case .autoLinked: return L("引き伸ばす（色を保つ）")
        case .auto: return L("引き伸ばす（色ごと）")
        case .linear: return L("そのまま（保存される値）")
        }
    }
    var help: String {
        switch self {
        case .automatic:
            return L("RAW（1 枚）はカメラ・「プレビュー」に近い見え方、そのほかのリニア画像は表示用に引き伸ばし、階調処理済みの画像は値のまま表示します（TIFF保存の「自動」と同じ見え方）")
        case .autoLinked: return L("常に表示用に引き伸ばします（R・G・Bを同じ量だけ。色のバランスは保存される画像と同じ）")
        case .auto: return L("常に色ごとに引き伸ばします（色かぶりを除いた見え方。保存される画像とは色が異なります）")
        case .linear: return L("値をそのまま表示します（保存されるTIFF・FITSの値と同じ）")
        }
    }
}

let resultTarget: Int32 = 5

enum StepRunStatus: Int32 {
    case none = 0, running, done, skipped, failed
}

// MARK: - component catalog

struct ParamOption: Hashable {
    let value: String
    let label: String
}

struct ParamSpecInfo: Identifiable, Hashable {
    var id: String { key }
    let key: String
    let label: String
    let description: String
    let type: ParamType
    let defaultValue: String
    let minValue: Double
    let maxValue: Double
    let options: [ParamOption]
    var isBounded: Bool { maxValue > minValue }
}

struct ComponentDescriptor: Identifiable, Hashable {
    let id: String
    let name: String
    let category: String
    let description: String
    let isTransform: Bool
    let params: [ParamSpecInfo]
    /// the category as shown (category itself stays Japanese: it is a key)
    var categoryTitle: String { categoryName(category) }
}

/// a category of the processes as shown: the core's, or the app's own ("レイヤー")
func categoryName(_ category: String) -> String {
    let t = coreText(category)
    return t != category ? t : L(category)
}

struct ComponentGroup: Identifiable {
    var id: String { category }
    let category: String
    let items: [ComponentDescriptor]
    var title: String { categoryName(category) }
}

enum ComponentCatalog {
    static let all: [ComponentDescriptor] = {
        var list: [ComponentDescriptor] = []
        for i in 0..<as_component_count() {
            guard let idp = as_component_id(i) else { continue }
            let id = String(cString: idp)
            var params: [ParamSpecInfo] = []
            for k in 0..<as_component_param_count(idp) {
                var s = ASParamSpec()
                guard as_component_param(idp, k, &s) == 1 else { continue }
                var options: [ParamOption] = []
                for o in 0..<s.optionCount {
                    var label: UnsafePointer<CChar>? = nil
                    let value = as_component_param_option(idp, k, o, &label)
                    options.append(ParamOption(value: cstr(value), label: cstr(label)))
                }
                params.append(ParamSpecInfo(
                    key: cstr(s.key), label: cstr(s.label), description: cstr(s.description),
                    type: ParamType(rawValue: s.type) ?? .string, defaultValue: cstr(s.defaultValue),
                    minValue: s.minValue, maxValue: s.maxValue, options: options))
            }
            list.append(ComponentDescriptor(
                id: id, name: cstr(as_component_name(idp)), category: cstr(as_component_category(idp)),
                description: cstr(as_component_description(idp)),
                isTransform: as_component_kind(idp) == 1, params: params))
        }
        return list
    }()

    static func find(_ id: String) -> ComponentDescriptor? {
        id == HistoryItem.layerID ? layer : all.first { $0.id == id }
    }

    /// レイヤー of the image workspace (not a component of the core: the workspace blends the layer's
    /// image onto the image below it). Its settings are edited like the parameters of a process.
    static let layer: ComponentDescriptor = {
        let blend = all.first { $0.id == "blend.image" }
        func spec(_ key: String, _ label: String, _ description: String, _ type: ParamType, _ value: String,
                  _ options: [ParamOption] = []) -> ParamSpecInfo {
            ParamSpecInfo(key: key, label: label, description: description, type: type, defaultValue: value,
                          minValue: 0, maxValue: 0, options: options)
        }
        let mode = blend?.params.first { $0.key == "mode" }
            ?? spec("mode", L("描画モード"), "", .enumeration, "normal", [ParamOption(value: "normal", label: L("通常"))])
        let opacity = blend?.params.first { $0.key == "opacity" }
            ?? ParamSpecInfo(key: "opacity", label: L("不透明度 (%)"), description: "", type: .float, defaultValue: "100",
                             minValue: 0, maxValue: 100, options: [])
        return ComponentDescriptor(
            id: HistoryItem.layerID, name: L("レイヤー"), category: "レイヤー", // i18n: key
            description: L("下の画像に、このレイヤーの画像（中に入れた処理を適用したもの）を描画モードと不透明度で重ねます。")
                + L("比較（明）で星や流星を重ね、比較（暗）で明るいものを除き、スクリーンでやわらかく明るく重ねます。")
                + L("レイヤーマスクで重ねる範囲（空だけ・地上だけ・星だけ …）を限定できます。"),
            isTransform: true,
            params: [
                spec("name", L("名前"), L("履歴に表示する名前"), .string, ""),
                spec("source", L("レイヤーの画像"), L("下の画像の複製か、ほかの画像ファイル"), .enumeration, "this",
                     [ParamOption(value: "this", label: L("下の画像を複製")), ParamOption(value: "file", label: L("画像ファイル"))]),
                spec("path", L("画像ファイル"), L("重ねる画像（FITS・TIFF・カメラRAW・DNG）。大きさが違うときは合わせて重ねます"),
                     .file, ""),
                mode,
                opacity,
            ])
    }()

    static func json(_ params: [String: String]) -> String {
        guard let data = try? JSONSerialization.data(withJSONObject: params, options: []),
              let s = String(data: data, encoding: .utf8) else { return "{}" }
        return s
    }

    /// Applies one component (with the given parameters) to an image. Thread-safe.
    static func apply(_ id: String, params: [String: String], to input: AstroImage) throws -> AstroImage {
        let js = json(params)
        let (h, msg) = withErrorBuffer { as_component_apply(id, js, input.handle, $0, $1) }
        guard let h else { throw CoreError(message: msg) }
        return AstroImage(handle: h)
    }

    /// Applies a component and blends the result with a selection mask (nil = whole image). Thread-safe.
    static func apply(_ id: String, params: [String: String], to input: AstroImage,
                      mask: AstroImage?) throws -> AstroImage {
        let js = json(params)
        let (h, msg) = withErrorBuffer { as_component_apply_masked(id, js, input.handle, mask?.handle, $0, $1) }
        guard let h else { throw CoreError(message: msg) }
        return AstroImage(handle: h)
    }

    /// Selection mask created by a mask component (選択マスク) from an image
    static func makeMask(_ id: String, params: [String: String], from input: AstroImage) throws -> AstroImage? {
        let js = json(params)
        let (h, msg) = withErrorBuffer { as_component_make_mask(id, js, input.handle, $0, $1) }
        if h == nil && !msg.isEmpty { throw CoreError(message: msg) }
        return h.map { AstroImage(handle: $0) }
    }

    // looked up once (thread-safe lazy statics): these are asked very often by the views
    private static let maskIDs: Set<String> = Set(all.map(\.id).filter { as_component_is_mask_operation($0) == 1 })
    private static let geometryIDs: Set<String> = Set(all.map(\.id).filter { as_component_changes_geometry($0) == 1 })
    private static let bayerIDs: Set<String> = Set(all.map(\.id).filter { as_component_accepts_bayer($0) == 1 })

    /// works on a RAW Bayer mosaic as it is (calibration, カラー現像, masks …); the other image
    /// processes need the developed image
    static func acceptsBayer(_ id: String) -> Bool { bayerIDs.contains(id) }

    static func isMaskOperation(_ id: String) -> Bool { maskIDs.contains(id) }

    /// notes of the last `apply` on this thread (information, warnings), e.g. why nothing was changed
    static func lastMessages() -> String {
        guard let p = as_component_last_messages() else { return "" }
        defer { as_string_free(p) }
        return String(cString: p)
    }

    /// pixel math: nil when the expression is valid, otherwise the message
    static func checkExpression(_ text: String) -> String? {
        let (ok, msg) = withErrorBuffer { as_pixelmath_check(text, $0, $1) }
        return ok == 1 ? nil : msg
    }

    /// ピクセルマッピング: writes the map of these parameters as a text file; returns the number of entries
    static func savePixelMap(params: [String: String], path: String) throws -> Int {
        let js = json(params)
        let (n, msg) = withErrorBuffer { as_pixelmap_save(js, path, $0, $1) }
        if n < 0 { throw CoreError(message: msg) }
        return Int(n)
    }

    /// crop / rotate: the result has another size (no before / after comparison of the same pixels)
    static func changesGeometry(_ id: String) -> Bool { geometryIDs.contains(id) }

    /// pixels around a region that the process needs (detail previews cut out this much more)
    static func contextMargin(_ id: String, params: [String: String]) -> Int {
        Int(as_component_context_margin(id, json(params)))
    }

    /// Transfer function of a tone component (channel 0 = RGB, 1...3 = R,G,B)
    static func transferCurve(_ id: String, params: [String: String], input: AstroImage?, channel: Int,
                              samples: Int = 256) -> [Float]? {
        var out = [Float](repeating: 0, count: samples)
        let js = json(params)
        let ok = as_component_transfer_curve(id, js, input?.handle, Int32(channel), Int32(samples), &out)
        return ok == 1 ? out : nil
    }

    /// Components grouped by category, keeping registration order.
    static var byCategory: [ComponentGroup] {
        var order: [String] = []
        var map: [String: [ComponentDescriptor]] = [:]
        for c in all {
            if map[c.category] == nil { order.append(c.category) }
            map[c.category, default: []].append(c)
        }
        return order.map { ComponentGroup(category: $0, items: map[$0] ?? []) }
    }

    static var supportedExtensions: [String] {
        cstr(as_supported_extensions()).split(separator: ",").map(String.init)
    }
    static var hasRawSupport: Bool { as_has_raw_support() != 0 }
    static var physicalMemoryMB: Int { Int(as_physical_memory_mb()) }

    /// RAW that is not developed yet is shown with the colours of the camera (display only)
    static func setDisplayCameraWhiteBalance(_ on: Bool) { as_preview_set_camera_wb(on ? 1 : 0) }

    // GPU (Metal): RCD colour development, blurs and resampling
    static var gpuAvailable: Bool { as_gpu_available() == 1 }
    static func setGPUEnabled(_ on: Bool) { as_gpu_set_enabled(on ? 1 : 0) }
    /// the GPU setting (タイムラプスの「GPU」): as chosen; not chosen yet: on for the Mac, on for iPhone / iPad only
    /// with a large share of the memory (the GPU's buffers count in it: about 2 GB on a 4 GB iPhone is too little)
    static var gpuPreference: Bool {
        if let v = UserDefaults.standard.object(forKey: "AstroStudio.gpu") as? Bool { return v }
        #if os(iOS)
        return processMemoryMB + memoryForWorkMB >= 3000
        #else
        return true
        #endif
    }
    /// on, available and the self test passed (the first call runs the self test: call it off the main thread)
    static var gpuEnabled: Bool { as_gpu_enabled() == 1 }
    static var gpuStatus: String {
        guard let p = as_gpu_status() else { return "" }
        defer { as_string_free(p) }
        return String(cString: p)
    }
    static var autoMemoryBudgetMB: Int { Int(as_auto_memory_budget_mb()) }
    /// what processing may still take now (iPhone / iPad: what is left of the app's share of the memory)
    static var memoryForWorkMB: Int { Int(as_memory_for_work_mb()) }
    /// what the app uses now (iPhone / iPad: what its share is measured against)
    static var processMemoryMB: Int { Int(as_process_memory_mb()) }
    /// what the GPU holds for the app (part of processMemoryMB)
    static var gpuMemoryMB: Int { Int(as_gpu_memory_mb()) }
    /// iPhone / iPad: large blocks in temporary files now (not part of processMemoryMB)
    static var fileBackedMB: Int { Int(as_file_backed_mb()) }
    /// address space used and the most there is (MB)
    static var addressSpaceMB: (used: Int, total: Int) {
        var total: Int32 = 0
        let used = as_address_space_mb(&total)
        return (Int(used), Int(total))
    }
    static var version: String { cstr(as_version()) }
}

// MARK: - image

struct ImageHeaderInfo: Hashable {
    var width = 0, height = 0, channels = 1
    var cfa = "NONE"
    var exposure = 0.0, iso = 0.0
    var gain = Double.nan, temperature = Double.nan
    var stackCount = 1
    var format = "", camera = "", dateObs = "", filter = ""

    init() {}
    init(_ i: ASImageInfo) {
        width = Int(i.width); height = Int(i.height); channels = Int(i.channels)
        cfa = ["NONE", "RGGB", "BGGR", "GRBG", "GBRG"][Int(max(0, min(4, i.cfa)))]
        exposure = i.exposure; iso = i.iso; gain = i.gain; temperature = i.temperature
        stackCount = Int(i.stackCount)
        format = tupleString(i.format); camera = tupleString(i.camera)
        dateObs = tupleString(i.dateObs); filter = tupleString(i.filter)
    }

    var summary: String {
        var parts = ["\(width)×\(height)", channels == 3 ? "RGB" : (cfa == "NONE" ? "Mono" : cfa)]
        if !format.isEmpty { parts.append(format) }
        if !camera.isEmpty { parts.append(camera) }
        if exposure > 0 { parts.append(String(format: "%.3gs", exposure)) }
        if iso > 0 { parts.append("ISO\(Int(iso))") }
        if gain.isFinite { parts.append("Gain \(String(format: "%g", gain))") }
        if temperature.isFinite { parts.append(String(format: "%.1f℃", temperature)) }
        if stackCount > 1 { parts.append(L("%@枚スタック", stackCount)) }
        return parts.joined(separator: "  ")
    }

    static func read(path: String) -> Result<ImageHeaderInfo, CoreError> {
        var info = ASImageInfo()
        let (ok, msg) = withErrorBuffer { as_image_read_header(path, &info, $0, $1) }
        return ok == 1 ? .success(ImageHeaderInfo(info)) : .failure(CoreError(message: msg))
    }
}

struct ImageStatistics {
    var groups = 0
    var median: [Double] = []
    var mad: [Double] = []
    var mean: [Double] = []
    var min: [Double] = []
    var max: [Double] = []

    func text(isCFA: Bool) -> String {
        let names = groups == 1 ? ["L"] : ["R", "G", "B"]
        return (0..<groups).map { g in
            String(format: L("%@ 中央値 %.1f  σ %.1f  最大 %.0f"), names[g], median[g] * 65535, 1.4826 * mad[g] * 65535,
                   max[g] * 65535)
        }.joined(separator: "\n") + L("  (ADU換算)")
    }
}

final class AstroImage {
    let handle: OpaquePointer

    init(handle: OpaquePointer) { self.handle = handle }
    deinit { as_image_free(handle) }

    /// `fetch` (iPhone / iPad): a file that is still in iCloud is downloaded first
    static func load(path: String, fetch: Bool = true) throws -> AstroImage {
        #if os(iOS)
        if fetch { try CloudFiles.fetch(path) }
        #endif
        let (h, msg) = withErrorBuffer { as_image_load(path, $0, $1) }
        guard let h else { throw CoreError(message: msg) }
        return AstroImage(handle: h)
    }

    var info: ImageHeaderInfo {
        var i = ASImageInfo()
        as_image_get_info(handle, &i)
        return ImageHeaderInfo(i)
    }

    /// a RAW Bayer mosaic (not developed yet)
    var isBayer: Bool { info.cfa != "NONE" }

    func statistics() -> ImageStatistics {
        var s = ASStats()
        as_image_stats(handle, &s)
        let n = Int(s.groups)
        func arr(_ t: (Double, Double, Double)) -> [Double] { Array([t.0, t.1, t.2].prefix(n)) }
        return ImageStatistics(groups: n, median: arr(s.median), mad: arr(s.mad), mean: arr(s.mean),
                               min: arr(s.min), max: arr(s.max))
    }

    func pixel(x: Int, y: Int, channel: Int = 0) -> Float {
        as_image_pixel(handle, Int32(x), Int32(y), Int32(channel))
    }

    /// Rec.709 luminance (RGB) or value (mono / Bayer) at a pixel
    func luminance(x: Int, y: Int) -> Float {
        let i = info
        let cx = max(0, min(i.width - 1, x)), cy = max(0, min(i.height - 1, y))
        if i.channels >= 3 {
            return 0.2126 * pixel(x: cx, y: cy, channel: 0) + 0.7152 * pixel(x: cx, y: cy, channel: 1)
                + 0.0722 * pixel(x: cx, y: cy, channel: 2)
        }
        return pixel(x: cx, y: cy)
    }

    /// Histogram of [0,1] per channel group (1 or 3 arrays of `bins` counts)
    func histogram(bins: Int = 256) -> [[UInt32]] {
        var buf = [UInt32](repeating: 0, count: bins * 3)
        let groups = Int(as_image_histogram(handle, Int32(bins), &buf))
        return (0..<groups).map { Array(buf[($0 * bins)..<(($0 + 1) * bins)]) }
    }

    /// R, G, B and luminance histograms (bins over 0...1) for the histogram panel
    func histogram4(bins: Int = 512) -> HistogramData {
        var buf = [UInt32](repeating: 0, count: bins * 4)
        let n = Int(as_image_histogram4(handle, Int32(bins), &buf))
        func part(_ k: Int) -> [UInt32] { Array(buf[(k * bins)..<((k + 1) * bins)]) }
        return HistogramData(isColor: n == 3, r: part(0), g: part(1), b: part(2), l: part(3))
    }

    /// histogram inside a mask (weighted by it) and how much of the image the mask covers (0…1)
    func histogram4(bins: Int = 512, mask: AstroImage) -> (histogram: HistogramData, coverage: Double) {
        var buf = [UInt32](repeating: 0, count: bins * 4)
        var coverage = 0.0
        let n = Int(as_image_histogram4_masked(handle, mask.handle, Int32(bins), &buf, &coverage))
        func part(_ k: Int) -> [UInt32] { Array(buf[(k * bins)..<((k + 1) * bins)]) }
        return (HistogramData(isColor: n == 3, r: part(0), g: part(1), b: part(2), l: part(3)), coverage)
    }

    /// Automatic stretch (STF) parameters per channel
    func autoStretch(linked: Bool, target: Double = 0.25, clip: Double = 2.8)
        -> (black: [Double], mid: [Double], white: [Double]) {
        var b = [Double](repeating: 0, count: 3)
        var m = [Double](repeating: 0.5, count: 3)
        var w = [Double](repeating: 1, count: 3)
        as_image_auto_stretch(handle, linked ? 1 : 0, target, clip, &b, &m, &w)
        return (b, m, w)
    }

    /// Stretched 8-bit preview. color = quick super-pixel debayer for Bayer data.
    func makePreview(maxDimension: Int, color: Bool, stretch: StretchMode) -> CGImage? {
        var w: Int32 = 0, h: Int32 = 0
        let mode: Int32 = color ? 1 : 0
        guard as_image_preview_size(handle, Int32(maxDimension), mode, &w, &h) == 1, w > 0, h > 0 else { return nil }
        var rgba = [UInt8](repeating: 0, count: Int(w) * Int(h) * 4)
        let ok = rgba.withUnsafeMutableBufferPointer {
            as_image_render_preview(handle, Int32(maxDimension), mode, stretch.rawValue, $0.baseAddress, w, h)
        }
        guard ok == 1 else { return nil }
        return makeCGImage(rgba: rgba, width: Int(w), height: Int(h), alpha: false)
    }

    // MARK: zoomable viewers

    var pixelSize: CGSize {
        let i = info
        return CGSize(width: i.width, height: i.height)
    }

    /// true after a tone stretch (curves, levels midtone, auto stretch, digital development)
    var isDisplayReferred: Bool { as_image_is_display_referred(handle) == 1 }
    /// marks it as made for viewing (shown as it is by the automatic display)
    func setDisplayReferred(_ on: Bool) { as_image_set_display_referred(handle, on ? 1 : 0) }

    /// Display stretch of this image (computed once; used for the overview and all zoomed regions)
    func displayStretch(color: Bool, stretch: StretchMode) -> ASDisplayStretch {
        var s = DisplayStretchDefaults.linear
        as_image_display_stretch(handle, color ? 1 : 0, stretch.rawValue, &s)
        return s
    }

    /// Renders the region `rect` (image pixels) into outW x outH pixels.
    func renderRegion(_ rect: CGRect, width outW: Int, height outH: Int, color: Bool,
                      stretch: ASDisplayStretch) -> CGImage? {
        guard outW > 0, outH > 0, rect.width > 0, rect.height > 0 else { return nil }
        var rgba = [UInt8](repeating: 0, count: outW * outH * 4)
        var st = stretch
        let ok = rgba.withUnsafeMutableBufferPointer { buf in
            as_image_render_region(handle, color ? 1 : 0, &st, Double(rect.minX), Double(rect.minY),
                                   Double(rect.width), Double(rect.height), Int32(outW), Int32(outH), buf.baseAddress)
        }
        guard ok == 1 else { return nil }
        return makeCGImage(rgba: rgba, width: outW, height: outH, alpha: false)
    }

    /// The whole image, at most `maxDimension` pixels on the longer side
    func renderOverview(maxDimension: Int, color: Bool, stretch: ASDisplayStretch) -> CGImage? {
        let size = pixelSize
        guard size.width > 0, size.height > 0 else { return nil }
        let f = min(1.0, Double(maxDimension) / Double(max(size.width, size.height)))
        let w = max(1, Int((Double(size.width) * f).rounded()))
        let h = max(1, Int((Double(size.height) * f).rounded()))
        return renderRegion(CGRect(origin: .zero, size: size), width: w, height: h, color: color, stretch: stretch)
    }

    /// Selection mask (1 plane, 0...1) as a translucent red overlay
    func renderMaskOverlay(_ rect: CGRect, width outW: Int, height outH: Int, opacity: Double = 0.5) -> CGImage? {
        guard outW > 0, outH > 0, rect.width > 0, rect.height > 0 else { return nil }
        var rgba = [UInt8](repeating: 0, count: outW * outH * 4)
        let ok = rgba.withUnsafeMutableBufferPointer { buf in
            as_mask_render_overlay(handle, Double(rect.minX), Double(rect.minY), Double(rect.width),
                                   Double(rect.height), Int32(outW), Int32(outH), 255, 40, 40, opacity, buf.baseAddress)
        }
        guard ok == 1 else { return nil }
        return makeCGImage(rgba: rgba, width: outW, height: outH, alpha: true)
    }

    /// FITS, 32 bit floating point
    func saveFITS(path: String) throws {
        let (ok, msg) = withErrorBuffer { as_image_save_fits(handle, path, -32, $0, $1) }
        if ok != 1 { throw CoreError(message: msg) }
    }

    /// FITS with a chosen BITPIX (8 / 16 / 32 unsigned integers, -32 / -64 float). stretch as for TIFF
    func exportFITS(path: String, bitpix: Int, stretch: Int) throws {
        let (ok, msg) = withErrorBuffer { as_image_export_fits(handle, path, Int32(bitpix), Int32(stretch), $0, $1) }
        if ok != 1 { throw CoreError(message: msg) }
    }

    /// AstroStudio document: the adjustments (JSON) + the original image (+ a JPEG picture of the result)
    /// スナップショット for イメージブレンド / ピクセル演算 (nil removes the name)
    static func setSnapshot(name: String, image: AstroImage?) {
        as_snapshot_set(name, image?.handle)
    }

    static func clearSnapshots() { as_snapshot_clear() }

    /// `extra`: further images stored in the file (name, image), e.g. the images of the layers
    static func saveDocument(path: String, json: String, original: AstroImage, preview: Data?,
                             extra: [(name: String, image: AstroImage)] = []) throws {
        let bytes = [UInt8](preview ?? Data())
        let names: [UnsafeMutablePointer<CChar>?] = extra.map { strdup($0.name) }
        defer { names.forEach { free($0) } }
        let cnames: [UnsafePointer<CChar>?] = names.map { $0.map { UnsafePointer($0) } }
        let handles: [OpaquePointer?] = extra.map { $0.image.handle }
        let (ok, msg) = withErrorBuffer { eb, el in
            bytes.withUnsafeBufferPointer { bp in
                cnames.withUnsafeBufferPointer { np in
                    handles.withUnsafeBufferPointer { hp in
                        as_document_save_with_images(path, json, original.handle, np.baseAddress, hp.baseAddress,
                                                     Int32(extra.count), bp.baseAddress, Int32(bp.count), eb, el)
                    }
                }
            }
        }
        if ok != 1 { throw CoreError(message: msg) }
    }

    /// one of the further images of an AstroStudio file
    static func loadDocumentImage(path: String, name: String) throws -> AstroImage {
        let (h, msg) = withErrorBuffer { as_document_load_image(path, name, $0, $1) }
        guard let h else { throw CoreError(message: msg) }
        return AstroImage(handle: h)
    }

    /// below with above blended onto it (レイヤー): a blend mode of イメージブレンド, opacity 0...1.
    /// above covers below exactly (scaled when its size differs). Thread-safe.
    /// `mask` (one plane, in the pixels of above): only there (レイヤーマスク)
    static func blend(below: AstroImage, above: AstroImage, mode: String, opacity: Double,
                      mask: AstroImage? = nil) throws -> AstroImage {
        let (h, msg) = withErrorBuffer {
            as_image_blend_masked(below.handle, above.handle, mode, opacity, mask?.handle, $0, $1)
        }
        guard let h else { throw CoreError(message: msg) }
        return AstroImage(handle: h)
    }

    static func loadDocument(path: String) throws -> (image: AstroImage, json: String) {
        var text: UnsafeMutablePointer<CChar>? = nil
        let (h, msg) = withErrorBuffer { as_document_load(path, &text, $0, $1) }
        defer { if let text { as_string_free(text) } }
        guard let h else { throw CoreError(message: msg) }
        return (AstroImage(handle: h), text.map { String(cString: $0) } ?? "")
    }

    /// TIFF (RGB with an sRGB profile). bits 8 / 16 / 32 (float).
    /// stretch: 0 values as they are, 1 automatic (linear images only), 2 auto stretch
    func saveTIFF(path: String, bits: Int = 16, stretch: Int = 1) throws {
        let (ok, msg) = withErrorBuffer { as_image_save_tiff(handle, path, Int32(bits), Int32(stretch), $0, $1) }
        if ok != 1 { throw CoreError(message: msg) }
    }

    /// Full-resolution crop for a detail preview (Bayer: whole 2x2 cells). Global statistics are taken
    /// from `stats` (the downscaled whole image); returns the crop and the region actually cut out.
    func detailRegion(_ rect: CGRect, stats: AstroImage?) -> (image: AstroImage, rect: CGRect)? {
        let r = rect.integral
        var x = Int32(r.minX), y = Int32(r.minY), w = Int32(r.width), h = Int32(r.height)
        guard let c = as_image_detail_region(handle, stats?.handle, &x, &y, &w, &h) else { return nil }
        return (AstroImage(handle: c), CGRect(x: Int(x), y: Int(y), width: Int(w), height: Int(h)))
    }

    /// Downscaled copy (longer side <= maxDimension; Bayer images stay Bayer)
    static func preview(of image: AstroImage, maxDimension: Int) -> AstroImage? {
        guard let h = as_image_preview(image.handle, Int32(maxDimension)) else { return nil }
        return AstroImage(handle: h)
    }

    func crop(_ rect: CGRect) -> AstroImage? {
        let r = rect.integral
        guard let h = as_image_crop(handle, Int32(r.minX), Int32(r.minY), Int32(r.width), Int32(r.height)) else {
            return nil
        }
        return AstroImage(handle: h)
    }

    /// Pixel values at (x, y) as text (Bayer: value and its color)
    func pixelText(x: Int, y: Int) -> String {
        let i = info
        guard x >= 0, y >= 0, x < i.width, y < i.height else { return "" }
        let pos = "x \(x)  y \(y)"
        func v(_ f: Float) -> String { f.isNaN ? "—" : String(format: "%.4f", f) }
        if i.channels >= 3 {
            return pos + "   R \(v(pixel(x: x, y: y, channel: 0)))  G \(v(pixel(x: x, y: y, channel: 1)))"
                + "  B \(v(pixel(x: x, y: y, channel: 2)))"
        }
        if i.cfa != "NONE", i.cfa.count == 4 {
            let pattern = Array(i.cfa)
            let color = pattern[(y & 1) * 2 + (x & 1)]
            return pos + L("   %@ %@  (ベイヤー)", color, v(pixel(x: x, y: y)))
        }
        return pos + "   \(v(pixel(x: x, y: y)))"
    }
}

/// Histograms of one image (bin k = value k / (bins - 1))
struct HistogramData {
    var isColor: Bool
    var r: [UInt32], g: [UInt32], b: [UInt32], l: [UInt32]
    var bins: Int { l.count }

    func channel(_ c: Int) -> [UInt32] {
        switch c {
        case 0: return r
        case 1: return g
        case 2: return b
        default: return l
        }
    }

    /// most frequent value (the end bins, where clipped values pile up, are not considered)
    func peak(_ c: Int) -> (bin: Int, value: Double)? {
        let h = channel(c)
        guard h.count > 3 else { return nil }
        var best = 1
        for k in 1..<(h.count - 1) where h[k] > h[best] { best = k }
        guard h[best] > 0 else { return nil }
        return (best, Double(best) / Double(h.count - 1))
    }
}

enum DisplayStretchDefaults {
    static var linear: ASDisplayStretch {
        var s = ASDisplayStretch()
        s.scale = (1, 1, 1)
        s.mid = (0.5, 0.5, 0.5)
        s.linear = 1
        return s
    }
}

/// RGBA bytes -> CGImage (alpha: premultiplied alpha, otherwise opaque)
func makeCGImage(rgba: [UInt8], width: Int, height: Int, alpha: Bool) -> CGImage? {
    let data = Data(rgba) as CFData
    guard let provider = CGDataProvider(data: data) else { return nil }
    let info = alpha ? CGImageAlphaInfo.premultipliedLast : CGImageAlphaInfo.noneSkipLast
    return CGImage(width: width, height: height, bitsPerComponent: 8, bitsPerPixel: 32, bytesPerRow: width * 4,
                   space: CGColorSpace(name: CGColorSpace.sRGB)!, bitmapInfo: CGBitmapInfo(rawValue: info.rawValue),
                   provider: provider, decode: nil, shouldInterpolate: true, intent: .defaultIntent)
}

// MARK: - pipeline

/// (Sendable: the flag is behind a lock; set on the main thread, read by the worker)
final class CancelToken: @unchecked Sendable {
    private let lock = NSLock()
    private var flag = false
    var isCancelled: Bool { lock.lock(); defer { lock.unlock() }; return flag }
    func cancel() { lock.lock(); flag = true; lock.unlock() }
}

enum RunOutcome {
    case ok
    case cancelled
    case failed(String)
}

private final class RunCallbacks {
    let progress: (Double, String) -> Void
    let log: (Int, String) -> Void
    let token: CancelToken
    init(progress: @escaping (Double, String) -> Void, log: @escaping (Int, String) -> Void, token: CancelToken) {
        self.progress = progress; self.log = log; self.token = token
    }
}

/// (Sendable: handed to the model's serial core queue, which is the only place it is used while running)
final class CorePipeline: @unchecked Sendable {
    let handle: OpaquePointer

    init(defaultSteps: Bool) { handle = as_pipeline_create(defaultSteps ? 1 : 0) }
    deinit { as_pipeline_destroy(handle) }

    var stepCount: Int { Int(as_pipeline_step_count(handle)) }
    func componentId(at index: Int) -> String { cstr(as_pipeline_step_component(handle, Int32(index))) }
    func isEnabled(_ index: Int) -> Bool { as_pipeline_step_enabled(handle, Int32(index)) != 0 }
    func setEnabled(_ index: Int, _ on: Bool) { as_pipeline_set_step_enabled(handle, Int32(index), on ? 1 : 0) }

    @discardableResult
    func addStep(_ componentId: String, at index: Int?) -> Int {
        Int(as_pipeline_add_step(handle, componentId, Int32(index ?? -1)))
    }
    func removeStep(_ index: Int) { as_pipeline_remove_step(handle, Int32(index)) }
    func moveStep(from: Int, to: Int) { as_pipeline_move_step(handle, Int32(from), Int32(to)) }

    func param(_ index: Int, _ key: String) -> String {
        coreString { as_pipeline_get_param(handle, Int32(index), key, $0, $1) } ?? ""
    }
    func setParam(_ index: Int, _ key: String, _ value: String) {
        as_pipeline_set_param(handle, Int32(index), key, value)
    }

    var outputDirectory: String {
        get { coreString { as_pipeline_get_output_dir(handle, $0, $1) } ?? "" }
        set { as_pipeline_set_output_dir(handle, newValue) }
    }
    /// "number" / "ask" / "overwrite"
    var outputMode: String {
        get { coreString { as_pipeline_get_output_mode(handle, $0, $1) } ?? "number" }
        set { as_pipeline_set_output_mode(handle, newValue) }
    }
    func setNextRunNaming(_ mode: String) { as_pipeline_set_next_run_naming(handle, mode) }
    func existingOutputs() -> [String] {
        (coreString { as_pipeline_existing_outputs(handle, $0, $1) } ?? "").split(separator: "\n").map(String.init)
    }
    var nextRunNumber: Int { Int(as_pipeline_next_run_number(handle)) }

    var memoryBudgetMB: Int {
        get { Int(as_pipeline_get_memory_budget(handle)) }
        set { as_pipeline_set_memory_budget(handle, Int32(newValue)) }
    }

    func loadPreset(_ name: String) -> Bool { as_pipeline_load_preset(handle, name) == 1 }

    func toJSON() -> String { coreString { as_pipeline_to_json(handle, $0, $1) } ?? "" }
    func load(json: String) throws {
        let (ok, msg) = withErrorBuffer { as_pipeline_from_json(handle, json, $0, $1) }
        if ok != 1 { throw CoreError(message: msg) }
    }

    /// Blocking. Call from a background queue. Callbacks arrive on worker threads.
    /// stopBefore: run only the steps before this index (editor "run up to here").
    func run(token: CancelToken, stopBefore: Int? = nil, progress: @escaping (Double, String) -> Void,
             log: @escaping (Int, String) -> Void) -> RunOutcome {
        let box = RunCallbacks(progress: progress, log: log, token: token)
        let user = Unmanaged.passRetained(box).toOpaque()
        defer { Unmanaged<RunCallbacks>.fromOpaque(user).release() }

        let progressCB: ASProgressCallback = { user, fraction, message in
            let box = Unmanaged<RunCallbacks>.fromOpaque(user!).takeUnretainedValue()
            box.progress(fraction, message.map { String(cString: $0) } ?? "")
            return box.token.isCancelled ? 1 : 0
        }
        let logCB: ASLogCallback = { user, level, message in
            let box = Unmanaged<RunCallbacks>.fromOpaque(user!).takeUnretainedValue()
            box.log(Int(level), message.map { String(cString: $0) } ?? "")
        }
        let (rc, msg) = withErrorBuffer { buf, len -> Int32 in
            if let stop = stopBefore {
                return as_pipeline_run_until(handle, Int32(stop), progressCB, logCB, user, buf, len)
            }
            return as_pipeline_run(handle, progressCB, logCB, user, buf, len)
        }
        switch rc {
        case 0: return .ok
        case 1: return .cancelled
        default: return .failed(msg)
        }
    }

    /// Downscaled input image of a step from the last run (image stage only).
    func stepInput(_ index: Int) -> AstroImage? {
        guard let h = as_pipeline_step_input(handle, Int32(index)) else { return nil }
        return AstroImage(handle: h)
    }

    /// true: the step works on each frame before stacking (its input is the first light frame)
    func stepInputIsFrame(_ index: Int) -> Bool { as_pipeline_step_input_is_frame(handle, Int32(index)) == 1 }

    /// Selection mask active when the step was reached (downscaled like the step input)
    func stepMask(_ index: Int) -> AstroImage? {
        guard let h = as_pipeline_step_mask(handle, Int32(index)) else { return nil }
        return AstroImage(handle: h)
    }

    /// Keep the full-resolution input of the step in the next runs (detail view of its editor)
    func setKeepFullInput(_ index: Int, _ on: Bool) {
        as_pipeline_set_step_keep_full(handle, Int32(index), on ? 1 : 0)
    }

    func stepFullSize(_ index: Int) -> CGSize? {
        var w: Int32 = 0, h: Int32 = 0
        guard as_pipeline_step_full_size(handle, Int32(index), &w, &h) == 1 else { return nil }
        return CGSize(width: Int(w), height: Int(h))
    }

    /// Full-resolution crop of the step input (Bayer: whole 2x2 cells) and the same region of its mask
    func stepInputRegion(_ index: Int, _ rect: CGRect) -> (image: AstroImage, mask: AstroImage?, rect: CGRect)? {
        let r = rect.integral
        var x = Int32(r.minX), y = Int32(r.minY), w = Int32(r.width), h = Int32(r.height)
        guard let img = as_pipeline_step_input_region(handle, Int32(index), &x, &y, &w, &h) else { return nil }
        let mask = as_pipeline_step_mask_region(handle, Int32(index), x, y, w, h).map { AstroImage(handle: $0) }
        return (AstroImage(handle: img), mask, CGRect(x: Int(x), y: Int(y), width: Int(w), height: Int(h)))
    }

    /// true if "run up to here" can reuse the stacked image of the last run
    func canReuseStack(until index: Int) -> Bool { as_pipeline_can_reuse_until(handle, Int32(index)) == 1 }

    var previewSize: Int {
        get { Int(as_pipeline_preview_size(handle)) }
        set { as_pipeline_set_preview_size(handle, Int32(newValue)) }
    }

    /// Safe to call from the progress callback while running.
    func stepStatuses() -> [StepRunStatus] {
        (0..<stepCount).map { StepRunStatus(rawValue: as_pipeline_step_status(handle, Int32($0))) ?? .none }
    }

    func frameCount(_ role: FrameRole) -> Int { Int(as_pipeline_frame_count(handle, role.rawValue)) }
    func framePath(_ role: FrameRole, _ index: Int) -> String {
        coreString { as_pipeline_frame_path(handle, role.rawValue, Int32(index), $0, $1) } ?? ""
    }
    func hasMaster(_ role: FrameRole) -> Bool { as_pipeline_has_master(handle, role.rawValue) != 0 }
    var hasResult: Bool { as_pipeline_has_result(handle) != 0 }

    /// target: FrameRole raw value (light = frame index) or `resultTarget`
    func image(target: Int32, index: Int) throws -> AstroImage {
        let (h, msg) = withErrorBuffer { as_pipeline_get_image(handle, target, Int32(index), $0, $1) }
        guard let h else { throw CoreError(message: msg) }
        return AstroImage(handle: h)
    }
}

// MARK: - time-lapse, pixels from / to the app

extension AstroImage {
    /// interleaved 16 bit pixels (1, 3 or 4 = RGBA channels) -> image
    static func fromRGB16(width: Int, height: Int, channels: Int, pixels: [UInt16], displayReferred: Bool) -> AstroImage? {
        guard pixels.count >= width * height * channels else { return nil }
        let h = pixels.withUnsafeBufferPointer {
            as_image_from_rgb16(Int32(width), Int32(height), Int32(channels), $0.baseAddress, displayReferred ? 1 : 0)
        }
        return h.map { AstroImage(handle: $0) }
    }

    /// 8 bit BGRA of the image as it is shown (linear images sRGB encoded, never stretched)
    func bgra8(into buffer: UnsafeMutableRawPointer, bytesPerRow: Int) -> Bool {
        as_image_get_bgra8(handle, buffer.assumingMemoryBound(to: UInt8.self), Int32(bytesPerRow)) == 1
    }

    /// 16 bit ARGB big-endian (kCVPixelFormatType_64ARGB) for ProRes
    func argb64be(into buffer: UnsafeMutableRawPointer, bytesPerRow: Int) -> Bool {
        as_image_get_argb64be(handle, buffer.assumingMemoryBound(to: UInt8.self), Int32(bytesPerRow)) == 1
    }

    /// BT.709 Y'CbCr 4:2:0 10 bit (kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange / FullRange) for HEVC Main 10
    func yuv420p10(y: UnsafeMutableRawPointer, yBytesPerRow: Int, uv: UnsafeMutableRawPointer, uvBytesPerRow: Int,
                   fullRange: Bool) -> Bool {
        as_image_get_yuv420_10(handle, y.assumingMemoryBound(to: UInt8.self), Int32(yBytesPerRow),
                               uv.assumingMemoryBound(to: UInt8.self), Int32(uvBytesPerRow), fullRange ? 1 : 0) == 1
    }

    /// the image as a CGImage (sRGB, 8 bit)
    func displayCGImage() -> CGImage? {
        let z = pixelSize
        let w = Int(z.width), h = Int(z.height)
        guard w > 0, h > 0 else { return nil }
        var bgra = [UInt8](repeating: 0, count: w * h * 4)
        let ok = bgra.withUnsafeMutableBytes { bgra8(into: $0.baseAddress!, bytesPerRow: w * 4) }
        guard ok else { return nil }
        // BGRA -> RGBA
        var i = 0
        while i < bgra.count {
            bgra.swapAt(i, i + 2)
            i += 4
        }
        return makeCGImage(rgba: bgra, width: w, height: h, alpha: false)
    }

    func resized(width: Int, height: Int) -> AstroImage? {
        as_image_resize(handle, Int32(width), Int32(height)).map { AstroImage(handle: $0) }
    }

    /// self * (1 - t) + other * t
    func mixed(with other: AstroImage, t: Double) -> AstroImage? {
        as_image_mix(handle, other.handle, t).map { AstroImage(handle: $0) }
    }

    /// One time-lapse frame: develop (file or `input`), steps, exposure offset, crop, output size.
    static func timelapseRender(path: String?, input: AstroImage?, stepsJSON: String, optionsJSON: String) throws -> AstroImage {
        let r = withErrorBuffer { eb, el -> OpaquePointer? in
            if let p = path { return as_tl_render(p, input?.handle, stepsJSON, optionsJSON, eb, el) }
            return as_tl_render(nil, input?.handle, stepsJSON, optionsJSON, eb, el)
        }
        guard let h = r.0 else { throw CoreError(message: r.1.isEmpty ? L("フレームを作れませんでした") : r.1) }
        return AstroImage(handle: h)
    }

    /// 中止: the time-lapse frames now in progress give up where they wait (their turn at the disk, the GPU)
    static func cancelWaitingFrames() { as_cancel_waiting_frames() }

    /// time-lapse frames in progress in the core: file \t stage \t seconds in the stage \t seconds (one per line)
    static var frameActivityText: String {
        guard let p = as_activity_lines() else { return "" }
        defer { as_string_free(p) }
        return String(cString: p)
    }

    /// mean luminance (linear light) without the brightest `trim` fraction
    func timelapseLuminance(trim: Double) -> Double { as_tl_luminance(handle, trim) }

    /// shown with the white balance of the camera (RAW not white balanced yet)
    var displaysCameraWhiteBalance: Bool { as_image_display_camera_wb(handle) == 1 }

    /// seconds of the last timelapseRender on this thread: load, develop, adjust, finish, quick (1 = super pixels)
    static func lastTimelapseTimings() -> [Double] {
        var t = [Double](repeating: 0, count: 5)
        t.withUnsafeMutableBufferPointer { as_tl_last_timings($0.baseAddress) }
        return t
    }

    /// each part of the last timelapseRender on this thread (develop.levels … the ids of the steps … gpu.download)
    static func lastTimelapseSteps() -> [TLStepTime] {
        guard let p = as_tl_last_steps() else { return [] }
        defer { as_string_free(p) }
        return String(cString: p).split(separator: "\n").compactMap { line in
            let f = line.split(separator: "\t", omittingEmptySubsequences: false)
            guard f.count >= 3, let s = Double(f[1]) else { return nil }
            return TLStepTime(id: String(f[0]), seconds: s, gpu: f[2] == "1", amount: f.count >= 4 ? Double(f[3]) ?? 0 : 0)
        }
    }

    /// the last timelapseRender on this thread ran on the GPU
    static var lastTimelapseOnGPU: Bool { as_tl_last_on_gpu() == 1 }

    /// the GPU is on but the last timelapseRender on this thread was done on the CPU: why ("" otherwise)
    static var lastTimelapseGPUProblem: String {
        guard let p = as_tl_last_gpu_problem() else { return "" }
        defer { as_string_free(p) }
        return String(cString: p)
    }

    /// the whole-frame measurements of the steps in the last timelapseRender on this thread ("<step>#<n>":
    /// numbers), how many given values were used, how many could not be recorded
    static func lastTimelapseMeasures() -> (values: [String: [Double]], given: Int, unsmoothable: Int) {
        var g: Int32 = 0, u: Int32 = 0
        guard let p = as_tl_last_measures(&g, &u) else { return ([:], 0, 0) }
        defer { as_string_free(p) }
        return (TLMeasureJSON.decodeObject(String(cString: p)) ?? [:], Int(g), Int(u))
    }

    /// the measurements of the photos smoothed over `window` photos (nil: none for that photo)
    static func smoothTimelapseMeasures(_ frames: [[String: [Double]]?], window: Int) -> [[String: [Double]]?] {
        var text = "["
        text.reserveCapacity(frames.count * 400)
        for (i, f) in frames.enumerated() {
            if i > 0 { text += "," }
            if let f { TLMeasureJSON.encode(f, into: &text) } else { text += "null" }
        }
        text += "]"
        guard let p = as_tl_smooth_measures(text, Int32(window)) else { return frames.map { _ in nil } }
        defer { as_string_free(p) }
        guard let data = String(cString: p).data(using: .utf8),
              let list = try? JSONSerialization.jsonObject(with: data) as? [Any], list.count == frames.count
        else { return frames.map { _ in nil } }
        return list.map { ($0 as? [String: Any]).map(TLMeasureJSON.values) }
    }

    /// how many whole-frame measurements a step makes (0: it does not measure each frame), tried on a small picture
    static func timelapseStepMeasures(_ stepJSON: String) -> (count: Int, unsmoothable: Int) {
        var u: Int32 = 0
        let n = as_tl_step_measures(stepJSON, &u)
        return (Int(n), Int(u))
    }

    /// the same for cols x rows areas (row by row)
    func timelapseLuminanceGrid(trim: Double, cols: Int, rows: Int) -> [Double] {
        var out = [Double](repeating: 0, count: cols * rows)
        out.withUnsafeMutableBufferPointer { as_tl_luminance_grid(handle, trim, Int32(cols), Int32(rows), $0.baseAddress) }
        return out
    }
}

/// Light trails over the frames of a time-lapse
final class TrailsAccumulator {
    enum Mode: Int32 { case accumulate = 1, window = 2, decay = 3 }
    private let handle: OpaquePointer

    init(mode: Mode, length: Int, decay: Double) {
        handle = as_tl_trails_create(mode.rawValue, Int32(max(1, length)), decay)
    }

    deinit { as_tl_trails_free(handle) }

    func add(_ frame: AstroImage, mask: AstroImage?) -> AstroImage? {
        as_tl_trails_add(handle, frame.handle, mask?.handle).map { AstroImage(handle: $0) }
    }
}

// MARK: - 月・惑星 (lucky imaging)

/// a video (SER / AVI, or MP4 / MOV decoded by the app) or a burst of photos in the core: graded,
/// the best frames aligned and stacked
/// (Sendable: the core session has its own lock; analyze / stack run on one background queue)
final class LuckySession: @unchecked Sendable {
    let handle: OpaquePointer
    private let provider: AnyObject?  // frames from the app (kept alive while the core may ask for them)

    private init(handle: OpaquePointer, provider: AnyObject?) {
        self.handle = handle
        self.provider = provider
    }
    deinit { as_lucky_free(handle) }

    static func open(video path: String) throws -> LuckySession {
        let (h, msg) = withErrorBuffer { as_lucky_open_video(path, $0, $1) }
        guard let h else { throw CoreError(message: msg) }
        return LuckySession(handle: h, provider: nil)
    }

    static func open(images paths: [String]) throws -> LuckySession {
        let c = paths.map { strdup($0) }
        defer { c.forEach { free($0) } }
        let ptrs: [UnsafePointer<CChar>?] = c.map { UnsafePointer($0) }
        let (h, msg) = withErrorBuffer { buf, len in
            ptrs.withUnsafeBufferPointer { as_lucky_open_images($0.baseAddress, Int32(paths.count), buf, len) }
        }
        guard let h else { throw CoreError(message: msg) }
        return LuckySession(handle: h, provider: nil)
    }

    /// frames the app decodes; `frame` is called from several threads and returns 16-bit RGB pixels
    static func open(count: Int, fps: Double, kind: String, feed: LuckyFrameFeed) -> LuckySession? {
        let user = Unmanaged.passUnretained(feed).toOpaque()
        let cb: ASLuckyFrameCallback = { user, index in
            let p = Unmanaged<LuckyFrameFeed>.fromOpaque(user!).takeUnretainedValue()
            guard let px = p.frame(Int(index)) else { return nil }
            return px.withUnsafeBufferPointer { as_image_from_rgb16(Int32(p.width), Int32(p.height), 3, $0.baseAddress, 1) }
        }
        guard let h = as_lucky_open_callback(Int32(count), Int32(feed.width), Int32(feed.height), 1, fps, kind, cb, user) else { return nil }
        return LuckySession(handle: h, provider: feed)
    }

    var description: String {
        guard let p = as_lucky_description(handle) else { return "" }
        defer { as_string_free(p) }
        return String(cString: p)
    }
    var count: Int { Int(as_lucky_count(handle)) }
    var size: CGSize {
        var w: Int32 = 0, h: Int32 = 0
        as_lucky_size(handle, &w, &h)
        return CGSize(width: Int(w), height: Int(h))
    }
    var fps: Double { as_lucky_fps(handle) }
    /// the mosaic of a mono stream: 0 none, 1 RGGB, 2 BGGR, 3 GRBG, 4 GBRG
    var bayer: Int {
        get { Int(as_lucky_bayer(handle)) }
        set { as_lucky_set_bayer(handle, Int32(newValue)) }
    }

    func frame(_ index: Int) -> AstroImage? {
        let (h, _) = withErrorBuffer { as_lucky_frame(handle, Int32(index), $0, $1) }
        return h.map { AstroImage(handle: $0) }
    }

    /// blocking (a background queue)
    func analyze(options: [String: Any], token: CancelToken, progress: @escaping (Double, String) -> Void) throws {
        let js = LuckySession.json(options)
        let box = LuckyProgress(progress: progress, token: token)
        let user = Unmanaged.passRetained(box).toOpaque()
        defer { Unmanaged<LuckyProgress>.fromOpaque(user).release() }
        let (ok, msg) = withErrorBuffer { as_lucky_analyze(handle, js, LuckyProgress.callback, user, $0, $1) }
        if ok != 1 { throw CoreError(message: token.isCancelled ? L("中止しました") : msg) }
    }

    /// quality of every frame (0: not usable)
    func qualities() -> [Double] {
        let n = count
        var q = [Double](repeating: 0, count: n)
        _ = q.withUnsafeMutableBufferPointer { as_lucky_frame_info(handle, $0.baseAddress, nil, nil, Int32(n)) }
        return q
    }

    /// frames found broken (torn by a transfer error …) and left out
    var damagedCount: Int { Int(as_lucky_damaged_count(handle)) }

    func note(_ index: Int) -> String {
        guard let p = as_lucky_frame_note(handle, Int32(index)) else { return "" }
        defer { as_string_free(p) }
        return String(cString: p)
    }

    /// the usable frames, best first
    func ranking() -> [Int] {
        let n = count
        var r = [Int32](repeating: 0, count: n)
        let k = r.withUnsafeMutableBufferPointer { Int(as_lucky_ranking(handle, $0.baseAddress, Int32(n))) }
        return r.prefix(min(k, n)).map { Int($0) }
    }

    /// blocking (a background queue)
    func stack(options: [String: Any], token: CancelToken, progress: @escaping (Double, String) -> Void) throws -> AstroImage {
        let js = LuckySession.json(options)
        let box = LuckyProgress(progress: progress, token: token)
        let user = Unmanaged.passRetained(box).toOpaque()
        defer { Unmanaged<LuckyProgress>.fromOpaque(user).release() }
        let (h, msg) = withErrorBuffer { as_lucky_stack(handle, js, LuckyProgress.callback, user, $0, $1) }
        guard let h else { throw CoreError(message: token.isCancelled ? L("中止しました") : msg) }
        return AstroImage(handle: h)
    }

    var stackMessage: String {
        guard let p = as_lucky_stack_message(handle) else { return "" }
        defer { as_string_free(p) }
        return String(cString: p)
    }

    struct StackPlace {
        var rect: CGRect   // in the best frame (before the scale)
        var scale: Double
        var anchor: Int
        var frames: Int
    }
    var stackPlace: StackPlace {
        var x: Int32 = 0, y: Int32 = 0, w: Int32 = 0, h: Int32 = 0, a: Int32 = 0, f: Int32 = 0
        var s = 1.0
        as_lucky_stack_roi(handle, &x, &y, &w, &h, &s, &a, &f)
        return StackPlace(rect: CGRect(x: Int(x), y: Int(y), width: Int(w), height: Int(h)), scale: s, anchor: Int(a), frames: Int(f))
    }

    struct Point {
        var center: CGPoint  // in the result (before the scale)
        var size: Double
        var frames: Int
    }
    func points() -> [Point] {
        var buf = [Double](repeating: 0, count: 4 * 4096)
        let n = buf.withUnsafeMutableBufferPointer { Int(as_lucky_points(handle, $0.baseAddress, 4096)) }
        return (0..<min(n, 4096)).map {
            Point(center: CGPoint(x: buf[4 * $0], y: buf[4 * $0 + 1]), size: buf[4 * $0 + 2], frames: Int(buf[4 * $0 + 3]))
        }
    }

    private static func json(_ o: [String: Any]) -> String {
        guard let d = try? JSONSerialization.data(withJSONObject: o), let s = String(data: d, encoding: .utf8) else { return "{}" }
        return s
    }
}

/// frames the app decodes for lucky imaging (MP4 / MOV): 16-bit RGB, interleaved; `frame` is called
/// from several threads
final class LuckyFrameFeed: @unchecked Sendable {
    let width: Int
    let height: Int
    let frame: (Int) -> [UInt16]?
    init(width: Int, height: Int, frame: @escaping (Int) -> [UInt16]?) {
        self.width = width
        self.height = height
        self.frame = frame
    }
}

private final class LuckyProgress {
    let progress: (Double, String) -> Void
    let token: CancelToken
    init(progress: @escaping (Double, String) -> Void, token: CancelToken) {
        self.progress = progress
        self.token = token
    }
    static let callback: ASProgressCallback = { user, fraction, message in
        let box = Unmanaged<LuckyProgress>.fromOpaque(user!).takeUnretainedValue()
        box.progress(fraction, message.map { String(cString: $0) } ?? "")
        return box.token.isCancelled ? 1 : 0
    }
}

// MARK: - ライブスタック

/// frames arriving one by one: calibrated, aligned on the stars of the first one and added to a running stack.
/// add / addFile from one (background) thread at a time; snapshot and the counts from any thread.
/// (Sendable: the core stacker has its own lock)
final class LiveStacker: @unchecked Sendable {
    struct Report: Decodable, Hashable {
        var accepted: Bool
        var reason: String
        var name: String
        var stars: Int
        var fwhm: Double
        var dx: Double
        var dy: Double
        var rotation: Double
        var background: Double
        var seconds: Double
        var exposure: Double

        init(from decoder: Decoder) throws {
            let c = try decoder.container(keyedBy: CodingKeys.self)
            accepted = (try? c.decode(Double.self, forKey: .accepted)).map { $0 != 0 } ?? false
            reason = (try? c.decode(String.self, forKey: .reason)) ?? ""
            name = (try? c.decode(String.self, forKey: .name)) ?? ""
            stars = Int((try? c.decode(Double.self, forKey: .stars)) ?? 0)
            fwhm = (try? c.decode(Double.self, forKey: .fwhm)) ?? 0
            dx = (try? c.decode(Double.self, forKey: .dx)) ?? 0
            dy = (try? c.decode(Double.self, forKey: .dy)) ?? 0
            rotation = (try? c.decode(Double.self, forKey: .rotation)) ?? 0
            background = (try? c.decode(Double.self, forKey: .background)) ?? 0
            seconds = (try? c.decode(Double.self, forKey: .seconds)) ?? 0
            exposure = (try? c.decode(Double.self, forKey: .exposure)) ?? 0
        }
        init(name: String, reason: String) {
            accepted = false
            self.reason = reason
            self.name = name
            stars = 0; fwhm = 0; dx = 0; dy = 0; rotation = 0; background = 0; seconds = 0; exposure = 0
        }
        enum CodingKeys: String, CodingKey { case accepted, reason, name, stars, fwhm, dx, dy, rotation, background, seconds, exposure }
    }

    private let handle: OpaquePointer

    /// options: see as_live_create (align, rotation, sigmaClip, kappa, maxFwhmRatio, minStarsRatio, matchBackground,
    /// hotPixels, dark, flat)
    init(options: [String: Any]) throws {
        let data = (try? JSONSerialization.data(withJSONObject: options)) ?? Data("{}".utf8)
        let json = String(data: data, encoding: .utf8) ?? "{}"
        let (h, msg) = withErrorBuffer { as_live_create(json, $0, $1) }
        guard let h else { throw CoreError(message: msg) }
        handle = h
    }
    deinit { as_live_free(handle) }

    private static func report(_ p: UnsafeMutablePointer<CChar>?, name: String) -> Report {
        guard let p else { return Report(name: name, reason: L("処理できません")) }
        defer { as_string_free(p) }
        let text = String(cString: p)
        return (try? JSONDecoder().decode(Report.self, from: Data(text.utf8))) ?? Report(name: name, reason: L("処理できません"))
    }

    func addFile(_ path: String) -> Report {
        var p: UnsafeMutablePointer<CChar>?
        _ = as_live_add_file(handle, path, &p)
        return Self.report(p, name: (path as NSString).lastPathComponent)
    }

    func add(_ image: AstroImage, name: String) -> Report {
        var p: UnsafeMutablePointer<CChar>?
        _ = as_live_add_image(handle, image.handle, name, &p)
        return Self.report(p, name: name)
    }

    /// the stack so far (linear); nil before the first accepted frame
    func snapshot() -> AstroImage? {
        guard let h = as_live_snapshot(handle) else { return nil }
        return AstroImage(handle: h)
    }

    var stacked: Int { Int(as_live_stacked(handle)) }
    var rejected: Int { Int(as_live_rejected(handle)) }
    var exposure: Double { as_live_exposure(handle) }
    func reset() { as_live_reset(handle) }
}

// MARK: - the preview stored in a RAW file

enum RawPreview {
    struct Result {
        let data: Data     // JPEG bytes, or 8 bit RGB
        let jpeg: Bool
        let width: Int     // (8 bit RGB)
        let height: Int
        let flip: Int      // LibRaw: 0, 3 = 180°, 5 = 90° counter-clockwise, 6 = 90° clockwise
    }

    /// fast (no decoding of the mosaic); minSize: of several previews the smallest with at least this long side
    static func read(path: String, minSize: Int = 256) -> Result? {
        var p: UnsafeMutablePointer<UInt8>?
        var size: Int32 = 0, w: Int32 = 0, h: Int32 = 0, jpeg: Int32 = 0, flip: Int32 = 0
        let (ok, _) = withErrorBuffer { as_raw_thumbnail(path, Int32(minSize), &p, &size, &w, &h, &jpeg, &flip, $0, $1) }
        guard ok == 1, let p else { return nil }
        defer { as_bytes_free(p) }
        return Result(data: Data(bytes: p, count: Int(size)), jpeg: jpeg != 0, width: Int(w), height: Int(h), flip: Int(flip))
    }
}

// MARK: - measurements as JSON ({key: [numbers]})

enum TLMeasureJSON {
    static func encode(_ m: [String: [Double]], into text: inout String) {
        text += "{"
        var first = true
        for (k, v) in m.sorted(by: { $0.key < $1.key }) {
            if !first { text += "," }
            first = false
            text += "\"" + k.replacingOccurrences(of: "\\", with: "\\\\").replacingOccurrences(of: "\"", with: "\\\"") + "\":["
            text += v.map { $0.isFinite ? String(format: "%.9g", $0) : "0" }.joined(separator: ",")
            text += "]"
        }
        text += "}"
    }

    static func encode(_ m: [String: [Double]]) -> String {
        var t = ""
        encode(m, into: &t)
        return t
    }

    static func values(_ o: [String: Any]) -> [String: [Double]] {
        var out: [String: [Double]] = [:]
        for (k, v) in o {
            if let a = v as? [Any] { out[k] = a.compactMap { ($0 as? NSNumber)?.doubleValue } }
        }
        return out
    }

    static func decodeObject(_ text: String) -> [String: [Double]]? {
        guard let data = text.data(using: .utf8), let o = try? JSONSerialization.jsonObject(with: data) as? [String: Any] else {
            return nil
        }
        return values(o)
    }
}

// MARK: - カメラ

struct CameraListing {
    struct Item: Identifiable, Hashable {
        var id: String
        var name: String
        var driver: String
        var width: Int
        var height: Int
        var color: Bool
        var bayer: String
        var pixelSize: Double
        var bits: Int
        var cooler: Bool
        var note: String
    }
    var cameras: [Item] = []
    var notes: [String] = []
}

/// a setting of a camera (gain, offset, ISO, binning, cooler …)
struct CameraControl: Identifiable, Hashable {
    var id: String
    var name: String
    var min: Double
    var max: Double
    var step: Double
    var value: Double
    var writable: Bool
    var choices: [String]
    var unit: String
    var help: String
}

enum CameraState: Int { case idle = 0, exposing, downloading, ready, failed }

/// a camera opened through the core (ZWO SDK, INDI, the simulator). Thread-safe in the core; use it from one
/// queue at a time for exposures.
final class CameraDevice: @unchecked Sendable {
    private let handle: OpaquePointer
    let item: CameraListing.Item

    private init(handle: OpaquePointer, item: CameraListing.Item) {
        self.handle = handle
        self.item = item
    }
    deinit { as_camera_close(handle) }

    /// the drivers' settings (UserDefaults: INDI, ASCOM Alpaca, the SDKs' libraries) and the site (the simulator, FITS headers)
    static func configure() {
        let d = UserDefaults.standard
        let site = ObservingSites.shared.current
        var libs: [String] = []
        var folders: [String] = []
        if let z = d.string(forKey: "AstroStudio.zwo.library"), !z.isEmpty { libs.append(z) }
        if let f = d.string(forKey: "AstroStudio.sdk.folder"), !f.isEmpty { folders.append(f) }
        if let fw = Bundle.main.privateFrameworksPath {
            libs.append(fw + "/libASICamera2.dylib")
            folders.append(fw)
        }
        let o: [String: Any] = ["indi": d.bool(forKey: "AstroStudio.indi.enabled") ? 1 : 0,
                                "indiHost": d.string(forKey: "AstroStudio.indi.host") ?? "localhost",
                                "indiPort": d.object(forKey: "AstroStudio.indi.port") as? Int ?? 7624,
                                "alpaca": d.bool(forKey: "AstroStudio.alpaca.enabled") ? 1 : 0,
                                "alpacaHost": (d.string(forKey: "AstroStudio.alpaca.host") ?? "").trimmingCharacters(in: .whitespaces),
                                "alpacaPort": d.object(forKey: "AstroStudio.alpaca.port") as? Int ?? 11111,
                                "zwoLibraries": libs, "sdkFolders": folders,
                                "latitude": site.latitude, "longitude": site.longitude]
        let json = (try? JSONSerialization.data(withJSONObject: o)).flatMap { String(data: $0, encoding: .utf8) } ?? "{}"
        as_camera_configure(json)
    }

    /// the cameras of all drivers (may take a moment: USB, the INDI server)
    static func list() -> CameraListing {
        guard let p = as_camera_list() else { return CameraListing() }
        defer { as_string_free(p) }
        guard let data = String(cString: p).data(using: .utf8),
              let o = try? JSONSerialization.jsonObject(with: data) as? [String: Any] else { return CameraListing() }
        var out = CameraListing()
        for c in (o["cameras"] as? [[String: Any]]) ?? [] {
            if let item = item(c) { out.cameras.append(item) }
        }
        out.notes = (o["notes"] as? [String]) ?? []
        return out
    }

    private static func item(_ c: [String: Any]) -> CameraListing.Item? {
        guard let id = c["id"] as? String else { return nil }
        func num(_ k: String) -> Double { (c[k] as? NSNumber)?.doubleValue ?? 0 }
        return CameraListing.Item(id: id, name: c["name"] as? String ?? id, driver: c["driver"] as? String ?? "",
                                  width: Int(num("width")), height: Int(num("height")), color: num("color") != 0,
                                  bayer: c["bayer"] as? String ?? "", pixelSize: num("pixelSize"), bits: Int(num("bits")),
                                  cooler: num("cooler") != 0, note: c["note"] as? String ?? "")
    }

    static func open(_ item: CameraListing.Item) throws -> CameraDevice {
        let (h, msg) = withErrorBuffer { as_camera_open(item.id, $0, $1) }
        guard let h else { throw CoreError(message: msg.isEmpty ? L("カメラを開けません") : msg) }
        // the size etc. as the camera reports it once open
        var it = item
        if let p = as_camera_info(h) {
            defer { as_string_free(p) }
            if let data = String(cString: p).data(using: .utf8), let o = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
               let i = CameraDevice.item(o) { it = i }
        }
        return CameraDevice(handle: h, item: it)
    }

    func controls() -> [CameraControl] {
        guard let p = as_camera_controls(handle) else { return [] }
        defer { as_string_free(p) }
        guard let data = String(cString: p).data(using: .utf8), let list = try? JSONSerialization.jsonObject(with: data) as? [[String: Any]] else {
            return []
        }
        return list.compactMap { c in
            guard let id = c["id"] as? String else { return nil }
            func num(_ k: String) -> Double { (c[k] as? NSNumber)?.doubleValue ?? 0 }
            return CameraControl(id: id, name: c["name"] as? String ?? id, min: num("min"), max: num("max"), step: num("step"),
                                 value: num("value"), writable: num("writable") != 0, choices: c["choices"] as? [String] ?? [],
                                 unit: c["unit"] as? String ?? "", help: c["help"] as? String ?? "")
        }
    }

    func set(_ control: String, _ value: Double) throws {
        let (ok, msg) = withErrorBuffer { as_camera_set(handle, control, value, $0, $1) }
        if ok != 1 { throw CoreError(message: msg) }
    }

    func start(seconds: Double, dark: Bool) throws {
        let (ok, msg) = withErrorBuffer { as_camera_start(handle, seconds, dark ? 1 : 0, $0, $1) }
        if ok != 1 { throw CoreError(message: msg) }
    }

    func state() -> (CameraState, Double, String) {
        var p = 0.0
        let (s, msg) = withErrorBuffer { as_camera_state(handle, &p, $0, $1) }
        return (CameraState(rawValue: Int(s)) ?? .failed, p, msg)
    }

    func download() throws -> AstroImage {
        let (h, msg) = withErrorBuffer { as_camera_download(handle, $0, $1) }
        guard let h else { throw CoreError(message: msg.isEmpty ? L("画像を受け取れません") : msg) }
        return AstroImage(handle: h)
    }

    func abort() { as_camera_abort(handle) }

    /// FITS keywords written with a frame (OFFSET, SITELAT …; IMAGETYP / FILTER / INSTRUME set those fields)
    static func setFitsCard(_ image: AstroImage, _ key: String, _ value: String) {
        as_image_set_fits_card(image.handle, key, value)
    }

    /// one exposure, waiting for it (the calling thread; `cancelled` is asked while waiting)
    func capture(seconds: Double, dark: Bool, cancelled: () -> Bool, progress: (Double) -> Void) throws -> AstroImage {
        try start(seconds: seconds, dark: dark)
        let started = Date()
        while true {
            if cancelled() {
                abort()
                throw CancellationError()
            }
            let (s, p, msg) = state()
            switch s {
            case .ready: return try download()
            case .failed, .idle: throw CoreError(message: msg.isEmpty ? L("撮影できませんでした") : msg)
            default: break
            }
            progress(p)
            if Date().timeIntervalSince(started) > seconds + 120 {
                abort()
                throw CoreError(message: L("カメラが応答しません（露出の後 2 分）"))
            }
            Thread.sleep(forTimeInterval: seconds < 0.5 ? 0.01 : 0.05)
        }
    }

    /// a frame of the simulator directly (polar alignment practice): SimParams fields as JSON
    static func simulate(_ params: [String: Any], time: Date, seed: Int) -> AstroImage? {
        let json = (try? JSONSerialization.data(withJSONObject: params)).flatMap { String(data: $0, encoding: .utf8) } ?? "{}"
        guard let h = as_camera_simulate(json, time.timeIntervalSince1970, Int32(seed)) else { return nil }
        return AstroImage(handle: h)
    }
}

// MARK: - 極軸合わせ (plate solving around the pole, the RA axis, the error, drift)

/// a plate solution: pixel <-> apparent place of the date (gnomonic; see as_polar_solve)
struct PolarWCS: Codable, Equatable {
    var ra0: Double
    var dec0: Double
    var m: [Double]
    var width: Int
    var height: Int

    var json: String {
        (try? JSONEncoder().encode(self)).flatMap { String(data: $0, encoding: .utf8) } ?? "{}"
    }

    func toPixel(ra: Double, dec: Double) -> CGPoint? {
        var x = 0.0, y = 0.0
        return as_polar_to_pixel(json, ra, dec, &x, &y) == 1 ? CGPoint(x: x, y: y) : nil
    }

    func toSky(_ p: CGPoint) -> (ra: Double, dec: Double)? {
        var r = 0.0, d = 0.0
        return as_polar_to_sky(json, Double(p.x), Double(p.y), &r, &d) == 1 ? (r, d) : nil
    }

    var scale: Double { sqrt(abs(m[0] * m[4] - m[1] * m[3])) * 206264.806 }  // ″/px
}

/// the error of the RA axis (arcminutes; + the axis too high / east of the target)
struct PolarErrorInfo: Codable, Equatable {
    var ok: Int
    var alt: Double
    var az: Double
    var total: Double
    var axisRa: Double
    var axisDec: Double
    var targetRa: Double
    var targetDec: Double
    var targetX: Double
    var targetY: Double
    var targetVisible: Int
    var poleX: Double
    var poleY: Double
    var poleVisible: Int
    var upX: Double
    var upY: Double
    var eastX: Double
    var eastY: Double
    var refraction: Double
}

struct PolarSolution: Codable {
    struct SolvedStar: Codable, Hashable {
        var x: Double
        var y: Double
        var mag: Double
        var name: String?
    }
    struct Pole: Codable {
        var x: Double
        var y: Double
        var visible: Int
    }
    var ok: Int
    var message: String
    var detected: Int
    var seconds: Double
    var wcs: PolarWCS?
    var matched: Int?
    var rms: Double?
    var fov: Double?
    var scale: Double?
    var rotation: Double?
    var mirrored: Int?
    var centerRa: Double?
    var centerDec: Double?
    var fromHint: Int?
    var stars: [SolvedStar]?
    var pole: Pole?
    var error: PolarErrorInfo?

    var solved: Bool { ok != 0 && wcs != nil }
}

struct PoleStarInfo: Codable {
    var name: String
    var hourAngle: Double  // degrees, 0 = above the pole
    var distance: Double   // arcminutes
    var ra: Double
    var dec: Double
    var lst: Double
    var refraction: Double
}

struct DetectedStar: Codable, Hashable {
    var x: Double
    var y: Double
    var flux: Double
    var peak: Double
    var fwhm: Double
}

enum PolarAlign {
    private static func json(_ o: [String: Any]) -> String {
        (try? JSONSerialization.data(withJSONObject: o)).flatMap { String(data: $0, encoding: .utf8) } ?? "{}"
    }

    private static func decode<T: Decodable>(_ p: UnsafeMutablePointer<CChar>?, _ type: T.Type) -> T? {
        guard let p else { return nil }
        defer { as_string_free(p) }
        return try? JSONDecoder().decode(T.self, from: Data(String(cString: p).utf8))
    }

    /// options: time, latitude, longitude, fov, searchRadius, axisX / axisY, refraction; hint: the last solution
    static func solve(_ image: AstroImage, options: [String: Any], hint: PolarWCS?) -> PolarSolution {
        var o = options
        if let hint, let d = try? JSONEncoder().encode(hint), let h = try? JSONSerialization.jsonObject(with: d) { o["hint"] = h }
        return decode(as_polar_solve(image.handle, json(o)), PolarSolution.self)
            ?? PolarSolution(ok: 0, message: L("解析できません"), detected: 0, seconds: 0)
    }

    /// the RA axis from two solutions with the axis turned in between
    static func axis(_ a: PolarWCS, _ b: PolarWCS) -> (point: CGPoint, angle: Double)? {
        struct R: Codable { var ok: Int; var x: Double; var y: Double; var angle: Double }
        guard let r = decode(as_polar_axis(a.json, b.json), R.self), r.ok != 0 else { return nil }
        return (CGPoint(x: r.x, y: r.y), r.angle)
    }

    static func error(_ w: PolarWCS, axis: CGPoint, time: Double, latitude: Double, longitude: Double, refraction: Bool) -> PolarErrorInfo? {
        let o: [String: Any] = ["time": time, "latitude": latitude, "longitude": longitude, "refraction": refraction ? 1 : 0]
        guard let e = decode(as_polar_error(w.json, Double(axis.x), Double(axis.y), json(o)), PolarErrorInfo.self), e.ok != 0 else { return nil }
        return e
    }

    static func stars(_ image: AstroImage, max: Int = 200) -> [DetectedStar] {
        struct R: Codable { var stars: [DetectedStar] }
        return decode(as_polar_stars(image.handle, Int32(max)), R.self)?.stars ?? []
    }

    static func poleStar(time: Double, latitude: Double, longitude: Double) -> PoleStarInfo? {
        decode(as_polar_pole_star(time, latitude, longitude), PoleStarInfo.self)
    }

    /// dec drift (″/min, + north) = kAlt · altitude error + kAz · azimuth error (′) + refraction
    static func driftCoefficients(hourAngle: Double, dec: Double, latitude: Double) -> (kAlt: Double, kAz: Double, refraction: Double) {
        var a = 0.0, z = 0.0, r = 0.0
        as_polar_drift_coefficients(hourAngle, dec, latitude, &a, &z, &r)
        return (a, z, r)
    }
}
