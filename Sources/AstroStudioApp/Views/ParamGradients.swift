import SwiftUI

/// Colored slider tracks: the track shows what the parameter does (color temperature from blue to
/// yellow, tint from green to magenta, saturation from gray to vivid, exposure from dark to light …).
enum ParamGradients {
    static func gradient(componentId: String?, key: String, spec: ParamSpecInfo) -> Gradient? {
        guard let id = componentId else { return nil }
        switch (id, key) {
        case ("adjust.white_balance", "temperature"):
            return temperature(spec)
        case ("adjust.white_balance", "tint"):
            return tint(spec)
        case ("adjust.vibrance", "saturation"), ("color.hue", "saturation"), ("color.lab", "chroma"):
            return saturation(vibrance: false)
        case ("adjust.vibrance", "vibrance"):
            return saturation(vibrance: true)
        case ("adjust.exposure", "exposure"), ("adjust.tone", "whites"), ("adjust.tone", "highlights"),
             ("adjust.tone", "shadows"), ("adjust.tone", "blacks"), ("color.hue", "lightness"):
            return dark2light
        case ("adjust.exposure", "contrast"), ("adjust.clarity", "amount"), ("color.lab", "lightness"):
            return Gradient(colors: [Color(white: 0.55), Color(white: 0.6), Color(white: 0.1), Color(white: 0.95)])
        case ("adjust.dehaze", "amount"):
            return Gradient(colors: [Color(white: 0.88), Color(red: 0.62, green: 0.68, blue: 0.78),
                                     Color(red: 0.12, green: 0.24, blue: 0.5)])
        case ("adjust.lens", "vignetting"):
            return dark2light
        case ("adjust.chromatic", "red"):
            return Gradient(colors: [.cyan, Color(white: 0.85), .red])
        case ("adjust.chromatic", "blue"):
            return Gradient(colors: [.yellow, Color(white: 0.85), .blue])
        case ("adjust.chromatic", "purple"):
            return Gradient(colors: [Color(white: 0.85), Color(red: 0.6, green: 0.2, blue: 0.85)])
        case ("adjust.chromatic", "green"):
            return Gradient(colors: [Color(white: 0.85), Color(red: 0.2, green: 0.75, blue: 0.3)])
        case ("color.hue", "hue"):
            return Gradient(colors: stride(from: 0.0, through: 1.0, by: 1.0 / 12).map { Color(hue: $0, saturation: 0.85, brightness: 0.95) })
        case ("color.lab", "red"): return gray2(.red)
        case ("color.lab", "yellow"): return gray2(.yellow)
        case ("color.lab", "green"): return gray2(.green)
        case ("color.lab", "cyan"): return gray2(.cyan)
        case ("color.lab", "blue"): return gray2(.blue)
        case ("color.lab", "magenta"): return gray2(Color(red: 1, green: 0, blue: 1))
        default:
            return nil
        }
    }

    static let dark2light = Gradient(colors: [Color(white: 0.05), Color(white: 0.5), Color(white: 0.97)])

    static func gray2(_ c: Color) -> Gradient { Gradient(colors: [Color(white: 0.6), c]) }

    static func saturation(vibrance: Bool) -> Gradient {
        var stops: [Gradient.Stop] = [.init(color: Color(white: 0.55), location: 0)]
        let hues: [Double] = [0, 0.08, 0.16, 0.33, 0.5, 0.62, 0.8, 0.95]
        for (i, h) in hues.enumerated() {
            let t = 0.5 + 0.5 * Double(i) / Double(hues.count - 1)
            stops.append(.init(color: Color(hue: h, saturation: vibrance ? 0.25 + 0.5 * (t - 0.5) * 2 : 0.35 + 0.6 * (t - 0.5) * 2,
                                            brightness: 0.92), location: t))
        }
        return Gradient(stops: stops)
    }

    // ---- color temperature: the color a gray subject takes with each setting

    /// linear sRGB of a black body (same formula as the core: Kim et al.)
    static func blackBody(_ kelvin: Double) -> (Double, Double, Double) {
        let T = min(25000, max(1667, kelvin))
        let t = 1e3 / T, t2 = t * t, t3 = t2 * t
        let x = T <= 4000 ? -0.2661239 * t3 - 0.2343589 * t2 + 0.8776956 * t + 0.179910
                          : -3.0258469 * t3 + 2.1070379 * t2 + 0.2226347 * t + 0.240390
        let x2 = x * x, x3 = x2 * x
        let y: Double
        if T <= 2222 { y = -1.1063814 * x3 - 1.34811020 * x2 + 2.18555832 * x - 0.20219683 }
        else if T <= 4000 { y = -0.9549476 * x3 - 1.37418593 * x2 + 2.09137015 * x - 0.16748867 }
        else { y = 3.0817580 * x3 - 5.87338670 * x2 + 3.75112997 * x - 0.37001483 }
        let X = x / y, Z = (1 - x - y) / y
        return (3.2404542 * X - 1.5371385 - 0.4985314 * Z, -0.9692660 * X + 1.8760108 + 0.0415560 * Z,
                0.0556434 * X - 0.2040259 + 1.0572252 * Z)
    }

    /// display color of mid gray after the correction (gains normalized like the core)
    static func correctedGray(_ g: (Double, Double, Double)) -> Color {
        let L = 0.2126 * g.0 + 0.7152 * g.1 + 0.0722 * g.2
        var r = 0.42 * g.0 / L, gg = 0.42 * g.1 / L, b = 0.42 * g.2 / L
        let m = max(r, gg, b)
        if m > 1 { r /= m; gg /= m; b /= m }
        func enc(_ v: Double) -> Double {
            let c = max(0, v)
            return c <= 0.0031308 ? 12.92 * c : 1.055 * pow(c, 1 / 2.4) - 0.055
        }
        return Color(.sRGB, red: enc(r), green: enc(gg), blue: enc(b))
    }

    static func temperature(_ spec: ParamSpecInfo) -> Gradient {
        let lo = spec.minValue, hi = spec.maxValue
        let ref = blackBody(6500)
        var stops: [Gradient.Stop] = []
        for i in 0...16 {
            let T = lo + (hi - lo) * Double(i) / 16
            let c = blackBody(T)
            let gains = (ref.0 / max(1e-6, c.0), ref.1 / max(1e-6, c.1), ref.2 / max(1e-6, c.2))
            stops.append(.init(color: correctedGray(gains), location: Double(i) / 16))
        }
        return Gradient(stops: stops)
    }

    static func tint(_ spec: ParamSpecInfo) -> Gradient {
        var stops: [Gradient.Stop] = []
        for i in 0...8 {
            let v = spec.minValue + (spec.maxValue - spec.minValue) * Double(i) / 8
            stops.append(.init(color: correctedGray((1, exp(-v / 100 * 0.3), 1)), location: Double(i) / 8))
        }
        return Gradient(stops: stops)
    }

    /// slider step for a range (temperature 10 K, ±100 → 1, ±5 EV → 0.01)
    static func step(for span: Double) -> Double {
        guard span > 0 else { return 0.001 }
        let e = floor(log10(span))
        return pow(10, span >= 1000 ? e - 3 : (span >= 100 ? e - 2 : e - 3))
    }
}

/// Slider with a colored track. Double-click returns to the default value.
struct GradientSlider: View {
    @Binding var value: Double
    let range: ClosedRange<Double>
    let gradient: Gradient
    let defaultValue: Double

    private let thumb: CGFloat = 14

    #if os(iOS)
    var body: some View {
        TouchSlider(value: $value, range: range, gradient: gradient, defaultValue: defaultValue)
    }
    #else
    var body: some View {
        GeometryReader { geo in
            let w = max(1, geo.size.width - thumb)
            let span = max(1e-12, range.upperBound - range.lowerBound)
            let t = CGFloat(min(1, max(0, (value - range.lowerBound) / span)))
            let d = CGFloat(min(1, max(0, (defaultValue - range.lowerBound) / span)))
            ZStack(alignment: .leading) {
                Capsule()
                    .fill(LinearGradient(gradient: gradient, startPoint: .leading, endPoint: .trailing))
                    .frame(height: 7)
                    .overlay(Capsule().stroke(Color.primary.opacity(0.25), lineWidth: 0.5))
                    .padding(.horizontal, thumb / 2 - 3)
                // default value mark
                Rectangle()
                    .fill(Color.primary.opacity(0.45))
                    .frame(width: 1, height: 11)
                    .offset(x: thumb / 2 + d * w - 0.5)
                Circle()
                    .fill(Color.white)
                    .frame(width: thumb, height: thumb)
                    .overlay(Circle().stroke(Color.black.opacity(0.35), lineWidth: 0.5))
                    .shadow(color: .black.opacity(0.3), radius: 1, y: 0.5)
                    .offset(x: t * w)
            }
            .frame(width: geo.size.width, height: geo.size.height)
            .contentShape(Rectangle())
            .gesture(DragGesture(minimumDistance: 0).onChanged { g in
                let tt = min(1, max(0, (g.location.x - thumb / 2) / w))
                let raw = range.lowerBound + Double(tt) * span
                let st = ParamGradients.step(for: span)
                value = min(range.upperBound, max(range.lowerBound, (raw / st).rounded() * st))
            })
            .simultaneousGesture(TapGesture(count: 2).onEnded { value = defaultValue })
        }
        .frame(height: 20)
        .help(L("ダブルクリックで初期値に戻ります"))
    }
    #endif
}
