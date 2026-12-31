import SwiftUI
import UniformTypeIdentifiers

/// 月・惑星: lucky imaging of a video or a burst (grading, stacking, wavelets)
struct PlanetaryView: View {
    @EnvironmentObject var pm: PlanetaryModel
    @EnvironmentObject var ws: WorkspaceModel
    @Environment(\.astroOpenWindow) private var openWindow
    @StateObject private var viewer = ViewerController()
    @StateObject private var smallViewer = ViewerController()
    /// iPhone: the column shown
    @AppStorage("AstroStudio.planetary.part") private var part = 0
    #if os(iOS)
    @Environment(\.horizontalSizeClass) private var sizeClass
    #endif

    var body: some View {
        VStack(spacing: 0) {
            ToolColumns(split: "planetary", left: ToolPart(title: L("設定"), minWidth: 300, idealWidth: 330, maxWidth: 440, pad: 340),
                        center: ToolPart(title: L("画像"), minWidth: 520), part: $part) {
                PlanetarySidebar(openInWorkspace: {
                    pm.openInWorkspace(ws)
                    showWindow("workspace", openWindow)
                })
            } centerView: {
                VStack(spacing: 0) {
                    viewBar
                    Divider()
                    viewerArea
                    if pm.viewMode == .frames && pm.hasSource {
                        Divider()
                        scrubber
                    }
                    Divider()
                    PlanetaryQualityGraph()
                        .frame(height: 118)
                }
            }
            .smallPreview {
                if let c = pm.content {
                    ZoomableImageView(content: c, mode: pm.viewMode == .result ? pm.compare : .after, controller: smallViewer)
                } else {
                    Text(L("動画・画像を開くと、ここに表示します")).font(.caption).foregroundStyle(.white.opacity(0.7)).padding()
                }
            } controls: {
                viewModePicker
                if pm.viewMode == .result && pm.stacked != nil { CompareSwitch(choices: finishChoices, selection: $pm.compare) }
            }
            Divider()
            statusBar
        }
        // iPhone: the picture once a video is opened or a stack is made
        .onChange(of: pm.sourceTitle) { _ in showPicture() }
        .onChange(of: pm.stacked != nil) { made in if made { showPicture() } }
        .onChange(of: pm.busy) { busy in KeepAwake.set("planetary", busy) }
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
            group.notify(queue: .main) { if !urls.isEmpty { pm.open(urls: urls.sorted { $0.path < $1.path }) } }
            return true
        }
    }

    /// iPhone: to the picture, unless it is already in sight above the settings
    private func showPicture() {
        #if os(iOS)
        // (as kept: the value of the view may be one change behind)
        if UserDefaults.standard.integer(forKey: "AstroStudio.planetary.part") == 0 && SmallPreview.isShown("planetary") { return }
        #endif
        part = 1
    }

    @ViewBuilder private var viewBar: some View {
        #if os(iOS)
        if sizeClass == .compact {
            // iPhone: two lines (one was wider than the screen, its right part out of reach)
            VStack(spacing: 5) {
                HStack(spacing: 8) {
                    viewModePicker
                    Spacer(minLength: 4)
                    displayPicker
                    ZoomFitButton(controller: viewer)
                }
                if pm.viewMode == .result && pm.stacked != nil {
                    HStack(spacing: 8) {
                        CompareSwitch(choices: finishChoices, selection: $pm.compare)
                        Text(finishChoices.first { $0.value == pm.compare }?.title ?? "").font(.caption).lineLimit(1)
                        Spacer(minLength: 4)
                        pointsToggle
                    }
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

    private var finishChoices: [CompareChoice<CompareMode>] {
        [CompareChoice(value: .before, title: L("仕上げ前"), icon: "circle", place: 0),
         CompareChoice(value: .split, title: CompareMode.split.label, icon: "circle.righthalf.filled", place: 1),
         CompareChoice(value: .after, title: L("仕上げ後"), icon: "circle.fill", place: 2)]
    }

    private var viewModePicker: some View {
        Picker("", selection: $pm.viewMode) {
            ForEach(PlanetaryModel.ViewMode.allCases) { Text($0.label).tag($0) }
        }
        .pickerStyle(.segmented)
        .labelsHidden()
        .fixedSize()
        .disabled(!pm.hasSource)
    }

    private var displayPicker: some View {
        Picker("", selection: $pm.display) {
            ForEach(PlanetaryDisplay.allCases) { Text($0.label).tag($0) }
        }
        .labelsHidden()
        .fixedSize()
        .help(L("見え方（データは変えません）：") + PlanetaryDisplay.allCases.map { $0.label + L("＝") + $0.help }.joined(separator: L("　")))
        .disabled(!pm.hasSource)
    }

    private var pointsToggle: some View {
        Toggle(L("合わせる点"), isOn: $pm.showPoints)
            .checkboxToggleStyle()
            .lineLimit(1)
            .fixedSize()
            .help(L("位置を合わせた点（枠の色：緑ほど多くのフレームを重ねた）"))
    }

    private var wideBar: some View {
        HStack(spacing: 8) {
            viewModePicker
            displayPicker
            if pm.viewMode == .result && pm.stacked != nil {
                Picker("", selection: $pm.compare) {
                    ForEach(CompareMode.allCases) { Text($0 == .before ? L("仕上げ前") : $0 == .after ? L("仕上げ後") : $0.label).tag($0) }
                }
                .pickerStyle(.segmented)
                .labelsHidden()
                .fixedSize()
                .help(L("仕上げ（RGB のずれ補正・ウェーブレット）の前と後。比較：白い線をドラッグ（全体表示ではどこからでも、拡大中は線の上か ⌥ を押しながら）"))
                pointsToggle
            }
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
        if let c = pm.content {
            ZoomableImageView(content: c, mode: pm.viewMode == .result ? pm.compare : .after,
                              showOverlay: pm.viewMode == .result && pm.showPoints, controller: viewer)
                .background(Color.black)
        } else {
            VStack(spacing: 12) {
                Image(systemName: "moon.stars").font(.system(size: 44)).foregroundStyle(.secondary)
                Text(L("月・惑星の動画（SER・AVI・MP4・MOV）か、連写した画像を開いてください"))
                    .foregroundStyle(.secondary)
                Text(L("すべてのフレームを評価し、良いフレームだけを位置を合わせて重ね、ウェーブレットで細部を引き出します"))
                    .font(.caption).foregroundStyle(.secondary)
                Button(L("開く…")) { pm.chooseSource() }
                    .controlSize(.large)
                    .disabled(pm.busy)
            }
            .frame(maxWidth: .infinity, maxHeight: .infinity)
            .background(Color.black.opacity(0.85))
        }
    }

    @ViewBuilder private var scrubber: some View {
        #if os(iOS)
        if sizeClass == .compact {
            // iPhone: the buttons and the slider, the frame's numbers below
            VStack(alignment: .leading, spacing: 2) {
                HStack(spacing: 8) {
                    scrubberButtons
                    scrubberSlider
                }
                Text(pm.frameNote).font(.caption.monospacedDigit()).lineLimit(1)
            }
            .buttonStyle(.borderless)
            .padding(.horizontal, 10)
            .padding(.vertical, 5)
        } else {
            wideScrubber
        }
        #else
        wideScrubber
        #endif
    }

    private var scrubberSlider: some View {
        Slider(value: Binding(get: { Double(pm.frameIndex) }, set: { pm.frameIndex = Int($0.rounded()) }),
               in: 0...Double(max(1, pm.frameCount - 1)))
    }

    @ViewBuilder private var scrubberButtons: some View {
        Button { pm.step(-1) } label: { Image(systemName: "chevron.left") }
            .help(L("前のフレーム"))
        Button { pm.step(1) } label: { Image(systemName: "chevron.right") }
            .help(L("次のフレーム"))
        Divider().frame(height: 16)
        Button { pm.stepRank(-1) } label: { Image(systemName: "arrow.up.circle") }
            .help(L("ひとつ良いフレーム"))
            .disabled(pm.ranking.isEmpty)
        Button { pm.stepRank(1) } label: { Image(systemName: "arrow.down.circle") }
            .help(L("ひとつ悪いフレーム"))
            .disabled(pm.ranking.isEmpty)
        Button(L("最良")) { if let b = pm.ranking.first { pm.frameIndex = b } }
            .disabled(pm.ranking.isEmpty)
    }

    private var wideScrubber: some View {
        HStack(spacing: 8) {
            Button { pm.step(-1) } label: { Image(systemName: "chevron.left") }
                .help(L("前のフレーム"))
            Button { pm.step(1) } label: { Image(systemName: "chevron.right") }
                .help(L("次のフレーム"))
            Divider().frame(height: 16)
            Button { pm.stepRank(-1) } label: { Image(systemName: "arrow.up.circle") }
                .help(L("ひとつ良いフレーム"))
                .disabled(pm.ranking.isEmpty)
            Button { pm.stepRank(1) } label: { Image(systemName: "arrow.down.circle") }
                .help(L("ひとつ悪いフレーム"))
                .disabled(pm.ranking.isEmpty)
            Button(L("最良")) { if let b = pm.ranking.first { pm.frameIndex = b } }
                .disabled(pm.ranking.isEmpty)
            Slider(value: Binding(get: { Double(pm.frameIndex) }, set: { pm.frameIndex = Int($0.rounded()) }),
                   in: 0...Double(max(1, pm.frameCount - 1)))
            Text(pm.frameNote)
                .font(.caption.monospacedDigit())
                .lineLimit(1)
                .frame(minWidth: 210, alignment: .leading)
        }
        .buttonStyle(.borderless)
        .padding(.horizontal, 10)
        .padding(.vertical, 5)
    }

    private var statusBar: some View {
        HStack(spacing: 10) {
            if pm.busy {
                ProgressView(value: pm.progress).frame(width: 180)
                Button(L("中止")) { pm.cancel() }.controlSize(.small)
            }
            Text(pm.status).font(.caption).foregroundStyle(.secondary).lineLimit(2).help(pm.status)
            Spacer()
            if let st = pm.stacked {
                let s = st.pixelSize
                Text(L("結果 %@×%@", Int(s.width), Int(s.height))).font(.caption.monospacedDigit()).foregroundStyle(.secondary)
            }
        }
        .padding(.horizontal, 12)
        .frame(height: StatusBar.twoLines)  // (a fixed height: the picture above must not move)
    }
}

// MARK: - settings

private struct PlanetarySidebar: View {
    @EnvironmentObject var pm: PlanetaryModel
    let openInWorkspace: () -> Void

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 14) {
                source
                DottedLine()
                grading
                DottedLine()
                stacking
                DottedLine()
                finishing
                DottedLine()
                output
            }
            .padding(14)
        }
        .keepsScroll("planetary")
    }

    private func header(_ title: String, _ icon: String) -> some View {
        Label(title, systemImage: icon).font(.headline)
    }

    private var source: some View {
        VStack(alignment: .leading, spacing: 6) {
            HStack {
                header(L("動画・画像"), "film")
                Spacer()
                Button(L("開く…")) { pm.chooseSource() }.disabled(pm.busy)
            }
            if pm.hasSource {
                Text(pm.sourceTitle).font(.callout).lineLimit(2)
                Text(pm.sourceInfo).font(.caption).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
                if pm.isMonoSource {
                    Picker(L("カメラのモザイク"), selection: $pm.bayer) {
                        Text(L("なし（モノクロ）")).tag(0)
                        Text("RGGB").tag(1)
                        Text("BGGR").tag(2)
                        Text("GRBG").tag(3)
                        Text("GBRG").tag(4)
                    }
                    .disabled(pm.busy)
                    .help(L("カラーカメラで「モノクロ（RAW）」として撮った動画は、ここでモザイクを指定するとカラーになります"))
                }
            } else {
                Text(L("SER・無圧縮の AVI・MP4・MOV、または連写した画像（FITS・TIFF・RAW など、複数選択）"))
                    .font(.caption).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
            }
        }
    }

    private var grading: some View {
        VStack(alignment: .leading, spacing: 6) {
            header(L("評価"), "chart.bar")
            Picker(L("写っているもの"), selection: $pm.target) {
                ForEach(PlanetaryModel.Target.allCases) { Text($0.label).tag($0) }
            }
            .pickerStyle(.segmented)
            .disabled(pm.busy)
            Text(pm.target.help).font(.caption).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
            HStack {
                Button(L("評価し直す")) { pm.analyze() }.disabled(!pm.hasSource || pm.busy)
                if pm.analyzed {
                    Text(L("使えるフレーム %@ / %@ 枚", pm.ranking.count, pm.frameCount) + (pm.damaged > 0 ? L("（壊れた %@ 枚を除外）", pm.damaged) : ""))
                        .font(.caption).foregroundStyle(.secondary)
                        .help(pm.damaged > 0 ? L("撮影のときの転送エラーで、行が横にずれたり色の並びが混ざったりしたフレームです。シャープに見えてしまうので、自動で外しました（フレームの表示で理由がわかります）") : "")
                }
            }
        }
    }

    private var stacking: some View {
        VStack(alignment: .leading, spacing: 8) {
            header(L("重ね合わせ"), "square.stack.3d.up")
            VStack(alignment: .leading, spacing: 2) {
                Text(L("良いフレームの上位 %@%", Int(pm.keepPercent.rounded())) + (pm.analyzed ? L("（%@ 枚）", pm.keepCount) : ""))
                    .font(.callout)
                ParamSlider(value: $pm.keepPercent, in: 1...100, step: 1)
            }
            Picker(L("合わせる点の大きさ"), selection: $pm.apSize) {
                Text(L("使わない（全体だけ）")).tag(0)
                ForEach([24, 32, 48, 64, 96, 128, 192], id: \.self) { Text("\($0) px").tag($0) }
            }
            .help(L("大気のゆらぎで場所ごとにずれる像を、この大きさの枠ごとに合わせます。小さいほど細かく合わせますが、模様の少ない所は合いにくくなります"))
            Picker(L("動く範囲"), selection: $pm.searchRadius) {
                Text(L("自動（枠の 1/4）")).tag(0)
                ForEach([4, 8, 16, 32], id: \.self) { Text("\($0) px").tag($0) }
            }
            .disabled(pm.apSize == 0)
            Toggle(L("点ごとに良いフレームを選ぶ"), isOn: $pm.localSelection)
                .disabled(pm.apSize == 0)
                .help(L("場所ごとに、そこがシャープなフレームを選んで重ねます（候補は上位の 2 倍の枚数）"))
            Picker(L("大きさ"), selection: $pm.scale) {
                Text(L("そのまま")).tag(1.0)
                Text(L("1.5 倍")).tag(1.5)
                Text(L("2 倍")).tag(2.0)
            }
            .help(L("細かくずれた多くのフレームから、元より細かい格子に重ねます（ドリズルと同じ考え方。枚数が多いときに）"))
            Toggle(L("明るさをそろえる（薄雲・かすみ）"), isOn: $pm.normalize)
            Button {
                pm.stack()
            } label: {
                Label(L("重ねる"), systemImage: "square.stack.3d.up.fill").frame(maxWidth: .infinity)
            }
            .buttonStyle(.borderedProminent)
            .controlSize(.large)
            .disabled(!pm.analyzed || pm.busy)
            if !pm.stackMessage.isEmpty {
                Text(pm.stackMessage).font(.caption).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
                if pm.stackSettings != pm.settingsText {
                    Text(L("設定を変えました。「重ねる」で反映します")).font(.caption).foregroundStyle(.orange)
                }
            }
        }
    }

    private var finishing: some View {
        VStack(alignment: .leading, spacing: 8) {
            HStack {
                header(L("仕上げ"), "wand.and.stars")
                Spacer()
                Button(L("初期値")) { pm.resetWavelet() }.font(.caption)
            }
            Toggle(L("RGB のずれ補正（大気の分散）"), isOn: $pm.rgbAlign)
                .help(L("低い空で赤と青がずれて写った（縁が赤・青になる）のを直します"))
            Toggle(L("ウェーブレット"), isOn: $pm.waveletOn)
            ForEach(Array(["1", "2", "4", "8", "16", "32"].enumerated()), id: \.offset) { j, size in
                VStack(alignment: .leading, spacing: 1) {
                    HStack {
                        Text("\(size) px").font(.caption.monospacedDigit()).frame(width: 40, alignment: .leading)
                        ParamSlider(value: number("gain\(j + 1)", 1), in: 0...10)
                        Text(String(format: "%.1f", Double(pm.wavelet["gain\(j + 1)"] ?? "1") ?? 1))
                            .font(.caption.monospacedDigit()).frame(width: 30, alignment: .trailing)
                    }
                    HStack {
                        Text(L("ノイズ")).font(.caption2).foregroundStyle(.secondary).frame(width: 40, alignment: .leading)
                        ParamSlider(value: number("denoise\(j + 1)", 0), in: 0...1)
                            .controlSize(.mini)
                        Text(String(format: "%.2f", Double(pm.wavelet["denoise\(j + 1)"] ?? "0") ?? 0))
                            .font(.caption2.monospacedDigit()).frame(width: 30, alignment: .trailing)
                    }
                }
                .disabled(!pm.waveletOn)
            }
            Text(L("倍率 1 で元のまま。細かい層（1・2 px）を上げるとノイズも増えるので、ノイズで小さな粒を先に取り除きます"))
                .font(.caption).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
        }
        .disabled(pm.stacked == nil)
    }

    private var output: some View {
        VStack(alignment: .leading, spacing: 6) {
            header(L("結果"), "square.and.arrow.down")
            HStack {
                Button(L("保存…")) { pm.save() }
                Button(L("画像の調整で開く")) { openInWorkspace() }
                    .help(L("さらに処理（トーン・ノイズ低減・デコンボリューション・レイヤー…）を続けます"))
            }
            .disabled(pm.result == nil || pm.busy)
        }
    }

    private func number(_ key: String, _ def: Double) -> Binding<Double> {
        Binding(get: { Double(pm.wavelet[key] ?? "") ?? def },
                set: { pm.wavelet[key] = String(format: "%.3f", $0) })
    }
}

// MARK: - the grades

/// how good every frame is (higher = sharper): orange = stacked, the line = the frame shown
private struct PlanetaryQualityGraph: View {
    @EnvironmentObject var pm: PlanetaryModel

    var body: some View {
        VStack(alignment: .leading, spacing: 3) {
            HStack(spacing: 10) {
                Text(L("フレームの良さ")).font(.caption.weight(.semibold))
                Text(L("■ 重ねるフレーム（上位 %@ 枚）", pm.keepCount)).font(.caption2).foregroundStyle(.orange)
                Text(L("■ ほか")).font(.caption2).foregroundStyle(.secondary)
                Text(L("クリックでそのフレームを表示")).font(.caption2).foregroundStyle(.secondary).layoutPriority(-1)
                Spacer(minLength: 0)
            }
            .lineLimit(1)
            GeometryReader { g in
                Canvas { ctx, size in draw(ctx, size) }
                    .contentShape(Rectangle())
                    .gesture(DragGesture(minimumDistance: 0).onChanged { v in
                        guard pm.frameCount > 0 else { return }
                        let f = min(1, max(0, v.location.x / max(1, g.size.width)))
                        pm.frameIndex = Int((f * Double(pm.frameCount - 1)).rounded())
                        if pm.viewMode != .frames { pm.viewMode = .frames }
                    })
            }
            .background(RoundedRectangle(cornerRadius: 5).fill(Color.black.opacity(0.8)))
        }
        .padding(.horizontal, 10)
        .padding(.vertical, 6)
    }

    private func draw(_ ctx: GraphicsContext, _ size: CGSize) {
        let q = pm.quality
        guard !q.isEmpty else {
            ctx.draw(Text(pm.hasSource ? L("評価すると、ここにフレームごとの良さが出ます") : " ").font(.caption).foregroundColor(.secondary),
                     at: CGPoint(x: size.width / 2, y: size.height / 2))
            return
        }
        let usable = q.filter { $0 > 0 }
        let lo = (usable.min() ?? 0) * 0.98, hi = max(lo + 1e-9, usable.max() ?? 1)
        let kept = Set(pm.ranking.prefix(pm.keepCount))
        let n = q.count
        let bw = max(1, size.width / CGFloat(n))
        for i in 0..<n where q[i] > 0 {
            let x = size.width * CGFloat(i) / CGFloat(max(1, n - 1))
            let h = (size.height - 6) * CGFloat((q[i] - lo) / (hi - lo))
            let r = CGRect(x: x - bw / 2, y: size.height - 3 - h, width: bw, height: max(1, h))
            ctx.fill(Path(r), with: .color(kept.contains(i) ? Color.orange.opacity(0.9) : Color.gray.opacity(0.55)))
        }
        // the cut
        if pm.keepCount > 0, pm.keepCount <= pm.ranking.count {
            let qc = q[pm.ranking[pm.keepCount - 1]]
            let y = size.height - 3 - (size.height - 6) * CGFloat((qc - lo) / (hi - lo))
            var p = Path()
            p.move(to: CGPoint(x: 0, y: y))
            p.addLine(to: CGPoint(x: size.width, y: y))
            ctx.stroke(p, with: .color(.orange.opacity(0.6)), style: StrokeStyle(lineWidth: 1, dash: [4, 3]))
        }
        let x = size.width * CGFloat(pm.frameIndex) / CGFloat(max(1, n - 1))
        var m = Path()
        m.move(to: CGPoint(x: x, y: 0))
        m.addLine(to: CGPoint(x: x, y: size.height))
        ctx.stroke(m, with: .color(.white.opacity(0.85)), lineWidth: 1)
    }
}

struct PlanetaryMenuItems: View {
    @ObservedObject var planetary: PlanetaryModel
    @Environment(\.astroOpenWindow) private var openWindow

    var body: some View {
        Button(L("月・惑星の画面を開く")) { showWindow("planetary", openWindow) }
            .keyboardShortcut("p", modifiers: [.command, .option])
        Button(L("動画・画像を開く…")) {
            showWindow("planetary", openWindow)
            planetary.chooseSource()
        }
    }
}
