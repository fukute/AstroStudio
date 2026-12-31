import SwiftUI
import UniformTypeIdentifiers
#if canImport(AstroCore)
import AstroCore  // Swift Package build (Xcode: the bridging header)
#endif

/// ライブスタック: frames taken with a camera, or saved by the capture program into a folder, stacked as they arrive
struct LiveStackView: View {
    @EnvironmentObject var lm: LiveStackModel
    @EnvironmentObject var ws: WorkspaceModel
    @Environment(\.astroOpenWindow) private var openWindow
    @StateObject private var viewer = ViewerController()
    @StateObject private var smallViewer = ViewerController()
    #if os(iOS)
    @Environment(\.horizontalSizeClass) private var sizeClass
    #endif
    /// iPhone (and iPad upright): the column shown
    @AppStorage("AstroStudio.live.part") private var part = 0

    var body: some View {
        VStack(spacing: 0) {
            ToolColumns(split: "livestack", left: ToolPart(title: L("設定"), minWidth: 290, idealWidth: 310, maxWidth: 400, pad: 320),
                        center: ToolPart(title: L("画像"), minWidth: 480),
                        right: ToolPart(title: L("フレーム"), minWidth: 300, idealWidth: 360, maxWidth: 520, pad: 330),
                        part: $part) {
                LiveSettingsSidebar(openInWorkspace: {
                    lm.openInWorkspace(ws)
                    showWindow("workspace", openWindow)
                })
            } centerView: {
                VStack(spacing: 0) {
                    viewBar
                    Divider()
                    viewerArea
                }
            } rightView: {
                LiveResultsPanel()
            }
            .smallPreview {
                if let c = lm.content {
                    ZoomableImageView(content: c, mode: .after, showOverlay: false, controller: smallViewer)
                } else {
                    Text(emptyMessage).font(.caption).foregroundStyle(.white.opacity(0.7)).multilineTextAlignment(.center).padding()
                }
            } controls: {
                viewModePicker
            }
            Divider()
            statusBar
        }
        // iPhone: the picture once frames come
        .onChange(of: lm.capturing) { on in if on { showPicture() } }
        .onChange(of: lm.watching) { on in if on { showPicture() } }
        // iPhone / iPad: the screen stays on while frames are taken or watched for
        .onChange(of: lm.watching || lm.cameraBusy) { on in KeepAwake.set("livestack", on) }
        .onDrop(of: [.fileURL], isTargeted: nil) { providers in
            var urls: [URL] = []
            let group = DispatchGroup()
            for p in providers {
                group.enter()
                _ = p.loadObject(ofClass: URL.self) { url, _ in
                    if let url { DispatchQueue.main.async { urls.append(url) } }
                    group.leave()
                }
            }
            group.notify(queue: .main) {
                let dirs = urls.filter { (try? $0.resourceValues(forKeys: [.isDirectoryKey]).isDirectory) == true }
                if let d = dirs.first, urls.count == 1 {
                    lm.folder = d
                } else if !urls.isEmpty {
                    lm.add(urls: urls.sorted { $0.path < $1.path })
                }
            }
            return true
        }
    }

    /// iPhone: to the picture, unless it is already in sight above the settings
    private func showPicture() {
        #if os(iOS)
        // (as kept: the value of the view may be one change behind)
        if UserDefaults.standard.integer(forKey: "AstroStudio.live.part") == 0 && SmallPreview.isShown("livestack") { return }
        #endif
        part = 1
    }

    @ViewBuilder private var viewBar: some View {
        #if os(iOS)
        if sizeClass == .compact {
            // iPhone: two lines (one was wider than the screen)
            VStack(spacing: 5) {
                HStack(spacing: 8) {
                    viewModePicker
                    Spacer(minLength: 4)
                    ZoomFitButton(controller: viewer)
                }
                HStack(spacing: 8) {
                    stretchPicker.fixedSize()
                    Spacer(minLength: 4)
                    autoToggle.fixedSize()
                }
            }
            .padding(.horizontal, 10)
            .padding(.vertical, 5)
        } else {
            wideBar
        }
        #else
        wideBar
        #endif
    }

    private var viewModePicker: some View {
        Picker("", selection: $lm.viewMode) {
            ForEach(LiveStackModel.ViewMode.allCases) { Text($0.label).tag($0) }
        }
        .pickerStyle(.segmented)
        .labelsHidden()
        .fixedSize()
    }

    private var stretchPicker: some View {
        Picker(L("表示"), selection: $lm.stretchMode) {
            ForEach(StretchMode.allCases) { Text($0.label).tag($0) }
        }
        .macWidth(210)
        .help(L("自動のときの見え方（重ねたデータはそのまま）。細かくは右の「表示の調整」で"))
    }

    private var autoToggle: some View {
        Toggle(L("自動"), isOn: Binding(get: { lm.display.auto }, set: { lm.display.auto = $0 }))
            .checkboxToggleStyle()
            .help(L("オン：ブラック・ミッド・ホワイトを重ねた像から自動で決めます"))
    }

    private var wideBar: some View {
        HStack(spacing: 8) {
            viewModePicker
            stretchPicker
            autoToggle
            Spacer(minLength: 8)
            ViewThatFits(in: .horizontal) {
                ViewerZoomBar(controller: viewer).fixedSize()
                ViewerZoomBar(controller: viewer, compact: true).fixedSize()
            }
            .layoutPriority(1)
        }
        .padding(.horizontal, 10)
        .scrollsSidewaysOnPhone()
        .frame(height: 34)
    }

    @ViewBuilder
    private var viewerArea: some View {
        if let c = lm.content {
            ZoomableImageView(content: c, mode: .after, showOverlay: false, controller: viewer)
                .background(Color.black)
        } else {
            VStack(spacing: 12) {
                Image(systemName: "sparkles.rectangle.stack").font(.system(size: 44)).foregroundStyle(.secondary)
                Text(emptyMessage).foregroundStyle(.secondary)
                Text(lm.source == .camera ? L("1 枚撮るたびに保存して、星で位置を合わせて重ね、だんだんノイズの少ない像になります")
                     : L("新しいフレームが保存されるたびに、星で位置を合わせて重ね、だんだんノイズの少ない像になります"))
                    .font(.caption).foregroundStyle(.secondary)
                if lm.source == .camera, lm.camera == nil {
                    Button(L("カメラを探す")) { lm.refreshCameras() }.controlSize(.large)
                } else if lm.source == .folder, !lm.watching {
                    HStack {
                        Button(L("フォルダを選ぶ…")) { lm.chooseFolder() }
                        Button(L("始める")) { lm.start() }
                            .buttonStyle(.borderedProminent)
                            .disabled(lm.folder == nil)
                    }
                    .controlSize(.large)
                }
            }
            .frame(maxWidth: .infinity, maxHeight: .infinity)
            .background(Color.black.opacity(0.85))
        }
    }

    private var emptyMessage: String {
        if lm.source == .camera {
            if lm.capturing { return L("最初のフレームを撮っています…") }
            return lm.camera == nil ? L("カメラを選んで「接続」、露出とゲインを決めて「撮影開始」を押してください")
                : L("露出とゲインを決めて「撮影開始」を押してください")
        }
        return lm.watching ? L("最初のフレームを待っています…") : L("撮影ソフトがフレームを保存するフォルダを選んで「始める」を押してください")
    }

    private var running: Bool { lm.watching || lm.cameraBusy }

    private var statusBar: some View {
        HStack(spacing: 10) {
            ProgressView().controlSize(.small).opacity(lm.working ? 1 : 0)
            Circle()
                .fill(running ? (lm.paused ? Color.orange : Color.green) : Color.gray)
                .frame(width: 8, height: 8)
            Text(lm.paused && running ? L("一時停止中") : lm.makingMaster != nil ? L("%@を撮影中", lm.makingMaster!.label)
                 : lm.capturing ? L("撮影中") : lm.watching ? L("フォルダを見ています") : L("止まっています"))
                .font(.caption.weight(.semibold))
            if lm.cameraBusy, lm.exposureProgress > 0 {
                ProgressView(value: lm.exposureProgress).frame(width: 90)
                Text(lm.captureNote).font(.caption.monospacedDigit()).foregroundStyle(.secondary)
            }
            if lm.queued > 0 { Text(L("待ち %@ 枚", lm.queued)).font(.caption).foregroundStyle(.secondary) }
            Text(lm.status).font(.caption).foregroundStyle(.secondary).lineLimit(1).help(lm.status)
            Spacer()
        }
        .padding(.horizontal, 12)
        .frame(height: StatusBar.height)  // (a fixed height: the picture above must not move)
    }
}

// MARK: - settings

private struct LiveSettingsSidebar: View {
    @EnvironmentObject var lm: LiveStackModel
    let openInWorkspace: () -> Void

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 14) {
                Picker("", selection: $lm.source) {
                    ForEach(LiveStackModel.Source.allCases) { Text($0.label).tag($0) }
                }
                .pickerStyle(.segmented)
                .labelsHidden()
                .disabled(lm.watching || lm.cameraBusy)
                if lm.source == .camera {
                    LiveCameraPanel()
                } else {
                    folder
                    controls
                }
                DottedLine()
                alignment
                DottedLine()
                filters
                DottedLine()
                combine
                DottedLine()
                calibration
                if lm.optionsPending {
                    Label(L("設定を変えました。「リセット」で反映します（それまでは前の設定で重ねます）"), systemImage: "exclamationmark.circle")
                        .font(.caption).foregroundStyle(.orange).fixedSize(horizontal: false, vertical: true)
                }
                DottedLine()
                output
            }
            .padding(14)
        }
        .keepsScroll("live")
    }

    private func header(_ title: String, _ icon: String) -> some View {
        Label(title, systemImage: icon).font(.headline)
    }

    private var folder: some View {
        VStack(alignment: .leading, spacing: 6) {
            HStack {
                header(L("見るフォルダ"), "folder")
                Spacer()
                Button(L("選ぶ…")) { lm.chooseFolder() }
            }
            Text(lm.folder?.shownPath ?? L("撮影ソフト（SharpCap・NINA・APT・ASIAIR など）の保存先"))
                .font(.caption).foregroundStyle(lm.folder == nil ? .secondary : .primary)
                .lineLimit(3).truncationMode(.middle)
            Toggle(L("今あるファイルも重ねる"), isOn: $lm.includeExisting)
                .help(L("オフ：始めた後に保存されたフレームだけ。オン：フォルダにすでにあるフレームから（撮影順）"))
            Toggle(L("サブフォルダも見る"), isOn: $lm.includeSubfolders)
                .help(L("日付・対象ごとにフォルダを分けて保存する撮影ソフトのとき"))
        }
        .disabled(lm.watching)
    }

    private var controls: some View {
        VStack(alignment: .leading, spacing: 8) {
            HStack {
                if lm.watching {
                    Button { lm.stop() } label: {
                        Label(L("止める"), systemImage: "stop.fill").frame(maxWidth: .infinity)
                    }
                    .controlSize(.large)
                } else {
                    Button { lm.start() } label: {
                        Label(L("始める"), systemImage: "play.fill").frame(maxWidth: .infinity)
                    }
                    .buttonStyle(.borderedProminent)
                    .controlSize(.large)
                    .disabled(lm.folder == nil)
                }
                Toggle(isOn: $lm.paused) { Image(systemName: "pause.fill") }
                    .toggleStyle(.button)
                    .controlSize(.large)
                    .help(L("一時停止：新しいフレームは待たせておき、再開したら重ねます（雲が通る間など）"))
                    .disabled(!lm.watching)
                Button { lm.reset() } label: { Image(systemName: "arrow.counterclockwise") }
                    .controlSize(.large)
                    .help(L("リセット：重ねた像を捨てて、次のフレームから新しく重ねます（構図を変えたとき・設定を変えたとき）"))
            }
        }
    }

    private var alignment: some View {
        VStack(alignment: .leading, spacing: 6) {
            header(L("位置合わせ"), "scope")
            Toggle(L("星で位置を合わせる"), isOn: $lm.align)
            Toggle(L("回転も合わせる（経緯台・視野回転）"), isOn: $lm.rotation)
                .disabled(!lm.align)
            Text(L("最初に重ねたフレームが基準になります")).font(.caption).foregroundStyle(.secondary)
        }
    }

    private var filters: some View {
        VStack(alignment: .leading, spacing: 6) {
            header(L("外すフレーム"), "line.3.horizontal.decrease.circle")
            Toggle(isOn: $lm.filterFwhm) {
                Text(L("星がぼけたフレーム（基準の %@ 倍より太い）", String(format: "%.1f", lm.maxFwhmRatio)))
            }
            ParamSlider(value: $lm.maxFwhmRatio, in: 1.2...3, step: 0.1)
                .disabled(!lm.filterFwhm)
                .help(L("風・ピントずれ・追尾の失敗"))
            Toggle(isOn: $lm.filterStars) {
                Text(L("星が少ないフレーム（基準の %@% 未満）", Int((lm.minStarsRatio * 100).rounded())))
            }
            ParamSlider(value: $lm.minStarsRatio, in: 0.1...0.9, step: 0.05)
                .disabled(!lm.filterStars)
                .help(L("雲・夜露・明るくなった空"))
        }
    }

    private var combine: some View {
        VStack(alignment: .leading, spacing: 6) {
            header(L("重ね方"), "square.stack.3d.up")
            Toggle(isOn: $lm.sigmaClip) {
                Text(L("飛び出した値を外す（κ %@）", String(format: "%.1f", lm.kappa)))
            }
            .help(L("人工衛星・飛行機・宇宙線を、5 枚目から外します。オフ：ただの平均"))
            ParamSlider(value: $lm.kappa, in: 1.5...4, step: 0.1)
                .disabled(!lm.sigmaClip)
            Toggle(L("空の明るさをそろえる"), isOn: $lm.matchBackground)
                .help(L("薄明・月明かりで空の明るさが変わっても、むらにしません"))
            Toggle(L("ホットピクセルを除く"), isOn: $lm.hotPixels)
                .help(L("ダークがないとき、ぽつんと明るい画素を周りの値で置き換えます"))
        }
    }

    private var calibration: some View {
        VStack(alignment: .leading, spacing: 6) {
            header(L("キャリブレーション"), "slider.horizontal.below.square.filled.and.square")
            master(.dark, lm.dark)
            master(.flat, lm.flat)
            master(.bias, lm.bias)
            Text(L("マスターフレーム（同じカメラ・同じ大きさ）。ダークを引き、フラット（バイアスを引いたもの）で割ってから重ねます"))
                .font(.caption).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
            if lm.source == .camera {
                LiveMasterCapture()
            }
        }
    }

    private func master(_ kind: LiveStackModel.MasterKind, _ url: URL?) -> some View {
        HStack {
            Text(kind.label).frame(width: 56, alignment: .leading)
            Text(url?.lastPathComponent ?? L("なし")).font(.caption).foregroundStyle(url == nil ? .secondary : .primary)
                .lineLimit(1).truncationMode(.middle)
                .help(url?.path ?? "")
            Spacer()
            if url != nil {
                Button {
                    switch kind {
                    case .dark: lm.dark = nil
                    case .flat: lm.flat = nil
                    case .bias: lm.bias = nil
                    }
                } label: { Image(systemName: "xmark.circle") }
                    .buttonStyle(.borderless)
            }
            Button(L("選ぶ…")) { lm.chooseMaster(kind) }
        }
        .disabled(lm.makingMaster != nil)
    }

    private var output: some View {
        VStack(alignment: .leading, spacing: 6) {
            header(L("重ねた像"), "square.and.arrow.down")
            Toggle(L("止めたときに自動で保存（FITS）"), isOn: $lm.autoSave)
                .help(L("撮影したフレームの保存先、または見ているフォルダの中の「%@」フォルダへ", LiveStackModel.outputFolderName))
            HStack {
                Button(L("保存…")) { lm.save() }
                    .help(L("FITS・TIFF：重ねたデータのまま（後で処理する）。PNG・JPEG：画面の見え方のまま"))
                Button(L("画像の調整で開く")) { openInWorkspace() }
            }
            .disabled(!lm.hasStack)
        }
    }
}

// MARK: - results

private struct LiveResultsPanel: View {
    @EnvironmentObject var lm: LiveStackModel
    @AppStorage("AstroStudio.live.panel") private var tab = 0

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            stats
            DottedLine()
            Picker("", selection: $tab) {
                Text(L("フレーム")).tag(0)
                Text(L("表示の調整")).tag(1)
            }
            .pickerStyle(.segmented)
            .labelsHidden()
            if tab == 1 {
                LiveDisplayPanel()
            } else {
                HistogramView(histogram: lm.histogram, title: L("重ねた像"), height: 96)
                DottedLine()
                LiveFrameGraph()
                    .frame(height: 96)
                DottedLine()
                frameList
            }
        }
        .padding(10)
    }

    private var stats: some View {
        Grid(alignment: .leading, horizontalSpacing: 14, verticalSpacing: 4) {
            GridRow {
                stat(L("重ねた"), L("%@ 枚", lm.stacked), .primary)
                stat(L("外した"), L("%@ 枚", lm.rejected), lm.rejected > 0 ? .orange : .secondary)
            }
            GridRow {
                stat(L("露出の合計"), lm.exposureText, .primary)
                if let t = lm.startedAt {
                    TimelineView(.periodic(from: .now, by: 1)) { _ in
                        stat(L("始めてから"), Self.elapsed(since: t), .secondary)
                    }
                }
            }
        }
    }

    private func stat(_ title: String, _ value: String, _ color: Color) -> some View {
        VStack(alignment: .leading, spacing: 0) {
            Text(title).font(.caption2).foregroundStyle(.secondary)
            Text(value).font(.title3.monospacedDigit().weight(.semibold)).foregroundStyle(color)
        }
    }

    private static func elapsed(since t: Date) -> String {
        let s = Int(Date().timeIntervalSince(t))
        return s >= 3600 ? String(format: "%d:%02d:%02d", s / 3600, (s % 3600) / 60, s % 60) : String(format: "%d:%02d", s / 60, s % 60)
    }

    private var frameList: some View {
        VStack(alignment: .leading, spacing: 4) {
            Text(L("フレーム（ダブルクリックで表示）")).font(.caption.weight(.semibold))
            List(selection: $lm.selection) {
                ForEach(lm.entries.reversed()) { e in
                    LiveFrameRow(entry: e)
                        .tag(e.id)
                        .contentShape(Rectangle())
                        .onTapGesture(count: 2) { lm.showFrame(e) }
                        .onTapGesture { lm.selection = e.id }
                }
            }
            .alternatingRowsListStyle()
        }
    }
}

private struct LiveFrameRow: View {
    let entry: LiveStackModel.Entry

    var body: some View {
        HStack(alignment: .top, spacing: 6) {
            icon.frame(width: 16)
            VStack(alignment: .leading, spacing: 1) {
                Text(entry.name).font(.caption).lineLimit(1).truncationMode(.middle)
                if let r = entry.report {
                    if r.accepted {
                        Text(String(format: L("星 %d  FWHM %.1f px  ずれ %+.1f, %+.1f  回転 %+.2f°  %.1f 秒"), r.stars, r.fwhm, r.dx, r.dy, r.rotation, r.seconds))
                            .font(.caption2.monospacedDigit()).foregroundStyle(.secondary).lineLimit(1)
                    } else {
                        Text(r.reason).font(.caption2).foregroundStyle(.orange).lineLimit(2)
                    }
                } else {
                    Text(entry.state == .working ? L("重ねています…") : L("待っています")).font(.caption2).foregroundStyle(.secondary)
                }
            }
        }
    }

    @ViewBuilder private var icon: some View {
        switch entry.state {
        case .waiting: Image(systemName: "clock").foregroundStyle(.secondary)
        case .working: ProgressView().controlSize(.mini)
        case .done:
            if entry.report?.accepted == true {
                Image(systemName: "checkmark.circle.fill").foregroundStyle(.green)
            } else {
                Image(systemName: "xmark.circle.fill").foregroundStyle(.orange)
            }
        }
    }
}

/// FWHM (orange) and the number of stars (blue) of every frame; frames left out marked below
private struct LiveFrameGraph: View {
    @EnvironmentObject var lm: LiveStackModel

    var body: some View {
        VStack(alignment: .leading, spacing: 2) {
            HStack(spacing: 8) {
                Text(L("フレームごと")).font(.caption.weight(.semibold))
                Text("— FWHM").font(.caption2).foregroundStyle(.orange)
                Text(L("— 星の数")).font(.caption2).foregroundStyle(Color(red: 0.4, green: 0.6, blue: 1))
                Text(L("▲ 外した")).font(.caption2).foregroundStyle(.red)
            }
            Canvas { ctx, size in draw(ctx, size) }
                .background(RoundedRectangle(cornerRadius: 5).fill(Color.black.opacity(0.8)))
        }
    }

    private func draw(_ ctx: GraphicsContext, _ size: CGSize) {
        let rs = lm.entries.compactMap(\.report)
        guard rs.count >= 1 else { return }
        let n = rs.count
        func x(_ i: Int) -> CGFloat { n == 1 ? size.width / 2 : 6 + (size.width - 12) * CGFloat(i) / CGFloat(n - 1) }
        let fw = rs.map(\.fwhm).filter { $0 > 0 }, st = rs.map { Double($0.stars) }
        let fwMax = max(1, (fw.max() ?? 1) * 1.1), stMax = max(1, (st.max() ?? 1) * 1.1)
        let h = size.height - 12
        func series(_ values: [Double], _ top: Double, _ color: Color) {
            var p = Path()
            var started = false
            for (i, v) in values.enumerated() where v > 0 {
                let pt = CGPoint(x: x(i), y: 4 + h * (1 - CGFloat(v / top)))
                if started { p.addLine(to: pt) } else { p.move(to: pt); started = true }
                ctx.fill(Path(ellipseIn: CGRect(x: pt.x - 1.5, y: pt.y - 1.5, width: 3, height: 3)), with: .color(color))
            }
            ctx.stroke(p, with: .color(color.opacity(0.8)), lineWidth: 1)
        }
        series(st, stMax, Color(red: 0.4, green: 0.6, blue: 1))
        series(rs.map(\.fwhm), fwMax, .orange)
        for (i, r) in rs.enumerated() where !r.accepted {
            var t = Path()
            let cx = x(i), y = size.height - 2
            t.move(to: CGPoint(x: cx, y: y - 6))
            t.addLine(to: CGPoint(x: cx - 3.5, y: y))
            t.addLine(to: CGPoint(x: cx + 3.5, y: y))
            t.closeSubpath()
            ctx.fill(t, with: .color(.red))
        }
    }
}

// MARK: - the camera

private struct LiveCameraPanel: View {
    @EnvironmentObject var lm: LiveStackModel
    @AppStorage("AstroStudio.live.showConnection") private var showConnection = false
    @AppStorage("AstroStudio.live.showSimulator") private var showSimulator = true
    @State private var exposureText = ""

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            cameraChoice
            if lm.camera != nil {
                DottedLine()
                exposure
                ForEach(lm.cameraControls) { c in
                    CameraControlRow(control: c, enabled: !lm.cameraBusy || Self.liveControls.contains(c.id)) { lm.setControl(c.id, $0) }
                }
                if !lm.simulatorControls.isEmpty {
                    DisclosureGroup(L("シミュレーター（練習用の空）"), isExpanded: $showSimulator) {
                        VStack(alignment: .leading, spacing: 6) {
                            ForEach(lm.simulatorControls) { c in
                                CameraControlRow(control: c, enabled: true) { lm.setControl(c.id, $0) }
                            }
                        }
                        .padding(.top, 4)
                    }
                    .font(.callout)
                }
                DottedLine()
                capture
            }
        }
        .onAppear {
            if lm.cameraList.cameras.isEmpty { lm.refreshCameras() }
        }
    }

    /// may be changed while frames are taken (the next frame uses them)
    static let liveControls: Set<String> = ["gain", "offset", "target", "cooler", "dew"]

    private var cameraChoice: some View {
        VStack(alignment: .leading, spacing: 6) {
            HStack {
                Label(L("カメラ"), systemImage: "camera").font(.headline)
                Spacer()
                if lm.listing || lm.connecting { ProgressView().controlSize(.small) }
                Button { lm.refreshCameras() } label: { Image(systemName: "arrow.clockwise") }
                    .buttonStyle(.borderless)
                    .help(L("つながっているカメラを探し直す"))
                    .disabled(lm.listing || lm.camera != nil)
            }
            Picker("", selection: $lm.cameraID) {
                if lm.cameraList.cameras.isEmpty { Text(lm.listing ? L("探しています…") : L("見つかりません")).tag("") }
                ForEach(lm.cameraList.cameras) { c in
                    Text(c.name + "  ·  " + Self.driverLabel(c.driver)).tag(c.id)
                }
            }
            .labelsHidden()
            .disabled(lm.camera != nil)
            if let c = lm.selectedCamera {
                Text(Self.describe(c)).font(.caption).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
            }
            HStack {
                if lm.camera == nil {
                    Button { lm.connect() } label: { Label(L("接続"), systemImage: "cable.connector").frame(maxWidth: .infinity) }
                        .buttonStyle(.borderedProminent)
                        .disabled(lm.selectedCamera == nil || lm.connecting)
                } else {
                    Button { lm.disconnect() } label: { Label(L("切断"), systemImage: "cable.connector.slash").frame(maxWidth: .infinity) }
                        .disabled(lm.cameraBusy)
                }
            }
            ForEach(lm.cameraList.notes, id: \.self) { n in
                Text(n).font(.caption2).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
            }
            DisclosureGroup(L("接続の設定（INDI・Alpaca・SDK）"), isExpanded: $showConnection) {
                VStack(alignment: .leading, spacing: 6) {
                    Toggle(L("INDI サーバーのカメラも探す"), isOn: $lm.indiEnabled)
                        .help(L("INDI（indiserver・KStars/Ekos・StellarMate・Astroberry）につながっているカメラ。キヤノン・ニコン・ソニーのデジカメも INDI の gPhoto ドライバーで使えます"))
                    HStack {
                        TextField(L("ホスト"), text: $lm.indiHost).textFieldStyle(.roundedBorder)
                        TextField(L("ポート"), value: $lm.indiPort, format: .number.grouping(.never))
                            .textFieldStyle(.roundedBorder).frame(width: 64)
                    }
                    .disabled(!lm.indiEnabled)
                    Toggle(L("ASCOM Alpaca のカメラも探す"), isOn: $lm.alpacaEnabled)
                        .help(L("ネットワークの ASCOM Alpaca のカメラ。Windows の PC で ASCOM Remote を動かすと、その PC の ASCOM ドライバーのカメラをほかの PC・Mac・スマホから使えます"))
                    HStack {
                        TextField(alpacaHostHint, text: $lm.alpacaHost).textFieldStyle(.roundedBorder)
                        TextField(L("ポート"), value: $lm.alpacaPort, format: .number.grouping(.never))
                            .textFieldStyle(.roundedBorder).frame(width: 64)
                    }
                    .disabled(!lm.alpacaEnabled)
                    #if os(macOS)
                    Text(L("ZWO ASI SDK（libASICamera2.dylib）")).font(.caption)
                    HStack {
                        TextField(L("自動（Application Support・/usr/local/lib など）"), text: $lm.zwoLibrary).textFieldStyle(.roundedBorder)
                        Button(L("選ぶ…")) { chooseLibrary() }
                    }
                    Text(L("ほかのカメラの SDK のフォルダ（Player One・QHY・PoleMaster・SVBONY・ToupTek 系）")).font(.caption)
                        .fixedSize(horizontal: false, vertical: true)
                    HStack {
                        TextField(L("自動（Application Support・/usr/local/lib など）"), text: $lm.sdkFolder).textFieldStyle(.roundedBorder)
                        Button(L("選ぶ…")) {
                            FilePanel.open(message: "", files: false, directories: true) { urls in if let u = urls.first { lm.sdkFolder = u.path } }
                        }
                    }
                    Text(L("ターミナルで tools/install_camera_sdks.sh を実行すると、ZWO・Player One・QHY（PoleMaster）・SVBONY の SDK がまとめて入ります（Apple silicon・Intel の両対応、libusb も）。設定を変えたら ↻ で探し直します"))
                        .font(.caption2).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
                    #else
                    Text(L("iPhone・iPad では USB のカメラ（ZWO など）を直接は使えません。Raspberry Pi などの INDI サーバー（StellarMate・Astroberry など）か、Windows の ASCOM Remote（Alpaca）に Wi-Fi でつなぐか、シミュレーターで試せます。設定を変えたら ↻ で探し直します"))
                        .font(.caption2).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
                    #endif
                }
                .padding(.top, 4)
            }
            .font(.callout)
            .disabled(lm.camera != nil)
        }
    }

    private var exposure: some View {
        HStack {
            Text(L("露出時間")).frame(width: 76, alignment: .leading)
            TextField(L("秒"), text: $exposureText)
                .textFieldStyle(.roundedBorder)
                .frame(width: 72)
                .onSubmit { commitExposure() }
                .onAppear { exposureText = Self.seconds(lm.exposureSeconds) }
                .onChange(of: lm.exposureSeconds) { v in exposureText = Self.seconds(v) }
            Text(L("秒")).font(.caption)
            Menu {
                ForEach([0.001, 0.01, 0.1, 0.5, 1, 2, 5, 10, 15, 30, 60, 120, 180, 300], id: \.self) { v in
                    Button(Self.seconds(v) + L(" 秒")) { lm.exposureSeconds = v }
                }
            } label: { Image(systemName: "clock") }
                .borderlessMenuStyle()
                .fixedSize()
            Spacer()
        }
        .disabled(lm.cameraBusy)
        .help(L("1 枚の露出。星が流れない長さに（赤道儀の追尾・焦点距離による）"))
    }

    private func commitExposure() {
        let t = exposureText.replacingOccurrences(of: "s", with: "").trimmingCharacters(in: .whitespaces)
        if let v = Double(t), v > 0 {
            let lo = lm.control("exposure")?.min ?? 0.0001, hi = lm.control("exposure")?.max ?? 3600
            lm.exposureSeconds = min(hi, max(lo, v))
        }
        exposureText = Self.seconds(lm.exposureSeconds)
    }

    private var capture: some View {
        VStack(alignment: .leading, spacing: 6) {
            HStack {
                Text(L("対象")).frame(width: 76, alignment: .leading)
                TextField(L("M42 など（ファイル名・FITS の OBJECT）"), text: $lm.objectName).textFieldStyle(.roundedBorder)
            }
            .disabled(lm.cameraBusy)
            HStack {
                Text(L("枚数")).frame(width: 76, alignment: .leading)
                TextField("", value: $lm.frameLimit, format: .number).textFieldStyle(.roundedBorder).frame(width: 60)
                Text(lm.frameLimit == 0 ? L("（0：止めるまで）") : L("枚で止める")).font(.caption).foregroundStyle(.secondary)
            }
            .disabled(lm.cameraBusy)
            Toggle(L("撮ったフレームを保存する（FITS 16 bit）"), isOn: $lm.saveFrames)
                .disabled(lm.cameraBusy)
                .help(L("後で本格的に重ね直すときのために、1 枚ずつ保存します（対象名_日時 フォルダ / Light_0001.fits …）"))
            HStack {
                Text(lm.captureFolderText).font(.caption)
                    .foregroundStyle(lm.captureFolder == nil ? .secondary : .primary)
                    .lineLimit(2).truncationMode(.middle)
                Spacer()
                Button(L("選ぶ…")) { lm.chooseCaptureFolder() }.disabled(lm.cameraBusy)
            }
            if let f = lm.sessionFolder {
                Button { FilePanel.reveal(f) } label: {
                    Label(f.lastPathComponent, systemImage: "folder").font(.caption)
                }
                .linkButtonStyle()
            }
            HStack {
                if lm.capturing {
                    Button { lm.stopCapture() } label: { Label(L("撮影を止める"), systemImage: "stop.fill").frame(maxWidth: .infinity) }
                        .controlSize(.large)
                } else {
                    Button { lm.startCapture() } label: { Label(L("撮影開始"), systemImage: "record.circle").frame(maxWidth: .infinity) }
                        .buttonStyle(.borderedProminent)
                        .controlSize(.large)
                        .disabled(lm.makingMaster != nil)
                }
                Toggle(isOn: $lm.paused) { Image(systemName: "pause.fill") }
                    .toggleStyle(.button)
                    .controlSize(.large)
                    .help(L("一時停止：今のフレームを撮り終えたら次を撮らずに待ちます（雲が通る間など）"))
                    .disabled(!lm.capturing)
                Button { lm.reset() } label: { Image(systemName: "arrow.counterclockwise") }
                    .controlSize(.large)
                    .help(L("リセット：重ねた像を捨てて、次のフレームから新しく重ねます（構図を変えたとき・設定を変えたとき）"))
            }
        }
    }

    // (iPhone / iPad: an app may not search the network by broadcast, the address is typed)
    private var alpacaHostHint: String {
        #if os(macOS)
        return L("ホスト（空：自動で探す）")
        #else
        return L("ホスト（PC の IP アドレス）")
        #endif
    }

    private func chooseLibrary() {
        FilePanel.open(message: "libASICamera2.dylib") { urls in if let u = urls.first { lm.zwoLibrary = u.path } }  // i18n: key
    }

    static func driverLabel(_ d: String) -> String { CameraText.driver(d) }
    static func describe(_ c: CameraListing.Item) -> String { CameraText.describe(c) }
    static func seconds(_ v: Double) -> String { CameraText.seconds(v) }
}

/// texts about cameras shared by the windows
enum CameraText {
    static func driver(_ d: String) -> String {
        switch d {
        case "zwo": return "ZWO"
        case "indi": return "INDI"
        case "simulator": return L("シミュレーター")
        default: return d
        }
    }

    static func describe(_ c: CameraListing.Item) -> String {
        if c.width <= 0 || c.height <= 0 {
            return L("大きさなどは接続するとわかります") + (c.note.isEmpty ? "" : "\n" + c.note)
        }
        var t = "\(c.width)×\(c.height)  " + (c.color ? L("カラー") + (c.bayer.isEmpty ? "" : L("（%@）", c.bayer)) : L("モノクロ"))
        if c.pixelSize > 0 { t += String(format: "  %.2f µm", c.pixelSize) }
        if c.bits > 0 { t += "  \(c.bits) bit" }
        if c.cooler { t += L("  冷却") }
        if !c.note.isEmpty { t += "\n" + c.note }
        return t
    }

    static func seconds(_ v: Double) -> String {
        v >= 10 ? String(format: "%.0f", v) : v >= 1 ? String(format: "%.1f", v) : v >= 0.01 ? String(format: "%.2f", v) : String(format: "%.4f", v)
    }
}

/// one camera setting: a choice (ISO, binning), on/off (cooler), a number (gain, offset, target temperature) or a reading
struct CameraControlRow: View {
    let control: CameraControl
    let enabled: Bool
    let set: (Double) -> Void
    @State private var value = 0.0
    @State private var editing = false
    @State private var text = ""

    private var isSwitch: Bool { control.choices.isEmpty && control.min == 0 && control.max == 1 && control.step >= 1 }

    var body: some View {
        HStack(spacing: 6) {
            Text(control.name).frame(width: 76, alignment: .leading).lineLimit(1)
            if !control.writable {
                Text(valueText(control.value) + (control.unit.isEmpty ? "" : " " + control.unit))
                    .font(.callout.monospacedDigit()).foregroundStyle(.secondary)
                Spacer()
            } else if !control.choices.isEmpty {
                Picker("", selection: Binding(get: { Int(control.value.rounded()) }, set: { set(Double($0)) })) {
                    ForEach(Array(control.choices.enumerated()), id: \.offset) { i, c in Text(c).tag(i) }
                }
                .labelsHidden()
            } else if isSwitch {
                Toggle("", isOn: Binding(get: { control.value >= 0.5 }, set: { set($0 ? 1 : 0) }))
                    .labelsHidden()
                Spacer()
            } else {
                ParamSlider(value: $value, in: control.min...max(control.min + 1e-9, control.max), onEditingChanged: { e in
                    editing = e
                    if !e { commit(value) }
                })
                TextField("", text: $text)
                    .textFieldStyle(.roundedBorder)
                    .frame(width: 58)
                    .onSubmit {
                        if let v = Double(text) { commit(v) } else { text = valueText(control.value) }
                    }
                if !control.unit.isEmpty { Text(control.unit).font(.caption).foregroundStyle(.secondary) }
            }
        }
        .disabled(!enabled)
        .help(control.help)
        .onAppear { sync() }
        .onChange(of: control.value) { _ in if !editing { sync() } }
        .onChange(of: value) { v in if editing { text = valueText(v) } }
    }

    private func sync() {
        value = min(max(control.value, control.min), control.max)
        text = valueText(control.value)
    }

    private func commit(_ v: Double) {
        var x = min(max(v, control.min), control.max)
        if control.step > 0 { x = control.min + ((x - control.min) / control.step).rounded() * control.step }
        value = x
        text = valueText(x)
        if abs(x - control.value) > 1e-12 { set(x) }
    }

    private func valueText(_ v: Double) -> String {
        control.step >= 1 || v.rounded() == v && abs(v) >= 10 ? String(format: "%.0f", v)
            : control.step >= 0.1 ? String(format: "%.1f", v) : String(format: "%.3g", v)
    }
}

/// dark / flat / bias frames taken with the connected camera
private struct LiveMasterCapture: View {
    @EnvironmentObject var lm: LiveStackModel

    var body: some View {
        VStack(alignment: .leading, spacing: 6) {
            Text(L("カメラでマスターを撮る")).font(.callout.weight(.semibold))
            HStack {
                Text(L("枚数"))
                TextField("", value: $lm.masterCount, format: .number).textFieldStyle(.roundedBorder).frame(width: 50)
                Text(L("枚を平均（飛び出した値は除く）")).font(.caption).foregroundStyle(.secondary)
            }
            HStack {
                Toggle(L("フラットの露出を自動で"), isOn: $lm.flatAuto)
                    .help(L("試し撮りして、明るさが 45% くらいになる露出を探します"))
                if !lm.flatAuto {
                    TextField("", value: $lm.flatExposure, format: .number).textFieldStyle(.roundedBorder).frame(width: 60)
                    Text(L("秒")).font(.caption)
                }
            }
            HStack {
                ForEach(LiveStackModel.MasterKind.allCases) { k in
                    Button(k.label) { lm.captureMaster(k) }
                        .help(help(k))
                        .disabled(lm.camera == nil || lm.cameraBusy)
                }
                if lm.makingMaster != nil {
                    ProgressView().controlSize(.small)
                    Button(L("中止")) { lm.cancelMaster() }
                }
            }
            Text(L("ダーク：鏡筒にふたをして、ライトと同じ露出・ゲイン・温度で。フラット：白い光（フラットパネル・薄明の空）を一様に当てて。バイアス：ふたをして最短の露出で"))
                .font(.caption2).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
        }
        .padding(8)
        .background(RoundedRectangle(cornerRadius: 6).fill(Color.secondary.opacity(0.08)))
    }

    private func help(_ k: LiveStackModel.MasterKind) -> String {
        switch k {
        case .dark: return L("今の露出時間（%@ 秒）でふたをして撮り、マスターダークにします", LiveCameraPanel.seconds(lm.exposureSeconds))
        case .flat: return L("フラットを撮り、マスターフラットにします（バイアスがあれば引きます）")
        case .bias: return L("最短の露出で撮り、マスターバイアスにします（フラットから引きます）")
        }
    }
}

// MARK: - the display adjustments

/// levels (black, mid, white) for all colours and each, and a tone curve: how the stack is shown (and saved as PNG / JPEG)
private struct LiveDisplayPanel: View {
    @EnvironmentObject var lm: LiveStackModel
    @AppStorage("AstroStudio.live.showRGB") private var showRGB = false

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 10) {
                HStack {
                    Toggle(L("自動のレベル"), isOn: Binding(get: { lm.display.auto }, set: { lm.display.auto = $0 }))
                        .help(L("オン：重ねた像からブラック・ミッド・ホワイトを決めます（枚数が増えると追いかけます）。スライダーを動かすと手動になります"))
                    Spacer()
                    Button(L("初期値に戻す")) { lm.resetDisplay() }
                }
                level(L("ブラック"), value: lm.display.black, range: 0...max(0.02, min(0.6, lm.display.white * 0.95)), log: false, digits: 4) {
                    lm.setLevel(\.black, min($0, lm.display.white - 1e-4))
                }
                level(L("ミッド"), value: lm.display.mid, range: 0.0005...0.6, log: true, digits: 4) { lm.setLevel(\.mid, $0) }
                    .help(L("中間の明るさ（小さいほど明るく持ち上げます）"))
                level(L("ホワイト"), value: lm.display.white, range: max(0.002, lm.display.black + 0.001)...1, log: true, digits: 4) {
                    lm.setLevel(\.white, max($0, lm.display.black + 1e-4))
                }
                DisclosureGroup(L("RGB 個別（色のバランス）"), isExpanded: $showRGB) {
                    VStack(alignment: .leading, spacing: 8) {
                        channel("R", .red, \.r)
                        channel("G", .green, \.g)
                        channel("B", Color(red: 0.35, green: 0.55, blue: 1), \.b)
                        Button(L("RGB をそろえる")) {
                            lm.display.r = .init()
                            lm.display.g = .init()
                            lm.display.b = .init()
                        }
                    }
                    .padding(.top, 4)
                }
                DottedLine()
                Text(L("トーンカーブ")).font(.callout.weight(.semibold))
                CurveEditorView(params: lm.curveAccess, histogram: lm.displayHistogram)
                Text(L("見え方だけを変えます（重ねたデータ・FITS / TIFF の保存はそのまま）。PNG・JPEG はこの見え方で保存します"))
                    .font(.caption2).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
            }
            .padding(.trailing, 4)
        }
        .keepsScroll("live.display")
    }

    private func level(_ title: String, value: Double, range: ClosedRange<Double>, log: Bool, digits: Int,
                       set: @escaping (Double) -> Void) -> some View {
        HStack(spacing: 6) {
            Text(title).frame(width: 56, alignment: .leading)
            LevelSlider(value: value, range: range, log: log, set: set)
            Text(String(format: "%.\(digits)f", value)).font(.caption.monospacedDigit()).frame(width: 52, alignment: .trailing)
        }
    }

    private func channel(_ name: String, _ color: Color, _ key: WritableKeyPath<LiveDisplay, LiveDisplay.Channel>) -> some View {
        VStack(alignment: .leading, spacing: 2) {
            Text(name).font(.caption.weight(.bold)).foregroundStyle(color)
            row(L("黒"), lm.display[keyPath: key].black, -0.05...0.05, log: false, text: String(format: "%+.4f", lm.display[keyPath: key].black)) {
                lm.display[keyPath: key].black = $0
            }
            row(L("中間"), lm.display[keyPath: key].mid, 0.25...4, log: true, text: String(format: "×%.2f", lm.display[keyPath: key].mid)) {
                lm.display[keyPath: key].mid = $0
            }
            row(L("白"), lm.display[keyPath: key].white, 0.5...2, log: true, text: String(format: "×%.2f", lm.display[keyPath: key].white)) {
                lm.display[keyPath: key].white = $0
            }
        }
    }

    private func row(_ title: String, _ value: Double, _ range: ClosedRange<Double>, log: Bool, text: String,
                     set: @escaping (Double) -> Void) -> some View {
        HStack(spacing: 6) {
            Text(title).font(.caption).frame(width: 30, alignment: .leading)
            LevelSlider(value: value, range: range, log: log, set: set)
            Text(text).font(.caption2.monospacedDigit()).frame(width: 52, alignment: .trailing)
        }
    }
}

/// a slider on a linear or logarithmic scale
private struct LevelSlider: View {
    let value: Double
    let range: ClosedRange<Double>
    let log: Bool
    let set: (Double) -> Void

    var body: some View {
        ParamSlider(value: Binding(get: { position(value) }, set: { set(valueAt($0)) }), in: 0...1)
    }

    private func position(_ v: Double) -> Double {
        let x = min(max(v, range.lowerBound), range.upperBound)
        if log, range.lowerBound > 0 { return Foundation.log(x / range.lowerBound) / Foundation.log(range.upperBound / range.lowerBound) }
        return (x - range.lowerBound) / max(1e-12, range.upperBound - range.lowerBound)
    }

    private func valueAt(_ t: Double) -> Double {
        if log, range.lowerBound > 0 { return range.lowerBound * pow(range.upperBound / range.lowerBound, t) }
        return range.lowerBound + t * (range.upperBound - range.lowerBound)
    }
}
