import SwiftUI

/// 極軸合わせ: the camera's live picture with the solution drawn on it, and the methods
struct PolarAlignView: View {
    @EnvironmentObject var pm: PolarAlignModel
    /// iPhone (and iPad upright): the column shown
    @AppStorage("AstroStudio.polar.part") private var part = 0

    var body: some View {
        VStack(spacing: 0) {
            ToolColumns(split: "polar", left: ToolPart(title: L("カメラ"), minWidth: 280, idealWidth: 300, maxWidth: 380, pad: 300),
                        center: ToolPart(title: L("画像"), minWidth: 520),
                        right: ToolPart(title: L("合わせ方"), minWidth: 340, idealWidth: 380, maxWidth: 500, pad: 350),
                        part: $part) {
                PolarSidebar(link: pm.link)
            } centerView: {
                VStack(spacing: 0) {
                    PolarImageBar()
                    Divider()
                    PolarImageArea(link: pm.link)
                }
            } rightView: {
                PolarMethodPanel(link: pm.link)
            }
            .smallPreview {
                PolarImageArea(link: pm.link)
            } controls: {
                PolarZoomPicker()
            }
            Divider()
            PolarStatusBar(link: pm.link)
        }
        // iPhone: the picture once the camera takes pictures; the screen stays on meanwhile
        .onReceive(pm.link.$looping) { on in
            #if os(iOS)
            let inSight = SmallPreview.isShown("polar")
            #else
            let inSight = false
            #endif
            if on && part == 0 && !inSight { part = 1 }
            KeepAwake.set("polar", on)
        }
        .onAppear { pm.runClock(true) }
        .onDisappear { pm.runClock(false) }
    }
}

// MARK: - the camera and the settings

private struct PolarSidebar: View {
    @EnvironmentObject var pm: PolarAlignModel
    @ObservedObject var link: CameraLink
    @AppStorage("AstroStudio.polar.showSimulator") private var showSimulator = true
    @State private var exposureText = ""
    @State private var fovText = ""

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 14) {
                SitePicker()
                DottedLine()
                camera
                if link.camera != nil {
                    DottedLine()
                    settings
                }
                DottedLine()
                solving
            }
            .padding(14)
        }
        .keepsScroll("polar")
        .onAppear {
            if link.list.cameras.isEmpty { link.refresh() }
            fovText = pm.fov > 0 ? String(format: "%.2f", pm.fov) : ""
        }
    }

    private var camera: some View {
        VStack(alignment: .leading, spacing: 6) {
            HStack {
                Label(L("カメラ"), systemImage: "camera.viewfinder").font(.headline)
                Spacer()
                if link.listing || link.connecting { ProgressView().controlSize(.small) }
                Button { link.refresh() } label: { Image(systemName: "arrow.clockwise") }
                    .buttonStyle(.borderless)
                    .disabled(link.listing || link.camera != nil)
                    .help(L("つながっているカメラを探し直す（INDI・Alpaca・SDK の設定はライブスタックの画面で）"))
            }
            Picker("", selection: $link.cameraID) {
                if link.list.cameras.isEmpty { Text(link.listing ? L("探しています…") : L("見つかりません")).tag("") }
                ForEach(link.list.cameras) { c in Text(c.name + "  ·  " + CameraText.driver(c.driver)).tag(c.id) }
            }
            .labelsHidden()
            .disabled(link.camera != nil)
            if let c = link.selected {
                Text(CameraText.describe(c)).font(.caption).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
            }
            HStack {
                if link.camera == nil {
                    Button {
                        link.connect { link.start() }
                    } label: { Label(L("接続して写す"), systemImage: "play.fill").frame(maxWidth: .infinity) }
                        .buttonStyle(.borderedProminent)
                        .disabled(link.selected == nil || link.connecting)
                } else {
                    if link.looping {
                        Button { link.stop() } label: { Label(L("止める"), systemImage: "pause.fill").frame(maxWidth: .infinity) }
                    } else {
                        Button { link.start() } label: { Label(L("写す"), systemImage: "play.fill").frame(maxWidth: .infinity) }
                            .buttonStyle(.borderedProminent)
                    }
                    Button(L("切断")) { link.disconnect() }
                }
            }
            Text(L("極軸望遠鏡の代わりのカメラ（ZWO・QHY の極軸カメラ、ガイドカメラ＋短い焦点のレンズ）。画角 3〜20° くらいが合わせやすいです"))
                .font(.caption2).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
        }
    }

    private var settings: some View {
        VStack(alignment: .leading, spacing: 8) {
            HStack {
                Text(L("露出時間")).frame(width: 76, alignment: .leading)
                TextField(L("秒"), text: $exposureText)
                    .textFieldStyle(.roundedBorder)
                    .frame(width: 70)
                    .onSubmit {
                        if let v = Double(exposureText), v > 0 { link.exposure = min(60, v) }
                        exposureText = CameraText.seconds(link.exposure)
                    }
                    .onAppear { exposureText = CameraText.seconds(link.exposure) }
                    .onChange(of: link.exposure) { v in exposureText = CameraText.seconds(v) }
                Text(L("秒")).font(.caption)
                Menu {
                    ForEach([0.2, 0.5, 1, 2, 3, 5], id: \.self) { v in Button(CameraText.seconds(v) + L(" 秒")) { link.exposure = v } }
                } label: { Image(systemName: "clock") }
                    .borderlessMenuStyle()
                    .fixedSize()
            }
            .help(L("星が 30 個以上写る長さに（ふつう 0.5〜3 秒）。ねじを回している間も次々に撮ります"))
            ForEach(link.userControls) { c in
                CameraControlRow(control: c, enabled: true) { link.set(c.id, $0) }
            }
            if !link.simulatorControls.isEmpty {
                DisclosureGroup(L("シミュレーター（練習用の空と赤道儀）"), isExpanded: $showSimulator) {
                    VStack(alignment: .leading, spacing: 6) {
                        ForEach(link.simulatorControls) { c in
                            CameraControlRow(control: c, enabled: true) { link.set(c.id, $0) }
                        }
                        Text(L("「極軸の高度・方位のずれ」が赤道儀のねじの代わりです"))
                            .font(.caption2).foregroundStyle(.secondary)
                    }
                    .padding(.top, 4)
                }
                .font(.callout)
            }
        }
    }

    private var solving: some View {
        VStack(alignment: .leading, spacing: 6) {
            Label(L("星の位置の解析"), systemImage: "scope").font(.headline)
            HStack {
                Text(L("写る範囲（横）")).frame(width: 96, alignment: .leading)
                TextField(L("自動"), text: $fovText)
                    .textFieldStyle(.roundedBorder)
                    .frame(width: 70)
                    .onSubmit {
                        pm.fov = Double(fovText).map { max(0, min(60, $0)) } ?? 0
                        fovText = pm.fov > 0 ? String(format: "%.2f", pm.fov) : ""
                    }
                Text("°").font(.caption)
            }
            .help(L("空欄：自動で探します。焦点距離 f mm・センサーの横 w mm なら 2·atan(w / 2f)"))
            Toggle(L("大気差を補正する"), isOn: $pm.refraction)
                .help(L("オン：赤道儀の軸を本当の天の極へ（大気で星が浮き上がって見える分を差し引く）。オフ：見かけの極へ（北極星が見える位置に合わせる極軸望遠鏡と同じ）"))
            if let r = pm.poleStar {
                Text(String(format: L("極の高さで大気差 %.1f′（場所の緯度から）"), r.refraction)).font(.caption2).foregroundStyle(.secondary)
            }
            Text(L("天の極のまわり（赤緯 ±70° より極側、10.5 等までの星 6,693 個）の星の並びから、写っている場所を計算します"))
                .font(.caption2).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
        }
    }
}

// MARK: - the picture

private struct PolarZoomPicker: View {
    @EnvironmentObject var pm: PolarAlignModel

    var body: some View {
        Picker("", selection: $pm.zoom) {
            Text(L("全体")).tag(1.0)
            Text("×2").tag(2.0)
            Text("×4").tag(4.0)
            Text("×8").tag(8.0)
        }
        .pickerStyle(.segmented)
        .labelsHidden()
        .fixedSize()
        .help(L("拡大：軸（＋）・追いかけている星の付近"))
    }
}

private struct PolarImageBar: View {
    @EnvironmentObject var pm: PolarAlignModel
    #if os(iOS)
    @Environment(\.horizontalSizeClass) private var sizeClass
    #endif

    var body: some View {
        #if os(iOS)
        if sizeClass == .compact {
            // iPhone: two lines (one was wider than the screen)
            VStack(alignment: .leading, spacing: 4) {
                HStack(spacing: 10) {
                    PolarZoomPicker()
                    Spacer(minLength: 4)
                    names.fixedSize()
                }
                solved.lineLimit(1).minimumScaleFactor(0.7)
            }
            .padding(.horizontal, 10)
            .padding(.vertical, 5)
        } else {
            wide
        }
        #else
        wide
        #endif
    }

    private var wide: some View {
        HStack(spacing: 10) {
            PolarZoomPicker()
            names
            Spacer()
            solved
        }
        .padding(.horizontal, 10)
        .scrollsSidewaysOnPhone()
        .frame(height: 34)
    }

    private var names: some View { Toggle(L("星の名前"), isOn: $pm.showStars).checkboxToggleStyle() }

    @ViewBuilder private var solved: some View {
        if let s = pm.solution, s.solved {
            Text(String(format: L("星 %d 個  %.2f°  %.1f″/px  %.0f ms"), s.matched ?? 0, s.fov ?? 0, s.scale ?? 0, s.seconds * 1000))
                .font(.caption.monospacedDigit()).foregroundStyle(.secondary)
        }
    }
}

private struct PolarImageArea: View {
    @EnvironmentObject var pm: PolarAlignModel
    @ObservedObject var link: CameraLink

    var body: some View {
        ZStack {
            Color.black
            if let cg = pm.picture {
                AnnotatedImageView(image: cg, size: pm.pictureSize, zoom: pm.zoom, focus: focus, overlay: draw) { p in
                    pm.pickStar(p)
                }
            } else {
                VStack(spacing: 10) {
                    Image(systemName: "camera.metering.center.weighted").font(.system(size: 42)).foregroundStyle(.secondary)
                    Text(link.camera == nil ? L("カメラを選んで「接続して写す」を押してください") : L("最初のフレームを待っています…"))
                        .foregroundStyle(.secondary)
                    Text(L("カメラがなくても、シミュレーター（極軸カメラ）で練習できます")).font(.caption).foregroundStyle(.secondary)
                }
            }
        }
    }

    private var focus: CGPoint? {
        switch pm.method {
        case .drift: return pm.driftStar
        default: return pm.axis ?? pm.turnedAxis
        }
    }

    private func draw(_ ctx: inout GraphicsContext, _ m: ImageMapping) {
        switch pm.method {
        case .drift: drawDrift(&ctx, m)
        default: drawSolution(&ctx, m)
        }
    }

    private func label(_ ctx: inout GraphicsContext, _ text: String, at p: CGPoint, color: Color, size: CGFloat = 12) {
        ctx.draw(Text(text).font(.system(size: size, weight: .semibold)).foregroundColor(color), at: p, anchor: .leading)
    }

    private func cross(_ ctx: inout GraphicsContext, _ p: CGPoint, _ r: CGFloat, _ color: Color, _ width: CGFloat) {
        var path = Path()
        path.move(to: CGPoint(x: p.x - r, y: p.y))
        path.addLine(to: CGPoint(x: p.x + r, y: p.y))
        path.move(to: CGPoint(x: p.x, y: p.y - r))
        path.addLine(to: CGPoint(x: p.x, y: p.y + r))
        ctx.stroke(path, with: .color(color), lineWidth: width)
    }

    private func drawSolution(_ ctx: inout GraphicsContext, _ m: ImageMapping) {
        guard let s = pm.solution, s.solved else { return }
        if pm.showStars {
            for st in s.stars ?? [] {
                let p = m.view(CGPoint(x: st.x, y: st.y))
                let r: CGFloat = max(5, 9 - CGFloat(st.mag) * 0.5)
                ctx.stroke(Path(ellipseIn: CGRect(x: p.x - r, y: p.y - r, width: 2 * r, height: 2 * r)), with: .color(.green.opacity(0.7)), lineWidth: 1)
                if let n = st.name, !n.isEmpty, st.mag < 6.5 || n == "Polaris" {
                    label(&ctx, n == "Polaris" ? L("北極星 Polaris") : n, at: CGPoint(x: p.x + r + 3, y: p.y), color: .green)
                }
            }
        }
        // the celestial pole
        if let pole = s.pole {
            let p = m.view(CGPoint(x: pole.x, y: pole.y))
            cross(&ctx, p, 7, .white.opacity(0.9), 1)
            label(&ctx, pm.site.latitude >= 0 ? L("天の北極") : L("天の南極"), at: CGPoint(x: p.x + 9, y: p.y - 9), color: .white.opacity(0.9), size: 11)
        }
        // the axis so far (turning) / the axis and the target
        if pm.step == .second, let a = pm.turnedAxis {
            let p = m.view(a)
            cross(&ctx, p, 12, .yellow, 1.5)
            label(&ctx, String(format: L("回転の中心（%.0f°）"), abs(pm.turned ?? 0)), at: CGPoint(x: p.x + 14, y: p.y + 12), color: .yellow, size: 11)
        }
        if pm.step == .adjust, let a = pm.axis {
            let pa = m.view(a)
            if let e = pm.error {
                let pt = m.view(CGPoint(x: e.targetX, y: e.targetY))
                var line = Path()
                line.move(to: pt)
                line.addLine(to: pa)
                ctx.stroke(line, with: .color(.cyan.opacity(0.8)), style: StrokeStyle(lineWidth: 1.5, dash: [5, 4]))
                for r in [CGFloat(6), 12] {
                    ctx.stroke(Path(ellipseIn: CGRect(x: pt.x - r, y: pt.y - r, width: 2 * r, height: 2 * r)), with: .color(.cyan), lineWidth: 2)
                }
                label(&ctx, L("目標"), at: CGPoint(x: pt.x + 15, y: pt.y), color: .cyan)
                // the directions of altitude / azimuth at the axis
                arrow(&ctx, from: pa, dx: e.upX, dy: e.upY, text: L("高度＋"), color: .orange)
                arrow(&ctx, from: pa, dx: e.eastX, dy: e.eastY, text: L("東"), color: .orange)
            }
            cross(&ctx, pa, 18, .red, 2)
            ctx.stroke(Path(ellipseIn: CGRect(x: pa.x - 4, y: pa.y - 4, width: 8, height: 8)), with: .color(.red), lineWidth: 1.5)
            label(&ctx, L("赤経軸"), at: CGPoint(x: pa.x + 20, y: pa.y + 14), color: .red, size: 11)
        }
    }

    private func arrow(_ ctx: inout GraphicsContext, from p: CGPoint, dx: Double, dy: Double, text: String, color: Color) {
        let l: CGFloat = 46
        let q = CGPoint(x: p.x + CGFloat(dx) * l, y: p.y + CGFloat(dy) * l)
        var path = Path()
        path.move(to: p)
        path.addLine(to: q)
        let a = atan2(CGFloat(dy), CGFloat(dx))
        for s in [CGFloat(2.6), -2.6] {
            path.move(to: q)
            path.addLine(to: CGPoint(x: q.x + 8 * cos(a + s), y: q.y + 8 * sin(a + s)))
        }
        ctx.stroke(path, with: .color(color.opacity(0.75)), lineWidth: 1.2)
        ctx.draw(Text(text).font(.system(size: 10)).foregroundColor(color), at: CGPoint(x: q.x + CGFloat(dx) * 12, y: q.y + CGFloat(dy) * 12))
    }

    private func drawDrift(_ ctx: inout GraphicsContext, _ m: ImageMapping) {
        for s in pm.stars.prefix(80) {
            let p = m.view(CGPoint(x: s.x, y: s.y))
            ctx.stroke(Path(ellipseIn: CGRect(x: p.x - 5, y: p.y - 5, width: 10, height: 10)), with: .color(.green.opacity(0.45)), lineWidth: 1)
        }
        guard let st = pm.driftStar else { return }
        let p = m.view(st)
        let color: Color = pm.lost ? .red : .yellow
        ctx.stroke(Path(ellipseIn: CGRect(x: p.x - 14, y: p.y - 14, width: 28, height: 28)), with: .color(color), lineWidth: 2)
        label(&ctx, pm.lost ? L("見失いました（クリックで選び直す）") : L("追いかけている星"), at: CGPoint(x: p.x + 18, y: p.y - 14), color: color, size: 11)
        if let w = pm.west {
            arrow(&ctx, from: p, dx: Double(w.dx), dy: Double(w.dy), text: L("西"), color: .orange)
            let n = pm.mirrored ? CGVector(dx: -w.dy, dy: w.dx) : CGVector(dx: w.dy, dy: -w.dx)
            arrow(&ctx, from: p, dx: Double(n.dx), dy: Double(n.dy), text: L("北"), color: .cyan)
        }
    }
}

/// the mapping of an image drawn in a view
struct ImageMapping {
    let scale: CGFloat
    let origin: CGPoint
    func view(_ p: CGPoint) -> CGPoint { CGPoint(x: origin.x + p.x * scale, y: origin.y + p.y * scale) }
    func image(_ v: CGPoint) -> CGPoint { CGPoint(x: (v.x - origin.x) / scale, y: (v.y - origin.y) / scale) }
}

/// a picture fitted into the view (or enlarged about a point), with drawings in image coordinates on top
struct AnnotatedImageView: View {
    let image: CGImage
    let size: CGSize            // full resolution (the picture may be smaller)
    var zoom: Double = 1
    var focus: CGPoint?
    let overlay: (inout GraphicsContext, ImageMapping) -> Void
    var onTap: ((CGPoint) -> Void)?

    var body: some View {
        GeometryReader { g in
            let m = mapping(g.size)
            Canvas { ctx, _ in
                ctx.draw(Image(decorative: image, scale: 1), in: CGRect(x: m.origin.x, y: m.origin.y,
                                                                       width: size.width * m.scale, height: size.height * m.scale))
                overlay(&ctx, m)
            }
            .contentShape(Rectangle())
            .onTap { onTap?(m.image($0)) }
        }
    }

    private func mapping(_ v: CGSize) -> ImageMapping {
        guard size.width > 0, size.height > 0 else { return ImageMapping(scale: 1, origin: .zero) }
        let fit = min(v.width / size.width, v.height / size.height)
        let s = fit * CGFloat(max(1, zoom))
        if zoom <= 1.001 {
            return ImageMapping(scale: s, origin: CGPoint(x: (v.width - size.width * s) / 2, y: (v.height - size.height * s) / 2))
        }
        let c = focus ?? CGPoint(x: size.width / 2, y: size.height / 2)
        return ImageMapping(scale: s, origin: CGPoint(x: v.width / 2 - c.x * s, y: v.height / 2 - c.y * s))
    }
}

// MARK: - the methods

private struct PolarMethodPanel: View {
    @EnvironmentObject var pm: PolarAlignModel
    @ObservedObject var link: CameraLink

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            Picker("", selection: $pm.method) {
                ForEach(PolarAlignModel.Method.allCases) { Text($0.label).tag($0) }
            }
            .pickerStyle(.segmented)
            .labelsHidden()
            Text(pm.method.title).font(.headline)
            DottedLine()
            ScrollView {
                Group {
                    switch pm.method {
                    case .rotate: RotatePanel(link: link)
                    case .reticle: ReticlePanel()
                    case .drift: DriftPanel(link: link)
                    }
                }
                .padding(.trailing, 4)
            }
            .keepsScroll("polar.method")
        }
        .padding(12)
    }
}

/// a numbered step
private struct StepRow<Content: View>: View {
    let number: Int
    let title: String
    let active: Bool
    let done: Bool
    @ViewBuilder let content: () -> Content

    var body: some View {
        HStack(alignment: .top, spacing: 8) {
            ZStack {
                Circle().fill(done ? Color.green : active ? Color.accentColor : Color.secondary.opacity(0.3)).frame(width: 22, height: 22)
                if done {
                    Image(systemName: "checkmark").font(.caption.weight(.bold)).foregroundStyle(.white)
                } else {
                    Text("\(number)").font(.caption.weight(.bold)).foregroundStyle(.white)
                }
            }
            VStack(alignment: .leading, spacing: 6) {
                Text(title).font(.callout.weight(.semibold)).foregroundStyle(active || done ? .primary : .secondary)
                if active { content() }
            }
            Spacer(minLength: 0)
        }
    }
}

private struct RotatePanel: View {
    @EnvironmentObject var pm: PolarAlignModel
    @ObservedObject var link: CameraLink

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            Text(L("極軸カメラの像から、赤経軸の向き（回転の中心）と天の極を求め、ずれを高度・方位に分けて示します。SharpCap の極軸合わせと同じ考え方です"))
                .font(.caption).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
            DottedLine()
            StepRow(number: 1, title: L("星を写して、この向きを記録"), active: pm.step == .first, done: pm.step.rawValue > 0) {
                solvedNote
                HStack {
                    Button(L("この向きを記録")) { pm.recordFirst() }
                        .buttonStyle(.borderedProminent)
                        .disabled(pm.solution?.solved != true)
                    if let s = pm.savedAxis {
                        Button(L("保存した軸を使う")) { pm.useSavedAxis() }
                            .help(L("前回求めた軸の位置（%@）。カメラを付け直していなければ回さずに合わせられます", s.date.formatted(date: .abbreviated, time: .shortened)))
                    }
                }
                Text(L("鏡筒は好きな向きのままで大丈夫です（ウェイトを下にした位置が楽です）")).font(.caption2).foregroundStyle(.secondary)
            }
            DottedLine()
            StepRow(number: 2, title: L("赤経軸を 60〜90° 回す"), active: pm.step == .second, done: pm.step.rawValue > 1) {
                VStack(alignment: .leading, spacing: 4) {
                    ProgressView(value: min(1, abs(pm.turned ?? 0) / 60))
                    Text(pm.turned.map { String(format: L("%.0f° 回しました"), abs($0)) } ?? L("回すと、ここに角度が出ます"))
                        .font(.callout.monospacedDigit())
                    Text(L("クランプをゆるめて手で回すか、ハンドコントローラーで赤経だけ動かします。回し終えたら、像が止まってから")).font(.caption2).foregroundStyle(.secondary)
                        .fixedSize(horizontal: false, vertical: true)
                }
                HStack {
                    Button(L("軸を求める")) { pm.computeAxis() }
                        .buttonStyle(.borderedProminent)
                        .disabled(!pm.turnEnough || pm.solution?.solved != true)
                    Button(L("1 からやり直す")) { pm.restart() }
                }
                if link.isSimulator {
                    Button(L("（試験）赤経軸を 70° 回す")) { pm.simulatorTurn(70) }.font(.caption)
                }
            }
            DottedLine()
            StepRow(number: 3, title: L("高度・方位のねじで合わせる"), active: pm.step == .adjust, done: false) {
                PolarErrorView()
                HStack {
                    Button(L("1 からやり直す")) { pm.restart() }
                    Spacer()
                    if pm.axisFromSaved { Text(L("保存した軸")).font(.caption).foregroundStyle(.secondary) }
                }
                Text(L("ねじを少し回すたびに数秒待つと、次のフレームで数字が変わります。合わせ終えたら、ねじを締めて最後にもう一度確認します"))
                    .font(.caption2).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
                if link.isSimulator {
                    Text(L("シミュレーター：左の「極軸の高度・方位のずれ」をねじの代わりに動かします")).font(.caption2).foregroundStyle(.orange)
                }
            }
        }
    }

    @ViewBuilder private var solvedNote: some View {
        if let s = pm.solution {
            if s.solved {
                Label(String(format: L("解析できました：星 %d 個・画角 %.2f°"), s.matched ?? 0, s.fov ?? 0), systemImage: "checkmark.circle.fill")
                    .font(.caption).foregroundStyle(.green)
            } else {
                Label(s.message, systemImage: "exclamationmark.triangle").font(.caption).foregroundStyle(.orange)
                    .fixedSize(horizontal: false, vertical: true)
            }
        } else {
            Text(pm.solving ? L("解析しています…") : L("写すと解析を始めます")).font(.caption).foregroundStyle(.secondary)
        }
    }
}

/// the error: numbers, what to do, a target plot and the history
private struct PolarErrorView: View {
    @EnvironmentObject var pm: PolarAlignModel

    var body: some View {
        if let e = pm.error {
            VStack(alignment: .leading, spacing: 8) {
                HStack(alignment: .firstTextBaseline) {
                    Text(AngleText.arcmin(e.total, signed: false)).font(.system(size: 34, weight: .bold, design: .rounded).monospacedDigit())
                    Text(pm.errorQuality.text).font(.callout.weight(.semibold)).foregroundStyle(pm.errorQuality.color)
                }
                Grid(alignment: .leading, horizontalSpacing: 10, verticalSpacing: 4) {
                    GridRow {
                        Text(L("高度")).foregroundStyle(.secondary)
                        Text(AngleText.arcmin(e.alt)).font(.title3.monospacedDigit().weight(.semibold))
                        Text(e.alt > 0 ? L("極軸が高い → 下げる") : L("極軸が低い → 上げる")).font(.callout)
                    }
                    GridRow {
                        Text(L("方位")).foregroundStyle(.secondary)
                        Text(AngleText.arcmin(e.az)).font(.title3.monospacedDigit().weight(.semibold))
                        Text(e.az > 0 ? L("東にずれている → 西へ") : L("西にずれている → 東へ")).font(.callout)
                    }
                }
                PolarTargetPlot(alt: e.alt, az: e.az, south: pm.site.latitude < 0)
                    .frame(height: 190)
                PolarHistory(samples: pm.history).frame(height: 70)
                Text(pm.refraction ? String(format: L("大気差 %.1f′ を補正した、本当の極へのずれです"), e.refraction)
                     : L("見かけの極（大気差で浮き上がった位置）へのずれです"))
                    .font(.caption2).foregroundStyle(.secondary)
                if e.targetVisible == 0 {
                    Text(L("目標が画面の外です。数字の向きにねじを回してください")).font(.caption).foregroundStyle(.orange)
                }
            }
        } else {
            Text(pm.solving ? L("解析しています…") : L("次のフレームを待っています…")).font(.caption).foregroundStyle(.secondary)
        }
    }
}

/// altitude up, azimuth as seen facing the pole (east to the right in the north, to the left in the south)
private struct PolarTargetPlot: View {
    let alt: Double
    let az: Double
    let south: Bool

    var body: some View {
        Canvas { ctx, size in
            let c = CGPoint(x: size.width / 2, y: size.height / 2)
            let R = min(size.width, size.height) / 2 - 14
            let total = hypot(alt, az)
            let range = [2.0, 5, 10, 20, 30, 60, 120, 300].first { $0 >= total * 1.15 } ?? max(300, total * 1.2)
            for k in 1...4 {
                let r = R * CGFloat(k) / 4
                ctx.stroke(Path(ellipseIn: CGRect(x: c.x - r, y: c.y - r, width: 2 * r, height: 2 * r)), with: .color(.secondary.opacity(0.35)), lineWidth: 1)
            }
            var axes = Path()
            axes.move(to: CGPoint(x: c.x - R, y: c.y))
            axes.addLine(to: CGPoint(x: c.x + R, y: c.y))
            axes.move(to: CGPoint(x: c.x, y: c.y - R))
            axes.addLine(to: CGPoint(x: c.x, y: c.y + R))
            ctx.stroke(axes, with: .color(.secondary.opacity(0.35)), lineWidth: 1)
            let east: CGFloat = south ? -1 : 1
            ctx.draw(Text(L("上")).font(.caption2), at: CGPoint(x: c.x, y: c.y - R - 7))
            ctx.draw(Text(L("下")).font(.caption2), at: CGPoint(x: c.x, y: c.y + R + 7))
            ctx.draw(Text(L("東")).font(.caption2), at: CGPoint(x: c.x + east * (R + 8), y: c.y))
            ctx.draw(Text(L("西")).font(.caption2), at: CGPoint(x: c.x - east * (R + 8), y: c.y))
            ctx.draw(Text(AngleText.arcmin(range, signed: false)).font(.caption2).foregroundColor(.secondary),
                     at: CGPoint(x: c.x + R * 0.72, y: c.y + R * 0.72 + 8))
            let p = CGPoint(x: c.x + east * CGFloat(az / range) * R, y: c.y - CGFloat(alt / range) * R)
            var l = Path()
            l.move(to: p)
            l.addLine(to: c)
            ctx.stroke(l, with: .color(.orange.opacity(0.6)), style: StrokeStyle(lineWidth: 1.5, dash: [4, 3]))
            ctx.fill(Path(ellipseIn: CGRect(x: p.x - 6, y: p.y - 6, width: 12, height: 12)), with: .color(.orange))
            ctx.stroke(Path(ellipseIn: CGRect(x: c.x - 5, y: c.y - 5, width: 10, height: 10)), with: .color(.green), lineWidth: 2)
        }
        .background(RoundedRectangle(cornerRadius: 6).fill(Color.black.opacity(0.25)))
        .help(L("●：今の極軸、◯：目標（真ん中）。極の方を向いて見た向きです"))
    }
}

private struct PolarHistory: View {
    let samples: [PolarAlignModel.ErrorSample]

    var body: some View {
        Canvas { ctx, size in
            guard samples.count >= 2 else {
                ctx.draw(Text(L("ずれの移り変わり")).font(.caption2).foregroundColor(.secondary), at: CGPoint(x: size.width / 2, y: size.height / 2))
                return
            }
            let top = max(1, samples.map(\.total).max() ?? 1) * 1.1
            var p = Path()
            for (i, s) in samples.enumerated() {
                let pt = CGPoint(x: 4 + (size.width - 8) * CGFloat(i) / CGFloat(samples.count - 1), y: size.height - 4 - (size.height - 8) * CGFloat(s.total / top))
                if i == 0 { p.move(to: pt) } else { p.addLine(to: pt) }
            }
            ctx.stroke(p, with: .color(.orange), lineWidth: 1.5)
            ctx.draw(Text(L("ずれ（最大 %@）", AngleText.arcmin(top / 1.1, signed: false))).font(.caption2).foregroundColor(.secondary),
                     at: CGPoint(x: 6, y: 8), anchor: .leading)
        }
        .background(RoundedRectangle(cornerRadius: 5).fill(Color.black.opacity(0.25)))
    }
}

// MARK: - the reticle

private struct ReticlePanel: View {
    @EnvironmentObject var pm: PolarAlignModel

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            if let s = pm.poleStar {
                ReticleView(star: s, south: pm.site.latitude < 0, inverted: pm.reticleInverted)
                    .frame(height: 280)
                Picker(L("見え方"), selection: $pm.reticleInverted) {
                    Text(L("極軸望遠鏡（倒立像）")).tag(true)
                    Text(L("肉眼・正立像")).tag(false)
                }
                .pickerStyle(.segmented)
                DottedLine()
                let clock = Self.clock(s, south: pm.site.latitude < 0, inverted: pm.reticleInverted)
                Grid(alignment: .leading, horizontalSpacing: 12, verticalSpacing: 4) {
                    GridRow {
                        Text(L("時計の位置")).foregroundStyle(.secondary)
                        Text(clock).font(.title3.monospacedDigit().weight(.semibold))
                    }
                    GridRow {
                        Text((pm.site.latitude >= 0 ? L("北極星") : L("はちぶんぎ座σ")) + L("の時角")).foregroundStyle(.secondary)
                        Text(AngleText.hours(s.hourAngle)).font(.callout.monospacedDigit())
                    }
                    GridRow {
                        Text(L("極からの距離")).foregroundStyle(.secondary)
                        Text(AngleText.arcmin(s.distance, signed: false)).font(.callout.monospacedDigit())
                    }
                    GridRow {
                        Text(L("地方恒星時")).foregroundStyle(.secondary)
                        Text(AngleText.hours(s.lst)).font(.callout.monospacedDigit())
                    }
                    GridRow {
                        Text(L("時刻")).foregroundStyle(.secondary)
                        Text(pm.now.formatted(date: .omitted, time: .standard)).font(.callout.monospacedDigit())
                    }
                }
                Text(L("極軸望遠鏡の円の上で、") + (pm.site.latitude >= 0 ? L("北極星") : L("はちぶんぎ座σ")) +
                     L("を図の位置（文字盤の %@）に入れます。極軸望遠鏡の 0 時（12 時）を真上にしてから合わせてください。像の向きは極軸望遠鏡によって違うので、天頂側が上になる「見え方」を選びます", clock))
                    .font(.caption).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
                Text(String(format: L("大気差 %.1f′：北極星は本当の位置より少し高く見えます（目で合わせる精度ではほぼ影響しません）"), s.refraction))
                    .font(.caption2).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
                if pm.solution?.solved == true {
                    Text(L("カメラの像でも天の極（＋）の位置を示しています")).font(.caption2).foregroundStyle(.secondary)
                }
            }
        }
    }

    /// where on the reticle's clock face the star goes ("3 時 25 分")
    static func clock(_ s: PoleStarInfo, south: Bool, inverted: Bool) -> String {
        let p = ReticleView.position(hourAngle: s.hourAngle, south: south, inverted: inverted)
        var a = atan2(Double(p.x), Double(-p.y)) / .pi * 180  // clockwise from the top
        if a < 0 { a += 360 }
        let hours = a / 30
        var h = Int(hours), m = Int(((hours - Double(h)) * 60).rounded())
        if m == 60 { h += 1; m = 0 }
        if h == 0 { h = 12 }
        return L("%@ 時 %@ 分", h, String(format: "%02d", m))
    }
}

/// a polar scope reticle: the pole in the centre, the pole star on its circle at the hour angle
struct ReticleView: View {
    let star: PoleStarInfo
    let south: Bool
    let inverted: Bool

    /// the unit position on the face (x right, y down) as seen facing the pole
    static func position(hourAngle: Double, south: Bool, inverted: Bool) -> CGPoint {
        let h = hourAngle * .pi / 180
        // facing north the star turns counter-clockwise (west is left); facing south clockwise
        var x = south ? sin(h) : -sin(h)
        var y = -cos(h)
        if inverted {
            x = -x
            y = -y
        }
        return CGPoint(x: x, y: y)
    }

    var body: some View {
        Canvas { ctx, size in
            let c = CGPoint(x: size.width / 2, y: size.height / 2)
            let R = min(size.width, size.height) / 2 - 22
            ctx.fill(Path(ellipseIn: CGRect(x: c.x - R - 14, y: c.y - R - 14, width: 2 * (R + 14), height: 2 * (R + 14))), with: .color(Color(white: 0.06)))
            let ring = Path(ellipseIn: CGRect(x: c.x - R, y: c.y - R, width: 2 * R, height: 2 * R))
            ctx.stroke(ring, with: .color(.red.opacity(0.8)), lineWidth: 1.5)
            for k in 0..<60 {
                let a = Double(k) / 60 * 2 * .pi
                let long = k % 5 == 0
                let r0 = R + (long ? -10 : -5), r1 = R
                var t = Path()
                t.move(to: CGPoint(x: c.x + r0 * CGFloat(sin(a)), y: c.y - r0 * CGFloat(cos(a))))
                t.addLine(to: CGPoint(x: c.x + r1 * CGFloat(sin(a)), y: c.y - r1 * CGFloat(cos(a))))
                ctx.stroke(t, with: .color(.red.opacity(long ? 0.85 : 0.45)), lineWidth: long ? 1.5 : 1)
                if long {
                    let n = k / 5 == 0 ? 12 : k / 5
                    ctx.draw(Text("\(n)").font(.system(size: 11)).foregroundColor(.red.opacity(0.8)),
                             at: CGPoint(x: c.x + (R + 11) * CGFloat(sin(a)), y: c.y - (R + 11) * CGFloat(cos(a))))
                }
            }
            var cross = Path()
            cross.move(to: CGPoint(x: c.x - R * 0.35, y: c.y))
            cross.addLine(to: CGPoint(x: c.x + R * 0.35, y: c.y))
            cross.move(to: CGPoint(x: c.x, y: c.y - R * 0.35))
            cross.addLine(to: CGPoint(x: c.x, y: c.y + R * 0.35))
            ctx.stroke(cross, with: .color(.red.opacity(0.7)), lineWidth: 1)
            let u = Self.position(hourAngle: star.hourAngle, south: south, inverted: inverted)
            let p = CGPoint(x: c.x + u.x * R, y: c.y + u.y * R)
            var spoke = Path()
            spoke.move(to: c)
            spoke.addLine(to: p)
            ctx.stroke(spoke, with: .color(.yellow.opacity(0.35)), style: StrokeStyle(lineWidth: 1, dash: [3, 3]))
            ctx.fill(Path(ellipseIn: CGRect(x: p.x - 6, y: p.y - 6, width: 12, height: 12)), with: .color(.yellow))
            ctx.draw(Text(south ? "σ Oct" : L("北極星")).font(.system(size: 12, weight: .semibold)).foregroundColor(.yellow),
                     at: CGPoint(x: p.x, y: p.y + (u.y > 0.6 ? -16 : 16)))
            ctx.draw(Text(L("天頂側 ↑")).font(.caption2).foregroundColor(.secondary), at: CGPoint(x: 34, y: 12))
        }
    }
}

// MARK: - drift

private struct DriftPanel: View {
    @EnvironmentObject var pm: PolarAlignModel
    @ObservedObject var link: CameraLink

    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            Text(L("極が見えない場所でも使える、昔ながらの方法です。主鏡筒のカメラで赤道付近の星を追尾し、赤緯方向にずれていく速さから極軸のずれを求めます。子午線の星で方位、東か西の低めの星で高度がわかります"))
                .font(.caption).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
            DottedLine()
            starSettings
            DottedLine()
            StepRow(number: 1, title: L("星を選ぶ"), active: pm.driftStep == .star, done: pm.driftStep.rawValue > 0) {
                Text(pm.driftStar == nil ? L("写すと明るい星を自動で選びます。画面をクリックして選び直せます") : L("黄色の丸の星を使います（クリックで選び直し）"))
                    .font(.caption).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
                Button(L("向きを測る（追尾を止める）")) { pm.startCalibration() }
                    .buttonStyle(.borderedProminent)
                    .disabled(pm.driftStar == nil)
                    .help(L("追尾を止めると星は西へ流れます。その向きで、画面の東西南北を決めます"))
            }
            DottedLine()
            StepRow(number: 2, title: L("向きを測る"), active: pm.driftStep == .calibrate, done: pm.driftStep.rawValue > 1) {
                Text(L("赤道儀の追尾を止めてください（星が 40 ピクセル流れたら自動で終わります）")).font(.caption).fixedSize(horizontal: false, vertical: true)
                HStack {
                    Button(L("今の位置で終える")) { pm.finishCalibration() }
                    Button(L("やめる")) { pm.resetDrift() }
                }
            }
            DottedLine()
            StepRow(number: 3, title: L("追尾して、赤緯のずれを測る"), active: pm.driftStep == .measure, done: false) {
                measure
            }
            if !pm.measurements.isEmpty {
                DottedLine()
                recorded
            }
            if link.isSimulator {
                DottedLine()
                simulator
            }
        }
    }

    private var starSettings: some View {
        VStack(alignment: .leading, spacing: 6) {
            HStack {
                Text(L("星の位置")).frame(width: 64, alignment: .leading)
                Picker("", selection: $pm.driftHA) {
                    Text(L("東（時角 −60°）")).tag(-60.0)
                    Text(L("子午線（0°）")).tag(0.0)
                    Text(L("西（+60°）")).tag(60.0)
                    if ![-60.0, 0, 60].contains(pm.driftHA) { Text(String(format: L("時角 %.0f°"), pm.driftHA)).tag(pm.driftHA) }
                }
                .labelsHidden()
            }
            HStack {
                Text(L("時角")).frame(width: 64, alignment: .leading)
                TextField("", value: $pm.driftHA, format: .number.precision(.fractionLength(0))).textFieldStyle(.roundedBorder).frame(width: 60)
                Text(L("°（＋西）")).font(.caption)
                Text(L("赤緯")).padding(.leading, 6)
                TextField("", value: $pm.driftDec, format: .number.precision(.fractionLength(0))).textFieldStyle(.roundedBorder).frame(width: 50)
                Text("°").font(.caption)
            }
            Toggle(L("像が裏返し（天頂ミラー・プリズム）"), isOn: $pm.mirrored)
                .help(L("北がどちらかを決めるのに使います。裏返しかわからないときは、赤緯を北へ少し動かして「北」の矢印の向きと比べてください"))
            HStack {
                Text(L("画素の角度")).frame(width: 64, alignment: .leading)
                TextField(L("測る"), value: $pm.manualScale, format: .number.precision(.fractionLength(2))).textFieldStyle(.roundedBorder).frame(width: 64)
                Text(L("″/px（0：向きと一緒に測る）")).font(.caption)
            }
            .help(L("206.265 × 画素の大きさ(µm) ÷ 焦点距離(mm)"))
        }
        .disabled(pm.measuring && pm.track.count > 2)
    }

    @ViewBuilder private var measure: some View {
        if pm.measuring {
            DriftGraph(samples: pm.track).frame(height: 130)
            if let r = pm.rate {
                Text(String(format: L("赤緯のずれ %+.2f″/分（%@）"), r, r >= 0 ? L("北へ") : L("南へ"))).font(.callout.monospacedDigit().weight(.semibold))
                let e = pm.driftEstimate
                if let az = e.az {
                    advice(L("方位"), az, az > 0 ? L("東にずれている → 西へ") : L("西にずれている → 東へ"))
                }
                if let alt = e.alt {
                    advice(L("高度"), alt, alt > 0 ? L("極軸が高い → 下げる") : L("極軸が低い → 上げる"))
                }
                let k = PolarAlign.driftCoefficients(hourAngle: pm.driftHA, dec: pm.driftDec, latitude: pm.site.latitude)
                if abs(k.refraction) > 0.05 {
                    Text(String(format: L("大気差による見かけのずれ %+.2f″/分 を差し引いています（低い星ほど大きい）"), k.refraction))
                        .font(.caption2).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
                }
                Text(String(format: L("%.1f 分測りました。長く測るほど正確です（ねじを回したら「測り直す」）"), pm.track.last?.minutes ?? 0))
                    .font(.caption2).foregroundStyle(.secondary)
            } else {
                Text(L("測っています…（30 秒ほどで速さが出ます）")).font(.caption).foregroundStyle(.secondary)
            }
            HStack {
                Button(L("測り直す")) { pm.startMeasuring() }
                Button(L("この結果を残す")) { pm.recordMeasurement() }.disabled(pm.rate == nil)
                    .help(L("別の時角の星でも測ると、高度と方位をまとめて計算します"))
                Button(L("最初から")) { pm.resetDrift() }
            }
        } else {
            Text(L("追尾を始めて、星を画面の真ん中あたりに戻してから押してください")).font(.caption).fixedSize(horizontal: false, vertical: true)
            HStack {
                Button(L("測り始める")) { pm.startMeasuring() }
                    .buttonStyle(.borderedProminent)
                    .disabled(pm.driftStar == nil || pm.west == nil)
                Button(L("最初から")) { pm.resetDrift() }
            }
            if let s = pm.measuredScale {
                Text(String(format: L("測った画素の角度 %.2f″/px"), s)).font(.caption2).foregroundStyle(.secondary)
            }
        }
    }

    private func advice(_ title: String, _ v: Double, _ text: String) -> some View {
        HStack {
            Text(title).foregroundStyle(.secondary)
            Text(AngleText.arcmin(v)).font(.title3.monospacedDigit().weight(.semibold))
            Text(text).font(.callout)
        }
    }

    private var recorded: some View {
        VStack(alignment: .leading, spacing: 4) {
            HStack {
                Text(L("残した結果")).font(.callout.weight(.semibold))
                Spacer()
                Button(L("消す")) { pm.clearMeasurements() }.buttonStyle(.borderless)
            }
            ForEach(pm.measurements) { m in
                Text(String(format: L("時角 %+.0f°・赤緯 %+.0f°：%+.2f″/分（%.1f 分）"), m.hourAngle, m.dec, m.rate, m.minutes))
                    .font(.caption.monospacedDigit())
            }
            let e = PolarAlignModel.estimate(pm.measurements, latitude: pm.site.latitude)
            if pm.measurements.count >= 2, let a = e.alt, let z = e.az {
                Text(L("まとめると：高度 %@・方位 %@", AngleText.arcmin(a), AngleText.arcmin(z))).font(.callout.monospacedDigit())
            }
        }
    }

    private var simulator: some View {
        VStack(alignment: .leading, spacing: 4) {
            Text(L("シミュレーターで練習")).font(.caption.weight(.semibold))
            HStack {
                Button(L("子午線の星")) { pm.simulatorField(hourAngle: 0) }
                Button(L("東の星")) { pm.simulatorField(hourAngle: -60) }
                Button(L("西の星")) { pm.simulatorField(hourAngle: 60) }
                Button(L("極に戻す")) { pm.simulatorPole() }
            }
            .font(.caption)
            Text(L("シミュレーターの時間は実際の時間です（1 分で数″ずれるので、数分かかります）")).font(.caption2).foregroundStyle(.secondary)
        }
        .padding(8)
        .background(RoundedRectangle(cornerRadius: 6).fill(Color.secondary.opacity(0.08)))
    }
}

/// the declination (orange) and right ascension (grey) of the tracked star over time
private struct DriftGraph: View {
    let samples: [PolarAlignModel.DriftSample]

    var body: some View {
        Canvas { ctx, size in
            guard let last = samples.last, samples.count >= 2 else {
                ctx.draw(Text(L("ずれのグラフ")).font(.caption2).foregroundColor(.secondary), at: CGPoint(x: size.width / 2, y: size.height / 2))
                return
            }
            let span = max(0.5, last.minutes)
            let top = max(2, samples.map { max(abs($0.dec), abs($0.ra)) }.max() ?? 2) * 1.15
            func pt(_ t: Double, _ v: Double) -> CGPoint {
                CGPoint(x: 6 + (size.width - 12) * CGFloat(t / span), y: size.height / 2 - (size.height / 2 - 8) * CGFloat(v / top))
            }
            var zero = Path()
            zero.move(to: CGPoint(x: 6, y: size.height / 2))
            zero.addLine(to: CGPoint(x: size.width - 6, y: size.height / 2))
            ctx.stroke(zero, with: .color(.secondary.opacity(0.4)), lineWidth: 1)
            for (key, color) in [(0, Color.gray), (1, Color.orange)] {
                var p = Path()
                for (i, s) in samples.enumerated() {
                    let q = pt(s.minutes, key == 1 ? s.dec : s.ra)
                    if i == 0 { p.move(to: q) } else { p.addLine(to: q) }
                }
                ctx.stroke(p, with: .color(color), lineWidth: key == 1 ? 2 : 1)
            }
            ctx.draw(Text(String(format: L("赤緯（北＋）±%.0f″"), top)).font(.caption2).foregroundColor(.orange), at: CGPoint(x: 8, y: 9), anchor: .leading)
            ctx.draw(Text(L("赤経")).font(.caption2).foregroundColor(.gray), at: CGPoint(x: 8, y: 22), anchor: .leading)
            ctx.draw(Text(String(format: L("%.1f 分"), span)).font(.caption2).foregroundColor(.secondary), at: CGPoint(x: size.width - 8, y: size.height - 8), anchor: .trailing)
        }
        .background(RoundedRectangle(cornerRadius: 5).fill(Color.black.opacity(0.3)))
    }
}

// MARK: - status

private struct PolarStatusBar: View {
    @EnvironmentObject var pm: PolarAlignModel
    @ObservedObject var link: CameraLink

    var body: some View {
        HStack(spacing: 10) {
            Circle().fill(link.looping ? Color.green : Color.gray).frame(width: 8, height: 8)
            Text(link.looping ? L("撮影中") : link.camera == nil ? L("カメラなし") : L("止まっています")).font(.caption.weight(.semibold))
            // always in place (only shown or not): a bar whose height changed with each exposure and each solve
            // moved the picture above it up and down every few seconds
            ProgressView(value: link.progress).frame(width: 80).opacity(link.looping && link.progress > 0 ? 1 : 0)
            ProgressView().controlSize(.small).opacity(pm.solving ? 1 : 0)
            Text(pm.status.isEmpty ? link.status : pm.status).font(.caption).foregroundStyle(.secondary).lineLimit(1)
                .help(pm.status.isEmpty ? link.status : pm.status)
            Spacer()
            Text(L("%@ フレーム", pm.frames)).font(.caption.monospacedDigit()).foregroundStyle(.secondary)
        }
        .padding(.horizontal, 12)
        .frame(height: StatusBar.height)
    }
}

/// the menu of the capture windows
struct CaptureMenuItems: View {
    @Environment(\.astroOpenWindow) private var openWindow

    var body: some View {
        Button(L("ライブスタックを開く")) { showWindow("livestack", openWindow) }
            .keyboardShortcut("l", modifiers: [.command, .option])
        Button(L("極軸合わせを開く")) { showWindow("polar", openWindow) }
            .keyboardShortcut("a", modifiers: [.command, .option])
    }
}

/// the heights of the status bars at the bottom of the windows: fixed, so that messages, progress bars and buttons that
/// come and go do not resize the picture above them
enum StatusBar {
    static let height: CGFloat = 28
    static let twoLines: CGFloat = 36
}
