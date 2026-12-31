import SwiftUI
#if os(macOS)
import AppKit
#endif

// タイムラプス window: the photos of a folder (shooting data, brightness), the brightness curve with
// the keyframes, the preview of the selected photo, and the settings (recipe at the keyframes,
// deflicker, light trails, video).

struct TimelapseView: View {
    @EnvironmentObject var tl: TimelapseModel
    @Environment(\.undoManager) private var undoManager
    @State private var tab = "adjust"
    /// iPhone (and iPad upright): the column shown
    @AppStorage("AstroStudio.tl.part") private var part = 1

    var body: some View {
        VStack(spacing: 0) {
            TLToolbar()
            Divider()
            if tl.hasFrames {
                // (iPad: the table of the photos wide enough for its columns)
                ToolColumns(split: "timelapse", left: ToolPart(title: L("写真"), minWidth: 460, idealWidth: 560, pad: 560),
                            center: ToolPart(title: L("プレビュー"), minWidth: 420),
                            right: ToolPart(title: L("設定"), minWidth: 330, idealWidth: 360, maxWidth: 460, pad: 380),
                            part: $part) {
                    VStack(spacing: 0) {
                        TLFrameTable()
                        Divider()
                        TLBrightnessGraph()
                            .frame(height: 190)
                    }
                } centerView: {
                    TLPreview()
                } rightView: {
                    TLSettingsPanel(tab: $tab)
                }
            } else {
                TLEmptyState()
            }
            Divider()
            TLStatusBar()
        }
        .sheet(isPresented: $tl.showKeyframeWizard) { TLKeyframeWizard().environmentObject(tl) }
        // the undo goes to this window (⌘Z after the sheet is closed)
        .sheet(isPresented: $tl.showCopySheet) { TLCopyKeyframesSheet(undo: undoManager).environmentObject(tl) }
        // iPhone / iPad: the screen stays on during an export
        .onChange(of: tl.rendering) { on in KeepAwake.set("timelapse", on) }
    }
}

// MARK: - toolbar / status

/// 適用（再計算） button with its state: ● orange = changes not applied yet, ✓ = applied
private struct TLApplyButton: View {
    @EnvironmentObject var tl: TimelapseModel
    let title: String
    let icon: String
    let color: Color
    let dirty: Bool
    let applied: Bool
    let action: () -> Void

    var body: some View {
        Button(action: action) {
            HStack(spacing: 4) {
                Image(systemName: icon).foregroundStyle(color)
                Text(title)
                if dirty {
                    Circle().fill(Color.orange).frame(width: 7, height: 7)
                } else if applied {
                    Image(systemName: "checkmark").font(.caption2.bold()).foregroundStyle(.green)
                }
            }
        }
        .disabled(!tl.hasFrames || tl.busy || tl.brightness.measured.compactMap { $0 }.count < 2)
    }
}

private struct TLToolbar: View {
    @EnvironmentObject var tl: TimelapseModel

    var body: some View {
        HStack(spacing: 10) {
            Button { tl.chooseFolder() } label: { Label(L("フォルダ…"), systemImage: "folder") }
            Menu {
                Button(L("プロジェクトを開く…")) { tl.openProject() }
                Button(L("プロジェクトを保存")) { tl.saveProject() }
                Button(L("名前を付けて保存…")) { tl.saveProject(saveAs: true) }
            } label: { Label(L("プロジェクト"), systemImage: "doc") }
                .fixedSize()
            Divider().frame(height: 20)
            Button { tl.analyze(all: false) } label: { Label(L("明るさを測定"), systemImage: "chart.xyaxis.line") }
                .disabled(!tl.hasFrames || tl.busy)
                .help(L("現像した各フレームの明るさを測ります（デフリッカー・キーフレームウィザードに使います）"))
            Button { tl.showKeyframeWizard = true } label: { Label(L("キーフレーム…"), systemImage: "wand.and.stars") }
                .disabled(!tl.hasFrames)
            TLApplyButton(title: "Auto Transition", icon: "point.topleft.down.to.point.bottomright.curvepath",
                          color: TLColors.transition, dirty: tl.transitionDirty,
                          applied: tl.project.applied.transitionDate != nil) { tl.applyTransition() }
                .help(L("Auto Transition を計算し直して適用します（写真のプレビュー・書き出しに反映）"))
            TLApplyButton(title: L("デフリッカー"), icon: "waveform.path.ecg", color: TLColors.deflicker, dirty: tl.deflickerDirty,
                          applied: tl.project.applied.deflickerDate != nil) { tl.applyDeflicker() }
                .help(L("デフリッカーを計算し直して適用します（写真のプレビュー・書き出しに反映）"))
            HStack(spacing: 2) {
                Button { tl.selectKeyframe(next: false) } label: { Image(systemName: "chevron.left") }
                    .help(L("前のキーフレーム"))
                Button { if let s = tl.selection { tl.toggleKeyframe(s) } } label: {
                    Image(systemName: tl.editingKeyframe ? "diamond.fill" : "diamond")
                }
                .help(L("選んでいるフレームをキーフレームにする / やめる"))
                Button { tl.selectKeyframe(next: true) } label: { Image(systemName: "chevron.right") }
                    .help(L("次のキーフレーム"))
                Button { tl.copyOnlyStep = nil; tl.showCopySheet = true } label: { Image(systemName: "doc.on.doc") }
                    .help(L("選んでいるフレームの調整を、すべてまたは選んだキーフレームへコピー"))
                    .disabled(tl.copyTargets(from: tl.selection ?? 0).isEmpty)
            }
            .disabled(!tl.hasFrames)
            Spacer()
            Button { tl.chooseOutputAndRender() } label: { Label(L("書き出し…"), systemImage: "film") }
                .keyboardShortcut("e", modifiers: [.command, .option])
                .disabled(!tl.hasFrames || tl.busy)
        }
        .padding(.horizontal, 12)
        .padding(.vertical, 8)
        .scrollsSidewaysOnPhone()
    }
}

private struct TLStatusBar: View {
    @EnvironmentObject var tl: TimelapseModel
    /// the warning being read (it stays on the screen when the job has moved on meanwhile)
    @State private var reading: String?
    #if os(iOS)
    @Environment(\.horizontalSizeClass) private var sizeClass
    #endif

    var body: some View {
        Group {
            #if os(iOS)
            if sizeClass == .compact && tl.busy { phone } else { wide }
            #else
            wide
            #endif
        }
        .alert(L("処理が進みにくくなっています"), isPresented: Binding(get: { reading != nil }, set: { if !$0 { reading = nil } })) {
            Button("OK") { reading = nil }
        } message: {
            Text(reading ?? "")
        }
    }

    #if os(iOS)
    /// iPhone, a job running: the bar and 中止 above, what is done over the whole width below; the warning is a button
    /// (beside the rest there was room for its sign only)
    private var phone: some View {
        VStack(alignment: .leading, spacing: 4) {
            HStack(spacing: 10) {
                ProgressView(value: tl.progress)
                if !tl.stallNote.isEmpty {
                    Button { reading = tl.stallNote } label: {
                        Label(L("理由を見る"), systemImage: "exclamationmark.triangle.fill").font(.caption)
                    }
                    .tint(.orange)
                    .fixedSize()
                }
                Button(L("中止")) { tl.cancel() }.fixedSize()
            }
            .buttonStyle(.bordered)
            .controlSize(.small)
            Text(tl.status).font(.caption).foregroundStyle(.secondary).lineLimit(2)
                .frame(maxWidth: .infinity, alignment: .leading)
        }
        .padding(.horizontal, 12)
        .frame(height: 72)
    }
    #endif

    private var wide: some View {
        HStack(spacing: 10) {
            if tl.busy {
                ProgressView(value: tl.progress).frame(width: 180)
                Button(L("中止")) { tl.cancel() }.controlSize(.small)
            }
            Text(tl.status).font(.caption).foregroundStyle(.secondary).lineLimit(1).help(tl.status)
            if !tl.stallNote.isEmpty {
                Label(tl.stallNote, systemImage: "exclamationmark.triangle.fill")
                    .font(.caption)
                    .foregroundStyle(.orange)
                    .lineLimit(2)
                    .help(tl.stallNote)
                    .onTapGesture { reading = tl.stallNote }  // (all of it, where it is cut off)
            }
            Spacer()
            if tl.hasFrames {
                let v = tl.videoSize
                let t = TLTiming(output: tl.project.output, frames: tl.frames)
                Text(L("%@×%@  %@ fps  %@ フレーム  ", Int(v.width), Int(v.height), tl.project.output.fps, t.videoFrames)
                     + String(format: L("%.1f 秒"), t.seconds))
                    .font(.caption.monospacedDigit()).foregroundStyle(.secondary)
            }
        }
        .padding(.horizontal, 12)
        .frame(height: StatusBar.twoLines)  // (a fixed height: the picture above must not move)
    }
}

private struct TLEmptyState: View {
    @EnvironmentObject var tl: TimelapseModel

    var body: some View {
        VStack(spacing: 14) {
            Image(systemName: "timelapse").font(.system(size: 48)).foregroundStyle(.secondary)
            Text(L("タイムラプスの写真が入ったフォルダを開いてください")).font(.title3)
            Text(L("RAW（各社）・DNG・JPEG・TIFF・FITS・PNG・HEIC。RAW と JPEG が混在する場合は RAW を使います。\n")
                 + L("撮影時刻・シャッター速度・絞り・ISO を読み取り、露出の変化（Holy Grail）とちらつきを補正できます。"))
                .font(.callout).foregroundStyle(.secondary).multilineTextAlignment(.center)
            HStack {
                Button(L("フォルダを開く…")) { tl.chooseFolder() }.keyboardShortcut(.defaultAction)
                Button(L("プロジェクトを開く…")) { tl.openProject() }
            }
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        .padding(40)
    }
}

// MARK: - colors (the table and the graph use the same)

enum TLColors {
    static let measured = Color.gray
    static let holyGrail = Color.orange
    static let transition = Color.purple
    static let deflicker = Color.blue
    static let result = Color.green
    static let keyframe = Color.yellow
}

// MARK: - frame table

private struct TLFrameTable: View {
    @EnvironmentObject var tl: TimelapseModel
    @AppStorage("AstroStudio.tl.thumbnails") private var thumbnails = true

    private static let time: DateFormatter = {
        let f = DateFormatter()
        f.dateFormat = "HH:mm:ss"
        return f
    }()

    private func ev(_ v: Double?) -> String {
        guard let v else { return "—" }
        return String(format: "%+.2f", v)
    }

    private func value(_ list: [Double], _ i: Int) -> Double? { i < list.count ? list[i] : nil }
    private func value(_ list: [Double?], _ i: Int) -> Double? { i < list.count ? list[i] : nil }

    /// corrections of 0 are shown faintly
    private func correction(_ v: Double?, _ c: Color) -> some View {
        Text(v.map { abs($0) < 0.005 ? "0" : String(format: "%+.2f", $0) } ?? "—")
            .monospacedDigit()
            .foregroundStyle(v.map { abs($0) < 0.005 } ?? true ? c.opacity(0.45) : c)
    }

    #if os(iOS)
    @Environment(\.horizontalSizeClass) private var sizeClass
    #endif

    var body: some View {
        VStack(spacing: 0) {
            title
            Divider()
            photos
        }
    }

    /// the number of the photos and the filter: the keyframes only
    private var title: some View {
        HStack(spacing: 6) {
            Text(tl.keyframesOnly ? L("キーフレーム %@ 枚", tl.listedFrames.count) : L("写真 %@ 枚", tl.frames.count))
                .font(.caption.bold())
                .foregroundStyle(.secondary)
                .lineLimit(1)
            Spacer(minLength: 4)
            Button { tl.keyframesOnly.toggle() } label: {
                Image(systemName: tl.keyframesOnly ? "line.3.horizontal.decrease.circle.fill" : "line.3.horizontal.decrease.circle")
                    .foregroundStyle(tl.keyframesOnly ? Color.accentColor : Color.secondary)
                    #if os(iOS)
                    .font(.title3)
                    .frame(width: 44, height: 30)
                    .contentShape(Rectangle())
                    #endif
            }
            .buttonStyle(.plain)
            .help(L("キーフレームだけを表示"))
            .accessibilityLabel(L("キーフレームだけを表示"))
        }
        .padding(.horizontal, 10)
        .padding(.vertical, 3)
    }

    @ViewBuilder private var photos: some View {
        #if os(iOS)
        if sizeClass == .compact {
            compactList
        } else {
            // the column made narrow: the rows of the iPhone (the table's columns need about 520 points)
            GeometryReader { geo in
                if geo.size.width < 500 { compactList } else { table }
            }
        }
        #else
        table
        #endif
    }

    #if os(iOS)
    /// iPhone: a table would show its first column only — a row of two lines per photo
    private var compactList: some View {
        ScrollViewReader { proxy in
            List(tl.listedFrames) { f in
                TLFrameRow(frame: f, thumbnails: thumbnails, time: f.date.map { Self.time.string(from: $0) } ?? "—")
                    .contentShape(Rectangle())
                    .onTapGesture { tl.selection = f.id }
                    .listRowBackground(tl.selection == f.id ? Color.accentColor.opacity(0.22) : Color.clear)
                    .id(f.id)
            }
            .listStyle(.plain)
            .onChange(of: tl.selection) { s in if let s { withAnimation { proxy.scrollTo(s) } } }
        }
    }
    #endif

    private var table: some View {
        let b = tl.brightness
        return Table(tl.listedFrames, selection: Binding(get: { tl.selection }, set: { tl.selection = $0 })) {
            TableColumn("◆") { f in
                Button { tl.toggleKeyframe(f.id) } label: {
                    Image(systemName: tl.project.keyframeIndex(at: f.id) != nil ? "diamond.fill" : "diamond")
                        .foregroundStyle(tl.project.keyframeIndex(at: f.id) != nil ? TLColors.keyframe : Color.secondary.opacity(0.4))
                }
                .buttonStyle(.plain)
            }
            .width(22)
            // (a Table takes at most 10 columns: the thumbnail shares the column of the number)
            TableColumn("#") { f in
                HStack(spacing: 4) {
                    if thumbnails {
                        FileThumbnail(path: f.path)
                            .help(f.name)
                    }
                    Text("\(f.id + 1)").monospacedDigit()
                }
            }
            .width(min: thumbnails ? 72 : 30, ideal: thumbnails ? 80 : 38)
            TableColumn(L("ファイル")) { f in Text(f.name).lineLimit(1) }
                .width(min: 80, ideal: 105, max: 180)
            TableColumn(L("時刻")) { f in Text(f.date.map { Self.time.string(from: $0) } ?? "—").monospacedDigit() }
                .width(min: 54, ideal: 60)
            TableColumn(L("露出")) { f in
                Text([f.apertureText, f.shutter == nil ? nil : f.shutterText,
                      f.iso.map { "ISO\(Int($0))" }].compactMap { $0 }.joined(separator: " "))
                    .monospacedDigit().lineLimit(1)
            }
            .width(min: 70, ideal: 95, max: 150)
            TableColumn(L("測定")) { f in
                Text(ev(value(b.measured, f.id))).monospacedDigit().foregroundStyle(TLColors.measured)
            }
            .width(min: 44, ideal: 50)
            TableColumn("HG") { f in correction(value(b.holyGrail, f.id), TLColors.holyGrail) }
                .width(min: 40, ideal: 46)
            TableColumn(L("移行")) { f in correction(value(b.transition, f.id), TLColors.transition) }
                .width(min: 40, ideal: 46)
            TableColumn(L("デフリッカー")) { f in
                let d = value(b.deflicker, f.id).map { $0 + (value(b.visual, f.id) ?? 0) }
                correction(d, TLColors.deflicker)
            }
            .width(min: 50, ideal: 60)
            TableColumn(L("結果")) { f in
                Text(ev(value(b.result, f.id))).monospacedDigit().foregroundStyle(TLColors.result)
            }
            .width(min: 44, ideal: 50)
        }
        .font(.caption)
        .contextMenu {
            Toggle(L("サムネイルを表示"), isOn: $thumbnails)
        }
    }
}

#if os(iOS)
/// a photo of the time-lapse in two lines (iPhone): ◆, the thumbnail, number, file, time; exposure, measured, result
private struct TLFrameRow: View {
    @EnvironmentObject var tl: TimelapseModel
    let frame: TLFrame
    let thumbnails: Bool
    let time: String

    private func ev(_ list: [Double?]) -> String {
        guard frame.id < list.count, let v = list[frame.id] else { return "—" }
        return String(format: "%+.2f", v)
    }

    private var exposure: String {
        [frame.apertureText, frame.shutter == nil ? nil : frame.shutterText, frame.iso.map { "ISO\(Int($0))" }]
            .compactMap { $0 }.joined(separator: " ")
    }

    var body: some View {
        let key = tl.project.keyframeIndex(at: frame.id) != nil
        let b = tl.brightness
        HStack(spacing: 8) {
            Button { tl.toggleKeyframe(frame.id) } label: {
                Image(systemName: key ? "diamond.fill" : "diamond")
                    .foregroundStyle(key ? TLColors.keyframe : Color.secondary.opacity(0.4))
            }
            .buttonStyle(.plain)
            if thumbnails { FileThumbnail(path: frame.path) }
            VStack(alignment: .leading, spacing: 2) {
                HStack(spacing: 6) {
                    Text("\(frame.id + 1)").monospacedDigit().bold()
                    Text(frame.name).lineLimit(1)
                    Spacer(minLength: 4)
                    Text(time).monospacedDigit().foregroundStyle(.secondary)
                }
                HStack(spacing: 8) {
                    Text(exposure).monospacedDigit().lineLimit(1).foregroundStyle(.secondary)
                    Spacer(minLength: 4)
                    Text(ev(b.measured)).monospacedDigit().foregroundStyle(TLColors.measured)
                    Text(ev(b.result)).monospacedDigit().foregroundStyle(TLColors.result)
                }
            }
        }
        .font(.caption)
    }
}
#endif

// MARK: - brightness graph

private struct TLBrightnessGraph: View {
    @EnvironmentObject var tl: TimelapseModel

    var body: some View {
        VStack(alignment: .leading, spacing: 2) {
            HStack(spacing: 10) {
                legend(TLColors.measured, L("測定"), dashed: false)
                legend(TLColors.holyGrail, L("HG 補正後"), dashed: false)
                legend(TLColors.deflicker, L("なめらかな明るさ"), dashed: true)
                legend(TLColors.transition, L("Auto Transition の目標"), dashed: true)
                legend(TLColors.result, L("結果（適用済み）"), dashed: false)
                if tl.transitionDirty || tl.deflickerDirty {
                    legend(TLColors.result.opacity(0.6), L("未適用の計算"), dashed: true)
                }
                Spacer()
                Image(systemName: "diamond.fill").font(.caption2).foregroundStyle(TLColors.keyframe)
                Text(L("キーフレーム")).font(.caption2).foregroundStyle(.secondary)
            }
            .padding(.horizontal, 8)
            .padding(.top, 4)
            .scrollsSidewaysOnPhone()
            GeometryReader { geo in
                Canvas { ctx, size in draw(ctx, size) }
                    .contentShape(Rectangle())
                    .gesture(DragGesture(minimumDistance: 0).onChanged { g in
                        let n = tl.frames.count
                        guard n > 0, geo.size.width > 0 else { return }
                        let x = min(max(0, g.location.x - 44), geo.size.width - 52)
                        tl.selection = min(n - 1, max(0, Int((x / max(1, geo.size.width - 52) * CGFloat(n - 1)).rounded())))
                    })
            }
        }
        .background(Color.astroTextBackground.opacity(0.4))
    }

    private func legend(_ c: Color, _ t: String, dashed: Bool) -> some View {
        HStack(spacing: 3) {
            Canvas { ctx, sz in
                var p = Path()
                p.move(to: CGPoint(x: 0, y: sz.height / 2))
                p.addLine(to: CGPoint(x: sz.width, y: sz.height / 2))
                ctx.stroke(p, with: .color(c), style: StrokeStyle(lineWidth: 2, dash: dashed ? [3, 2] : []))
            }
            .frame(width: 14, height: 6)
            Text(t).font(.caption2).foregroundStyle(.secondary)
        }
    }

    private func line(_ ctx: GraphicsContext, _ values: [Double?], _ n: Int, color: Color, dashed: Bool, width: CGFloat,
                      x: (Int) -> CGFloat, y: (Double) -> CGFloat) {
        var p = Path()
        var open = false
        for i in 0..<min(n, values.count) {
            guard let v = values[i] else { open = false; continue }
            let pt = CGPoint(x: x(i), y: y(v))
            if open { p.addLine(to: pt) } else { p.move(to: pt); open = true }
        }
        ctx.stroke(p, with: .color(color), style: StrokeStyle(lineWidth: width, dash: dashed ? [4, 3] : []))
    }

    private func draw(_ ctx: GraphicsContext, _ size: CGSize) {
        let b = tl.brightness
        let n = tl.frames.count
        guard n > 0 else { return }
        // top: brightness, bottom: the corrections (EV)
        let top = CGRect(x: 44, y: 12, width: max(1, size.width - 52), height: max(1, (size.height - 24) * 0.62))
        let bottom = CGRect(x: 44, y: top.maxY + 10, width: top.width, height: max(1, size.height - top.maxY - 14))
        func px(_ i: Int) -> CGFloat { top.minX + top.width * CGFloat(n > 1 ? Double(i) / Double(n - 1) : 0.5) }
        let hgCurve: [Double?] = (0..<n).map { i in
            i < b.measured.count ? b.measured[i].map { $0 + b.holyGrail[i] + (i < b.exposure.count ? b.exposure[i] : 0) } : nil
        }
        let hasHG = b.holyGrail.contains { $0 != 0 }
        let showTarget = tl.project.deflicker.autoTransition || tl.project.deflicker.leveling > 0
        let dirty = tl.transitionDirty || tl.deflickerDirty
        let p = tl.pending
        let curves: [[Double?]] = [b.measured, hasHG ? hgCurve : [], b.smooth, showTarget ? b.target : [], b.result,
                                   dirty ? p.result : []]
        let all = curves.flatMap { $0.compactMap { $0 } }
        var lo = all.min() ?? -4, hi = all.max() ?? 0
        if hi - lo < 0.5 { lo -= 0.25; hi += 0.25 }
        func py(_ v: Double) -> CGFloat { top.maxY - top.height * CGFloat((v - lo) / (hi - lo)) }
        let corr = b.holyGrail + b.transition + zip(b.deflicker, b.visual).map { $0 + $1 }
            + (dirty ? p.transition + zip(p.deflicker, p.visual).map { $0 + $1 } : [])
        let cmax = max(0.25, corr.map(abs).max() ?? 0.25)
        func cy(_ v: Double) -> CGFloat { bottom.midY - bottom.height / 2 * CGFloat(v / cmax) }

        // frames and grid
        for r in [top, bottom] {
            ctx.stroke(Path(roundedRect: r, cornerRadius: 2), with: .color(.secondary.opacity(0.2)), lineWidth: 0.5)
        }
        var grid = Path()
        var e = lo.rounded(.up)
        let stepEV = max(1, ((hi - lo) / 6).rounded(.up))
        while e <= hi {
            grid.move(to: CGPoint(x: top.minX, y: py(e)))
            grid.addLine(to: CGPoint(x: top.maxX, y: py(e)))
            ctx.draw(Text(String(format: "%+.0f", e)).font(.system(size: 9)).foregroundColor(.secondary),
                     at: CGPoint(x: top.minX - 4, y: py(e)), anchor: .trailing)
            e += stepEV
        }
        var zero = Path()
        zero.move(to: CGPoint(x: bottom.minX, y: bottom.midY))
        zero.addLine(to: CGPoint(x: bottom.maxX, y: bottom.midY))
        ctx.stroke(grid, with: .color(.secondary.opacity(0.15)), lineWidth: 0.5)
        ctx.stroke(zero, with: .color(.secondary.opacity(0.4)), lineWidth: 0.5)
        ctx.draw(Text(L("明るさ EV")).font(.system(size: 9)).foregroundColor(.secondary),
                 at: CGPoint(x: 2, y: top.minY - 2), anchor: .topLeading)
        ctx.draw(Text(L("補正 EV")).font(.system(size: 9)).foregroundColor(.secondary),
                 at: CGPoint(x: 2, y: bottom.minY), anchor: .topLeading)
        ctx.draw(Text(String(format: "±%.1f", cmax)).font(.system(size: 9)).foregroundColor(.secondary),
                 at: CGPoint(x: bottom.minX - 4, y: bottom.minY + 6), anchor: .trailing)

        // keyframes
        for k in tl.project.keyframes {
            let x = px(k.frame)
            var l = Path()
            l.move(to: CGPoint(x: x, y: top.minY))
            l.addLine(to: CGPoint(x: x, y: bottom.maxY))
            ctx.stroke(l, with: .color(TLColors.keyframe.opacity(0.5)), style: StrokeStyle(lineWidth: 1, dash: [3, 3]))
        }
        // brightness curves
        line(ctx, b.measured, n, color: TLColors.measured, dashed: false, width: 1.2, x: px, y: py)
        if hasHG { line(ctx, hgCurve, n, color: TLColors.holyGrail, dashed: false, width: 1.2, x: px, y: py) }
        line(ctx, b.smooth, n, color: TLColors.deflicker, dashed: true, width: 1.4, x: px, y: py)
        if showTarget { line(ctx, b.target, n, color: TLColors.transition, dashed: true, width: 1.6, x: px, y: py) }
        if dirty { line(ctx, p.result, n, color: TLColors.result.opacity(0.6), dashed: true, width: 1.4, x: px, y: py) }
        line(ctx, b.result, n, color: TLColors.result, dashed: false, width: 1.8, x: px, y: py)
        // the keyframe levels Auto Transition goes through
        for k in b.keyLevels {
            let c = CGPoint(x: px(k.frame), y: py(k.value))
            ctx.fill(Path(ellipseIn: CGRect(x: c.x - 3.5, y: c.y - 3.5, width: 7, height: 7)), with: .color(TLColors.transition))
        }
        // corrections
        let opt: (([Double]) -> [Double?]) = { $0.map { Optional($0) } }
        if hasHG { line(ctx, opt(b.holyGrail), n, color: TLColors.holyGrail, dashed: false, width: 1.2, x: px, y: cy) }
        line(ctx, opt(b.transition), n, color: TLColors.transition, dashed: false, width: 1.2, x: px, y: cy)
        line(ctx, opt(b.deflicker), n, color: TLColors.deflicker, dashed: false, width: 1.2, x: px, y: cy)
        if b.visual.contains(where: { $0 != 0 }) {
            line(ctx, opt(b.visual), n, color: TLColors.deflicker, dashed: true, width: 1.2, x: px, y: cy)
        }
        // the calculation not applied yet (thin dashed)
        if tl.transitionDirty {
            line(ctx, opt(p.transition), n, color: TLColors.transition.opacity(0.55), dashed: true, width: 1, x: px, y: cy)
        }
        if tl.deflickerDirty {
            line(ctx, opt(zip(p.deflicker, p.visual).map { $0 + $1 }), n, color: TLColors.deflicker.opacity(0.55), dashed: true,
                 width: 1, x: px, y: cy)
        }
        // keyframe diamonds
        for k in tl.project.keyframes {
            let x = px(k.frame)
            var d = Path()
            d.move(to: CGPoint(x: x, y: top.minY - 7))
            d.addLine(to: CGPoint(x: x + 5, y: top.minY - 2))
            d.addLine(to: CGPoint(x: x, y: top.minY + 3))
            d.addLine(to: CGPoint(x: x - 5, y: top.minY - 2))
            d.closeSubpath()
            ctx.fill(d, with: .color(TLColors.keyframe))
            ctx.stroke(d, with: .color(.black.opacity(0.5)), lineWidth: 0.5)
        }
        // selection
        if let s = tl.selection {
            var l = Path()
            l.move(to: CGPoint(x: px(s), y: top.minY))
            l.addLine(to: CGPoint(x: px(s), y: bottom.maxY))
            ctx.stroke(l, with: .color(.accentColor), lineWidth: 1.5)
        }
        if all.isEmpty {
            ctx.draw(Text(L("「明るさを測定」で明るさのグラフが表示されます")).font(.caption).foregroundColor(.secondary),
                     at: CGPoint(x: top.midX, y: top.midY))
        }
    }
}

// MARK: - preview (photo / video)

private struct TLPreview: View {
    @EnvironmentObject var tl: TimelapseModel
    @State private var video = false
    @AppStorage("AstroStudio.tl.histogram") private var showHistogram = true
    #if os(iOS)
    @Environment(\.horizontalSizeClass) private var sizeClass
    private var phone: Bool { sizeClass == .compact }
    #else
    private var phone: Bool { false }
    #endif

    var body: some View {
        VStack(spacing: 0) {
            if video {
                TLVideoScreen(player: tl.player)
                TLVideoControls(player: tl.player)
                if showHistogram { TLVideoHistogram(player: tl.player) }
            } else {
                photo
                photoTools
                if showHistogram {
                    HistogramView(histogram: tl.compare == .before && !tl.wholePhoto ? tl.beforeHistogram : tl.afterHistogram,
                                  title: tl.compare == .before && !tl.wholePhoto ? L("（調整前）") : L("（調整後）"), height: 64)
                }
            }
            Divider()
            modeBar
        }
    }

    /// photo / video, comparison, histogram on / off
    private var modeBar: some View {
        HStack(spacing: 8) {
            Picker("", selection: $video) {
                Label(L("写真"), systemImage: "photo").tag(false)
                Label(phone ? L("動画") : L("動画プレビュー"), systemImage: "play.rectangle").tag(true)
            }
            .pickerStyle(.segmented)
            .labelsHidden()
            .fixedSize()
            if video {
                TLVideoComparePicker(player: tl.player)
            } else if !tl.wholePhoto {
                CompareSwitch(choices: TLCompare.photo, selection: $tl.compare, maxWidth: 250)
                .help(L("調整前 = 現像だけ（レシピ・露出の補正・デフリッカーなし）"))
            }
            Spacer()
            Toggle(isOn: $showHistogram) { Image(systemName: "chart.bar.xaxis") }
                .toggleStyle(.button)
                .help(L("ヒストグラムを表示する"))
        }
        .padding(.horizontal, 8)
        .padding(.vertical, 5)
    }

    private var photo: some View {
        ZStack {
            Color.black.opacity(0.9)
            if tl.preview.after != nil {
                ZoomableImageView(content: tl.preview, mode: tl.wholePhoto ? .after : tl.compare, controller: tl.controller,
                                  tool: tl.framing ? (tl.cropTool as CanvasTool) : (tl.groundEditing ? (tl.groundTool as CanvasTool) : nil))
            } else if !tl.previewMessage.isEmpty {
                Text(tl.previewMessage).foregroundStyle(.secondary).padding()
            }
            VStack {
                HStack(alignment: .top) {
                    if !tl.wholePhoto { TLCorrectionBadges() }
                    if tl.groundEditing {
                        Text(L("稜線をクリックして点を置き、ドラッグで動かします。⌥ クリックで点を消します。オレンジの部分（地上）は、スターエンハンスとカブリ補正が処理しません"))
                            .font(.caption)
                            .padding(6)
                            .background(.black.opacity(0.6), in: RoundedRectangle(cornerRadius: 6))
                            .foregroundStyle(.white)
                            .frame(maxWidth: 420, alignment: .leading)
                    }
                    Spacer()
                    if tl.previewBusy { ProgressView().controlSize(.small) }
                }
                .padding(8)
                Spacer()
                if phone && !tl.wholePhoto { TLCompareCaption(mode: tl.compare) }
            }
        }
    }

    private var photoTools: some View {
        HStack(spacing: 10) {
            Toggle(isOn: $tl.framing) { Label(L("動画にする範囲"), systemImage: "crop") }
                .toggleStyle(.button)
                .help(L("写真全体を表示して、動画にする範囲（切り抜き・傾き）を枠で指定します"))
            if tl.framing {
                Button { tl.cropRotate90(clockwise: false) } label: { Image(systemName: "rotate.left") }
                Button { tl.cropRotate90(clockwise: true) } label: { Image(systemName: "rotate.right") }
                Button(L("リセット")) { tl.resetCrop() }
            }
            Toggle(isOn: $tl.groundEditing) {
                Label(tl.project.ground.count >= 2 ? L("地上マスク ✓") : L("地上マスク"), systemImage: "mountain.2")
            }
            .toggleStyle(.button)
            .help(L("写真全体を表示して、山の稜線をなぞって地上の範囲を指定します。スターエンハンスとカブリ補正は地上を処理せず、光跡も地上には付けません"))
            if tl.groundEditing && !tl.project.ground.isEmpty {
                Button(L("消す")) { tl.clearGround() }
                    .help(L("地上マスクを消す"))
            }
            Spacer()
            if let s = tl.selection, s < tl.frames.count {
                Text("\(s + 1) / \(tl.frames.count)  \(tl.frames[s].name)").font(.caption).foregroundStyle(.secondary).lineLimit(1)
            }
            ViewerZoomBar(controller: tl.controller)
        }
        .padding(.horizontal, 8)
        .padding(.vertical, 4)
        .scrollsSidewaysOnPhone()
    }
}

private struct TLVideoComparePicker: View {
    @ObservedObject var player: TLVideoPreview

    var body: some View {
        CompareSwitch(choices: TLCompare.video, selection: $player.compare, maxWidth: 320)
    }
}

// MARK: before / after switches

struct CompareChoice<Value: Hashable>: Identifiable {
    let value: Value
    let title: String
    let icon: String
    /// place among the icons (before, both, after — as they are on the picture)
    let place: Int
    var id: Value { value }
}

/// The switch before / both / after: names on the Mac and on iPad where they fit; icons on iPhone (the names were
/// cut off): ○ before, ◑ both halves, ● after
struct CompareSwitch<Value: Hashable>: View {
    let choices: [CompareChoice<Value>]
    @Binding var selection: Value
    var maxWidth: CGFloat = 250
    #if os(iOS)
    @Environment(\.horizontalSizeClass) private var sizeClass
    #endif

    private var names: some View {
        Picker("", selection: $selection) {
            ForEach(choices) { Text($0.title).tag($0.value) }
        }
        .pickerStyle(.segmented)
        .labelsHidden()
    }

    #if os(iOS)
    /// buttons, not a segmented picker: the picker let go of the finger whenever the view was drawn anew under it
    /// (a preview finished, the video went on), and its parts were small
    private var icons: some View {
        let width: CGFloat = choices.count > 3 ? 40 : 46
        return HStack(spacing: 0) {
            ForEach(choices.sorted { $0.place < $1.place }) { c in
                Button { selection = c.value } label: {
                    Image(systemName: c.icon)
                        .font(.system(size: 16))
                        .foregroundStyle(selection == c.value ? Color.white : Color.primary)
                        .frame(width: width, height: 34)
                        .background(selection == c.value ? Color.accentColor : Color.clear, in: RoundedRectangle(cornerRadius: 7))
                        .contentShape(Rectangle().inset(by: -5))
                }
                .buttonStyle(.plain)
                .accessibilityLabel(c.title)
                .accessibilityAddTraits(selection == c.value ? .isSelected : [])
            }
        }
        .background(Color.secondary.opacity(0.18), in: RoundedRectangle(cornerRadius: 8))
        .fixedSize()
    }
    #endif

    var body: some View {
        #if os(iOS)
        if sizeClass == .compact {
            icons
        } else {
            ViewThatFits(in: .horizontal) {
                names.fixedSize()
                icons
            }
        }
        #else
        names.frame(maxWidth: maxWidth)
        #endif
    }
}

private enum TLCompare {
    static var photo: [CompareChoice<CompareMode>] {
        [CompareChoice(value: .after, title: L("調整後"), icon: "circle.fill", place: 2),
         CompareChoice(value: .split, title: L("左右で比較"), icon: "circle.righthalf.filled", place: 1),
         CompareChoice(value: .before, title: L("調整前"), icon: "circle", place: 0)]
    }

    static var video: [CompareChoice<TLVideoPreview.Compare>] {
        TLVideoPreview.Compare.allCases.map { c in
            switch c {
            case .after: return CompareChoice(value: c, title: c.label, icon: "circle.fill", place: 2)
            case .before: return CompareChoice(value: c, title: c.label, icon: "circle", place: 0)
            case .split: return CompareChoice(value: c, title: c.label, icon: "circle.righthalf.filled", place: 1)
            case .side: return CompareChoice(value: c, title: c.label, icon: "rectangle.split.2x1", place: 3)
            }
        }
    }
}

/// iPhone: which side of the picture is which, in words (the switch has only icons)
private struct TLCompareCaption: View {
    let mode: CompareMode

    private func label(_ t: String) -> some View {
        Text(t).font(.caption2.bold()).padding(.horizontal, 6).padding(.vertical, 2)
            .background(.black.opacity(0.55), in: RoundedRectangle(cornerRadius: 4)).foregroundStyle(.white)
    }

    var body: some View {
        HStack {
            if mode != .after { label(L("調整前")) }
            Spacer()
            if mode != .before { label(L("調整後")) }
        }
        .padding(6)
        .allowsHitTesting(false)
    }
}

#if os(iOS)
/// iPhone: the photo over the settings (its own page is a flick away: every look at the result left the place in
/// the settings). It stays while the settings scroll below; the line under it makes it larger or smaller, the
/// button at the right hides it.
private struct TLSmallPreview: View {
    @EnvironmentObject var tl: TimelapseModel
    /// the screen upright: above the settings; on its side: beside them
    let above: Bool
    let room: CGSize
    @StateObject private var viewer = ViewerController()
    @AppStorage("AstroStudio.tl.smallPreview") private var shown = true
    @AppStorage("AstroStudio.tl.smallPreviewHeight") private var height = 200.0
    @State private var dragStart: Double?

    private var tallest: Double { max(110, Double(room.height) * 0.55) }
    private var fitted: CGFloat { CGFloat(min(tallest, max(100, height))) }

    var body: some View {
        VStack(spacing: 0) {
            if shown {
                picture.frame(height: above ? fitted : nil)
                if above { grip }
            }
            bar
            if above { Divider() } else if !shown { Spacer(minLength: 0) }
        }
        .frame(width: above ? nil : (shown ? room.width * 0.45 : 200))
    }

    private var picture: some View {
        ZStack {
            Color.black
            if tl.preview.after != nil {
                ZoomableImageView(content: tl.preview, mode: tl.wholePhoto ? .after : tl.compare, controller: viewer)
            } else if !tl.previewMessage.isEmpty {
                Text(tl.previewMessage).font(.caption).foregroundStyle(.secondary).padding()
            }
            VStack {
                HStack {
                    Spacer()
                    if tl.previewBusy { ProgressView().controlSize(.small).tint(.white).padding(6) }
                }
                Spacer()
                if !tl.wholePhoto { TLCompareCaption(mode: tl.compare) }
            }
        }
        .clipped()
    }

    /// dragged up or down: the height of the picture
    private var grip: some View {
        Capsule().fill(Color.secondary.opacity(dragStart == nil ? 0.5 : 0.9))
            .frame(width: 44, height: 5)
            .frame(maxWidth: .infinity)
            .frame(height: 18)
            .contentShape(Rectangle())
            .highPriorityGesture(
                DragGesture(minimumDistance: 1, coordinateSpace: .global)
                    .onChanged { g in
                        let from = dragStart ?? Double(fitted)
                        dragStart = from
                        height = min(tallest, max(100, from + Double(g.translation.height)))
                    }
                    .onEnded { _ in dragStart = nil }
            )
            .accessibilityLabel(L("プレビューの大きさ"))
    }

    private var bar: some View {
        HStack(spacing: 4) {
            if shown {
                CompareSwitch(choices: TLCompare.photo, selection: $tl.compare).disabled(tl.wholePhoto)
            } else {
                Text(L("プレビュー")).font(.caption).foregroundStyle(.secondary)
            }
            Spacer(minLength: 4)
            if let s = tl.selection, s < tl.frames.count, above {
                Text("\(s + 1) / \(tl.frames.count)").font(.caption.monospacedDigit()).foregroundStyle(.secondary).lineLimit(1)
            }
            if above || !shown { keyframeButtons }
            Button { withAnimation(.easeInOut(duration: 0.2)) { shown.toggle() } } label: {
                Image(systemName: shown ? "chevron.up" : "photo").frame(width: 34, height: 30).contentShape(Rectangle())
            }
            .accessibilityLabel(shown ? L("プレビューを隠す") : L("プレビューを表示"))
        }
        .buttonStyle(.borderless)
        .padding(.horizontal, 8)
        .padding(.top, shown && above ? 0 : 4)
        .padding(.bottom, 4)
    }

    private var keyframeButtons: some View {
        HStack(spacing: 0) {
            Button { tl.selectKeyframe(next: false) } label: {
                Image(systemName: "chevron.left").frame(width: 32, height: 30).contentShape(Rectangle())
            }
            .accessibilityLabel(L("前のキーフレーム"))
            Button { if let s = tl.selection { tl.toggleKeyframe(s) } } label: {
                Image(systemName: tl.editingKeyframe ? "diamond.fill" : "diamond").frame(width: 32, height: 30).contentShape(Rectangle())
            }
            .accessibilityLabel(L("選んでいるフレームをキーフレームにする / やめる"))
            Button { tl.selectKeyframe(next: true) } label: {
                Image(systemName: "chevron.right").frame(width: 32, height: 30).contentShape(Rectangle())
            }
            .accessibilityLabel(L("次のキーフレーム"))
        }
    }
}
#endif

/// the corrections applied to the selected photo (shown over the preview)
private struct TLCorrectionBadges: View {
    @EnvironmentObject var tl: TimelapseModel

    private func badge(_ title: String, _ v: Double, _ c: Color) -> some View {
        Text(title + String(format: " %+.2f", v))
            .font(.caption2.monospacedDigit().bold())
            .padding(.horizontal, 5).padding(.vertical, 2)
            .background(c.opacity(0.85), in: RoundedRectangle(cornerRadius: 4))
            .foregroundStyle(.white)
    }

    var body: some View {
        let b = tl.brightness
        let i = tl.selection ?? 0
        let hg = i < b.holyGrail.count ? b.holyGrail[i] : 0
        let at = i < b.transition.count ? b.transition[i] : 0
        let df = (i < b.deflicker.count ? b.deflicker[i] : 0) + (i < b.visual.count ? b.visual[i] : 0)
        let area = b.areaGrid(i) != nil
        VStack(alignment: .leading, spacing: 3) {
            HStack(spacing: 4) {
                if abs(hg) >= 0.005 { badge("HG", hg, TLColors.holyGrail) }
                if abs(at) >= 0.005 { badge(L("移行"), at, TLColors.transition) }
                if abs(df) >= 0.005 { badge(L("デフリッカー"), df, TLColors.deflicker) }
                if area {
                    Text(L("区画 %@×%@", b.areaDivision, b.areaDivision)).font(.caption2.bold())
                        .padding(.horizontal, 5).padding(.vertical, 2)
                        .background(TLColors.deflicker.opacity(0.6), in: RoundedRectangle(cornerRadius: 4))
                        .foregroundStyle(.white)
                }
                if abs(hg) < 0.005 && abs(at) < 0.005 && abs(df) < 0.005 && !area {
                    Text(L("明るさの補正なし")).font(.caption2).padding(.horizontal, 5).padding(.vertical, 2)
                        .background(.black.opacity(0.5), in: RoundedRectangle(cornerRadius: 4)).foregroundStyle(.white)
                }
            }
            if tl.transitionDirty || tl.deflickerDirty {
                Label(L("未適用の変更があります（「明るさ」の適用ボタンで反映）"), systemImage: "exclamationmark.triangle.fill")
                    .font(.caption2.bold())
                    .padding(.horizontal, 5).padding(.vertical, 2)
                    .background(Color.orange.opacity(0.9), in: RoundedRectangle(cornerRadius: 4))
                    .foregroundStyle(.black)
            }
        }
        .help(L("この写真に適用されている明るさの補正（EV）。書き出しにも同じ値が使われます"))
    }
}

// MARK: - video preview

private struct TLVideoScreen: View {
    @EnvironmentObject var tl: TimelapseModel
    @ObservedObject var player: TLVideoPreview

    var body: some View {
        let t = TLTiming(output: tl.project.output, frames: tl.frames)
        ZStack {
            Color.black
            if player.isEmpty {
                VStack(spacing: 10) {
                    Image(systemName: "play.rectangle").font(.system(size: 40)).foregroundStyle(.secondary)
                    Text(L("小さいサイズで全フレームを作り、動画として再生します。調整前（現像だけ）と調整後を比べられます"))
                        .foregroundStyle(.secondary).multilineTextAlignment(.center)
                    if !player.building { TLBuildPreviewButton(player: player) }
                }
                .padding(30)
            } else {
                TLPlayerCanvas(player: player, timing: t)
            }
            if player.building {
                VStack {
                    Spacer()
                    HStack {
                        ProgressView(value: player.progress).frame(width: 220)
                        Text(L("%@ 枚", player.count)).font(.caption).monospacedDigit()
                        Button(L("中止")) { tl.cancelVideoPreview() }.controlSize(.small)
                    }
                    .padding(8)
                    .overPictureBackground()
                    .padding(10)
                }
            }
        }
        .onAppear { player.videoFrames = t.videoFrames; player.fps = t.fps }
        .onChange(of: t.videoFrames) { v in player.videoFrames = v }
        .onChange(of: t.fps) { v in
            player.fps = v
            if player.playing { player.play() }
        }
    }
}

private struct TLBuildPreviewButton: View {
    @EnvironmentObject var tl: TimelapseModel
    @ObservedObject var player: TLVideoPreview

    var body: some View {
        Button { tl.makeVideoPreview() } label: {
            Label(player.isEmpty ? L("動画プレビューを作る") : L("作り直す"), systemImage: "arrow.clockwise")
        }
        .disabled(tl.busy)
        .help(L("全フレームを小さく描画します（複数のフレームを同時に処理）。適用済みの補正を使います。見た目の明るさも測ります"))
    }
}

private struct TLVideoControls: View {
    @EnvironmentObject var tl: TimelapseModel
    @ObservedObject var player: TLVideoPreview

    private func clock(_ seconds: Double) -> String {
        String(format: "%d:%05.2f", Int(seconds) / 60, seconds.truncatingRemainder(dividingBy: 60))
    }

    private func slider(_ t: TLTiming) -> some View {
        Slider(value: Binding(get: { Double(min(player.position, max(0, t.videoFrames - 1))) },
                              set: { player.pause(); player.position = Int($0.rounded()) }),
               in: 0...Double(max(1, t.videoFrames - 1)))
    }

    private func time(_ t: TLTiming) -> some View {
        Text(clock(Double(player.position) / max(1, t.fps)) + " / " + clock(t.seconds))
            .font(.caption.monospacedDigit())
    }

    @ViewBuilder private var playButtons: some View {
        Button { player.step(-1) } label: { Image(systemName: "backward.frame.fill") }
        Button { player.togglePlay() } label: {
            Image(systemName: player.playing ? "pause.fill" : "play.fill").frame(width: 18)
        }
        Button { player.step(1) } label: { Image(systemName: "forward.frame.fill") }
    }

    #if os(iOS)
    @Environment(\.horizontalSizeClass) private var sizeClass

    var body: some View {
        if sizeClass == .compact { narrow } else { wide }
    }

    /// iPhone: the slider over the whole width, the buttons below
    private var narrow: some View {
        let t = TLTiming(output: tl.project.output, frames: tl.frames)
        return VStack(spacing: 6) {
            HStack(spacing: 8) {
                slider(t)
                time(t).fixedSize()
            }
            .disabled(player.isEmpty)
            HStack(spacing: 18) {
                Group {
                    playButtons
                    Toggle(isOn: $player.loop) { Image(systemName: "repeat") }
                        .toggleStyle(.button).controlSize(.small)
                        .accessibilityLabel(L("繰り返し"))
                }
                .disabled(player.isEmpty)
                Spacer(minLength: 0)
                Picker(L("大きさ"), selection: $player.maxSide) {
                    ForEach([480, 640, 960, 1280], id: \.self) { Text(String($0)).tag($0) }
                }
                .labelsHidden()
                .fixedSize()
                .disabled(player.building)
                if !player.isEmpty && !player.building { TLBuildPreviewButton(player: player).labelStyle(.iconOnly) }
            }
            if player.stale && !player.building {
                Label(L("設定・適用した補正が変わりました。作り直すと反映されます"), systemImage: "exclamationmark.arrow.circlepath")
                    .font(.caption).foregroundStyle(.orange)
                    .fixedSize(horizontal: false, vertical: true)
                    .frame(maxWidth: .infinity, alignment: .leading)
            }
        }
        .padding(.horizontal, 10)
        .padding(.vertical, 5)
    }
    #else
    var body: some View { wide }
    #endif

    private var wide: some View {
        let t = TLTiming(output: tl.project.output, frames: tl.frames)
        return VStack(spacing: 5) {
            HStack(spacing: 8) {
                playButtons
                slider(t)
                time(t)
                Toggle(L("繰り返し"), isOn: $player.loop).checkboxToggleStyle().controlSize(.small)
            }
            .disabled(player.isEmpty)
            HStack(spacing: 10) {
                if player.stale && !player.building {
                    Label(L("設定・適用した補正が変わりました。作り直すと反映されます"), systemImage: "exclamationmark.arrow.circlepath")
                        .font(.caption).foregroundStyle(.orange)
                } else if !player.isEmpty {
                    Text(L("適用済みの補正で作ったプレビューです")).font(.caption).foregroundStyle(.secondary)
                }
                Spacer()
                Picker(L("大きさ"), selection: $player.maxSide) {
                    Text("480").tag(480)
                    Text("640").tag(640)
                    Text("960").tag(960)
                    Text("1280").tag(1280)
                }
                .frame(width: 120)
                .disabled(player.building)
                if !player.isEmpty && !player.building { TLBuildPreviewButton(player: player) }
            }
        }
        .padding(.horizontal, 8)
        .padding(.vertical, 5)
    }
}

/// histogram of the frame of the video preview being shown
private struct TLVideoHistogram: View {
    @EnvironmentObject var tl: TimelapseModel
    @ObservedObject var player: TLVideoPreview

    var body: some View {
        let t = TLTiming(output: tl.project.output, frames: tl.frames)
        let s = t.source(min(player.position, max(0, t.videoFrames - 1)))
        let before = player.compare == .before
        HistogramView(histogram: player.histogram(s.a, before: before), title: before ? L("（調整前）") : L("（調整後）"), height: 64)
    }
}

/// the frames of the preview with the comparison (before / after / split / side by side)
private struct TLPlayerCanvas: View {
    @ObservedObject var player: TLVideoPreview
    let timing: TLTiming
    @State private var dragging = false

    private struct Pictures {
        var a: CGImage?
        var b: CGImage?
        var t: Double
    }

    private func pictures(before: Bool) -> Pictures {
        let s = timing.source(min(player.position, max(0, timing.videoFrames - 1)))
        let a = player.image(s.a, before: before)
        let b = s.b != s.a ? player.image(s.b, before: before) : nil
        return Pictures(a: a, b: b, t: s.t)
    }

    @ViewBuilder
    private func frame(_ p: Pictures) -> some View {
        ZStack {
            if let a = p.a {
                Image(decorative: a, scale: 1).resizable().aspectRatio(contentMode: .fit)
            } else {
                Text(L("このフレームはプレビューにありません（作り直してください）")).font(.caption).foregroundStyle(.secondary)
            }
            if let b = p.b {
                Image(decorative: b, scale: 1).resizable().aspectRatio(contentMode: .fit).opacity(p.t)
            }
        }
    }

    private func label(_ t: String) -> some View {
        Text(t).font(.caption.bold()).padding(.horizontal, 6).padding(.vertical, 2)
            .background(.black.opacity(0.55), in: RoundedRectangle(cornerRadius: 4)).foregroundStyle(.white)
    }

    var body: some View {
        switch player.compare {
        case .after:
            frame(pictures(before: false))
        case .before:
            frame(pictures(before: true)).overlay(alignment: .topLeading) { label(L("調整前")).padding(8) }
        case .side:
            HStack(spacing: 4) {
                frame(pictures(before: true)).overlay(alignment: .topLeading) { label(L("調整前")).padding(6) }
                frame(pictures(before: false)).overlay(alignment: .topLeading) { label(L("調整後")).padding(6) }
            }
        case .split:
            GeometryReader { geo in
                let size = geo.size
                let aspect = timing.photos.isEmpty ? 16.0 / 9 : imageAspect
                let fit = fitted(aspect, in: size)
                let x = fit.minX + fit.width * player.split
                ZStack(alignment: .topLeading) {
                    frame(pictures(before: true))
                    frame(pictures(before: false))
                        .mask(Rectangle().frame(width: max(0, size.width - x)).offset(x: x).frame(maxWidth: .infinity, alignment: .leading))
                    Rectangle().fill(Color.white).frame(width: dragging ? 2 : 1.5, height: fit.height)
                        .position(x: x, y: fit.midY)
                    label(L("調整前")).position(x: max(fit.minX + 34, x - 40), y: fit.minY + 16)
                    label(L("調整後")).position(x: min(fit.maxX - 34, x + 40), y: fit.minY + 16)
                }
                .contentShape(Rectangle())
                .gesture(DragGesture(minimumDistance: 0).onChanged { g in
                    dragging = true
                    player.split = min(1, max(0, (g.location.x - fit.minX) / max(1, fit.width)))
                }.onEnded { _ in dragging = false })
                .onHover { inside in if inside { PlatformCursor.resizeLeftRight.push() } else { PlatformCursor.pop() } }
            }
        }
    }

    private var imageAspect: CGFloat {
        let s = timing.source(min(player.position, max(0, timing.videoFrames - 1)))
        if let a = player.image(s.a, before: false), a.height > 0 { return CGFloat(a.width) / CGFloat(a.height) }
        return 16.0 / 9
    }

    private func fitted(_ aspect: CGFloat, in size: CGSize) -> CGRect {
        guard size.width > 0, size.height > 0, aspect > 0 else { return .zero }
        if size.width / size.height > aspect {
            let w = size.height * aspect
            return CGRect(x: (size.width - w) / 2, y: 0, width: w, height: size.height)
        }
        let h = size.width / aspect
        return CGRect(x: 0, y: (size.height - h) / 2, width: size.width, height: h)
    }
}

// MARK: - settings

private struct TLSettingsPanel: View {
    @EnvironmentObject var tl: TimelapseModel
    @Binding var tab: String

    #if os(iOS)
    @Environment(\.horizontalSizeClass) private var sizeClass
    @Environment(\.verticalSizeClass) private var heightClass

    var body: some View {
        if sizeClass == .compact || heightClass == .compact {
            // iPhone: the photo stays in sight (upright: above, on its side: at the left)
            GeometryReader { geo in
                let above = heightClass != .compact
                let layout = above ? AnyLayout(VStackLayout(spacing: 0)) : AnyLayout(HStackLayout(spacing: 0))
                layout {
                    TLSmallPreview(above: above, room: geo.size)
                    panels
                }
            }
        } else {
            panels
        }
    }
    #else
    var body: some View { panels }
    #endif

    private var panels: some View {
        VStack(spacing: 0) {
            Picker("", selection: $tab) {
                Text(L("調整")).tag("adjust")
                Text(L("明るさ")).tag("deflicker")
                Text(L("光跡")).tag("trails")
                Text(L("出力")).tag("output")
            }
            .pickerStyle(.segmented)
            .labelsHidden()
            .padding(8)
            Divider()
            switch tab {
            case "deflicker": TLDeflickerPanel()
            case "trails": TLTrailsPanel()
            case "output": TLOutputPanel()
            default: TLRecipePanel()
            }
        }
    }
}

// MARK: recipe at the keyframes

private struct TLRecipePanel: View {
    @EnvironmentObject var tl: TimelapseModel

    /// processes that make sense for every frame of a video
    private var addable: [ComponentGroup] {
        WorkspaceCatalog.processGroups.compactMap { g in
            let items = g.items.filter { d in
                !d.id.hasPrefix("snapshot.") && !["blend.image", "repair.heal", "tone.autostretch", "math.pixel"].contains(d.id)
                    && !d.params.contains { $0.type == .fileList }
            }
            return items.isEmpty ? nil : ComponentGroup(category: g.category, items: items)
        }
    }

    private var header: (String, String, Color) {
        let f = (tl.selection ?? 0) + 1
        if tl.project.keyframes.isEmpty {
            return ("square.stack", L("キーフレームなし — すべてのフレームに同じ調整をします"), .secondary)
        }
        if tl.editingKeyframe { return ("diamond.fill", L("フレーム %@ はキーフレームです。ここで調整します", f), .orange) }
        return ("arrow.left.and.right", L("フレーム %@ の値は前後のキーフレームから補間されています。変更するとキーフレームになります", f),
                .secondary)
    }

    var body: some View {
        Form {
            Section {
                Label(header.1, systemImage: header.0).font(.caption).foregroundStyle(header.2)
                    .fixedSize(horizontal: false, vertical: true)
                if !tl.project.keyframes.isEmpty {
                    Button { tl.copyOnlyStep = nil; tl.showCopySheet = true } label: {
                        Label(L("この調整を他のキーフレームへコピー…"), systemImage: "doc.on.doc")
                    }
                    .disabled(tl.copyTargets(from: tl.selection ?? 0).isEmpty)
                }
                Picker(L("フレーム間の変化"), selection: $tl.project.interpolation) {
                    Text(L("なめらか")).tag("smooth")
                    Text(L("直線")).tag("linear")
                    Text(L("次のキーフレームまで保持")).tag("hold")
                }
            }
            Section(L("現像（すべてのフレーム）")) {
                Picker(L("カラー現像"), selection: $tl.project.develop.debayer) {
                    Text(L("RCD（高画質）")).tag("rcd")
                    Text(L("バイリニア（速い）")).tag("bilinear")
                }
                Picker(L("ホワイトバランス"), selection: $tl.project.develop.wb) {
                    Text(L("撮影時の設定")).tag("camera")
                    Text(L("補正しない（色温度で調整）")).tag("none")
                }
                Toggle(L("カメラのカラーマトリクス"), isOn: $tl.project.develop.matrix)
                Picker(L("白飛びした部分"), selection: $tl.project.develop.highlights) {
                    Text(L("白のまま（推奨）")).tag("clip")
                    Text(L("そのまま（紫になることがあります）")).tag("none")
                }
                .help(L("センサーが飽和した明かりは、ホワイトバランスをかけると赤と青だけが強くなり紫色になります。「白のまま」で白く保ちます"))
                Toggle(L("解像度に応じて高速現像"), isOn: $tl.project.develop.fast)
                    .help(L("動画に必要な画素数が写真の半分以下の時は、2×2 画素をまとめて現像します（デモザイクなし。細かさは動画と同じで数倍速い）"))
            }
            ForEach(tl.project.steps) { step in
                TLStepSection(step: step)
            }
            Section {
                Menu {
                    ForEach(addable) { g in
                        Menu(g.title) {
                            ForEach(g.items) { d in
                                Button { tl.addStep(d.id) } label: { Label(d.name, systemImage: componentIcon(d.id)) }
                            }
                        }
                    }
                } label: { Label(L("処理を追加"), systemImage: "plus") }
                Text(L("処理は上から順に適用されます。「表示用の階調」より前は光の量（リニア）、後は見た目の明るさに対する調整です"))
                    .font(.caption).foregroundStyle(.secondary)
            }
        }
        .groupedFormStyle()
        .scrollBarsAlwaysShown()
        .keepsScroll("timelapse.adjust")
    }
}

private struct TLStepSection: View {
    @EnvironmentObject var tl: TimelapseModel
    @Environment(\.undoManager) private var undoManager
    let step: TLStep
    private var expanded: Bool { !tl.foldedSteps.contains(step.id) }

    private var index: Int? { tl.project.steps.firstIndex { $0.id == step.id } }

    /// this step measures the whole photo (TLAdaptiveMeasures): how the video deals with it
    private var adaptiveNote: some View {
        let on = tl.project.deflicker.smoothAdjust
        let fixed = tl.adaptiveSummary.unsmoothableKeys.contains(step.key)
        let text = fixed ? L("写真ごとに画像全体を測る処理ですが、測定値をなめらかにできません。動画がちらつく原因になります")
            : on ? L("写真ごとに画像全体を測る処理です。タイムラプスでは測定値を前後 %@ 枚でなめらかにして使います（明るさタブの「調整のちらつき防止」）", tl.project.deflicker.smoothWindow)
            : L("写真ごとに画像全体を測る処理です。動画がちらつく原因になります（明るさタブの「調整のちらつき防止」をオンにしてください）")
        return Label(text, systemImage: fixed || !on ? "exclamationmark.triangle" : "waveform.path.ecg")
            .font(.caption)
            .foregroundStyle(fixed || !on ? Color.orange : Color.secondary)
            .fixedSize(horizontal: false, vertical: true)
    }

    var body: some View {
        if let d = tl.descriptor(step) {
            Section {
                if step.enabled && tl.adaptiveSummary.stepKeys.contains(step.key) {
                    adaptiveNote
                }
                if expanded && step.enabled {
                    if d.params.contains(where: { $0.type == .curve }) {
                        // tone curve: edited at the keyframe, interpolated between the keyframes
                        CurveEditorView(params: ParamAccess(get: { tl.paramValue(step, $0) }, set: { tl.setParam(step, $0, $1) }),
                                        histogram: tl.curveHistograms[step.key] ?? [])
                            .frame(height: 300)
                    }
                    ForEach(d.params.filter { $0.type != .curve }) { spec in
                        ParamEditor(spec: spec, value: tl.binding(step, spec.key), componentId: d.id)
                    }
                }
            } header: {
                HStack(spacing: 6) {
                    Button { if expanded { tl.foldedSteps.insert(step.id) } else { tl.foldedSteps.remove(step.id) } } label: {
                        Image(systemName: expanded ? "chevron.down" : "chevron.right").frame(width: 12)
                    }
                    .buttonStyle(.plain)
                    Toggle("", isOn: Binding(get: { step.enabled }, set: { v in
                        if let i = index { tl.project.steps[i].enabled = v }
                    }))
                    .labelsHidden()
                    .controlSize(.small)
                    Label(d.name, systemImage: componentIcon(d.id))
                    Spacer()
                    Menu {
                        Button(L("値を戻す")) { tl.resetStep(step) }
                        Button(L("この処理の値をすべてのキーフレームにコピー")) { tl.copyStepToAllKeyframes(step, undo: undoManager) }
                            .disabled(tl.copyTargets(from: tl.selection ?? 0).isEmpty)
                        Button(L("この処理だけ選んでコピー…")) {
                            tl.copyOnlyStep = step.key
                            tl.showCopySheet = true
                        }
                            .disabled(tl.copyTargets(from: tl.selection ?? 0).isEmpty)
                        Divider()
                        Button(L("上へ")) { if let i = index, i > 0 { tl.moveSteps(from: IndexSet(integer: i), to: i - 1) } }
                        Button(L("下へ")) {
                            if let i = index, i + 1 < tl.project.steps.count { tl.moveSteps(from: IndexSet(integer: i), to: i + 2) }
                        }
                        Divider()
                        Button(L("削除"), role: .destructive) { tl.removeStep(step) }
                    } label: { Image(systemName: "ellipsis.circle") }
                        .borderlessMenuStyle()
                        .fixedSize()
                }
            }
        }
    }
}

// MARK: deflicker / Auto Transition

private struct TLDeflickerPanel: View {
    @EnvironmentObject var tl: TimelapseModel

    private var cameraChanges: Int {
        var c = 0
        var prev: Double?
        for f in tl.frames {
            if let e = f.exposureEV {
                if let p = prev, abs(e - p) > 0.01 { c += 1 }
                prev = e
            }
        }
        return c
    }

    private var measuredCount: Int { tl.brightness.measured.compactMap { $0 }.count }
    private var gridCount: Int { tl.frames.filter { tl.project.measuredGrid[$0.name] != nil }.count }
    private var visualCount: Int { tl.frames.filter { tl.project.visual[$0.name] != nil }.count }

    private func swatch(_ c: Color) -> some View {
        RoundedRectangle(cornerRadius: 2).fill(c).frame(width: 10, height: 10)
    }

    private static let time: DateFormatter = {
        let f = DateFormatter()
        f.dateFormat = "M/d HH:mm"
        return f
    }()

    private func applyRow(_ title: String, _ color: Color, dirty: Bool, date: Date?, apply: @escaping () -> Void,
                          clear: @escaping () -> Void) -> some View {
        VStack(alignment: .leading, spacing: 4) {
            HStack {
                swatch(color)
                Text(title).fontWeight(.semibold)
                Spacer()
                if dirty {
                    Label(date == nil ? L("未適用") : L("変更あり（未適用）"), systemImage: "circle.fill")
                        .font(.caption).foregroundStyle(.orange)
                } else if let d = date {
                    Label(L("適用済み ") + Self.time.string(from: d), systemImage: "checkmark.circle.fill")
                        .font(.caption).foregroundStyle(.green)
                } else {
                    Text(L("なし")).font(.caption).foregroundStyle(.secondary)
                }
            }
            HStack {
                Button(action: apply) { Label(L("適用（再計算）"), systemImage: "arrow.triangle.2.circlepath") }
                    .buttonStyle(.borderedProminent)
                    .tint(dirty ? .orange : .accentColor)
                    .disabled(measuredCount < 2 || tl.busy)
                Button(L("解除"), action: clear).disabled(date == nil)
            }
            .controlSize(.small)
        }
    }

    var body: some View {
        Form {
            Section {
                applyRow("Auto Transition", TLColors.transition, dirty: tl.transitionDirty,
                         date: tl.project.applied.transitionDate, apply: { tl.applyTransition() }, clear: { tl.clearTransition() })
                applyRow(L("デフリッカー"), TLColors.deflicker, dirty: tl.deflickerDirty,
                         date: tl.project.applied.deflickerDate, apply: { tl.applyDeflicker() }, clear: { tl.clearDeflicker() })
                VStack(alignment: .leading, spacing: 3) {
                    Text(L("反映される所")).font(.caption.bold())
                    Label(L("写真のプレビュー：適用するとすぐ反映（左上に補正量を表示）"), systemImage: "photo")
                    Label(L("書き出し：適用済みの補正を使います（未適用の変更は使われません）"), systemImage: "film")
                    Label(tl.player.isEmpty ? L("動画プレビュー：作ると反映") : (tl.player.stale ? L("動画プレビュー：作り直すと反映（今のプレビューは古い補正）")
                                                                              : L("動画プレビュー：反映済み")),
                          systemImage: "play.rectangle")
                        .foregroundStyle(tl.player.stale ? Color.orange : Color.secondary)
                    Text(L("下の設定を変えると、グラフの点線（計算結果）だけが変わります。適用ボタンで写真に反映されます。Holy Grail のオン・オフはすぐに反映されます"))
                        .foregroundStyle(.secondary)
                }
                .font(.caption)
                .fixedSize(horizontal: false, vertical: true)
            } header: {
                Text(L("適用"))
            }
            Section(L("明るさの測定")) {
                Text(L("測定済み %@ / %@ 枚（分割用 %@ 枚）", measuredCount, tl.frames.count, gridCount)).font(.caption)
                HStack {
                    Button(L("未測定のフレームを測定")) { tl.analyze(all: false) }
                    Button(L("すべて測り直す")) { tl.analyze(all: true) }
                }
                .disabled(tl.busy)
                LabeledSlider(label: L("測定から除く明るい部分"), value: $tl.project.deflicker.trim, range: 0...20, format: "%.0f %%")
                Text(L("現像した写真の明るさを、複数のフレームを同時に測ります。星・街の明かり・月などの明るい点は除きます。値を変えたら測り直してください"))
                    .font(.caption).foregroundStyle(.secondary)
            }
            Section {
                Toggle(L("シャッター速度・絞り・ISO の変化を打ち消す"), isOn: $tl.project.deflicker.holyGrail)
                Text(L("夕方から夜・夜明けなど、撮影中にカメラの露出（シャッター速度・絞り・ISO）を変えた時に使います。")
                     + L("設定を変えた所で明るさが段になって飛ぶのを、撮影データ（EXIF）から計算して打ち消します")
                     + L("（例：15 秒→30 秒で以降のフレームを −1 EV）。打ち消した後の明るさの変化は Auto Transition・キーフレームの露出で整えます"))
                    .font(.caption).foregroundStyle(.secondary)
                    .fixedSize(horizontal: false, vertical: true)
                Label(cameraChanges > 0 ? L("撮影中に露出の設定が %@ 回変わっています（一覧の HG 列・グラフの橙）", cameraChanges)
                                        : L("この撮影では露出の設定が変わっていないので、補正はありません"),
                      systemImage: cameraChanges > 0 ? "checkmark.circle" : "info.circle")
                    .font(.caption).foregroundStyle(cameraChanges > 0 ? Color.orange : Color.secondary)
            } header: {
                HStack { swatch(TLColors.holyGrail); Text(L("露出設定の変化（Holy Grail）")) }
            }
            Section {
                Toggle(L("キーフレームの明るさに合わせて移り変わる"), isOn: $tl.project.deflicker.autoTransition)
                LabeledSlider(label: L("強さ"), value: $tl.project.deflicker.transitionStrength, range: 0...100, format: "%.0f %%")
                    .disabled(!tl.project.deflicker.autoTransition)
                Text(L("キーフレームで仕上げた明るさ（グラフの点）を結ぶように、間のフレームの露出を自動で補正します。")
                     + L("夕暮れ・夜明けなどで、明るさの変化をキーフレームどおりのなめらかな変化にします。キーフレームの「露出」を変えると、それに合わせて変わります"))
                    .font(.caption).foregroundStyle(.secondary)
                LabeledSlider(label: L("明るさの変化を抑える"), value: $tl.project.deflicker.leveling, range: 0...100, format: "%.0f %%")
                Text(L("100% ですべてのフレームが同じ明るさになります")).font(.caption).foregroundStyle(.secondary)
            } header: {
                HStack { swatch(TLColors.transition); Text(L("Auto Transition（移り変わり）")) }
            }
            .disabled(measuredCount < 2)
            Section {
                Toggle(L("ちらつきを除く"), isOn: $tl.project.deflicker.enabled)
                Stepper(value: $tl.project.deflicker.window, in: 3...301, step: 2) {
                    Text(L("なめらかにする幅  %@ フレーム", tl.project.deflicker.window))
                }
                Stepper(value: $tl.project.deflicker.passes, in: 1...5) {
                    Text(L("繰り返し  %@ 回", tl.project.deflicker.passes))
                }
                LabeledSlider(label: L("ちらつきを除く強さ"), value: $tl.project.deflicker.strength, range: 0...100, format: "%.0f %%")
                Picker(L("画面の分割"), selection: $tl.project.deflicker.division) {
                    ForEach(TLDeflicker.divisions, id: \.self) { d in
                        Text(d == 1 ? L("分割しない（画面全体）") : L("%@ × %@（%@ 区画）", d, d, d * d)).tag(d)
                    }
                }
                if tl.project.deflicker.division > 1 {
                    LabeledSlider(label: L("区画ごとの補正の強さ"), value: $tl.project.deflicker.areaStrength, range: 0...100, format: "%.0f %%")
                    Text(L("画面を区画に分けて、区画ごとのちらつき（雲の影・街灯・一部だけの明るさの揺れ）も除きます。補正はなめらかにつながります。")
                         + (gridCount < 2 ? L("\n分割用の明るさがありません。「すべて測り直す」を実行してください") : ""))
                        .font(.caption).foregroundStyle(gridCount < 2 ? Color.orange : Color.secondary)
                }
            } header: {
                HStack { swatch(TLColors.deflicker); Text(L("デフリッカー（ちらつきの除去）")) }
            }
            .disabled(measuredCount < 2)
            adaptiveSection
            Section {
                Toggle(L("仕上がった映像の明るさでもう一度均す"), isOn: $tl.project.deflicker.visual)
                LabeledSlider(label: L("強さ"), value: $tl.project.deflicker.visualStrength, range: 0...100, format: "%.0f %%")
                    .disabled(!tl.project.deflicker.visual)
                Text(L("動画プレビューを作ると、トーンカーブなどの調整を含めた仕上がりの明るさを測ります（測定済み %@ 枚）。", visualCount)
                     + L("その明るさのちらつきも除きます（グラフの青の点線）。効果を見るにはプレビューを作り直してください"))
                    .font(.caption).foregroundStyle(.secondary)
            } header: {
                HStack { swatch(TLColors.deflicker.opacity(0.6)); Text(L("見た目のデフリッカー")) }
            }
            if !tl.brightness.notes.isEmpty {
                Section {
                    ForEach(tl.brightness.notes, id: \.self) { n in
                        Label(n, systemImage: "info.circle").font(.caption).foregroundStyle(.secondary)
                    }
                }
            }
            Section {
                HStack { swatch(TLColors.measured); Text(L("測定：現像した写真の明るさ")).font(.caption) }
                HStack { swatch(TLColors.result); Text(L("結果：すべての補正の後の明るさ")).font(.caption) }
            } header: { Text(L("一覧とグラフの色")) }
        }
        .groupedFormStyle()
        .scrollBarsAlwaysShown()
        .keepsScroll("timelapse.brightness")
    }
}

// MARK: 調整のちらつき防止

extension TLDeflickerPanel {
    @ViewBuilder var adaptiveSection: some View {
        let s = tl.adaptiveSummary
        Section {
            Toggle(L("写真ごとに測る調整を、前後の写真でなめらかにする"), isOn: $tl.project.deflicker.smoothAdjust)
            Stepper(value: $tl.project.deflicker.smoothWindow, in: 3...121, step: 2) {
                Text(L("なめらかにする幅  %@ 枚", tl.project.deflicker.smoothWindow))
            }
            .disabled(!tl.project.deflicker.smoothAdjust)
            Picker(L("測定の間隔"), selection: $tl.project.deflicker.measureEvery) {
                Text(L("自動（%@ 枚ごと）", TLAdaptiveMeasures.autoInterval(tl.project.deflicker.smoothWindow))).tag(0)
                Text(L("すべての写真")).tag(1)
                ForEach([2, 3, 4, 6, 8], id: \.self) { n in Text(L("%@ 枚ごと", n)).tag(n) }
            }
            .disabled(!tl.project.deflicker.smoothAdjust)
            Text(L("書き出しの前に、何枚ごとに測るかです。間の写真は前後の測定値をつないで使うので、なめらかにする幅が広いほど間隔を空けても仕上がりは変わらず、測定の時間が短くなります"))
                .font(.caption)
                .foregroundStyle(.secondary)
                .fixedSize(horizontal: false, vertical: true)
            if s.steps.isEmpty {
                Label(L("今のレシピには、写真ごとに画像全体を測る調整はありません"), systemImage: "checkmark.circle")
                    .font(.caption).foregroundStyle(.secondary)
            } else {
                Label(L("対象：") + s.steps.joined(separator: L("・")), systemImage: "waveform.path.ecg")
                    .font(.caption)
                    .fixedSize(horizontal: false, vertical: true)
                Text(L("測定済み %@ / %@ 枚", s.valid, s.total) + (s.valid < s.total && tl.project.deflicker.smoothAdjust
                        ? L("（足りない写真は、動画プレビュー・書き出しの前に測ります）") : ""))
                    .font(.caption)
                    .foregroundStyle(s.valid < s.total ? Color.orange : Color.secondary)
                HStack {
                    Button(L("未測定の写真を測る")) { tl.measureAdaptive(all: false) }
                    Button(L("すべて測り直す")) { tl.measureAdaptive(all: true) }
                }
                .controlSize(.small)
                .disabled(tl.busy || !tl.project.deflicker.smoothAdjust)
                if !s.unsmoothable.isEmpty {
                    Label(L("なめらかにできない調整：") + s.unsmoothable.joined(separator: L("・")) + L("（ちらつく場合は外してください）"),
                          systemImage: "exclamationmark.triangle")
                        .font(.caption).foregroundStyle(.orange)
                }
                if !tl.project.deflicker.smoothAdjust {
                    Label(L("オフ：これらの調整は写真ごとに測り直すため、動画がちらつく原因になります"), systemImage: "exclamationmark.triangle")
                        .font(.caption).foregroundStyle(.orange)
                }
            }
            Text(L("カブリ補正（自動）・霞の除去・オートストレッチなどは、写真ごとに画像全体を測り直します（背景の曲面・霞の色・統計）。")
                 + L("星・天の川・雲が動き、ノイズもあるので測定値が写真ごとに少しずつ違い、写真そのものはちらついていなくても動画がちらつきます。")
                 + L("その測定値を前後の写真で平均して使います（写真のプレビュー・動画プレビュー・書き出し）。")
                 + L("明るさの測定のときに一緒に測り、足りない写真は動画プレビュー・書き出しの前に小さく現像して測ります。")
                 + L("調整・切り抜きを変えた写真、露出の補正が 0.15 EV 以上変わった写真は測り直します"))
                .font(.caption).foregroundStyle(.secondary)
                .fixedSize(horizontal: false, vertical: true)
        } header: {
            HStack { swatch(TLColors.deflicker.opacity(0.35)); Text(L("調整のちらつき防止")) }
        }
    }
}

struct LabeledSlider: View {
    let label: String
    @Binding var value: Double
    let range: ClosedRange<Double>
    let format: String

    var body: some View {
        VStack(alignment: .leading, spacing: 2) {
            HStack {
                Text(label)
                Spacer()
                Text(String(format: format, value)).monospacedDigit().foregroundStyle(.secondary)
            }
            ParamSlider(value: $value, in: range)
        }
    }
}

// MARK: light trails

private struct TLTrailsPanel: View {
    @EnvironmentObject var tl: TimelapseModel
    @State private var drawing = false

    var body: some View {
        Form {
            Section(L("光の軌跡")) {
                Picker(L("軌跡"), selection: $tl.project.trails.mode) {
                    Text(L("なし（普通のタイムラプス）")).tag("none")
                    Text(L("最初から伸び続ける")).tag("accumulate")
                    Text(L("最近のフレームだけ（一定の長さ）")).tag("window")
                    Text(L("尾を引いて消えていく")).tag("decay")
                }
                if tl.project.trails.mode == "window" {
                    Stepper(value: $tl.project.trails.length, in: 2...500) {
                        Text(L("軌跡の長さ  %@ フレーム", tl.project.trails.length))
                    }
                    Text(L("長さ × 動画の画素数 × 6 バイトのメモリを使います（4K・30 フレームで約 1.5 GB）"))
                        .font(.caption).foregroundStyle(.secondary)
                }
                if tl.project.trails.mode == "decay" {
                    LabeledSlider(label: L("1 フレームごとに残す明るさ"), value: $tl.project.trails.decay, range: 50...99.5, format: "%.1f %%")
                }
                Text(L("星や車の光が線になって伸びていく動画を作ります（比較明合成）。軌跡は書き出しの時に計算され、プレビューは 1 枚分です"))
                    .font(.caption).foregroundStyle(.secondary)
            }
            if tl.project.trails.mode != "none" {
                Section(L("軌跡を付ける範囲")) {
                    Toggle(L("マスクで範囲を指定する（地上の景色には付けない）"), isOn: $tl.project.trails.useMask)
                    if tl.project.trails.useMask {
                        Button(L("マスクを描く…")) { drawing = true }
                        Text(L("動画の画面（切り抜いた範囲）に対するマスクです")).font(.caption).foregroundStyle(.secondary)
                    }
                }
            }
        }
        .groupedFormStyle()
        .scrollBarsAlwaysShown()
        .keepsScroll("timelapse.trails")
        .sheet(isPresented: $drawing) {
            VStack(alignment: .leading, spacing: 10) {
                Text(L("光跡を付ける範囲")).font(.title3.bold())
                MaskDrawPanel(model: tl.trailsMask, legend: L("赤い部分 = 光跡を付ける範囲"))
                HStack {
                    Spacer()
                    Button(L("閉じる")) { drawing = false }.keyboardShortcut(.defaultAction)
                }
            }
            .padding(16)
            .macSheetFrame(width: 1040, height: 660)
        }
    }
}

// MARK: video output

private struct TLOutputPanel: View {
    @EnvironmentObject var tl: TimelapseModel

    private var o: TLOutput { tl.project.output }
    private var timing: TLTiming { TLTiming(output: o, frames: tl.frames) }
    private var isVideo: Bool { TLVideo.formats.first { $0.id == o.format }?.video ?? true }

    private var warning: String? {
        let v = tl.videoSize
        if o.format == "h264" && (v.width > 4096 || v.height > 4096) {
            return L("H.264 は 4096 ピクセルまでです。HEVC か ProRes を選んでください")
        }
        if o.format.hasPrefix("hevc") && (v.width > 8192 || v.height > 4320) {
            return L("HEVC は 8192 × 4320 までです")
        }
        return nil
    }

    private func intBinding(_ kp: WritableKeyPath<TLOutput, Int>) -> Binding<String> {
        Binding(get: { String(tl.project.output[keyPath: kp]) },
                set: { if let v = Int($0.trimmingCharacters(in: .whitespaces)) { tl.project.output[keyPath: kp] = v } })
    }

    private func doubleBinding(_ kp: WritableKeyPath<TLOutput, Double>) -> Binding<String> {
        Binding(get: { String(format: "%g", tl.project.output[keyPath: kp]) },
                set: { if let v = Double($0.trimmingCharacters(in: .whitespaces)) { tl.project.output[keyPath: kp] = v } })
    }

    var body: some View {
        let v = tl.videoSize
        let t = timing
        Form {
            Section(L("形式")) {
                Picker(L("ファイル"), selection: $tl.project.output.format) {
                    ForEach(TLVideo.formats, id: \.id) { Text($0.label).tag($0.id) }
                }
                if o.format.hasPrefix("hevc10") || o.format.hasPrefix("prores") {
                    Text(o.format.hasPrefix("hevc10")
                         ? L("10 bit：薄明・夕焼けのなだらかな空に段（バンディング）が出にくくなります。HEVC 10 bit は対応する Mac（Apple シリコンなど）で作れます")
                         : L("10 bit 以上：薄明・夕焼けのなだらかな空に段（バンディング）が出にくく、編集ソフトでの色調整にも向きます"))
                        .font(.caption).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
                }
                if o.format == "h264" || o.format.hasPrefix("hevc") || o.format == "jpeg" {
                    LabeledSlider(label: L("画質"), value: $tl.project.output.quality, range: 10...100, format: "%.0f %%")
                }
                if o.format == "h264" || o.format.hasPrefix("hevc") {
                    TextField(L("ビットレート（Mbps、0 = 画質から）"), text: doubleBinding(\.bitrate))
                    let bits = VideoFrameWriter.bitrate(o, Int(v.width), Int(v.height), TLVideo.rate(o).fps,
                                                        efficiency: o.format == "h264" ? 1 : 0.6)
                    Text(String(format: L("約 %.0f Mbps"), Double(bits) / 1_000_000)).font(.caption).foregroundStyle(.secondary)
                }
            }
            Section(L("画面")) {
                Picker(L("解像度"), selection: $tl.project.output.resolution) {
                    ForEach(TLVideo.resolutions, id: \.id) { Text($0.label).tag($0.id) }
                }
                if o.resolution == "custom" {
                    TextField(L("幅"), text: intBinding(\.customWidth))
                    TextField(L("高さ"), text: intBinding(\.customHeight))
                } else {
                    Picker(L("縦横比"), selection: $tl.project.output.aspect) {
                        ForEach(TLVideo.aspects, id: \.id) { Text($0.label).tag($0.id) }
                    }
                }
                LabeledContent(L("動画の画素数"), value: "\(Int(v.width)) × \(Int(v.height))")
                if let w = warning {
                    Label(w, systemImage: "exclamationmark.triangle").font(.caption).foregroundStyle(.orange)
                }
                Button(L("動画にする範囲（切り抜き）を編集")) { tl.framing = true }
                Text(L("写真の上の枠で、動画にする範囲と傾きを指定します。枠は縦横比に合わせて動きます"))
                    .font(.caption).foregroundStyle(.secondary)
            }
            Section(L("再生")) {
                Picker(L("フレームレート"), selection: $tl.project.output.fps) {
                    ForEach(TLVideo.frameRates, id: \.id) { Text($0.label + " fps").tag($0.id) }
                }
                Picker(L("長さの決め方"), selection: $tl.project.output.timing) {
                    Text(L("1 枚を何フレーム表示するか")).tag("hold")
                    Text(L("動画の長さ（秒）")).tag("duration")
                    Text(L("実際の時間の何倍速か")).tag("speed")
                }
                switch o.timing {
                case "duration":
                    TextField(L("動画の長さ（秒）"), text: doubleBinding(\.duration))
                case "speed":
                    TextField(L("倍速"), text: doubleBinding(\.speed))
                    TextField(L("撮影間隔（秒、0 = 撮影時刻から）"), text: doubleBinding(\.interval))
                    Text(String(format: L("撮影間隔 %.1f 秒"), TLTiming.interval(o, frames: tl.frames, photos: t.photos)))
                        .font(.caption).foregroundStyle(.secondary)
                default:
                    Stepper(value: $tl.project.output.hold, in: 1...60) { Text(L("1 枚 = %@ フレーム", o.hold)) }
                }
                Picker(L("写真の間"), selection: $tl.project.output.sampling) {
                    Text(L("なめらかにつなぐ（クロスフェード）")).tag("blend")
                    Text(L("そのまま（コマ送り）")).tag("nearest")
                }
                Stepper(value: $tl.project.output.startFrame, in: 1...max(1, tl.frames.count)) {
                    Text(L("最初の写真  %@", o.startFrame))
                }
                Stepper(value: $tl.project.output.endFrame, in: 0...max(0, tl.frames.count)) {
                    Text(L("最後の写真  ") + (o.endFrame == 0 ? L("最後まで") : "\(o.endFrame)"))
                }
            }
            Section(L("処理の速さ")) {
                Toggle(L("GPU（Metal）で処理する"), isOn: $tl.useGPU)
                    .disabled(tl.busy)
                    .help(L("写真ごとの処理（黒・白レベル、WB、色の補間、縮小、切り抜き、レシピの調整、表示用の階調）を、")
                          + L("写真を GPU に置いたまま続けて処理し、最後の動画の 1 枚だけを受け取ります。")
                          + L("最初に GPU と CPU で同じ結果になるかを検査し、違う時は自動で CPU にします。")
                          + L("GPU にない調整があると、そこから先は CPU で処理します（書き出しの記録の内訳に GPU / CPU が出ます）"))
                if !tl.gpuStatus.isEmpty {
                    Label(tl.gpuStatus, systemImage: tl.gpuActive ? "bolt.fill" : "cpu")
                        .font(.caption).foregroundStyle(tl.gpuActive ? Color.green : Color.secondary)
                        .fixedSize(horizontal: false, vertical: true)
                }
                Text(L("動画に必要な画素数が写真の半分以下（例：24 M の写真からフル HD）の時は、自動で高速現像（2×2 画素をまとめる）にします。")
                     + L("仕上がりの細かさは同じで、数倍速くなります。動画の圧縮は Mac のハードウェア（メディアエンジン）で行います"))
                    .font(.caption).foregroundStyle(.secondary)
                if !tl.lastExportReport.isEmpty {
                    Text(tl.lastExportReport).font(.caption.monospacedDigit()).textSelection(.enabled)
                        .fixedSize(horizontal: false, vertical: true)
                    Text(L("内訳は 1 枚の処理の中の時間です。何枚も同時に処理するので、GPU の時は他の写真の処理を待つ時間も含みます"))
                        .font(.caption2).foregroundStyle(.secondary)
                    HStack {
                        Button(L("報告をコピー")) { tl.copyReport() }
                        Button(L("操作ログを表示")) { OpLog.reveal() }
                    }
                    Text(L("報告は Mac の情報と一緒にコピーされます。書き出しのたびに操作ログ（ヘルプ → 操作ログを表示）にも残します"))
                        .font(.caption2).foregroundStyle(.secondary)
                }
            }
            Section(L("結果")) {
                let photos = t.photos.count
                let real = Double(photos) * TLTiming.interval(o, frames: tl.frames, photos: t.photos)
                LabeledContent(L("写真"), value: L("%@ 枚", photos))
                LabeledContent(L("動画"), value: String(format: L("%d フレーム・%.2f 秒"), t.videoFrames, t.seconds))
                LabeledContent(L("写真 1 枚の表示"), value: photos > 0 ? String(format: L("%.3f 秒"), t.seconds / Double(photos)) : "—")
                LabeledContent(L("実際の時間"), value: String(format: L("%.0f 分（%.0f 倍速）"), real / 60, t.seconds > 0 ? real / t.seconds : 0))
                Button(L("書き出し…")) { tl.chooseOutputAndRender() }
                    .disabled(tl.busy || warning != nil)
                if !isVideo {
                    Text(L("連番画像は動画編集ソフトで読み込めます（TIFF は 16 bit・sRGB）")).font(.caption).foregroundStyle(.secondary)
                }
            }
        }
        .groupedFormStyle()
        .scrollBarsAlwaysShown()
        .keepsScroll("timelapse.output")
    }
}

// MARK: - keyframe wizard

private struct TLKeyframeWizard: View {
    @EnvironmentObject var tl: TimelapseModel
    @Environment(\.dismiss) private var dismiss
    @State private var count = 4
    @State private var byBrightness = true

    private func place() {
        tl.makeKeyframes(count: count, byBrightness: byBrightness)
        dismiss()
    }

    #if os(iOS)
    var body: some View {
        NavigationStack {
            Form {
                Section {
                    Stepper(value: $count, in: 2...max(2, min(50, tl.frames.count))) { Text(L("キーフレームの数  %@", count)) }
                } footer: {
                    Text(L("キーフレームで調整した値は、間のフレームでなめらかに変わります。夕暮れ・夜明けなどでは、明るさが大きく変わる所にキーフレームを置くと調整しやすくなります。"))
                }
                Section {
                    Picker(L("置く場所"), selection: $byBrightness) {
                        Text(L("明るさの変化が同じになるように")).tag(true)
                        Text(L("等間隔")).tag(false)
                    }
                    .pickerStyle(.inline)
                } footer: {
                    if byBrightness && tl.brightness.measured.compactMap({ $0 }).count < 2 {
                        Text(L("明るさが測定されていないので等間隔に置きます"))
                    }
                }
                Section {
                    Button(L("キーフレームを置く")) { place() }
                    Button(L("すべてのキーフレームを削除"), role: .destructive) { tl.removeAllKeyframes(); dismiss() }
                        .disabled(tl.project.keyframes.isEmpty)
                } footer: {
                    Text(L("今のキーフレームは置き換えます（同じフレームのキーフレームの値は残ります）"))
                }
            }
            .navigationTitle(L("キーフレームウィザード"))
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) { Button(L("キャンセル")) { dismiss() } }
            }
        }
    }
    #else
    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            Label(L("キーフレームウィザード"), systemImage: "wand.and.stars").font(.title2.bold())
            Text(L("キーフレームで調整した値は、間のフレームでなめらかに変わります。夕暮れ・夜明けなどでは、明るさが大きく変わる所にキーフレームを置くと調整しやすくなります。"))
                .font(.callout).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
            Stepper(value: $count, in: 2...max(2, min(50, tl.frames.count))) { Text(L("キーフレームの数  %@", count)) }
            Picker(L("置く場所"), selection: $byBrightness) {
                Text(L("明るさの変化が同じになるように")).tag(true)
                Text(L("等間隔")).tag(false)
            }
            .radioGroupPickerStyle()
            if byBrightness && tl.brightness.measured.compactMap({ $0 }).count < 2 {
                Label(L("明るさが測定されていないので等間隔に置きます"), systemImage: "info.circle").font(.caption).foregroundStyle(.secondary)
            }
            Text(L("今のキーフレームは置き換えます（同じフレームのキーフレームの値は残ります）")).font(.caption).foregroundStyle(.secondary)
            HStack {
                Button(L("すべてのキーフレームを削除")) { tl.removeAllKeyframes(); dismiss() }
                    .disabled(tl.project.keyframes.isEmpty)
                Spacer()
                Button(L("キャンセル")) { dismiss() }.keyboardShortcut(.cancelAction)
                Button(L("キーフレームを置く")) {
                    place()
                }
                .keyboardShortcut(.defaultAction)
            }
        }
        .padding(20)
        .frame(width: 520)
    }
    #endif
}

// MARK: - copy adjustments to keyframes

private struct TLCopyKeyframesSheet: View {
    @EnvironmentObject var tl: TimelapseModel
    @Environment(\.dismiss) private var dismiss
    let undo: UndoManager?
    @State private var source = 0
    @State private var items = Set<String>()
    @State private var targets = Set<Int>()
    @State private var expanded = Set<String>()
    /// iPhone / iPad: one list at a time (0: the adjustments, 1: the keyframes)
    @State private var page = 0

    /// frames the adjustments can come from: the selected one and the keyframes
    private var sources: [Int] {
        Array(Set(tl.project.keyframes.map(\.frame) + [tl.selection ?? 0])).sorted()
    }

    private func frameName(_ f: Int) -> String { f < tl.frames.count ? tl.frames[f].name : "" }

    private func allItems() -> Set<String> {
        var s = Set<String>()
        for step in tl.project.steps {
            for spec in tl.descriptor(step)?.params ?? [] { s.insert(TimelapseModel.copyItem(step, spec.key)) }
        }
        return s
    }

    private func display(_ value: String, _ spec: ParamSpecInfo) -> String {
        switch spec.type {
        case .bool: return value == "true" ? L("オン") : L("オフ")
        case .enumeration: return spec.options.first { $0.value == value }?.label ?? value
        case .float, .int: return Double(value).map { String(format: "%.4g", $0) } ?? value
        default: return value.count > 24 ? String(value.prefix(24)) + "…" : value
        }
    }

    var body: some View {
        let src = tl.sourceParams(source)
        let keys = tl.copyTargets(from: source)
        VStack(alignment: .leading, spacing: 12) {
            Label(L("調整を他のキーフレームへコピー"), systemImage: "doc.on.doc").font(.title2.bold())
            Picker(L("コピー元"), selection: $source) {
                ForEach(sources, id: \.self) { f in
                    Text((tl.project.keyframeIndex(at: f) != nil ? L("◆ キーフレーム  ") : L("フレーム（補間された値）  "))
                         + "\(f + 1)  \(frameName(f))").tag(f)
                }
            }
            .frame(maxWidth: 520)
            #if os(iOS)
            Picker("", selection: $page) {
                Text(L("調整") + " \(items.count)").tag(0)
                Text(L("キーフレーム") + " \(targets.count) / \(keys.count)").tag(1)
            }
            .pickerStyle(.segmented)
            .labelsHidden()
            #endif
            HStack(alignment: .top, spacing: 14) {
                if !isMobilePlatform || page == 0 {
                VStack(alignment: .leading, spacing: 6) {
                    HStack {
                        if !isMobilePlatform { Text(L("コピーする調整（%@ 項目）", items.count)).font(.headline) }
                        Spacer()
                        Button(L("すべて")) { items = allItems() }
                        Button(L("なし")) { items = [] }
                    }
                    .controlSize(.small)
                    List {
                        ForEach(tl.project.steps) { step in stepRow(step, src) }
                    }
                    Text(L("▸ を開くと、項目ごとに選べます（右の数値はコピー元の値）")).font(.caption).foregroundStyle(.secondary)
                }
                .frame(minWidth: isMobilePlatform ? nil : 400)
                }
                if !isMobilePlatform || page == 1 {
                VStack(alignment: .leading, spacing: 6) {
                    HStack {
                        if !isMobilePlatform { Text(L("コピー先のキーフレーム（%@ / %@）", targets.count, keys.count)).font(.headline) }
                        Spacer()
                        Button(L("すべて")) { targets = Set(keys.map(\.frame)) }
                        Button(L("前")) { targets = Set(keys.map(\.frame).filter { $0 < source }) }
                            .help(L("コピー元より前のキーフレーム"))
                        Button(L("後")) { targets = Set(keys.map(\.frame).filter { $0 > source }) }
                            .help(L("コピー元より後のキーフレーム"))
                        Button(L("なし")) { targets = [] }
                    }
                    .controlSize(.small)
                    if keys.isEmpty {
                        Text(L("ほかにキーフレームがありません")).foregroundStyle(.secondary)
                            .frame(maxWidth: .infinity, maxHeight: .infinity)
                    } else {
                        List {
                            ForEach(keys, id: \.frame) { k in
                                Toggle(isOn: Binding(get: { targets.contains(k.frame) },
                                                     set: { v in if v { targets.insert(k.frame) } else { targets.remove(k.frame) } })) {
                                    HStack {
                                        Image(systemName: "diamond.fill").foregroundStyle(.orange)
                                        Text(L("フレーム %@", k.frame + 1)).monospacedDigit()
                                        Text(frameName(k.frame)).foregroundStyle(.secondary).lineLimit(1)
                                    }
                                }
                                .checkboxToggleStyle()
                            }
                        }
                    }
                }
                .frame(minWidth: isMobilePlatform ? nil : 300)
                }
            }
            #if os(iOS)
            .buttonStyle(.bordered)
            #endif
            Text(L("すべてのキーフレームに同じ値をコピーすると、その調整は動画全体で一定になります。コピーした後は ⌘Z（編集 → 取り消す）で元に戻せます"))
                .font(.caption).foregroundStyle(.secondary)
            HStack {
                Spacer()
                Button(L("キャンセル")) { dismiss() }.keyboardShortcut(.cancelAction)
                Button(L("コピー")) {
                    tl.copyAdjustments(from: source, items: items, to: targets, undo: undo)
                    dismiss()
                }
                .keyboardShortcut(.defaultAction)
                .disabled(items.isEmpty || targets.isEmpty)
            }
        }
        .padding(18)
        .macSheetFrame(width: 880, height: 620)
        .onAppear {
            source = tl.selection ?? 0
            if let only = tl.copyOnlyStep, let step = tl.project.step(only) {
                items = Set((tl.descriptor(step)?.params ?? []).map { TimelapseModel.copyItem(step, $0.key) })
                expanded = [only]
            } else {
                items = allItems()
            }
            tl.copyOnlyStep = nil
            targets = Set(tl.copyTargets(from: source).map(\.frame))
        }
        .onChange(of: source) { f in targets = Set(tl.copyTargets(from: f).map(\.frame)) }
    }

    @ViewBuilder
    private func stepRow(_ step: TLStep, _ src: [String: [String: String]]) -> some View {
        if let d = tl.descriptor(step) {
            let all = d.params.map { TimelapseModel.copyItem(step, $0.key) }
            let on = all.filter { items.contains($0) }.count
            VStack(alignment: .leading, spacing: 3) {
                HStack(spacing: 6) {
                    Button {
                        if expanded.contains(step.key) { expanded.remove(step.key) } else { expanded.insert(step.key) }
                    } label: {
                        Image(systemName: expanded.contains(step.key) ? "chevron.down" : "chevron.right").frame(width: 12)
                    }
                    .buttonStyle(.plain)
                    Toggle(isOn: Binding(get: { !all.isEmpty && on == all.count },
                                         set: { v in if v { items.formUnion(all) } else { items.subtract(all) } })) {
                        Label(d.name, systemImage: componentIcon(d.id))
                    }
                    .checkboxToggleStyle()
                    if on > 0 && on < all.count {
                        Text(L("%@ / %@ 項目", on, all.count)).font(.caption).foregroundStyle(.secondary)
                    }
                    if !step.enabled {
                        Text(L("（オフ）")).font(.caption).foregroundStyle(.secondary)
                    }
                }
                if expanded.contains(step.key) {
                    ForEach(d.params) { spec in
                        let item = TimelapseModel.copyItem(step, spec.key)
                        Toggle(isOn: Binding(get: { items.contains(item) },
                                             set: { v in if v { items.insert(item) } else { items.remove(item) } })) {
                            HStack {
                                Text(spec.label)
                                Spacer()
                                Text(display(src[step.key]?[spec.key] ?? spec.defaultValue, spec))
                                    .monospacedDigit().foregroundStyle(.secondary)
                            }
                        }
                        .checkboxToggleStyle()
                        .padding(.leading, 30)
                    }
                }
            }
        }
    }
}

// MARK: - menu

struct TimelapseMenuItems: View {
    @ObservedObject var timelapse: TimelapseModel
    @Environment(\.astroOpenWindow) private var openWindow

    var body: some View {
        Button(L("タイムラプス画面を開く")) { showWindow("timelapse", openWindow) }
            .keyboardShortcut("t", modifiers: [.command, .option])
        Button(L("フォルダを開く…")) {
            showWindow("timelapse", openWindow)
            timelapse.chooseFolder()
        }
        Button(L("プロジェクトを開く…")) {
            showWindow("timelapse", openWindow)
            timelapse.openProject()
        }
        Button(L("プロジェクトを保存")) { timelapse.saveProject() }
            .disabled(!timelapse.hasFrames)
        Divider()
        Button(L("調整を他のキーフレームへコピー…")) {
            showWindow("timelapse", openWindow)
            timelapse.copyOnlyStep = nil
            timelapse.showCopySheet = true
        }
        .keyboardShortcut("c", modifiers: [.command, .option])
        .disabled(timelapse.copyTargets(from: timelapse.selection ?? 0).isEmpty)
        Divider()
        Button(L("書き出し…")) { timelapse.chooseOutputAndRender() }
            .disabled(!timelapse.hasFrames || timelapse.busy)
    }
}

// MARK: - scroll bars always shown

extension View {
    /// The scroll bar of the panel always shown (the overlay scroll bars of macOS only show while scrolling, and
    /// the panels on the right are longer than the window)
    @ViewBuilder func scrollBarsAlwaysShown() -> some View {
        #if os(macOS)
        visibleScrollIndicators().background(AlwaysShownScrollBars())
        #else
        visibleScrollIndicators()
        #endif
    }
}

#if os(macOS)
private struct AlwaysShownScrollBars: NSViewRepresentable {
    func makeNSView(context: Context) -> NSView { Probe() }
    func updateNSView(_ nsView: NSView, context: Context) { (nsView as? Probe)?.apply() }

    /// finds the scroll view of the Form it is behind and gives it scroll bars that stay
    final class Probe: NSView {
        override func viewDidMoveToWindow() {
            super.viewDidMoveToWindow()
            apply()
        }
        override func layout() {
            super.layout()
            apply()
        }

        func apply() {
            DispatchQueue.main.async { [weak self] in
                guard let self, self.window != nil, let s = self.scrollView() else { return }
                if s.scrollerStyle != .legacy { s.scrollerStyle = .legacy }
                if s.autohidesScrollers { s.autohidesScrollers = false }
                if !s.hasVerticalScroller { s.hasVerticalScroller = true }
            }
        }

        private func scrollView() -> NSScrollView? {
            if let s = enclosingScrollView { return s }
            let mine = convert(bounds, to: nil)
            var level = superview
            for _ in 0..<6 {
                guard let v = level else { break }
                if let s = Self.search(v, overlapping: mine) { return s }
                level = v.superview
            }
            return nil
        }

        private static func search(_ v: NSView, overlapping r: NSRect) -> NSScrollView? {
            for sub in v.subviews {
                if let s = sub as? NSScrollView, s.convert(s.bounds, to: nil).intersects(r) { return s }
                if let s = search(sub, overlapping: r) { return s }
            }
            return nil
        }
    }
}
#endif
