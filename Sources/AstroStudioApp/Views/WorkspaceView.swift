#if os(macOS)
import AppKit
#endif
import SwiftUI
import UniformTypeIdentifiers

/// "画像の調整": adjust one image (the result of the sequence, a file or an AstroStudio document).
///  - left: icon rail (効果・ライブラリ・切り抜き・マスク・処理のカテゴリ). Clicking an icon slides the
///    function panel open to its right: the list of that category, then the settings of the process
///  - centre: zoomable before / after preview (full resolution when zoomed in) with the tools for
///    masks and cropping drawn over the image
///  - right: histogram and the editable history (masks hold their own processes; drag to reorder,
///    double-click to re-adjust, check box to switch off, delete)
struct WorkspaceView: View {
    @EnvironmentObject var model: StudioModel
    @EnvironmentObject var ws: WorkspaceModel
    @State private var viewer = ViewerController()  // not observed here
    @AppStorage("AstroStudio.workspaceRightWidth") private var rightWidth: Double = 330
    @AppStorage("AstroStudio.cropResultInViewer") private var cropResultInViewer = true
    @State private var showChannels = false
    /// iPhone / iPad (narrow): the history instead of the open function's settings
    @State private var phoneShowsHistory = false
    #if os(iOS)
    /// iPhone: what is below the picture (PhoneInfoBar)
    @AppStorage("AstroStudio.phoneInfo.page") private var phoneInfoPage = PhoneInfoPage.info
    @AppStorage("AstroStudio.phoneInfo.shown") private var phoneInfoShown = true
    @Environment(\.horizontalSizeClass) private var sizeClass
    #endif

    /// the result of the crop over the picture (bottom right): not on a narrow screen (iPhone), where it would
    /// cover the frame — the settings of 切り抜き・回転 show it below the picture there
    private var cropResultOverPicture: Bool {
        #if os(iOS)
        if sizeClass == .compact { return false }
        #endif
        return cropResultInViewer
    }

    private var cropResultSwitch: Bool {
        #if os(iOS)
        return sizeClass != .compact
        #else
        return true
        #endif
    }

    private var functionOpen: Bool { ws.panel != nil || ws.active != nil }

    var body: some View {
        layout
        .animation(.easeInOut(duration: 0.22), value: functionOpen)
        .sheet(isPresented: $ws.showComposite) { CompositeSheet().environmentObject(ws) }
        .sheet(isPresented: $ws.showExport) { ExportSheet().environmentObject(ws) }
        .sheet(isPresented: $ws.showSaveSet) { SaveSetSheet().environmentObject(ws) }
        .sheet(isPresented: $showChannels) { ChannelSheet().environmentObject(ws) }
        .onReceive(NotificationCenter.default.publisher(for: .astroOpenChannelSheet)) { _ in showChannels = true }
        .navigationTitle(ws.documentTitle.isEmpty ? L("画像の調整") : L("画像の調整 — ") + ws.documentTitle)
    }

    @ViewBuilder
    private var layout: some View {
        #if os(iOS)
        // the Mac's layout needs about 1150 points; narrower: the same parts arranged for the screen —
        // iPad upright and iPhone across: rail | panel (or the history) | image; iPhone upright: the image above
        GeometryReader { geo in
            if geo.size.width >= 1150 {
                wideLayout
            } else {
                phoneLayout(upright: geo.size.width < 700, width: geo.size.width, height: geo.size.height)
            }
        }
        #else
        wideLayout
        #endif
    }

    /// the Mac (and iPad): rail | function panel | image | history
    private var wideLayout: some View {
        HStack(spacing: 0) {
            ToolRail()
            Divider()
            if functionOpen {
                FunctionPanel()
                    .frame(width: 340)
                    .transition(.move(edge: .leading).combined(with: .opacity))
                Divider()
            }
            imageColumn
                .frame(minWidth: 420, maxWidth: .infinity)
                .clipped()
            PanelDivider(width: $rightWidth, range: 260...560)
            RightPanel()
                .frame(width: CGFloat(rightWidth))
        }
    }

    private var imageColumn: some View {
        VStack(spacing: 0) {
            topBar
            viewBar
            Divider()
            imageArea
            Divider()
            statusBar
        }
    }

    #if os(iOS)
    /// iPhone: upright, the image above and the rail with the panel (or the history) below; across, side by side
    @ViewBuilder
    private func phoneLayout(upright: Bool, width: CGFloat, height: CGFloat) -> some View {
        // iPhone (and a window as narrow): the histogram below the picture, where the information is
        let phone = upright || UIDevice.current.userInterfaceIdiom == .phone
        let tools = HStack(spacing: 0) {
            ToolRail()
            Divider()
            VStack(spacing: 0) {
                if functionOpen {
                    // no room for both: the function's settings or the history (the adjustment stays meanwhile)
                    Picker(L("表示"), selection: $phoneShowsHistory) {
                        Text(L("設定")).tag(false)
                        Text(L("履歴")).tag(true)
                    }
                    .pickerStyle(.segmented)
                    .labelsHidden()
                    .padding(.horizontal, 10)
                    .padding(.vertical, 6)
                    Divider()
                }
                if functionOpen && !phoneShowsHistory {
                    FunctionPanel()
                } else {
                    RightPanel(withHistogram: !phone)  // (the histogram and) the history
                }
            }
        }
        // a function chosen or a process opened again: its settings
        .onChange(of: ws.active?.id) { _ in phoneShowsHistory = false }
        .onChange(of: ws.panel) { _ in phoneShowsHistory = false }
        let image = VStack(spacing: 0) {
            ScrollView(.horizontal, showsIndicators: false) { topBar }
            ScrollView(.horizontal, showsIndicators: false) { viewBar }
            Divider()
            imageArea
            Divider()
            if phone && ws.isGeometryProcess {
                CropDial()  // turning with the finger below the picture, not on it
            } else if phone {
                PhoneInfoBar(page: $phoneInfoPage, shown: $phoneInfoShown)
            } else {
                statusBar
            }
        }
        .clipped()
        // room for the histogram, so that the picture does not lose all of it
        let extra: CGFloat = ws.isGeometryProcess ? 70 : phoneInfoShown && phoneInfoPage != .info ? 50 : 0
        // the parts never wider than the screen (a setting too wide for the panel would push all of it sideways)
        if upright {
            VStack(spacing: 0) {
                image.frame(width: width, height: max(280, height * 0.5) + extra)
                Divider()
                tools.frame(width: width).clipped()
            }
        } else {
            HStack(spacing: 0) {
                tools.frame(width: 368).clipped()
                Divider()
                image.frame(width: max(200, width - 369))
            }
        }
    }
    #endif

    // MARK: bars

    private var topBar: some View {
        HStack(spacing: 8) {
            Menu {
                Button(L("ファイルを開く…（画像・AstroStudio）")) { ws.openFile() }
                #if os(iOS)
                Button(L("「写真」から開く…")) { ws.openFromPhotos() }
                #endif
                Button(L("プレビュー中の画像（結果画像など）を開く")) { openFromSequence() }
            } label: {
                Label(L("開く"), systemImage: "folder")
            }
            .fixedSize()
            .disabled(ws.busy)
            Menu {
                Button(L("保存（AstroStudio 形式）")) { ws.saveDocument() }
                Button(L("別名で保存（AstroStudio 形式）…")) { ws.saveDocument(saveAs: true) }
            } label: {
                Label(L("保存"), systemImage: "square.and.arrow.down")
            } primaryAction: {
                ws.saveDocument()
            }
            .fixedSize()
            .disabled(!ws.hasImage || ws.busy)
            .help(L("元の画像と調整（処理・マスク・切り抜き）をまとめて保存します。開くと再調整できます"))
            Button { ws.showExport = true } label: { Label(L("書き出し"), systemImage: "square.and.arrow.up") }
                .disabled(!ws.hasImage || ws.busy)
                .help(L("JPEG・PNG・TIFF・BMP・FITS で書き出します"))
            Divider().frame(height: 18)
            Button { ws.showComposite = true } label: { Label(L("複数ファイルの合成"), systemImage: "square.stack.3d.up") }
                .disabled(ws.busy)
            Button { showChannels = true } label: { Label(L("チャンネル合成"), systemImage: "paintpalette") }
                .disabled(ws.busy)
                .help(L("RGB・LRGB・ナローバンド（SAO・HOO など）のモノクロ画像からカラー画像を作ります"))
            Spacer(minLength: 0)
        }
        .labelStyle(.titleAndIcon)
        .buttonStyle(.borderless)
        .padding(.horizontal, 10)
        .padding(.top, 8)
    }

    private var viewBar: some View {
        HStack(spacing: 8) {
            if ws.active != nil && !ws.isGeometryProcess && (!ws.isMaskProcess || ws.isLayerMaskEditing) {
                Picker("", selection: $ws.compare) {
                    ForEach(CompareMode.allCases) { Text($0.label).tag($0) }
                }
                .pickerStyle(.segmented)
                .labelsHidden()
                .fixedSize()
            }
            Picker(L("表示"), selection: $ws.display) {
                ForEach(EditorDisplay.allCases) { Text($0.label).tag($0) }
            }
            .fixedSize()
            Toggle(L("撮影時の色"), isOn: $ws.cameraWBDisplay)
                .lineLimit(1)
                .fixedSize()
                .help(L("現像前の RAW を、カメラの色（撮影時のホワイトバランスとカメラのカラーマトリクス）で表示します。表示だけで、データには「ホワイトバランス」「カラーマトリクス」の処理で適用します。オフ：センサーの色のまま"))
            if ws.hasOverlay && !ws.isGeometryProcess {
                Toggle(L("マスク表示"), isOn: $ws.showMask)
                    .lineLimit(1)
                    .fixedSize()
                    .help(ws.hasLayerMaskOverlay && !ws.hasMask
                          ? L("レイヤーマスク（レイヤーを重ねる範囲）を赤く表示します。表示だけで、結果には影響しません")
                          : L("マスクの部分を赤く表示します。表示だけで、結果には影響しません"))
            }
            if ws.isGeometryProcess && cropResultSwitch {
                Toggle(L("仕上がりを右下に表示"), isOn: $cropResultInViewer)
                    .lineLimit(1)
                    .fixedSize()
            }
            // always there (only shown while working): nothing moves when it appears
            ProgressView().controlSize(.small).opacity(ws.busy || ws.previewBusy ? 1 : 0)
            Spacer(minLength: 8)
            // a narrow window: the zoom bar without its slider (the labels stay on one line)
            ViewThatFits(in: .horizontal) {
                ViewerZoomBar(controller: viewer).fixedSize()
                ViewerZoomBar(controller: viewer, compact: true).fixedSize()
            }
            .layoutPriority(1)
        }
        .padding(.horizontal, 10)
        .frame(height: 34)
    }

    private var viewerMode: CompareMode {
        if ws.isGeometryProcess || (ws.isMaskProcess && !ws.isLayerMaskEditing) { return .before }
        return ws.active == nil ? .after : ws.compare
    }

    @ViewBuilder
    private var imageArea: some View {
        ZStack(alignment: .top) {
            Color.astroUnderPageBackground
            if let content = ws.content {
                ZoomableImageView(content: content, mode: viewerMode,
                                  showOverlay: ws.showMask && ws.hasOverlay && !ws.isGeometryProcess, controller: viewer,
                                  detail: ws.renderDetail, onPick: pickHandler, tool: ws.tool)
                if ws.active != nil { badges.allowsHitTesting(false) }
                if ws.isGeometryProcess && cropResultOverPicture {
                    VStack {
                        Spacer()
                        HStack {
                            Spacer()
                            ResultThumbnail(image: ws.resultThumbnail, title: L("仕上がり（回転・切り抜き後）"), height: 230,
                                            problem: ws.resultProblem)
                                .frame(width: 330)
                                .padding(8)
                                .overPictureBackground()
                                .padding(12)
                                .allowsHitTesting(false)
                        }
                    }
                }
            } else {
                VStack(spacing: 12) {
                    Image(systemName: "wand.and.stars").font(.system(size: 40))
                    Text(L("「開く」から画像（FITS・TIFF・RAW）や AstroStudio ファイルを選ぶか、メインウインドウのプレビュー中の画像を開いてください"))
                        .multilineTextAlignment(.center)
                    HStack {
                        Button(L("ファイルを開く…")) { ws.openFile() }
                        Button(L("プレビュー中の画像を開く")) { openFromSequence() }
                        Button(L("複数ファイルの合成…")) { ws.showComposite = true }
                    }
                }
                .foregroundStyle(.secondary)
                .padding(30)
                .frame(maxWidth: .infinity, maxHeight: .infinity)
            }
        }
    }

    @ViewBuilder
    private var badges: some View {
        if ws.isGeometryProcess {
            HStack { badge(L("切り抜き・回転：枠をドラッグして範囲を指定")); Spacer() }.padding(.trailing, 16)
        } else if ws.isMaskProcess && !ws.isLayerMaskEditing {
            HStack { badge(L("マスク：赤い部分に効果がかかります")); Spacer() }.padding(.trailing, 16)
        } else {
            let layer = ws.isLayerProcess || ws.isLayerMaskEditing
            let before = layer ? L("重ねる前") : (ws.isEditing ? L("この処理の直前") : L("調整前"))
            let after = ws.isLayerMaskEditing ? L("マスクの中だけ重ねた結果（赤：マスク）")
                : layer ? L("重ねた結果") : (ws.isEditing ? L("この処理の調整後（後の処理は適用時に再計算）") : L("調整後"))
            HStack {
                switch ws.compare {
                case .split:
                    badge(before); Spacer(); badge(after)
                case .after:
                    badge(after); Spacer()
                case .before:
                    badge(before); Spacer()
                }
            }
            .padding(.trailing, 16)
        }
    }

    private func badge(_ text: String) -> some View {
        Text(text)
            .font(.caption2.bold())
            .padding(.horizontal, 6).padding(.vertical, 2)
            .background(Capsule().fill(Color.black.opacity(0.55)))
            .foregroundStyle(.white)
            .padding(6)
    }

    private var statusBar: some View {
        VStack(alignment: .leading, spacing: 2) {
            HStack {
                Text(ws.documentInfo).font(.caption).foregroundStyle(.secondary).lineLimit(1)
                Spacer()
                if let p = ws.documentPath {
                    Text((p as NSString).lastPathComponent).font(.caption).foregroundStyle(.secondary).lineLimit(1)
                }
                Text(ws.displayNote).font(.caption).foregroundStyle(.secondary)
            }
            // always two lines high: messages that come and go must not change the size of the
            // image area (the picture would jump up and down while adjusting)
            VStack(alignment: .leading, spacing: 2) {
                if !ws.status.isEmpty {
                    Text(ws.status).font(.caption).lineLimit(1)
                }
                if !ws.message.isEmpty {
                    Text(ws.message).font(.caption).foregroundStyle(.orange).lineLimit(ws.status.isEmpty ? 2 : 1)
                        .help(ws.message)
                }
            }
            .frame(maxWidth: .infinity, minHeight: statusLines, maxHeight: statusLines, alignment: .topLeading)
        }
        .padding(.horizontal, 10)
        .padding(.vertical, 6)
    }

    /// two lines of caption text
    private var statusLines: CGFloat { 2 * captionLineHeight() + 2 }

    private var pickHandler: ((CGPoint) -> Void)? {
        if let d = ws.active, d.id == "repair.pixelmap" {
            // clicked pixel = defective pixel (image pixel coordinates)
            return { p in
                let entry = "\(Int(p.x)),\(Int(p.y))"
                let old = ws.value("points")
                ws.setValue("points", old.isEmpty ? entry : old + ";" + entry)
            }
        }
        guard let d = ws.active, ws.tool == nil, d.params.contains(where: { $0.key == "point" }) else { return nil }
        return { p in
            guard let v = ws.luminance(at: p) else { return }
            ws.setValue("point", formatParam(Double(max(0, min(1, v)))))
        }
    }

    private func openFromSequence() {
        model.fetchImageForWorkspace { img, title in
            if let img { ws.open(image: img, title: title) } else { ws.message = L("プレビュー中の画像がありません（シーケンスを実行してください）") }
        }
    }
}

// MARK: - icon rail

private struct ToolRail: View {
    @EnvironmentObject var ws: WorkspaceModel

    var body: some View {
        ScrollView(.vertical, showsIndicators: false) {
            VStack(spacing: 4) {
                railButton(.effects, icon: "sparkles", title: L("効果（ビビッド・暖かい …）"), tint: .orange)
                railButton(.library, icon: "books.vertical", title: L("ライブラリ（保存した処理セット）"), tint: .brown)
                Divider().frame(width: 30).padding(.vertical, 2)
                cropButton
                railButton(.masks, icon: "theatermasks", title: L("マスク（範囲・グラデーション・ブラシ）"),
                           tint: stepColor("mask.shape"))
                railButton(.layers, icon: componentIcon(HistoryItem.layerID),
                           title: L("レイヤー（複製・ほかの画像を比較（明）・比較（暗）などで重ねる）"),
                           tint: stepColor(HistoryItem.layerID))
                Divider().frame(width: 30).padding(.vertical, 2)
                ForEach(WorkspaceCatalog.processGroups) { g in
                    railButton(.category(g.category), icon: categoryIcon(g.category), title: categoryName(g.category),
                               tint: stepColor(g.items.first?.id ?? ""))
                }
                Divider().frame(width: 30).padding(.vertical, 2)
                Button {
                    NotificationCenter.default.post(name: .astroOpenChannelSheet, object: nil)
                } label: {
                    Image(systemName: "paintpalette")
                        .font(.system(size: 16))
                        .frame(width: 36, height: 32)
                }
                .buttonStyle(.plain)
                .foregroundStyle(stepColor("input.channels"))
                .help(L("チャンネル合成（RGB・LRGB・ナローバンド）"))
                .disabled(ws.busy)
                Button { ws.showComposite = true } label: {
                    Image(systemName: "square.stack.3d.up")
                        .font(.system(size: 16))
                        .frame(width: 36, height: 32)
                }
                .buttonStyle(.plain)
                .foregroundStyle(stepColor("compose.blend"))
                .help(L("複数ファイルの合成（比較明・平均・被写界深度・超解像 …）"))
                .disabled(ws.busy)
            }
            .padding(.vertical, 8)
            .padding(.horizontal, 5)
        }
        .frame(width: 48)
        .background(Color.astroControlBackground.opacity(0.6))
    }

    private func isOn(_ p: RailPanel) -> Bool {
        if let d = ws.active {
            switch p {
            case .masks: return ComponentCatalog.isMaskOperation(d.id)
            case .layers: return d.id == HistoryItem.layerID
            case .category(let c): return d.category == c || (c == "基本補正" && d.id == "tone.curves" && ws.panel == p)
            default: return ws.panel == p
            }
        }
        return ws.panel == p
    }

    private func railButton(_ p: RailPanel, icon: String, title: String, tint: Color) -> some View {
        let on = isOn(p)
        return Button {
            if on && ws.active == nil {
                ws.panel = nil
            } else {
                if ws.active != nil { ws.leaveActive() }
                ws.panel = p
            }
        } label: {
            Image(systemName: icon)
                .font(.system(size: 16))
                .frame(width: 36, height: 32)
                .background(RoundedRectangle(cornerRadius: 7).fill(on ? tint.opacity(0.25) : Color.clear))
                .overlay(RoundedRectangle(cornerRadius: 7).stroke(on ? tint : Color.clear, lineWidth: 1.5))
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .foregroundStyle(tint)
        .help(title)
        .disabled(ws.busy && !on)
    }

    private var cropButton: some View {
        let on = ws.isGeometryProcess
        let tint = stepColor("geometry.crop")
        return Button {
            if on { ws.cancel(); return }
            if ws.active != nil { ws.leaveActive() }
            ws.panel = nil
            ws.whenIdle { ws.selectCrop() }
        } label: {
            Image(systemName: "crop.rotate")
                .font(.system(size: 16))
                .frame(width: 36, height: 32)
                .background(RoundedRectangle(cornerRadius: 7).fill(on ? tint.opacity(0.25) : Color.clear))
                .overlay(RoundedRectangle(cornerRadius: 7).stroke(on ? tint : Color.clear, lineWidth: 1.5))
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .foregroundStyle(tint)
        .help(L("切り抜き・回転（傾き補正・90° 回転・反転）"))
        .disabled(!ws.hasImage || ws.busy)
    }
}

// MARK: - right column

private struct RightPanel: View {
    @EnvironmentObject var ws: WorkspaceModel
    /// false on iPhone: the histogram is below the picture there
    var withHistogram = true
    /// the histogram can be put away (more room for the history, a small screen)
    @AppStorage("AstroStudio.histogramShown") private var histogramShown = true

    var body: some View {
        VStack(spacing: 0) {
            if withHistogram {
                HistogramView(histogram: ws.histogramData,
                              title: ws.active.map { L("（%@ の結果）", $0.name) } ?? "", height: 110,
                              shown: $histogramShown)
                // the part inside the mask (a mask, a layer mask, or the one being drawn)
                if histogramShown, let inside = ws.maskHistogram {
                    HistogramView(histogram: inside, title: ws.maskHistogramTitle, height: 54, compact: true)
                }
                Divider()
            }
            HistoryPanel()
        }
    }
}

#if os(iOS)
/// iPhone, 切り抜き・回転: a scale moved sideways turns the frame finely (0.1° for 1 point), quarter turns beside it;
/// a double tap: 0°
private struct CropDial: View {
    @EnvironmentObject var ws: WorkspaceModel
    @State private var start: Double?

    private var angle: Double { Double(ws.value("angle")) ?? 0 }
    private var quarter: Double { (angle / 90).rounded() * 90 }
    private var fine: Double { angle - quarter }

    private func set(_ f: Double, quarter q: Double) { ws.setCropAngle(q + min(44.9, max(-44.9, f))) }

    var body: some View {
        HStack(spacing: 6) {
            turn("rotate.left", L("左に 90°"), clockwise: false)
            VStack(spacing: 1) {
                Text(String(format: "%.1f°", abs(fine) < 0.05 ? 0 : fine))
                    .font(.callout.monospacedDigit().weight(.semibold))
                    .foregroundStyle(abs(fine) < 0.05 ? Color.green : Color.primary)
                Canvas { ctx, size in
                    let mid = size.width / 2
                    for k in -45...45 {
                        let x = mid + CGFloat(Double(k) - fine) * 10
                        guard x >= 0, x <= size.width else { continue }
                        let h: CGFloat = k % 10 == 0 ? 16 : k % 5 == 0 ? 11 : 6
                        var p = Path()
                        p.move(to: CGPoint(x: x, y: size.height - h))
                        p.addLine(to: CGPoint(x: x, y: size.height))
                        ctx.stroke(p, with: .color(k == 0 ? .green : .secondary), lineWidth: k == 0 ? 2 : 1)
                    }
                    var needle = Path()
                    needle.move(to: CGPoint(x: mid, y: 0))
                    needle.addLine(to: CGPoint(x: mid, y: size.height))
                    ctx.stroke(needle, with: .color(.accentColor), lineWidth: 2)
                }
                .frame(height: 24)
            }
            .contentShape(Rectangle())
            .highPriorityGesture(
                DragGesture(minimumDistance: 2)
                    .onChanged { v in
                        if start == nil { start = fine }
                        var f = (start ?? 0) - Double(v.translation.width) / 10
                        if abs(f) < 0.15 { f = 0 }
                        set(f, quarter: quarter)
                    }
                    .onEnded { _ in start = nil }
            )
            .onTapGesture(count: 2) { set(0, quarter: quarter) }
            .accessibilityElement()
            .accessibilityLabel(L("傾きの補正"))
            .accessibilityValue(String(format: "%.1f°", fine))
            .accessibilityAdjustableAction { d in set(fine + (d == .increment ? 0.5 : -0.5), quarter: quarter) }
            turn("rotate.right", L("右に 90°"), clockwise: true)
        }
        .padding(.horizontal, 6)
        .frame(height: 58)
    }

    private func turn(_ icon: String, _ title: String, clockwise: Bool) -> some View {
        Button { ws.cropRotate90(clockwise: clockwise) } label: {
            Image(systemName: icon).font(.system(size: 18)).frame(width: 40, height: 44).contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .foregroundStyle(Color.accentColor)
        .accessibilityLabel(title)
    }
}

/// what PhoneInfoBar shows
enum PhoneInfoPage: String {
    case info, histogram, mask
}

/// iPhone, below the picture: the information of the image, its histogram or the mask's (small icons, or a flick
/// to the side), put away with the chevron. The line beside the icons always shows the last message.
private struct PhoneInfoBar: View {
    @EnvironmentObject var ws: WorkspaceModel
    @Binding var page: PhoneInfoPage
    @Binding var shown: Bool

    private var pages: [PhoneInfoPage] { ws.maskHistogram == nil ? [.info, .histogram] : [.info, .histogram, .mask] }
    /// (the mask was deleted: the histogram of the image)
    private var current: PhoneInfoPage { pages.contains(page) ? page : .histogram }

    var body: some View {
        VStack(spacing: 0) {
            HStack(spacing: 4) {
                icon(.info, "info.circle", L("画像の情報"))
                icon(.histogram, "chart.bar.xaxis", L("ヒストグラム"))
                if ws.maskHistogram != nil { icon(.mask, "theatermasks", L("マスクの中のヒストグラム")) }
                line.font(.caption).lineLimit(1).frame(maxWidth: .infinity, alignment: .leading)
                Button { withAnimation(.easeInOut(duration: 0.18)) { shown.toggle() } } label: {
                    Image(systemName: shown ? "chevron.down" : "chevron.up")
                        .font(.caption.weight(.semibold))
                        .frame(width: 40, height: 32)
                        .contentShape(Rectangle())
                }
                .foregroundStyle(.secondary)
                .accessibilityLabel(shown ? L("隠す") : L("表示する"))
            }
            .buttonStyle(.plain)
            .padding(.leading, 6)
            if shown {
                content
                    .frame(maxWidth: .infinity, alignment: .topLeading)
                    .contentShape(Rectangle())
                    .simultaneousGesture(DragGesture(minimumDistance: 24).onEnded { v in
                        guard abs(v.translation.width) > 40, abs(v.translation.width) > 1.5 * abs(v.translation.height) else { return }
                        go(v.translation.width < 0 ? 1 : -1)
                    })
            }
        }
    }

    @ViewBuilder private var line: some View {
        if !ws.message.isEmpty {
            Text(ws.message).foregroundStyle(.orange)
        } else if shown && current == .mask {
            Text(ws.maskHistogramTitle).foregroundStyle(.secondary)
        } else if !ws.status.isEmpty {
            Text(ws.status)
        } else if !shown {
            Text(ws.documentInfo).foregroundStyle(.secondary)
        }
    }

    @ViewBuilder private var content: some View {
        switch current {
        case .info:
            VStack(alignment: .leading, spacing: 2) {
                Text(ws.documentInfo).lineLimit(1)
                Text(ws.documentPath.map { ($0 as NSString).lastPathComponent } ?? " ").lineLimit(1).truncationMode(.middle)
                Text(ws.displayNote.isEmpty ? " " : ws.displayNote).lineLimit(1)
            }
            .font(.caption)
            .foregroundStyle(.secondary)
            .padding(.horizontal, 10)
            .padding(.bottom, 6)
        case .histogram:
            HistogramView(histogram: ws.histogramData, height: 64, bare: true)
        case .mask:
            HistogramView(histogram: ws.maskHistogram, height: 64, bare: true)
        }
    }

    private func go(_ step: Int) {
        guard let i = pages.firstIndex(of: current), pages.indices.contains(i + step) else { return }
        withAnimation(.easeInOut(duration: 0.18)) { page = pages[i + step] }
    }

    private func icon(_ p: PhoneInfoPage, _ name: String, _ title: String) -> some View {
        let on = shown && current == p
        return Button {
            withAnimation(.easeInOut(duration: 0.18)) {
                page = p
                shown = true
            }
        } label: {
            Image(systemName: name)
                .font(.system(size: 15))
                .foregroundStyle(on ? Color.accentColor : Color.secondary)
                .frame(width: 36, height: 26)
                .background(RoundedRectangle(cornerRadius: 6).fill(on ? Color.accentColor.opacity(0.18) : Color.clear))
                .frame(height: 32)
                .contentShape(Rectangle())
        }
        .accessibilityLabel(title)
    }
}
#endif

// MARK: - multi-file composites

struct CompositeSheet: View {
    @EnvironmentObject var ws: WorkspaceModel
    @Environment(\.dismiss) private var dismiss
    @State private var files: [String] = []
    @State private var componentId = "compose.blend"
    @State private var params: [String: String] = [:]
    @State private var selection = Set<String>()
    /// 景色（地上）を重ねない: only the area of the mask is composed
    @State private var useArea = false
    @StateObject private var area = MaskDrawModel()

    private var descriptor: ComponentDescriptor? { ComponentCatalog.find(componentId) }
    /// the composite has the area settings (比較明・比較暗・平均 …)
    private var hasArea: Bool { descriptor?.params.contains { $0.key == "areaMask" } ?? false }
    private static let areaKeys: Set<String> = ["areaMask", "areaMaskFile", "outside"]
    private var showArea: Bool { hasArea && useArea }

    private func binding(_ spec: ParamSpecInfo) -> Binding<String> {
        Binding(get: { params[spec.key] ?? spec.defaultValue }, set: { params[spec.key] = $0 })
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            Label(L("複数ファイルの合成"), systemImage: "square.stack.3d.up").font(.title2.bold())
            AdaptiveStack(spacing: 14) {
                VStack(alignment: .leading, spacing: 6) {
                    Text(L("ファイル（%@ 枚）", files.count)).font(.headline)
                    List(selection: $selection) {
                        ForEach(files, id: \.self) { f in
                            Text((f as NSString).lastPathComponent).help(f)
                        }
                        #if os(iOS)
                        .onDelete { rows in files.remove(atOffsets: rows) }  // (a list selects only in edit mode)
                        #endif
                    }
                    .frame(minHeight: 260)
                    .onDrop(of: [.fileURL], isTargeted: nil) { providers in
                        for p in providers {
                            _ = p.loadObject(ofClass: URL.self) { url, _ in
                                if let url { DispatchQueue.main.async { add(StudioModel.expand([url])) } }
                            }
                        }
                        return true
                    }
                    HStack {
                        Button(L("追加…")) { choose() }
                        Button(L("フォルダを追加…")) { chooseFolder() }
                        Button(L("削除")) { files.removeAll { selection.contains($0) }; selection.removeAll() }
                            .disabled(selection.isEmpty)
                        Spacer()
                    }
                    Text(L("ドラッグ＆ドロップでも追加できます")).font(.caption).foregroundStyle(.secondary)
                }
                .frame(width: showArea ? 240 : 320)
                VStack(alignment: .leading, spacing: 8) {
                    Picker(L("合成の種類"), selection: $componentId) {
                        ForEach(WorkspaceCatalog.composites) { d in
                            Label(d.name, systemImage: componentIcon(d.id)).tag(d.id)
                        }
                    }
                    if let d = descriptor {
                        Text(d.description).font(.caption).foregroundStyle(.secondary)
                            .fixedSize(horizontal: false, vertical: true)
                        Form {
                            ForEach(d.params.filter { !Self.areaKeys.contains($0.key) }) { spec in
                                ParamEditor(spec: spec, value: binding(spec), componentId: d.id)
                            }
                            if hasArea {
                                Section(L("景色（地上）を重ねない")) {
                                    Toggle(L("合成する範囲をマスクで指定する"), isOn: $useArea)
                                    Text(L("星空だけを合成し、地上の景色はぶれたり光跡が重なったりしないようにします。")
                                         + L("マスクは右の画像の上で描くか、白黒の画像ファイルで指定します"))
                                        .font(.caption).foregroundStyle(.secondary)
                                        .fixedSize(horizontal: false, vertical: true)
                                    if useArea {
                                        ForEach(d.params.filter { $0.key == "outside" || $0.key == "areaMaskFile" }) { spec in
                                            ParamEditor(spec: spec, value: binding(spec), componentId: d.id)
                                        }
                                    }
                                }
                            }
                        }
                        .groupedFormStyle()
                    }
                }
                .frame(macMinWidth: 340, maxWidth: showArea ? 360 : .infinity)
                if showArea {
                    MaskDrawPanel(model: area, legend: L("赤い部分 = 合成する範囲（それ以外は「範囲の外」の設定）"))
                        .macMinWidth(560)
                }
            }
            HStack {
                Text(L("結果は「画像の調整」で開きます。ファイルの読み込みには「ファイル読み込み」と同じ仕組み（RAW・FITS・TIFF）を使います"))
                    .font(.caption).foregroundStyle(.secondary)
                Spacer()
                Button(L("キャンセル")) { dismiss() }
                    .keyboardShortcut(.cancelAction)
                Button(L("合成")) {
                    if let d = descriptor {
                        var p = params
                        for s in d.params where p[s.key] == nil { p[s.key] = s.defaultValue }
                        if hasArea {
                            p["areaMask"] = useArea ? area.json : ""
                            if !useArea { p["areaMaskFile"] = "" }
                        }
                        ws.composite(files: files, component: d, params: p)
                    }
                    dismiss()
                }
                .keyboardShortcut(.defaultAction)
                .disabled(files.isEmpty || ws.busy)
            }
        }
        .padding(18)
        .macFrame(width: showArea ? 1240 : 780, height: showArea ? 720 : 560)
        .onChange(of: componentId) { _ in params = [:] }
        .onChange(of: files) { f in if let first = f.first { area.showFile(first) } }
        .onChange(of: useArea) { on in if on, let first = files.first { area.showFile(first) } }
    }

    private func add(_ paths: [String]) {
        for p in paths where !files.contains(p) { files.append(p) }
    }

    private func choose() {
        FilePanel.open(message: L("合成するファイルを選んでください"), multiple: true, photos: true) { urls in add(urls.map(\.path)) }
    }

    private func chooseFolder() {
        FilePanel.open(message: L("合成するファイルのフォルダを選んでください"), files: false,
                       directories: true) { urls in add(StudioModel.expand(urls)) }
    }
}

// MARK: - channel combination (RGB / LRGB / narrow band)

extension Notification.Name {
    static let astroOpenChannelSheet = Notification.Name("AstroStudio.openChannelSheet")
}

struct ChannelSheet: View {
    @EnvironmentObject var ws: WorkspaceModel
    @Environment(\.dismiss) private var dismiss
    @State private var params: [String: String] = [:]

    private var descriptor: ComponentDescriptor? { ComponentCatalog.find("input.channels") }
    private func value(_ key: String) -> String {
        params[key] ?? descriptor?.params.first(where: { $0.key == key })?.defaultValue ?? ""
    }

    private func binding(_ key: String) -> Binding<String> {
        Binding(get: { value(key) }, set: { params[key] = $0 })
    }

    /// settings that matter for the chosen kind
    private func visible(_ key: String) -> Bool {
        let mode = value("mode")
        switch key {
        case "fileL", "lWeight": return mode == "lrgb"
        case "fileR", "fileG", "fileB": return mode != "narrow"
        case "fileHa", "fileOIII", "fileSII", "palette": return mode == "narrow"
        default:
            if key.hasPrefix("mix_") { return mode == "narrow" && value("palette") == "custom" }
            return true
        }
    }

    private var ready: Bool {
        let keys = value("mode") == "narrow" ? ["fileHa", "fileOIII", "fileSII"] : ["fileL", "fileR", "fileG", "fileB"]
        return keys.contains { !value($0).isEmpty }
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            Label(L("チャンネル合成（RGB・LRGB・ナローバンド）"), systemImage: "paintpalette").font(.title2.bold())
            if let d = descriptor {
                Text(d.description).font(.caption).foregroundStyle(.secondary)
                    .fixedSize(horizontal: false, vertical: true)
                Form {
                    ForEach(d.params.filter { visible($0.key) }) { spec in
                        ParamEditor(spec: spec, value: binding(spec.key), componentId: d.id)
                    }
                }
                .groupedFormStyle()
            } else {
                Text(L("チャンネル合成の処理が見つかりません")).foregroundStyle(.orange)
            }
            HStack {
                Text(L("結果は「画像の調整」で開きます。シーケンスでは「入力」の「チャンネル合成」として使えます"))
                    .font(.caption).foregroundStyle(.secondary)
                Spacer()
                Button(L("キャンセル")) { dismiss() }
                    .keyboardShortcut(.cancelAction)
                Button(L("合成")) {
                    if let d = descriptor {
                        var p = params
                        for s in d.params where p[s.key] == nil { p[s.key] = s.defaultValue }
                        ws.composite(files: [], component: d, params: p)
                    }
                    dismiss()
                }
                .keyboardShortcut(.defaultAction)
                .disabled(!ready || ws.busy)
            }
        }
        .padding(18)
        .macFrame(width: 620, height: 640)
    }
}

// MARK: - menu bar

/// "画像処理" menu: every process opens the workspace with that process selected
struct ProcessMenuItems: View {
    @ObservedObject var workspace: WorkspaceModel
    let model: StudioModel
    @Environment(\.astroOpenWindow) private var openWindow

    var body: some View {
        Button(L("画像の調整画面を開く")) { showWindow("workspace", openWindow) }
            .keyboardShortcut("e")
        Button(L("プレビュー中の画像を調整画面で開く")) {
            showWindow("workspace", openWindow)
            model.fetchImageForWorkspace { img, title in
                if let img { workspace.open(image: img, title: title) }
            }
        }
        Button(L("ファイルを開いて調整…（画像・AstroStudio）")) {
            showWindow("workspace", openWindow)
            workspace.openFile()
        }
        Button(L("AstroStudio 形式で保存")) { workspace.saveDocument() }
            .keyboardShortcut("s", modifiers: [.command, .option])
            .disabled(!workspace.hasImage)
        Button(L("書き出し（JPEG・PNG・TIFF・BMP・FITS）…")) {
            showWindow("workspace", openWindow)
            workspace.showExport = true
        }
        .keyboardShortcut("e", modifiers: [.command, .shift])
        .disabled(!workspace.hasImage)
        Divider()
        Menu(L("効果")) {
            ForEach(EffectPresets.all) { set in
                Button {
                    showWindow("workspace", openWindow)
                    workspace.applySet(set)
                } label: {
                    Label(set.name, systemImage: set.icon)
                }
                .disabled(!workspace.hasImage)
            }
        }
        Button(L("切り抜き・回転")) {
            showWindow("workspace", openWindow)
            workspace.panel = nil
            workspace.selectCrop()
        }
        .disabled(!workspace.hasImage)
        Menu(L("マスク")) {
            ForEach(MaskKind.all) { k in
                Button {
                    showWindow("workspace", openWindow)
                    workspace.selectMask(k)
                } label: {
                    Label(k.name, systemImage: k.icon)
                }
                .disabled(!workspace.hasImage)
            }
        }
        ForEach(WorkspaceCatalog.processGroups) { g in
            Menu(g.title) {
                ForEach(g.items) { d in
                    Button {
                        showWindow("workspace", openWindow)
                        workspace.panel = .category(g.category)
                        workspace.select(d)
                    } label: {
                        Label(d.name, systemImage: componentIcon(d.id))
                    }
                    .disabled(!workspace.hasImage)
                }
            }
        }
        Divider()
        Button(L("複数ファイルの合成…")) {
            showWindow("workspace", openWindow)
            workspace.showComposite = true
        }
        Button(L("チャンネル合成（RGB・LRGB・ナローバンド）…")) {
            showWindow("workspace", openWindow)
            // the window may still be opening: give it a moment to listen
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.4) {
                NotificationCenter.default.post(name: .astroOpenChannelSheet, object: nil)
            }
        }
    }
}
