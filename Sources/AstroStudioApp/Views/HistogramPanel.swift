import SwiftUI

/// Histogram of the image shown in the preview (bottom of the middle column).
///  - R / G / B / 輝度 can be switched on and off
///  - 対数: logarithmic count axis (faint parts of the histogram become visible)
///  - ピーク: the most frequent value of each channel (usually the sky background)
///  - hover: value and counts under the mouse
struct HistogramPanel: View {
    @EnvironmentObject var model: StudioModel

    var body: some View {
        HistogramView(histogram: model.previewHistogram, title: model.previewSource?.title ?? "")
    }
}

/// Histogram drawing with channel switches, logarithmic scale, peaks and a hover readout
struct HistogramView: View {
    let histogram: HistogramData?
    var title: String = ""
    var height: CGFloat = 140
    /// small, below the main one (the mask's part): its title only, the channel switches of the main one
    var compact = false
    /// iPhone, below the picture: the channel switches and the chart only (the peaks are written in the chart)
    var bare = false
    /// given: the heading puts the histogram away and brings it back (only the heading while away)
    var shown: Binding<Bool>? = nil
    @AppStorage("AstroStudio.hist.r") private var showR = true
    @AppStorage("AstroStudio.hist.g") private var showG = true
    @AppStorage("AstroStudio.hist.b") private var showB = true
    @AppStorage("AstroStudio.hist.l") private var showL = true
    @AppStorage("AstroStudio.hist.log") private var logScale = false
    @AppStorage("AstroStudio.hist.peak") private var showPeaks = true
    @State private var hoverX: CGFloat?

    private static let colors: [Color] = [Color(red: 0.95, green: 0.25, blue: 0.25), Color(red: 0.2, green: 0.8, blue: 0.3),
                                          Color(red: 0.3, green: 0.5, blue: 1.0), Color.primary]
    private static let names = ["R", "G", "B", L("輝度")]

    var body: some View {
        VStack(alignment: .leading, spacing: compact ? 3 : 6) {
            if bare {
                toggles.scrollsSidewaysOnPhone()
            } else if compact {
                HStack(spacing: 4) {
                    Image(systemName: "theatermasks.fill").foregroundStyle(.red.opacity(0.85))
                    Text(title).font(.caption.weight(.semibold)).lineLimit(1)
                    Spacer()
                }
            } else {
                HStack(spacing: 6) {
                    if let shown {
                        Image(systemName: shown.wrappedValue ? "chevron.down" : "chevron.right")
                            .font(.caption.weight(.semibold))
                            .foregroundStyle(.secondary)
                            .frame(width: 12)
                    }
                    Image(systemName: "chart.bar.xaxis").foregroundStyle(Color.accentColor)
                    Text(L("ヒストグラム")).font(.headline)
                    Text(title).font(.caption).foregroundStyle(.secondary).lineLimit(1)
                    Spacer()
                }
                .contentShape(Rectangle())
                .onTapGesture {
                    guard let shown else { return }
                    withAnimation(.easeInOut(duration: 0.18)) { shown.wrappedValue.toggle() }
                }
                .help(shown.map { $0.wrappedValue ? L("ヒストグラムを隠す") : L("ヒストグラムを表示") } ?? "")
                if isShown { toggles }
            }
            if isShown {
                chart
                if !bare {
                    readout
                        .font(compact ? .caption2.monospacedDigit() : .caption.monospacedDigit())
                        .lineLimit(compact ? 1 : 2)
                        .frame(maxWidth: .infinity, alignment: .leading)
                }
            }
        }
        .padding(bare ? EdgeInsets(top: 0, leading: 10, bottom: 6, trailing: 10)
                 : compact ? EdgeInsets(top: 0, leading: 10, bottom: 8, trailing: 10) : EdgeInsets(top: 10, leading: 10, bottom: 10, trailing: 10))
    }

    private var isShown: Bool { shown?.wrappedValue ?? true }

    private var toggles: some View {
            HStack(spacing: 10) {
                channelToggle("R", $showR, 0)
                channelToggle("G", $showG, 1)
                channelToggle("B", $showB, 2)
                channelToggle(L("輝度"), $showL, 3)
                Divider().frame(height: 14)
                Toggle(L("対数"), isOn: $logScale).checkboxToggleStyle()
                    .help(L("縦軸（画素数）を対数で表示します。少ない画素数の部分も見えます"))
                Toggle(L("ピーク"), isOn: $showPeaks).checkboxToggleStyle()
                    .help(L("最も多い明るさ（ふつうは空の背景）を表示します"))
            }
            .font(.caption)
            .disabled(histogram == nil)
    }

    private var chart: some View {
            ZStack(alignment: .topLeading) {
                RoundedRectangle(cornerRadius: 6).fill(Color.black.opacity(0.82))
                if let hist = histogram {
                    Canvas { ctx, size in draw(&ctx, size, hist) }
                        .padding(.horizontal, 6)
                        .padding(.vertical, 6)
                } else {
                    Text(L("画像がありません")).font(.caption).foregroundStyle(.secondary)
                        .frame(maxWidth: .infinity, maxHeight: .infinity)
                }
            }
            .frame(height: height)
            .overlay(RoundedRectangle(cornerRadius: 6).stroke(Color.accentColor.opacity(0.35), lineWidth: 1))
            .background(GeometryReader { g in
                Color.clear
                    .onAppear { panelWidthEstimate = g.size.width }
                    .onChange(of: g.size.width) { panelWidthEstimate = $0 }
            })
            .onContinuousHover { phase in
                switch phase {
                case .active(let p): hoverX = p.x
                case .ended: hoverX = nil
                }
            }
    }

    private func channelToggle(_ title: String, _ on: Binding<Bool>, _ c: Int) -> some View {
        Toggle(isOn: on) {
            Text(title).foregroundColor(c < 3 ? Self.colors[c] : .primary).fontWeight(.semibold)
        }
        .checkboxToggleStyle()
        .disabled(c < 3 && !(histogram?.isColor ?? true))
    }

    /// channels to draw (mono images: luminance only)
    private func enabled(_ hist: HistogramData) -> [Int] {
        var list: [Int] = []
        if hist.isColor {
            if showR { list.append(0) }
            if showG { list.append(1) }
            if showB { list.append(2) }
        }
        if showL || !hist.isColor { list.append(3) }
        return list
    }

    private func draw(_ ctx: inout GraphicsContext, _ size: CGSize, _ hist: HistogramData) {
        // grid: 0, 1/4, 1/2, 3/4, 1
        for k in 0...4 {
            let x = size.width * CGFloat(k) / 4
            var p = Path()
            p.move(to: CGPoint(x: x, y: 0))
            p.addLine(to: CGPoint(x: x, y: size.height))
            ctx.stroke(p, with: .color(.white.opacity(0.12)), lineWidth: 1)
        }
        let channels = enabled(hist)
        guard !channels.isEmpty, hist.bins > 2 else { return }
        // scale: tallest bin, without the end bins where clipped values pile up
        var top: UInt32 = 1
        for c in channels { let h = hist.channel(c); for k in 1..<(h.count - 1) { top = max(top, h[k]) } }
        let logTop = log1p(Double(top))
        func y(_ count: UInt32) -> CGFloat {
            let f = logScale ? log1p(Double(count)) / logTop : Double(count) / Double(top)
            return size.height * (1 - CGFloat(min(1, f)))
        }
        let n = hist.bins
        for c in channels {
            let h = hist.channel(c)
            var area = Path()
            area.move(to: CGPoint(x: 0, y: size.height))
            var line = Path()
            for k in 0..<n {
                let p = CGPoint(x: size.width * CGFloat(k) / CGFloat(n - 1), y: y(h[k]))
                area.addLine(to: p)
                if k == 0 { line.move(to: p) } else { line.addLine(to: p) }
            }
            area.addLine(to: CGPoint(x: size.width, y: size.height))
            area.closeSubpath()
            let color = c == 3 ? Color.white : Self.colors[c]
            ctx.fill(area, with: .color(color.opacity(c == 3 ? 0.14 : 0.22)))
            ctx.stroke(line, with: .color(color.opacity(0.95)), lineWidth: c == 3 ? 1.4 : 1.1)
        }
        if showPeaks {
            for (i, c) in channels.enumerated() {
                guard let pk = hist.peak(c) else { continue }
                let x = size.width * CGFloat(pk.value)
                var p = Path()
                p.move(to: CGPoint(x: x, y: 0))
                p.addLine(to: CGPoint(x: x, y: size.height))
                let color = c == 3 ? Color.white : Self.colors[c]
                ctx.stroke(p, with: .color(color.opacity(0.8)), style: StrokeStyle(lineWidth: 1, dash: [3, 3]))
                let label = Text("\(Self.names[c]) \(String(format: "%.3f", pk.value))")
                    .font(.system(size: 9, weight: .semibold)).foregroundColor(color)
                let right = x > size.width * 0.75
                ctx.draw(label, at: CGPoint(x: right ? x - 3 : x + 3, y: 6 + CGFloat(i) * 11),
                         anchor: right ? .topTrailing : .topLeading)
            }
        }
        if let hx = hoverX {
            let x = min(size.width, max(0, hx - 6))
            var p = Path()
            p.move(to: CGPoint(x: x, y: 0))
            p.addLine(to: CGPoint(x: x, y: size.height))
            ctx.stroke(p, with: .color(.yellow.opacity(0.7)), lineWidth: 1)
        }
    }

    @ViewBuilder
    private var readout: some View {
        if let hist = histogram {
            let channels = enabled(hist)
            if let hx = hoverX {
                // value and counts under the mouse (the canvas is inset by 6 points)
                let width = max(1, panelWidthEstimate - 12)
                let v = Double(min(1, max(0, (hx - 6) / width)))
                let k = Int((v * Double(hist.bins - 1)).rounded())
                Text(L("値 %@（%@ ADU）  ", String(format: "%.4f", v), Int(v * 65535)) +
                     channels.map { "\(Self.names[$0]) \(hist.channel($0)[k])" }.joined(separator: "  "))
            } else if showPeaks {
                Text(L("ピーク  ") + channels.compactMap { c in
                    hist.peak(c).map { L("%@ %@（%@）", Self.names[c], String(format: "%.4f", $0.value), Int($0.value * 65535)) }
                }.joined(separator: "  "))
            } else {
                Text(L("横軸 0〜1（16bit換算 0〜65535 ADU）")).foregroundStyle(.secondary)
            }
        } else {
            Text(" ")
        }
    }

    /// width of the histogram area (for the hover readout), measured with a geometry reader
    @State private var panelWidthEstimate: CGFloat = 300
}
