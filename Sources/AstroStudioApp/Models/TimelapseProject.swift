import CoreGraphics
import Foundation

// Time-lapse project: the frames of a folder, the processing recipe with keyframes, deflicker /
// exposure leveling, light trails and the video settings. Saved as JSON (.astrotl).
//
// Keyframes: each keyframe holds the parameters of every step of the recipe at that frame. The
// frames in between follow: numbers are interpolated (smooth = monotone cubic, linear, hold),
// choices keep the value of the keyframe before. Without keyframes the recipe is the same for all.
//
// Brightness (all in EV = log2 of the linear light), per frame i:
//   L   measured brightness of the developed photo (before the recipe; whole photo and 12 x 12 areas)
//   hg  Holy Grail: cancels the changes of shutter / aperture / ISO from the shooting data
//   E   exposure of the recipe at the frame (露出 of the keyframes)
//   A = L + hg + E          brightness before the corrections
//   S = smooth(L + hg) + E  smooth curve (deflicker window / passes)
//   df = k (S - A)          deflicker: the flicker is removed by `strength`
//   T   target: S, or with Auto Transition the brightness of the keyframes (S at the keyframes)
//       interpolated between them; 露出の変化を抑える pulls T towards a constant brightness
//   at = T - S              Auto Transition / leveling
//   vdf visual deflicker: the brightness of the finished frames (measured on the video preview,
//       after the recipe) smoothed again
//   offset = hg + at + df + vdf  is applied in linear light before the recipe; with areas
//   (分割) the flicker of each area is removed as well (a smooth exposure map).

struct TLStep: Identifiable, Codable, Hashable {
    var id = UUID()
    var componentId: String
    var enabled = true

    var key: String { id.uuidString }
}

struct TLKeyframe: Codable, Hashable {
    var frame: Int
    /// step id -> parameters
    var params: [String: [String: String]]
}

struct TLDevelop: Codable, Hashable {
    var debayer = "rcd"      // rcd / bilinear
    var wb = "camera"        // camera / none (color temperature in the recipe)
    var matrix = true        // camera color matrix
    var highlights = "clip"  // clip: blown highlights stay white / none
    var fast = true          // quick development when the video needs at most half of the photo
}

extension TLDevelop {
    init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        let d = TLDevelop()
        debayer = try c.decodeIfPresent(String.self, forKey: .debayer) ?? d.debayer
        wb = try c.decodeIfPresent(String.self, forKey: .wb) ?? d.wb
        matrix = try c.decodeIfPresent(Bool.self, forKey: .matrix) ?? d.matrix
        highlights = try c.decodeIfPresent(String.self, forKey: .highlights) ?? d.highlights
        fast = try c.decodeIfPresent(Bool.self, forKey: .fast) ?? d.fast
    }
}

struct TLDeflicker: Codable, Hashable {
    var enabled = true
    var holyGrail = true       // cancel the changes of shutter / aperture / ISO
    var window = 15            // frames averaged for the smooth brightness curve
    var passes = 2
    var strength = 100.0       // % of the flicker removed
    var leveling = 0.0         // % of the brightness change removed (100: the same brightness)
    var trim = 2.0             // % of the brightest pixels left out of the measurement
    var division = 1           // the photo divided into division x division areas (1, 2, 3, 4, 6, 12)
    var areaStrength = 100.0   // % of the flicker of the areas removed
    var autoTransition = false // brightness between the keyframes follows the keyframes
    var transitionStrength = 100.0
    var visual = false         // deflicker again on the finished frames (measured on the video preview)
    var visualStrength = 100.0
    // adjustments that measure the whole photo (カブリ補正（自動）, 霞の除去, automatic stretches …): their
    // measurements smoothed over the neighbouring photos (TLAdaptiveMeasures)
    var smoothAdjust = true
    var smoothWindow = 31      // photos
    /// measured before an export: every n-th photo (0: automatic, TLAdaptiveMeasures.interval); the photos
    /// between get the values on the line between their neighbours
    var measureEvery = 0

    static let divisions = [1, 2, 3, 4, 6, 12]
}

extension TLDeflicker {
    // older projects: settings that are not in the file keep their defaults
    init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        let d = TLDeflicker()
        enabled = try c.decodeIfPresent(Bool.self, forKey: .enabled) ?? d.enabled
        holyGrail = try c.decodeIfPresent(Bool.self, forKey: .holyGrail) ?? d.holyGrail
        window = try c.decodeIfPresent(Int.self, forKey: .window) ?? d.window
        passes = try c.decodeIfPresent(Int.self, forKey: .passes) ?? d.passes
        strength = try c.decodeIfPresent(Double.self, forKey: .strength) ?? d.strength
        leveling = try c.decodeIfPresent(Double.self, forKey: .leveling) ?? d.leveling
        trim = try c.decodeIfPresent(Double.self, forKey: .trim) ?? d.trim
        division = try c.decodeIfPresent(Int.self, forKey: .division) ?? d.division
        areaStrength = try c.decodeIfPresent(Double.self, forKey: .areaStrength) ?? d.areaStrength
        autoTransition = try c.decodeIfPresent(Bool.self, forKey: .autoTransition) ?? d.autoTransition
        transitionStrength = try c.decodeIfPresent(Double.self, forKey: .transitionStrength) ?? d.transitionStrength
        visual = try c.decodeIfPresent(Bool.self, forKey: .visual) ?? d.visual
        visualStrength = try c.decodeIfPresent(Double.self, forKey: .visualStrength) ?? d.visualStrength
        smoothAdjust = try c.decodeIfPresent(Bool.self, forKey: .smoothAdjust) ?? d.smoothAdjust
        smoothWindow = try c.decodeIfPresent(Int.self, forKey: .smoothWindow) ?? d.smoothWindow
        measureEvery = try c.decodeIfPresent(Int.self, forKey: .measureEvery) ?? d.measureEvery
    }
}

/// The corrections that are applied (Auto Transition / deflicker): computed when the 適用 button is
/// pressed and kept per photo. The photo preview, the video preview and the export use these;
/// changing the settings only changes the calculation until it is applied again.
struct TLApplied: Codable, Hashable {
    var transition: [String: Double] = [:]   // EV by file name
    var transitionDate: Date?
    var deflicker: [String: Double] = [:]
    var visual: [String: Double] = [:]
    var areas: [String: String] = [:]        // n x n EV (TLGrid.encode)
    var areaDivision = 1
    var deflickerDate: Date?
}

struct TLTrails: Codable, Hashable {
    var mode = "none"          // none / accumulate / window / decay
    var length = 30            // frames (window)
    var decay = 90.0           // % kept per frame (decay)
    var useMask = false
    var mask = ""              // mask.shape parameters (JSON, fractions of the video frame)
}

struct TLOutput: Codable, Hashable {
    var format = "h264"
    var resolution = "uhd"
    var aspect = "16:9"
    var customWidth = 3840
    var customHeight = 2160
    var fps = "30"
    var timing = "hold"        // hold / duration / speed
    var hold = 1               // video frames per photo
    var duration = 10.0        // seconds
    var speed = 300.0          // times faster than real time
    var interval = 0.0         // seconds between the photos (0: from the shooting time)
    var sampling = "blend"     // nearest / blend
    var startFrame = 1         // 1-based
    var endFrame = 0           // 0: the last
    var quality = 80.0         // % (H.264 / HEVC / JPEG)
    var bitrate = 0.0          // Mbit/s (0: from the quality)
    var crop: [String: String] = [:]   // geometry.crop parameters (fractions of the photo)
}

struct TLProject: Codable, Equatable {
    var version = 1
    var folder = ""
    var develop = TLDevelop()
    var steps: [TLStep] = []
    /// parameters while there are no keyframes (step id -> parameters)
    var base: [String: [String: String]] = [:]
    var keyframes: [TLKeyframe] = []
    var interpolation = "smooth"
    var deflicker = TLDeflicker()
    var trails = TLTrails()
    var output = TLOutput()
    /// measured brightness (log2, linear light) by file name
    var measured: [String: Double] = [:]
    /// brightness of the 12 x 12 areas (TLGrid) by file name
    var measuredGrid: [String: String] = [:]
    /// brightness of the finished frames without the corrections (log2, video preview) by file name
    var visual: [String: Double] = [:]
    /// Auto Transition / deflicker as applied
    var applied = TLApplied()
    /// the whole-photo measurements of the adjustments by file name (smoothed over the photos for the video)
    var adaptive: [String: TLAdaptive] = [:]
    /// the ground of a landscape: the ridge traced on the photo, [x, y] fractions of the photo (by x; fewer than
    /// 2: none). Star enhance and gradient removal leave the ground below it alone
    var ground: [[Double]] = []

    /// the ridge as render options of the core
    var groundOptions: [String: Any] {
        ground.count >= 2 ? ["ground": ground, "groundFeather": 0.004] : [:]
    }

    static func standard() -> TLProject {
        var p = TLProject()
        let ids = ["adjust.white_balance", "adjust.exposure", "tone.display", "adjust.tone", "tone.curves", "adjust.clarity",
                   "adjust.dehaze", "adjust.vibrance", "filter.sharpen"]
        for id in ids where ComponentCatalog.find(id) != nil {
            let s = TLStep(componentId: id)
            p.steps.append(s)
            switch id {
            case "adjust.clarity", "adjust.dehaze": p.base[s.key] = ["amount": "0"]
            case "filter.sharpen": p.base[s.key] = ["amount": "0.4", "radius": "1.2"]
            default: break
            }
        }
        return p
    }
}

extension TLProject {
    init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        let d = TLProject()
        version = try c.decodeIfPresent(Int.self, forKey: .version) ?? d.version
        folder = try c.decodeIfPresent(String.self, forKey: .folder) ?? d.folder
        develop = try c.decodeIfPresent(TLDevelop.self, forKey: .develop) ?? d.develop
        steps = try c.decodeIfPresent([TLStep].self, forKey: .steps) ?? d.steps
        base = try c.decodeIfPresent([String: [String: String]].self, forKey: .base) ?? d.base
        keyframes = try c.decodeIfPresent([TLKeyframe].self, forKey: .keyframes) ?? d.keyframes
        interpolation = try c.decodeIfPresent(String.self, forKey: .interpolation) ?? d.interpolation
        deflicker = try c.decodeIfPresent(TLDeflicker.self, forKey: .deflicker) ?? d.deflicker
        trails = try c.decodeIfPresent(TLTrails.self, forKey: .trails) ?? d.trails
        output = try c.decodeIfPresent(TLOutput.self, forKey: .output) ?? d.output
        measured = try c.decodeIfPresent([String: Double].self, forKey: .measured) ?? d.measured
        measuredGrid = try c.decodeIfPresent([String: String].self, forKey: .measuredGrid) ?? d.measuredGrid
        visual = try c.decodeIfPresent([String: Double].self, forKey: .visual) ?? d.visual
        applied = try c.decodeIfPresent(TLApplied.self, forKey: .applied) ?? d.applied
        adaptive = try c.decodeIfPresent([String: TLAdaptive].self, forKey: .adaptive) ?? d.adaptive
        ground = try c.decodeIfPresent([[Double]].self, forKey: .ground) ?? d.ground
    }

    /// the settings that change the look of the video (not the measurements), for "the preview is old"
    var lookSignature: String {
        var p = self
        p.measured = [:]
        p.measuredGrid = [:]
        p.visual = [:]
        p.adaptive = [:]
        p.applied = TLApplied()   // the offsets are part of the signature (TimelapseModel)
        p.folder = ""
        p.output.format = ""
        p.output.quality = 0
        p.output.bitrate = 0
        let enc = JSONEncoder()
        enc.outputFormatting = .sortedKeys
        return (try? enc.encode(p)).map { String(decoding: $0, as: UTF8.self) } ?? ""
    }
}

/// brightness of the 12 x 12 areas of a photo, stored compactly (log2 x 1000 as 16 bit, base64)
enum TLGrid {
    static let size = 12

    static func encode(_ v: [Double]) -> String {
        var q = v.map { Int16(clamping: Int(($0 * 1000).rounded())) }
        return Data(bytes: &q, count: q.count * 2).base64EncodedString()
    }

    static func decode(_ s: String) -> [Double]? { decode(s, count: size * size) }

    static func decode(_ s: String, count: Int) -> [Double]? {
        guard let d = Data(base64Encoded: s), d.count == count * 2 else { return nil }
        var q = [Int16](repeating: 0, count: count)
        _ = q.withUnsafeMutableBytes { d.copyBytes(to: $0) }
        return q.map { Double($0) / 1000 }
    }

    /// the 12 x 12 areas combined into n x n (log2 of the mean light)
    static func combine(_ fine: [Double], into n: Int) -> [Double] {
        guard n > 0, size % n == 0, fine.count == size * size else { return [] }
        let k = size / n
        var out = [Double](repeating: 0, count: n * n)
        for cy in 0..<n {
            for cx in 0..<n {
                var sum = 0.0
                for y in (cy * k)..<((cy + 1) * k) {
                    for x in (cx * k)..<((cx + 1) * k) { sum += exp2(fine[y * size + x]) }
                }
                out[cy * n + cx] = log2(max(1e-9, sum / Double(k * k)))
            }
        }
        return out
    }
}

/// One photo of the sequence (shooting data from the file)
struct TLFrame: Identifiable, Hashable {
    let id: Int
    let path: String
    var name: String { (path as NSString).lastPathComponent }
    var date: Date?
    var shutter: Double?
    var aperture: Double?
    var iso: Double?
    var width = 0
    var height = 0

    /// camera exposure in EV (larger = more light collected)
    var exposureEV: Double? {
        guard let t = shutter, t > 0 else { return nil }
        let n = (aperture ?? 0) > 0.05 ? aperture! : 1
        let s = (iso ?? 0) > 0 ? iso! : 100
        return log2(t * s / 100 / (n * n))
    }

    /// f-number ("—" for lenses without electronic contacts: f/0.0 in the file)
    var apertureText: String? {
        guard let a = aperture, a > 0.05 else { return nil }
        return String(format: "f/%.1f", a)
    }

    var shutterText: String {
        guard let t = shutter, t > 0 else { return "—" }
        return t >= 1 ? String(format: "%g s", t) : "1/\(Int((1 / t).rounded()))"
    }
}

// MARK: - parameters of a frame (keyframes)

enum TLInterpolation {
    /// value at x through the points (xs ascending)
    static func value(_ xs: [Double], _ ys: [Double], at x: Double, mode: String) -> Double {
        let n = min(xs.count, ys.count)
        guard n > 0 else { return 0 }
        if n == 1 || x <= xs[0] { return ys[0] }
        if x >= xs[n - 1] { return ys[n - 1] }
        var k = 0
        while k < n - 2 && x > xs[k + 1] { k += 1 }
        let h = max(1e-9, xs[k + 1] - xs[k])
        let t = (x - xs[k]) / h
        switch mode {
        case "hold": return ys[k]
        case "linear": return ys[k] + t * (ys[k + 1] - ys[k])
        default:
            // monotone cubic (Fritsch–Carlson): smooth, no overshoot between the keyframes
            var d = [Double](repeating: 0, count: n - 1)
            for i in 0..<(n - 1) { d[i] = (ys[i + 1] - ys[i]) / max(1e-9, xs[i + 1] - xs[i]) }
            var m = [Double](repeating: 0, count: n)
            m[0] = d[0]
            m[n - 1] = d[n - 2]
            if n > 2 {
                for i in 1..<(n - 1) { m[i] = d[i - 1] * d[i] <= 0 ? 0 : (d[i - 1] + d[i]) / 2 }
            }
            for i in 0..<(n - 1) {
                if d[i] == 0 {
                    m[i] = 0
                    m[i + 1] = 0
                } else {
                    let a = m[i] / d[i], b = m[i + 1] / d[i]
                    let s = a * a + b * b
                    if s > 9 {
                        let tau = 3 / s.squareRoot()
                        m[i] = tau * a * d[i]
                        m[i + 1] = tau * b * d[i]
                    }
                }
            }
            let t2 = t * t, t3 = t2 * t
            return (2 * t3 - 3 * t2 + 1) * ys[k] + (t3 - 2 * t2 + t) * h * m[k]
                + (-2 * t3 + 3 * t2) * ys[k + 1] + (t3 - t2) * h * m[k + 1]
        }
    }
}

extension TLProject {
    func step(_ key: String) -> TLStep? { steps.first { $0.key == key } }

    /// value of a parameter without keyframes
    func baseValue(_ step: TLStep, _ spec: ParamSpecInfo) -> String {
        base[step.key]?[spec.key] ?? spec.defaultValue
    }

    var sortedKeyframes: [TLKeyframe] { keyframes.sorted { $0.frame < $1.frame } }

    func keyframeIndex(at frame: Int) -> Int? { keyframes.firstIndex { $0.frame == frame } }

    /// parameters of every step at a frame (step id -> parameters)
    func params(at frame: Int) -> [String: [String: String]] {
        var out: [String: [String: String]] = [:]
        let keys = sortedKeyframes
        for s in steps {
            guard let d = ComponentCatalog.find(s.componentId) else { continue }
            var p: [String: String] = [:]
            for spec in d.params {
                let b = baseValue(s, spec)
                if keys.isEmpty {
                    p[spec.key] = b
                    continue
                }
                let values = keys.map { $0.params[s.key]?[spec.key] ?? b }
                let numeric = spec.type == .float || spec.type == .int
                let nums = values.compactMap { Double($0) }
                if spec.type == .curve && interpolation != "hold" && Set(values).count > 1 {
                    p[spec.key] = TLProject.interpolateCurves(values, at: Double(frame), frames: keys.map { Double($0.frame) },
                                                              mode: interpolation)
                } else if numeric && nums.count == values.count {
                    let x = TLInterpolation.value(keys.map { Double($0.frame) }, nums, at: Double(frame), mode: interpolation)
                    p[spec.key] = spec.type == .int ? String(Int(x.rounded())) : String(format: "%.6g", x)
                } else {
                    // choices / text: the keyframe before (or the first)
                    let before = keys.lastIndex { $0.frame <= frame } ?? 0
                    p[spec.key] = values[before]
                }
            }
            out[s.key] = p
        }
        return out
    }

    /// tone curves between keyframes: the curves are sampled and every sample follows the keyframes
    static func interpolateCurves(_ values: [String], at x: Double, frames: [Double], mode: String) -> String {
        let curves = values.map { CurveMath.parse($0) }
        let n = 24
        var pts: [CGPoint] = []
        for k in 0...n {
            let cx = CGFloat(k) / CGFloat(n)
            let ys = curves.map { Double(CurveMath.evaluate($0, cx)) }
            let y = TLInterpolation.value(frames, ys, at: x, mode: mode)
            pts.append(CGPoint(x: cx, y: CGFloat(min(1, max(0, y)))))
        }
        return CurveMath.format(pts)
    }

    /// exposure of the recipe at every frame (EV: 露出 of the enabled 露出・コントラスト steps)
    func recipeExposure(frames n: Int) -> [Double] {
        let exp = steps.filter { $0.enabled && $0.componentId == "adjust.exposure" }
        guard !exp.isEmpty, n > 0 else { return [Double](repeating: 0, count: max(0, n)) }
        let keys = sortedKeyframes
        let xs = keys.map { Double($0.frame) }
        var out = [Double](repeating: 0, count: n)
        for s in exp {
            let b = Double(base[s.key]?["exposure"] ?? "0") ?? 0
            if keys.isEmpty {
                for i in 0..<n { out[i] += b }
                continue
            }
            let ys = keys.map { Double($0.params[s.key]?["exposure"] ?? "") ?? b }
            for i in 0..<n { out[i] += TLInterpolation.value(xs, ys, at: Double(i), mode: interpolation) }
        }
        return out
    }

    /// the recipe of a frame for the core: [{"id": ..., "params": {...}}]
    /// (count: only the first ones, the input of the step after them)
    func stepsJSON(at frame: Int, count: Int? = nil) -> String {
        let p = params(at: frame)
        let list: [[String: Any]] = steps.prefix(count ?? steps.count).filter(\.enabled).map { s in
            // uid: the same step in every photo (its whole-photo measurements are smoothed over the photos)
            ["id": s.componentId, "uid": s.key, "params": p[s.key] ?? [:]]
        }
        // (sorted keys: the same text in every run, the signature of the measurements of the photo depends on it)
        guard let data = try? JSONSerialization.data(withJSONObject: list, options: [.sortedKeys]),
              let text = String(data: data, encoding: .utf8) else {
            return "[]"
        }
        return text
    }
}

// MARK: - deflicker / Auto Transition / exposure leveling

struct TLBrightness {
    /// L: measured brightness (EV), nil: not measured
    var measured: [Double?] = []
    /// hg: Holy Grail correction (EV) from the shooting data
    var holyGrail: [Double] = []
    /// E: exposure of the recipe (EV)
    var exposure: [Double] = []
    /// A: brightness before the corrections
    var scene: [Double?] = []
    /// S: the smooth curve (deflicker)
    var smooth: [Double?] = []
    /// T: the target (Auto Transition / leveling)
    var target: [Double?] = []
    /// at, df, vdf: the corrections (EV)
    var transition: [Double] = []
    var deflicker: [Double] = []
    var visual: [Double] = []
    /// offset = hg + at + df + vdf: applied before the recipe
    var offset: [Double] = []
    /// brightness after all the corrections
    var result: [Double?] = []
    /// brightness of the keyframes the transition goes through (frame, EV)
    var keyLevels: [(frame: Int, value: Double)] = []
    /// deflicker by areas: n x n EV per frame (empty: the whole photo only)
    var areaDivision = 1
    var areas: [[Double]] = []
    /// notes for the panel
    var notes: [String] = []

    func areaGrid(_ i: Int) -> [Double]? {
        guard areaDivision > 1, i < areas.count, areas[i].count == areaDivision * areaDivision else { return nil }
        return areas[i].allSatisfy({ $0 == 0 }) ? nil : areas[i]
    }

    static func smooth(_ v: [Double], window: Int, passes: Int) -> [Double] {
        guard v.count > 2, window > 1 else { return v }
        var cur = v
        let r = max(1, window / 2)
        for _ in 0..<max(1, passes) {
            // moving average; near the ends the window shrinks symmetrically (no lag at the ends)
            var prefix = [Double](repeating: 0, count: cur.count + 1)
            for i in 0..<cur.count { prefix[i + 1] = prefix[i] + cur[i] }
            var next = cur
            for i in 0..<cur.count {
                let k = min(r, i, cur.count - 1 - i)
                next[i] = (prefix[i + k + 1] - prefix[i - k]) / Double(2 * k + 1)
            }
            cur = next
        }
        return cur
    }

    /// values with the gaps (nil) filled from the neighbours
    static func filled(_ v: [Double?]) -> [Double]? {
        let known = v.indices.filter { v[$0] != nil }
        guard !known.isEmpty else { return nil }
        var out = [Double](repeating: 0, count: v.count)
        var k = 0
        for i in v.indices {
            if let x = v[i] { out[i] = x; continue }
            while k + 1 < known.count && known[k + 1] < i { k += 1 }
            let p = known[k] < i ? known[k] : nil
            let q = known.first { $0 > i }
            switch (p, q) {
            case let (p?, q?): out[i] = v[p]! + (v[q]! - v[p]!) * Double(i - p) / Double(q - p)
            case let (p?, nil): out[i] = v[p]!
            case let (nil, q?): out[i] = v[q]!
            default: break
            }
        }
        return out
    }

    struct Input {
        var frames: [TLFrame]
        var measured: [Double?]
        var grids: [[Double]?]        // 12 x 12 areas per frame
        var visual: [Double?]         // finished frames without the corrections
        var exposure: [Double]        // recipe exposure E per frame
        var keyframes: [Int]
        var interpolation: String
        var settings: TLDeflicker
    }

    static func compute(_ inp: Input) -> TLBrightness {
        let n = inp.frames.count
        let s = inp.settings
        var b = TLBrightness()
        b.measured = (0..<n).map { $0 < inp.measured.count ? inp.measured[$0] : nil }
        b.exposure = (0..<n).map { $0 < inp.exposure.count ? inp.exposure[$0] : 0 }
        var hg = [Double](repeating: 0, count: n)
        if s.holyGrail, let ref = inp.frames.lazy.compactMap(\.exposureEV).first {
            for i in 0..<n { if let e = inp.frames[i].exposureEV { hg[i] = -(e - ref) } }
        }
        b.holyGrail = hg
        b.transition = [Double](repeating: 0, count: n)
        b.deflicker = b.transition
        b.visual = b.transition
        b.scene = (0..<n).map { i in b.measured[i].map { $0 + hg[i] + b.exposure[i] } }
        b.smooth = [Double?](repeating: nil, count: n)
        b.target = b.smooth
        b.result = b.smooth
        b.offset = hg

        let known = b.measured.compactMap { $0 }.count
        guard known >= 2, let lc = filled((0..<n).map { i in b.measured[i].map { $0 + hg[i] } }) else {
            if known < 2 { b.notes.append(L("明るさを測定すると、デフリッカーと Auto Transition が使えます")) }
            return b
        }
        // S: the smooth curve
        let base = s.enabled ? smooth(lc, window: s.window, passes: s.passes) : lc
        let sm = (0..<n).map { base[$0] + b.exposure[$0] }
        let k = s.enabled ? min(1, max(0, s.strength / 100)) : 0
        // T: Auto Transition between the keyframes
        var target = sm
        let keys = inp.keyframes.filter { $0 >= 0 && $0 < n }.sorted()
        if s.autoTransition {
            if keys.isEmpty {
                b.notes.append(L("Auto Transition にはキーフレームが必要です"))
            } else {
                let xs = keys.map(Double.init), ys = keys.map { sm[$0] }
                b.keyLevels = keys.map { (frame: $0, value: sm[$0]) }
                let a = min(1, max(0, s.transitionStrength / 100))
                for i in 0..<n {
                    let t = TLInterpolation.value(xs, ys, at: Double(i), mode: inp.interpolation == "hold" ? "linear" : inp.interpolation)
                    target[i] = sm[i] + a * (t - sm[i])
                }
            }
        }
        // 露出の変化を抑える: towards a constant brightness
        let u = min(1, max(0, s.leveling / 100))
        if u > 0 {
            let median = target.sorted()[n / 2]
            for i in 0..<n { target[i] += u * (median - target[i]) }
        }
        for i in 0..<n {
            let a = lc[i] + b.exposure[i]
            b.smooth[i] = sm[i]
            b.target[i] = target[i]
            b.transition[i] = target[i] - sm[i]
            b.deflicker[i] = k * (sm[i] - a)
        }
        // visual deflicker: the finished frames (measured on the video preview) smoothed again
        if s.visual {
            let vis = (0..<n).map { i -> Double? in
                guard i < inp.visual.count, let v = inp.visual[i] else { return nil }
                return v + hg[i] + b.exposure[i] + b.transition[i] + b.deflicker[i]
            }
            if vis.compactMap({ $0 }).count >= 2, let vf = filled(vis) {
                let vs = smooth(vf, window: s.window, passes: s.passes)
                let kv = min(1, max(0, s.visualStrength / 100))
                for i in 0..<n where vis[i] != nil { b.visual[i] = kv * (vs[i] - vf[i]) }
            } else {
                b.notes.append(L("見た目のデフリッカーは、動画プレビューを作ると測定されます"))
            }
        }
        for i in 0..<n {
            b.offset[i] = hg[i] + b.transition[i] + b.deflicker[i] + b.visual[i]
            if let m = b.measured[i] { b.result[i] = m + b.offset[i] + b.exposure[i] }
        }
        // deflicker by areas: the flicker of each area that the whole-photo correction leaves
        let d = s.division
        if s.enabled, d > 1, TLGrid.size % d == 0 {
            let cells = d * d
            var series = [[Double?]](repeating: [Double?](repeating: nil, count: n), count: cells)
            var count = 0
            for i in 0..<n {
                guard i < inp.grids.count, let g = inp.grids[i] else { continue }
                let c = TLGrid.combine(g, into: d)
                guard c.count == cells else { continue }
                count += 1
                for j in 0..<cells { series[j][i] = c[j] + hg[i] }
            }
            if count >= 2 {
                let ka = min(1, max(0, s.areaStrength / 100))
                var areas = [[Double]](repeating: [Double](repeating: 0, count: cells), count: n)
                for j in 0..<cells {
                    guard let f = filled(series[j]) else { continue }
                    let sj = smooth(f, window: s.window, passes: s.passes)
                    for i in 0..<n where series[j][i] != nil {
                        // flicker of the area minus the flicker of the whole photo (already corrected)
                        let local = (sj[i] - f[i]) - (base[i] - lc[i])
                        areas[i][j] = max(-2, min(2, ka * local))
                    }
                }
                b.areaDivision = d
                b.areas = areas
            } else {
                b.notes.append(L("画面の分割には明るさの測定し直しが必要です（分割ごとの明るさがありません）"))
            }
        }
        return b
    }
}

extension TLBrightness {
    /// the corrections as applied (TLApplied) on top of the calculation `pending`
    static func applying(_ a: TLApplied, to pending: TLBrightness, frames: [TLFrame]) -> TLBrightness {
        var b = pending
        let n = frames.count
        b.transition = frames.map { a.transition[$0.name] ?? 0 }
        b.deflicker = frames.map { a.deflicker[$0.name] ?? 0 }
        b.visual = frames.map { a.visual[$0.name] ?? 0 }
        b.areaDivision = a.areaDivision
        let cells = a.areaDivision * a.areaDivision
        b.areas = a.areaDivision > 1 ? frames.map { f in
            a.areas[f.name].flatMap { TLGrid.decode($0, count: cells) } ?? [Double](repeating: 0, count: cells)
        } : []
        // (written out step by step: as one expression, older Swift compilers give up type-checking it)
        let holyGrail: [Double] = b.holyGrail, transition: [Double] = b.transition
        let deflicker: [Double] = b.deflicker, visual: [Double] = b.visual
        var offset = [Double](repeating: 0, count: n)
        for i in 0..<n {
            let hg: Double = i < holyGrail.count ? holyGrail[i] : 0
            var o: Double = hg + transition[i]
            o += deflicker[i]
            o += visual[i]
            offset[i] = o
        }
        b.offset = offset
        let measured: [Double?] = b.measured, exposure: [Double] = b.exposure
        var result = [Double?](repeating: nil, count: n)
        for i in 0..<min(n, measured.count) {
            guard let m = measured[i] else { continue }
            let ex: Double = i < exposure.count ? exposure[i] : 0
            result[i] = m + offset[i] + ex
        }
        b.result = result
        return b
    }

    /// the largest difference of two lists (EV)
    static func difference(_ x: [Double], _ y: [Double]) -> Double {
        var d = 0.0
        for i in 0..<max(x.count, y.count) {
            d = max(d, abs((i < x.count ? x[i] : 0) - (i < y.count ? y[i] : 0)))
        }
        return d
    }

    /// the deflicker of the calculation differs from the applied one
    static func deflickerDiffers(_ p: TLBrightness, _ e: TLBrightness) -> Bool {
        if difference(p.deflicker, e.deflicker) > 0.01 || difference(p.visual, e.visual) > 0.01 { return true }
        let pa = p.areas.isEmpty ? 1 : p.areaDivision, ea = e.areas.isEmpty ? 1 : e.areaDivision
        if pa != ea { return p.areas.contains { $0.contains { abs($0) > 0.01 } } || e.areas.contains { $0.contains { abs($0) > 0.01 } } }
        for i in 0..<min(p.areas.count, e.areas.count) where difference(p.areas[i], e.areas[i]) > 0.01 { return true }
        return false
    }
}

// MARK: - video size and timing

enum TLVideo {
    static let resolutions: [(id: String, label: String, long: Int)] = [
        ("hd", L("HD 720p（1280）"), 1280), ("fhd", L("フルHD 1080p（1920）"), 1920), ("2k", L("2K DCI（2048）"), 2048),
        ("uhd", L("4K UHD（3840）"), 3840), ("dci4k", L("4K DCI（4096）"), 4096), ("5k", L("5K（5120）"), 5120),
        ("6k", L("6K（6144）"), 6144), ("8kuhd", L("8K UHD（7680）"), 7680), ("8kdci", L("8K DCI（8192）"), 8192),
        ("original", L("元の画素数（切り抜いた範囲）"), 0), ("custom", L("サイズを指定"), 0),
    ]

    static let aspects: [(id: String, label: String)] = [
        ("16:9", L("16:9（テレビ・YouTube）")), ("256:135", L("17:9（DCI 1.90:1）")), ("1.85:1", L("1.85:1（ビスタ）")),
        ("2:1", "2:1"), ("64:27", L("21:9（2.37:1）")), ("2.39:1", L("2.39:1（シネマスコープ）")), ("3:2", L("3:2（写真）")),
        ("4:3", "4:3"), ("5:4", "5:4"), ("1:1", L("1:1（正方形）")), ("4:5", L("4:5（縦）")), ("9:16", L("9:16（縦・スマートフォン）")),
        ("original", L("写真と同じ")),
    ]

    static let frameRates: [(id: String, label: String, scale: Int32, duration: Int64)] = [
        ("23.976", "23.976", 24000, 1001), ("24", "24", 24000, 1000), ("25", "25", 25000, 1000),
        ("29.97", "29.97", 30000, 1001), ("30", "30", 30000, 1000), ("48", "48", 48000, 1000),
        ("50", "50", 50000, 1000), ("59.94", "59.94", 60000, 1001), ("60", "60", 60000, 1000),
        ("100", "100", 100000, 1000), ("119.88", "119.88", 120000, 1001), ("120", "120", 120000, 1000),
    ]

    static let formats: [(id: String, label: String, ext: String, video: Bool)] = [
        ("h264", L("MP4（H.264）"), "mp4", true), ("hevc", L("MP4（HEVC / H.265）"), "mp4", true),
        ("hevcmov", L("MOV（HEVC / H.265）"), "mov", true),
        ("hevc10", L("MP4（HEVC 10 bit）"), "mp4", true), ("hevc10mov", L("MOV（HEVC 10 bit）"), "mov", true),
        ("prores422", L("MOV（ProRes 422・10 bit）"), "mov", true),
        ("prores422hq", L("MOV（ProRes 422 HQ・10 bit）"), "mov", true), ("prores4444", L("MOV（ProRes 4444・12 bit）"), "mov", true),
        ("tiff16", L("連番 TIFF（16 bit）"), "tif", false), ("png", L("連番 PNG（8 bit）"), "png", false),
        ("jpeg", L("連番 JPEG"), "jpg", false),
    ]

    static func ratio(_ aspect: String) -> Double? {
        let parts = aspect.split(separator: ":").compactMap { Double($0) }
        return parts.count == 2 && parts[1] > 0 ? parts[0] / parts[1] : nil
    }

    static func even(_ v: Double) -> Int { max(2, Int((v / 2).rounded()) * 2) }

    /// pixels of the video. photo: size of the photos; cropSize: the part of the photo used (pixels)
    static func size(_ o: TLOutput, photo: CGSize, cropSize: CGSize) -> CGSize {
        if o.resolution == "custom" {
            return CGSize(width: even(Double(max(16, o.customWidth))), height: even(Double(max(16, o.customHeight))))
        }
        let r = o.aspect == "original" ? (photo.height > 0 ? Double(photo.width / photo.height) : 1.5) : (ratio(o.aspect) ?? 16.0 / 9)
        if o.resolution == "original" {
            let w = max(16, Double(cropSize.width))
            return CGSize(width: even(w), height: even(w / r))
        }
        let long = Double(resolutions.first { $0.id == o.resolution }?.long ?? 3840)
        return r >= 1 ? CGSize(width: even(long), height: even(long / r)) : CGSize(width: even(long * r), height: even(long))
    }

    static func rate(_ o: TLOutput) -> (fps: Double, scale: Int32, duration: Int64) {
        let f = frameRates.first { $0.id == o.fps } ?? frameRates[4]
        return (Double(f.scale) / Double(f.duration), f.scale, f.duration)
    }
}

/// which photos make each video frame
struct TLTiming {
    let photos: [Int]           // photo indexes used (in order)
    let videoFrames: Int
    let fps: Double
    let sampling: String

    init(output o: TLOutput, frames: [TLFrame]) {
        let n = frames.count
        let a = min(max(0, o.startFrame - 1), max(0, n - 1))
        let b = o.endFrame > 0 ? min(n - 1, o.endFrame - 1) : n - 1
        let list: [Int] = n == 0 || b < a ? [] : Array(a...b)
        let rate = TLVideo.rate(o).fps
        let count = list.count
        var v = 0
        switch o.timing {
        case "duration":
            v = count == 0 ? 0 : max(1, Int((o.duration * rate).rounded()))
        case "speed":
            let real = Double(count) * TLTiming.interval(o, frames: frames, photos: list)
            v = count == 0 ? 0 : max(1, Int((real / max(0.001, o.speed) * rate).rounded()))
        default:
            v = count * max(1, o.hold)
        }
        photos = list
        fps = rate
        sampling = o.sampling
        videoFrames = v
    }

    /// seconds between the photos: the setting, or the median of the shooting times
    static func interval(_ o: TLOutput, frames: [TLFrame], photos: [Int]) -> Double {
        if o.interval > 0 { return o.interval }
        var d: [Double] = []
        for k in 1..<max(1, photos.count) {
            if let t0 = frames[photos[k - 1]].date, let t1 = frames[photos[k]].date {
                let s = t1.timeIntervalSince(t0)
                if s > 0 { d.append(s) }
            }
        }
        guard !d.isEmpty else { return 1 }
        return d.sorted()[d.count / 2]
    }

    var seconds: Double { Double(videoFrames) / max(1, fps) }

    /// photos (indexes into the sequence) and blend weight of the second for a video frame
    func source(_ v: Int) -> (a: Int, b: Int, t: Double) {
        let count = photos.count
        guard count > 0, videoFrames > 0 else { return (0, 0, 0) }
        let p = Double(v) * Double(count) / Double(videoFrames)
        let i = min(count - 1, Int(p.rounded(.down)))
        // slowed down (several video frames per photo): cross-fade to the next photo
        if sampling == "blend", videoFrames > count, i + 1 < count {
            let t = p - Double(i)
            if t > 1e-6 { return (photos[i], photos[i + 1], t) }
        }
        return (photos[i], photos[i], 0)
    }
}
