#if os(macOS)
import AppKit
#endif
import SwiftUI
#if canImport(AstroCore)
import AstroCore  // Swift Package build (Xcode: the bridging header)
#endif

/// Formats a parameter value the same way everywhere (dot decimal separator, no trailing zeros)
func formatParam(_ d: Double) -> String {
    var t = String(format: "%.5f", d)
    while t.contains("."), t.hasSuffix("0") { t.removeLast() }
    if t.hasSuffix(".") { t.removeLast() }
    return t == "-0" ? "0" : t
}

// MARK: - preview model of one editor window

/// How an editor maps the values to the screen
enum EditorDisplay: String, CaseIterable, Identifiable {
    case automatic, stretch, asIs
    var id: String { rawValue }
    var label: String {
        switch self {
        case .automatic: return L("自動")
        case .stretch: return L("引き伸ばす")
        case .asIs: return L("そのまま")
        }
    }
}

/// the crop frame of a 切り抜き・回転 step is edited on the image of the step editor
extension EditorPreviewModel: CropHost {
    func value(_ key: String) -> String {
        guard let model, let stepID else { return "" }
        return model.value(stepID, key)
    }

    func setValues(_ values: [String: String]) {
        guard let model, let stepID else { return }
        for (k, v) in values where model.value(stepID, k) != v { model.setValue(stepID, k, v) }
        tool?.redraw?()
    }

    var cropFrameSize: CGSize { documentSize ?? .zero }
}

/// Thread-safe counter used to drop outdated detail renders
final class SerialCounter {
    private let lock = NSLock()
    private var value = 0
    func next() -> Int { lock.lock(); defer { lock.unlock() }; value += 1; return value }
    func isCurrent(_ v: Int) -> Bool { lock.lock(); defer { lock.unlock() }; return v == value }
}

/// Holds the input image of the edited step and renders before/after previews.
///  - overview: the downscaled step input (and its processed version), shown at once
///  - details: when zoomed in, the visible part is cut out of the full-resolution step input,
///    processed with the current parameters and rendered with the same display stretch
/// Heavy work runs on a private queue; results are published on the main thread.
final class EditorPreviewModel: ObservableObject {
    @Published var content: ViewerContent?
    @Published var histogram: [[UInt32]] = []
    @Published var curves: [Int: [Float]] = [:]  // channel (0 = RGB, 1...3) -> samples of f(x)
    @Published var message = ""
    @Published var busy = false
    @Published var inputDescription = ""
    @Published var detailNote = ""
    @Published var hasOverlay = false
    @Published var showMask = false
    /// 自動: linear images are stretched for display, stretched images are shown as they are
    /// (like the main preview and the TIFF). The processed image uses the same mapping as the
    /// input unless it has been stretched by this step, so the comparison shows the real change.
    @Published var display: EditorDisplay = .automatic {
        didSet { renderBefore(); update(immediate: true) }
    }
    @Published var displayNote = ""
    private(set) var input: AstroImage?
    private var inputMask: AstroImage?
    private var fullSize: CGSize?

    // overview state (main thread)
    private var beforeOverview: CGImage?
    private var afterOverview: CGImage?
    private var overlayOverview: CGImage?
    private var beforeStretch = DisplayStretchDefaults.linear
    private var afterStretch = DisplayStretchDefaults.linear
    private var contentID = 0
    private var isMaskStep = false
    /// crop / rotate: the frame is drawn over the input (the result has another size)
    @Published private(set) var isGeometryStep = false
    @Published private(set) var tool: CanvasTool?
    /// crop / rotate: picture of the result (shown in the settings)
    @Published private(set) var resultThumbnail: CGImage?
    var cropBaseSize: CGSize?

    private weak var model: StudioModel?
    private var stepID: StepItem.ID?
    private let queue = DispatchQueue(label: "astrostudio.editor", qos: .userInitiated)
    private var generation = 0
    private var pending: DispatchWorkItem?
    private let detailSerial = SerialCounter()

    func attach(_ model: StudioModel, _ stepID: StepItem.ID) {
        self.model = model
        self.stepID = stepID
        if let step = model.steps.first(where: { $0.id == stepID }) {
            isMaskStep = ComponentCatalog.isMaskOperation(step.componentId)
            showMask = isMaskStep
            isGeometryStep = ComponentCatalog.changesGeometry(step.componentId)
            if step.componentId == "geometry.crop" { tool = CropTool(model: self) }
        }
        model.setDetailInput(stepID, enabled: true)
        reloadInput()
    }

    func detach() {
        guard let model, let stepID else { return }
        model.setDetailInput(stepID, enabled: false)
    }

    func reloadInput() {
        guard let model, let stepID else { return }
        model.fetchStepInput(stepID) { [weak self] snap in
            guard let self else { return }
            self.input = snap?.image
            self.inputMask = snap?.mask
            self.fullSize = snap?.fullSize
            self.hasOverlay = self.isMaskStep || snap?.mask != nil
            if let snap {
                var text = (snap.isFrame ? L("この処理の手前の1枚目のライトフレーム（各フレームに同じ処理をします）: ")
                                         : L("この処理の手前の画像: ")) + snap.image.info.summary + L("（プレビュー用に縮小）")
                if snap.mask != nil { text += L("　選択マスクあり") }
                self.inputDescription = text
                self.message = ""
                if let full = snap.fullSize {
                    self.detailNote = L("拡大すると %@×%@ のフル解像度で表示します", Int(full.width), Int(full.height))
                } else {
                    self.detailNote = L("拡大部分をフル解像度で見るには「この処理の手前まで実行」を押してください")
                        + (snap.canReuseStack ? L("（スタック済みの画像を再利用するので短時間で終わります）") : "")
                }
            } else {
                self.inputDescription = ""
                self.detailNote = ""
                self.beforeOverview = nil
                self.afterOverview = nil
                self.overlayOverview = nil
                self.content = nil
                self.histogram = []
                self.message = L("この処理の手前の画像がまだありません。「この処理の手前まで実行」を押すか、シーケンスを実行してください。")
                    + L("（スタック前の各フレームに適用される処理は、1枚目のライトフレームでプレビューします）")
            }
            self.renderBefore()
            self.update(immediate: true)
        }
    }

    /// Recompute the "after" preview (debounced while sliders / curve points are dragged)
    func update(immediate: Bool = false) {
        pending?.cancel()
        let work = DispatchWorkItem { [weak self] in self?.compute() }
        pending = work
        DispatchQueue.main.asyncAfter(deadline: .now() + (immediate ? 0 : 0.06), execute: work)
    }

    /// display mapping of the step input
    private static func inputStretch(_ img: AstroImage, _ mode: EditorDisplay) -> ASDisplayStretch {
        switch mode {
        case .asIs: return DisplayStretchDefaults.linear
        case .stretch: return img.displayStretch(color: true, stretch: .autoLinked)
        case .automatic: return img.displayStretch(color: true, stretch: .automatic)
        }
    }

    /// display mapping of the processed image
    private static func outputStretch(_ out: AstroImage, input: ASDisplayStretch, _ mode: EditorDisplay) -> ASDisplayStretch {
        switch mode {
        case .asIs: return DisplayStretchDefaults.linear
        case .stretch: return input
        case .automatic: return out.isDisplayReferred ? DisplayStretchDefaults.linear : input
        }
    }

    /// Document size of the viewer: full resolution when available, otherwise the preview size
    private var documentSize: CGSize? {
        guard let input else { return nil }
        return fullSize ?? input.pixelSize
    }

    private func renderBefore() {
        guard let input else { return }
        let mode = display
        let mask = inputMask
        let maskStep = isMaskStep
        queue.async {
            let st = EditorPreviewModel.inputStretch(input, mode)
            let note: String
            switch mode {
            case .asIs: note = L("値のまま表示しています（保存される値と同じ）")
            case .stretch: note = L("表示用に引き伸ばしています（値は変えていません）")
            case .automatic:
                note = st.linear == 1 ? L("階調処理済みの画像なので値のまま表示しています（結果プレビュー・TIFFと同じ見え方）")
                    : st.camera == 1 ? L("RAW なのでカメラの仕上がりに近い見え方で表示しています（調整前・調整後とも同じ見え方）")
                    : L("リニア画像なので表示用に引き伸ばしています（調整前・調整後とも同じ引き伸ばし方）")
            }
            let size = input.pixelSize
            let whole = CGRect(origin: .zero, size: size)
            let cg = input.renderRegion(whole, width: Int(size.width), height: Int(size.height), color: true, stretch: st)
            let overlay = maskStep ? nil : mask?.renderMaskOverlay(whole, width: Int(size.width), height: Int(size.height))
            let hist = input.histogram(bins: 256)
            DispatchQueue.main.async {
                self.beforeStretch = st
                self.displayNote = note
                self.beforeOverview = cg
                if !maskStep { self.overlayOverview = overlay }
                self.histogram = hist
                self.publish()
            }
        }
    }

    private func compute() {
        guard let model, let stepID, let step = model.steps.first(where: { $0.id == stepID }) else { return }
        let params = model.paramValues(stepID)
        let componentId = step.componentId
        let isTransform = (step.descriptor?.isTransform ?? false) && !isGeometryStep
        let maskStep = isMaskStep
        let geometryStep = isGeometryStep
        let input = self.input
        let mask = inputMask
        let mode = display
        generation += 1
        let gen = generation
        busy = input != nil
        queue.async {
            var afterImage: CGImage?
            var afterSt = DisplayStretchDefaults.linear
            var overlay: CGImage?
            var thumbnail: CGImage?
            var msg = ""
            var curves: [Int: [Float]] = [:]
            if let input {
                let size = input.pixelSize
                let whole = CGRect(origin: .zero, size: size)
                do {
                    if maskStep {
                        // the image is not changed: show the mask that this step creates
                        if let m = try ComponentCatalog.makeMask(componentId, params: params, from: input) {
                            overlay = m.renderMaskOverlay(whole, width: Int(size.width), height: Int(size.height))
                        }
                    } else if isTransform {
                        let out = try ComponentCatalog.apply(componentId, params: params, to: input, mask: mask)
                        afterSt = EditorPreviewModel.outputStretch(out, input: EditorPreviewModel.inputStretch(input, mode), mode)
                        afterImage = out.renderRegion(whole, width: Int(size.width), height: Int(size.height),
                                                      color: true, stretch: afterSt)
                    } else if geometryStep {
                        // the result of the crop / rotation, as a picture in the settings
                        let out = try ComponentCatalog.apply(componentId, params: params, to: input)
                        let st = EditorPreviewModel.outputStretch(out, input: EditorPreviewModel.inputStretch(input, mode), mode)
                        let z = out.pixelSize
                        thumbnail = out.renderRegion(CGRect(origin: .zero, size: z), width: Int(z.width), height: Int(z.height),
                                                     color: true, stretch: st)
                        msg = L("切り抜き・回転の範囲を枠で表示しています（枠をドラッグして変更できます）")
                    } else {
                        msg = L("この処理は画像の調整ではないため、調整後のプレビューはありません")
                    }
                } catch {
                    msg = error.localizedDescription
                }
            }
            for ch in 0...3 {
                if let c = ComponentCatalog.transferCurve(componentId, params: params, input: input, channel: ch) {
                    curves[ch] = c
                }
            }
            DispatchQueue.main.async {
                guard gen == self.generation else { return }
                self.afterOverview = afterImage
                self.afterStretch = afterSt
                if maskStep { self.overlayOverview = overlay }
                if geometryStep { self.resultThumbnail = thumbnail }
                self.curves = curves
                self.busy = false
                if !msg.isEmpty { self.message = msg } else if input != nil { self.message = "" }
                self.publish()
            }
        }
    }

    /// New viewer content (every change of the pictures gets a new id: old detail tiles are dropped)
    private func publish() {
        guard let size = documentSize, beforeOverview != nil || afterOverview != nil else {
            content = nil
            return
        }
        contentID += 1
        content = ViewerContent(id: contentID, imageSize: size, after: afterOverview ?? beforeOverview,
                                before: beforeOverview, overlay: overlayOverview)
    }

    /// Detail tile for the viewer: crop of the full-resolution input, processed with the current parameters
    func renderDetail(_ id: Int, _ rect: CGRect, _ density: CGFloat, _ completion: @escaping (DetailTile?) -> Void) {
        guard id == contentID, fullSize != nil, let model, let stepID,
              let step = model.steps.first(where: { $0.id == stepID }) else { completion(nil); return }
        let params = model.paramValues(stepID)
        let componentId = step.componentId
        let isTransform = (step.descriptor?.isTransform ?? false) && !isGeometryStep
        let maskStep = isMaskStep
        let beforeSt = beforeStretch, afterSt = afterStretch
        let serial = detailSerial.next()
        // context around the visible part that the process needs (blur radius, wavelets, tiles ...)
        let margin = CGFloat(max(8, ComponentCatalog.contextMargin(componentId, params: params)))
        let request = rect.insetBy(dx: -margin, dy: -margin)
        let queue = self.queue
        let counter = detailSerial
        model.fetchStepRegion(stepID, rect: request) { region in
            guard let region else {
                DispatchQueue.main.async { completion(nil) }
                return
            }
            queue.async {
                guard counter.isCurrent(serial) else {
                    DispatchQueue.main.async { completion(nil) }
                    return
                }
                let local = rect.offsetBy(dx: -region.rect.minX, dy: -region.rect.minY)
                let w = max(1, Int((rect.width * density).rounded(.up)))
                let h = max(1, Int((rect.height * density).rounded(.up)))
                var tile = DetailTile(contentID: id, rect: rect)
                tile.before = region.image.renderRegion(local, width: w, height: h, color: true, stretch: beforeSt)
                if maskStep {
                    if let m = try? ComponentCatalog.makeMask(componentId, params: params, from: region.image) {
                        tile.overlay = m.renderMaskOverlay(local, width: w, height: h)
                    }
                } else {
                    if isTransform,
                       let out = try? ComponentCatalog.apply(componentId, params: params, to: region.image,
                                                             mask: region.mask) {
                        tile.after = out.renderRegion(local, width: w, height: h, color: true, stretch: afterSt)
                    }
                    tile.overlay = region.mask?.renderMaskOverlay(local, width: w, height: h)
                }
                DispatchQueue.main.async { completion(tile) }
            }
        }
    }

    /// Luminance of the step input at a point of the viewer (document coordinates)
    func luminance(at p: CGPoint) -> Float? {
        guard let input, let doc = documentSize, doc.width > 0, doc.height > 0 else { return nil }
        let size = input.pixelSize
        return input.luminance(x: Int(p.x * size.width / doc.width), y: Int(p.y * size.height / doc.height))
    }
}

// MARK: - the editor window

struct StepEditorView: View {
    @EnvironmentObject var model: StudioModel
    let stepID: StepItem.ID
    @StateObject private var preview = EditorPreviewModel()
    @State private var viewer = ViewerController()  // not observed here: zoom changes redraw only the zoom bar
    @State private var mode: CompareMode = .split
    /// width of the settings panel (the divider can be dragged)
    @AppStorage("AstroStudio.editorPanelWidth") private var panelWidth: Double = 390

    var body: some View {
        Group {
            if let index = model.index(of: stepID), let desc = model.steps[index].descriptor {
                // The settings panel has its own width, so it can never be pushed out of the window
                // by the preview (a split view gave all the space to the wide preview toolbar).
                editorLayout(index, desc)
                .navigationTitle("\(index + 1). \(desc.name)")
                .onAppear { preview.attach(model, stepID) }
                .onDisappear { preview.detach() }
                .onChange(of: model.revision) { _ in preview.update() }
                .onChange(of: model.runCounter) { _ in preview.reloadInput() }
            } else {
                VStack(spacing: 8) {
                    Image(systemName: "questionmark.square.dashed").font(.largeTitle)
                    Text(L("この処理はシーケンスから削除されました"))
                }
                .foregroundStyle(.secondary)
                .padding(40)
            }
        }
    }

    @ViewBuilder
    private func editorLayout(_ index: Int, _ desc: ComponentDescriptor) -> some View {
        #if os(iOS)
        // iPhone, iPad in a narrow window: the preview above, the settings below
        GeometryReader { geo in
            if geo.size.width < 760 {
                VStack(spacing: 0) {
                    previewColumn(desc)
                        .frame(height: max(260, geo.size.height * 0.48))
                        .clipped()
                    Divider()
                    settingsPanel(index, desc)
                }
            } else {
                sideBySide(index, desc)
            }
        }
        #else
        sideBySide(index, desc)
        #endif
    }

    /// The settings panel has its own width, so it can never be pushed out of the window
    /// by the preview (a split view gave all the space to the wide preview toolbar).
    private func sideBySide(_ index: Int, _ desc: ComponentDescriptor) -> some View {
        HStack(spacing: 0) {
            previewColumn(desc)
                .frame(minWidth: 360, maxWidth: .infinity, minHeight: 380)
                .clipped()

            PanelDivider(width: $panelWidth)

            settingsPanel(index, desc)
                .frame(width: CGFloat(panelWidth))
        }
    }

    private func previewColumn(_ desc: ComponentDescriptor) -> some View {
        VStack(spacing: 0) {
            toolbar.scrollsSidewaysOnPhone()
            zoomRow
            Divider()
            previewArea(desc)
            Divider()
            footer
        }
    }

    private func settingsPanel(_ index: Int, _ desc: ComponentDescriptor) -> some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 14) {
                VStack(alignment: .leading, spacing: 4) {
                    Text("\(index + 1). \(desc.name)").font(.title3.bold())
                    Text(desc.description).font(.caption).foregroundStyle(.secondary)
                        .fixedSize(horizontal: false, vertical: true)
                }
                editor(for: desc)
                HStack {
                    Button(L("初期値に戻す")) { model.resetParams(stepID) }
                    Spacer()
                }
            }
            .padding(14)
        }
        .disabled(model.isRunning)
    }

    private var toolbar: some View {
        HStack(spacing: 10) {
            Picker("", selection: $mode) {
                ForEach(CompareMode.allCases) { Text($0.label).tag($0) }
            }
            .pickerStyle(.segmented)
            .labelsHidden()
            .fixedSize()
            Picker(L("表示"), selection: $preview.display) {
                ForEach(EditorDisplay.allCases) { Text($0.label).tag($0) }
            }
            .fixedSize()
            .help(L("自動：リニア画像は表示用に引き伸ばし、階調処理済みの画像は値のまま表示します（結果プレビュー・保存されるTIFFと同じ）。")
                  + L("処理結果には影響しません"))
            if preview.hasOverlay {
                Toggle(L("マスク表示"), isOn: $preview.showMask)
                    .help(L("選択マスクの部分を赤く表示します（処理はマスクの部分だけに適用されます）"))
            }
            if preview.busy { ProgressView().controlSize(.small) }
            Spacer(minLength: 0)
        }
        .padding(.horizontal, 8)
        .padding(.top, 8)
    }

    private var zoomRow: some View {
        HStack {
            Text(isMobilePlatform ? L("ドラッグで移動・ダブルタップで等倍／全体・2本の指で拡大縮小")
                                  : L("ドラッグで移動・ダブルクリックで等倍／全体・⌘＋スクロールやピンチで拡大縮小"))
                .font(.caption2).foregroundStyle(.tertiary)
                .lineLimit(1)
                .frame(minWidth: 0, idealWidth: 0, maxWidth: .infinity, alignment: .leading)
            ViewerZoomBar(controller: viewer)
                .fixedSize()
        }
        .padding(.horizontal, 8)
        .padding(.vertical, 4)
    }

    @ViewBuilder
    private func previewArea(_ desc: ComponentDescriptor) -> some View {
        ZStack(alignment: .top) {
            Color.astroUnderPageBackground
            if let content = preview.content {
                ZoomableImageView(content: content, mode: preview.isGeometryStep ? .before : mode,
                                  showOverlay: preview.showMask && preview.hasOverlay,
                                  controller: viewer, detail: preview.renderDetail, onPick: pickHandler(desc),
                                  tool: preview.tool)
                badges.allowsHitTesting(false)
            } else {
                VStack(spacing: 8) {
                    Image(systemName: "photo").font(.largeTitle)
                    Text(L("プレビューなし"))
                }
                .foregroundStyle(.secondary)
                .frame(maxWidth: .infinity, maxHeight: .infinity)
            }
        }
    }

    @ViewBuilder
    private var badges: some View {
        HStack {
            switch mode {
            case .split:
                badge(L("調整前"))
                Spacer()
                badge(L("調整後"))
            case .after:
                badge(L("調整後"))
                Spacer()
            case .before:
                badge(L("調整前"))
                Spacer()
            }
        }
        .padding(.trailing, 16)  // keep clear of the vertical scroll bar
    }

    private func badge(_ text: String) -> some View {
        Text(text)
            .font(.caption2.bold())
            .padding(.horizontal, 6)
            .padding(.vertical, 2)
            .background(Capsule().fill(Color.black.opacity(0.55)))
            .foregroundStyle(.white)
            .padding(6)
    }

    private var footer: some View {
        HStack(alignment: .top) {
            VStack(alignment: .leading, spacing: 2) {
                if !preview.inputDescription.isEmpty {
                    Text(preview.inputDescription).font(.caption).foregroundStyle(.secondary)
                }
                if !preview.displayNote.isEmpty {
                    Text(L("表示: ") + preview.displayNote).font(.caption).foregroundStyle(.secondary)
                }
                if !preview.detailNote.isEmpty {
                    Text(preview.detailNote).font(.caption).foregroundStyle(.secondary)
                }
                if !preview.message.isEmpty {
                    Text(preview.message).font(.caption).foregroundStyle(.orange)
                        .fixedSize(horizontal: false, vertical: true)
                }
            }
            Spacer()
            Button(L("この処理の手前まで実行")) { model.run(until: stepID) }
                .disabled(model.isRunning)
                .help(L("シーケンスをこの処理の直前まで実行して、プレビュー用の画像（フル解像度を含む）を作ります。ファイルは保存しません"))
        }
        .padding(8)
    }

    @ViewBuilder
    private func editor(for desc: ComponentDescriptor) -> some View {
        switch desc.id {
        case "tone.curves":
            CurveEditorView(params: model.access(stepID), histogram: preview.histogram)
            Form {
                ForEach(desc.params.filter { $0.type != .curve }) { spec in
                    ParamEditor(spec: spec, value: model.binding(stepID, spec.key), stepID: stepID, componentId: desc.id)
                }
            }
            .formStyle(.grouped)
        case "tone.levels":
            LevelsEditorView(params: model.access(stepID), histogram: preview.histogram, curves: preview.curves,
                             input: preview.input)
        default:
            if preview.isGeometryStep {
                ResultThumbnail(image: preview.resultThumbnail, title: L("仕上がりのプレビュー（回転・切り抜き後）"), height: 240)
            }
            if desc.id == "repair.pixelmap" {
                Label(L("プレビューをクリックすると、その画素を欠陥画素として追加します（拡大すると正確に指定できます）"),
                      systemImage: "hand.tap")
                    .font(.caption).foregroundStyle(.secondary)
            }
            if !preview.curves.isEmpty {
                TransferCurveView(curves: preview.curves, histogram: preview.histogram)
                    .frame(height: 220)
            }
            if desc.params.contains(where: { $0.key == "point" }) {
                Label(L("プレビューをクリックすると、その場所の明るさを「引き伸ばす階調」に設定します"),
                      systemImage: "hand.tap")
                    .font(.caption).foregroundStyle(.secondary)
            }
            if desc.params.isEmpty {
                Text(L("設定項目はありません")).foregroundStyle(.secondary)
            } else {
                Form {
                    ForEach(desc.params) { spec in
                        ParamEditor(spec: spec, value: model.binding(stepID, spec.key), stepID: stepID, componentId: desc.id)
                    }
                }
                .formStyle(.grouped)
            }
        }
    }

    /// Components with a "point" parameter: clicking the preview picks the brightness there
    private func pickHandler(_ desc: ComponentDescriptor) -> ((CGPoint) -> Void)? {
        if desc.id == "repair.pixelmap" {
            return { p in
                let entry = "\(Int(p.x)),\(Int(p.y))"
                let old = model.value(stepID, "points")
                model.setValue(stepID, "points", old.isEmpty ? entry : old + ";" + entry)
            }
        }
        guard desc.params.contains(where: { $0.key == "point" }) else { return nil }
        return { p in
            guard let v = preview.luminance(at: p) else { return }
            model.setValue(stepID, "point", formatParam(Double(max(0, min(1, v)))))
        }
    }
}

// MARK: - curve math (same Fritsch-Carlson spline as the core, for instant drawing)

enum CurveMath {
    static func parse(_ text: String) -> [CGPoint] {
        var pts: [CGPoint] = []
        for item in text.split(separator: ";") {
            let xy = item.split(separator: ",")
            if xy.count == 2, let x = Double(xy[0]), let y = Double(xy[1]) {
                pts.append(CGPoint(x: min(1, max(0, x)), y: min(1, max(0, y))))
            }
        }
        pts.sort { $0.x < $1.x }
        return pts.count >= 2 ? pts : [CGPoint(x: 0, y: 0), CGPoint(x: 1, y: 1)]
    }

    static func format(_ pts: [CGPoint]) -> String {
        pts.map { "\(formatParam(Double($0.x))),\(formatParam(Double($0.y)))" }.joined(separator: ";")
    }

    static func evaluate(_ p: [CGPoint], _ x: CGFloat) -> CGFloat {
        let n = p.count
        guard n >= 2 else { return x }
        if x <= p[0].x { return p[0].y }
        if x >= p[n - 1].x { return p[n - 1].y }
        var d = [CGFloat](repeating: 0, count: n - 1)
        for i in 0..<(n - 1) { d[i] = (p[i + 1].y - p[i].y) / max(1e-9, p[i + 1].x - p[i].x) }
        var m = [CGFloat](repeating: 0, count: n)
        m[0] = d[0]
        m[n - 1] = d[n - 2]
        if n > 2 { for i in 1..<(n - 1) { m[i] = d[i - 1] * d[i] <= 0 ? 0 : (d[i - 1] + d[i]) / 2 } }
        for i in 0..<(n - 1) {
            if d[i] == 0 { m[i] = 0; m[i + 1] = 0; continue }
            let a = m[i] / d[i], b = m[i + 1] / d[i]
            let s = a * a + b * b
            if s > 9 {
                let t = 3 / s.squareRoot()
                m[i] = t * a * d[i]
                m[i + 1] = t * b * d[i]
            }
        }
        var i = 0
        while i + 2 < n && x > p[i + 1].x { i += 1 }
        let h = p[i + 1].x - p[i].x
        let t = (x - p[i].x) / h
        let t2 = t * t, t3 = t2 * t
        let y = (2 * t3 - 3 * t2 + 1) * p[i].y + (t3 - 2 * t2 + t) * h * m[i]
            + (-2 * t3 + 3 * t2) * p[i + 1].y + (t3 - t2) * h * m[i + 1]
        return min(1, max(0, y))
    }
}

/// Histogram drawing shared by the editors (sqrt scaled)
private func drawHistogram(_ ctx: inout GraphicsContext, size: CGSize, hist: [[UInt32]], channel: Int) {
    guard !hist.isEmpty else { return }
    let colors: [Color] = [.red, .green, .blue]
    let sets: [(Int, Color)]
    if channel == 0 || hist.count < 3 {
        sets = hist.count >= 3 ? [(0, colors[0]), (1, colors[1]), (2, colors[2])] : [(0, Color.gray)]
    } else {
        sets = [(channel - 1, colors[channel - 1])]
    }
    var peak: Double = 1
    for (g, _) in sets { for (i, v) in hist[g].enumerated() where i > 0 && i < hist[g].count - 1 { peak = max(peak, Double(v)) } }
    for (g, color) in sets {
        let h = hist[g]
        var path = Path()
        path.move(to: CGPoint(x: 0, y: size.height))
        for (i, v) in h.enumerated() {
            let x = CGFloat(i) / CGFloat(h.count - 1) * size.width
            let y = size.height * (1 - CGFloat(min(1, (Double(v) / peak).squareRoot())))
            path.addLine(to: CGPoint(x: x, y: y))
        }
        path.addLine(to: CGPoint(x: size.width, y: size.height))
        path.closeSubpath()
        ctx.fill(path, with: .color(color.opacity(sets.count > 1 ? 0.25 : 0.35)))
    }
}

private func drawGrid(_ ctx: inout GraphicsContext, size: CGSize) {
    ctx.fill(Path(CGRect(origin: .zero, size: size)), with: .color(Color.astroTextBackground))
    var grid = Path()
    for k in 1..<4 {
        let f = CGFloat(k) / 4
        grid.move(to: CGPoint(x: size.width * f, y: 0)); grid.addLine(to: CGPoint(x: size.width * f, y: size.height))
        grid.move(to: CGPoint(x: 0, y: size.height * f)); grid.addLine(to: CGPoint(x: size.width, y: size.height * f))
    }
    ctx.stroke(grid, with: .color(.gray.opacity(0.25)), lineWidth: 1)
    var diag = Path()
    diag.move(to: CGPoint(x: 0, y: size.height))
    diag.addLine(to: CGPoint(x: size.width, y: 0))
    ctx.stroke(diag, with: .color(.gray.opacity(0.35)), style: StrokeStyle(lineWidth: 1, dash: [4, 4]))
}

private let channelColors: [Color] = [.primary, .red, .green, .blue]

// MARK: - tone curve editor

/// Parameters edited by the curve / levels editors: a sequence step or the image workspace
struct ParamAccess {
    let get: (String) -> String
    let set: (String, String) -> Void
}

struct CurveEditorView: View {
    let params: ParamAccess
    let histogram: [[UInt32]]
    @State private var channel = 0
    @State private var dragIndex: Int?
    @State private var removed = false
    /// the points while a finger / the mouse moves one: the drag's own copy (the view's points of the last
    /// drawing can be behind the drag — a point just added was taken for the end point on iPhone)
    @State private var dragPoints: [CGPoint]?
    /// iPhone / iPad: from the finger to the point it took (the point moves as far as the finger, and does not
    /// jump under it: a touch alone changes nothing)
    @State private var grab = CGSize.zero

    private var key: String { ["curve", "curveR", "curveG", "curveB"][channel] }

    var body: some View {
        VStack(alignment: .leading, spacing: 8) {
            Picker("", selection: $channel) {
                Text("RGB").tag(0)
                Text("R").tag(1)
                Text("G").tag(2)
                Text("B").tag(3)
            }
            .pickerStyle(.segmented)
            .labelsHidden()

            GeometryReader { geo in
                let size = geo.size
                let pts = CurveMath.parse(params.get(key))
                Canvas { ctx, sz in
                    drawGrid(&ctx, size: sz)
                    drawHistogram(&ctx, size: sz, hist: histogram, channel: channel)
                    var curve = Path()
                    for k in 0...200 {
                        let x = CGFloat(k) / 200
                        let p = CGPoint(x: x * sz.width, y: (1 - CurveMath.evaluate(pts, x)) * sz.height)
                        if k == 0 { curve.move(to: p) } else { curve.addLine(to: p) }
                    }
                    ctx.stroke(curve, with: .color(channelColors[channel]), lineWidth: 2)
                    for (i, p) in pts.enumerated() {
                        let c = CGPoint(x: p.x * sz.width, y: (1 - p.y) * sz.height)
                        let r: CGFloat = i == dragIndex ? 6 : 4.5
                        ctx.fill(Path(ellipseIn: CGRect(x: c.x - r, y: c.y - r, width: 2 * r, height: 2 * r)),
                                 with: .color(.accentColor))
                    }
                }
                #if os(iOS)
                // a finger on a point moves it at once; elsewhere the panel scrolls, and a tap adds a point
                .overlay {
                    TouchPad(grabs: { p, z in Self.nearest(CurveMath.parse(params.get(key)), p, z) != nil },
                             moved: { from, to in drag(from: from, to: to, size: size) },
                             ended: { endDrag() },
                             tapped: { p in drag(from: p, to: p, size: size); endDrag() })
                }
                #else
                .contentShape(Rectangle())
                .gesture(
                    DragGesture(minimumDistance: 0)
                        .onChanged { v in drag(from: v.startLocation, to: v.location, size: size) }
                        .onEnded { _ in endDrag() }
                )
                #endif
            }
            .aspectRatio(1, contentMode: .fit)
            .overlay(RoundedRectangle(cornerRadius: 4).stroke(Color.gray.opacity(0.4)))
            #if os(iOS)
            // (a smaller graph: room for the settings around it)
            .frame(maxWidth: 230)
            .frame(maxWidth: .infinity)
            #endif

            HStack {
                Button(L("このカーブをリセット")) { params.set(key, "0,0;1,1") }
                Spacer()
                Text(L("%@ 点", CurveMath.parse(params.get(key)).count))
                    .font(.caption).foregroundStyle(.secondary)
            }
            Text(isMobilePlatform ? L("点をドラッグして調整、空いている所をタップして点を追加、枠の外へドラッグして削除します。")
                                  : L("点をドラッグして調整、空いている所をクリックして点を追加、枠の外へドラッグして削除します。"))
                .font(.caption).foregroundStyle(.secondary)
                .fixedSize(horizontal: false, vertical: true)
        }
    }

    private func endDrag() {
        dragIndex = nil
        removed = false
        dragPoints = nil
        grab = .zero
    }

    /// the point of the curve near a place of the graph (a finger is less exact than the mouse)
    private static func nearest(_ pts: [CGPoint], _ at: CGPoint, _ size: CGSize) -> Int? {
        let reach: CGFloat = isMobilePlatform ? 26 : 12
        var best: (Int, CGFloat)? = nil
        for (i, p) in pts.enumerated() {
            let d = hypot(p.x * size.width - at.x, (1 - p.y) * size.height - at.y)
            if d < reach && (best == nil || d < best!.1) { best = (i, d) }
        }
        return best?.0
    }

    private func drag(from start: CGPoint, to finger: CGPoint, size: CGSize) {
        if removed { return }
        var held = grab
        var pts = dragPoints ?? CurveMath.parse(params.get(key))
        defer { if !removed { dragPoints = pts } }
        func toCurve(_ p: CGPoint) -> CGPoint {
            CGPoint(x: min(1, max(0, p.x / size.width)), y: min(1, max(0, 1 - p.y / size.height)))
        }
        if dragIndex == nil {
            // pick the nearest point, or insert a new one
            if let b = Self.nearest(pts, start, size) {
                dragIndex = b
                if isMobilePlatform {
                    held = CGSize(width: pts[b].x * size.width - start.x, height: (1 - pts[b].y) * size.height - start.y)
                    grab = held
                }
            } else {
                let np = toCurve(start)
                let idx = pts.firstIndex { $0.x > np.x } ?? pts.count
                if idx == 0 || idx == pts.count { return }  // outside the end points
                if np.x - pts[idx - 1].x < 0.01 || pts[idx].x - np.x < 0.01 { return }
                pts.insert(np, at: idx)
                dragIndex = idx
            }
        }
        guard let i = dragIndex, i < pts.count else { return }
        let location = CGPoint(x: finger.x + held.width, y: finger.y + held.height)
        let outside = location.x < -24 || location.y < -24 || location.x > size.width + 24
            || location.y > size.height + 24
        if outside && i != 0 && i != pts.count - 1 && pts.count > 2 {
            pts.remove(at: i)
            removed = true
            dragIndex = nil
            dragPoints = nil
            params.set(key, CurveMath.format(pts))
            return
        }
        var p = toCurve(location)
        let lo: CGFloat = i == 0 ? 0 : pts[i - 1].x + 0.01
        let hi: CGFloat = i == pts.count - 1 ? 1 : pts[i + 1].x - 0.01
        p.x = min(hi, max(lo, p.x))
        pts[i] = p
        params.set(key, CurveMath.format(pts))
    }
}

// MARK: - levels editor

struct LevelsEditorView: View {
    let params: ParamAccess
    let histogram: [[UInt32]]
    let curves: [Int: [Float]]
    let input: AstroImage?
    @State private var channel = 0
    @State private var dragging: Int?  // 0 black, 1 mid, 2 white
    #if os(iOS)
    @State private var touchStart = CGPoint.zero
    #endif

    private var suffix: String { ["", "R", "G", "B"][channel] }

    private func value(_ name: String) -> Double { Double(params.get(name + suffix)) ?? 0 }
    private func setParam(_ name: String, _ v: Double, suffix sfx: String? = nil) {
        params.set(name + (sfx ?? suffix), formatParam(v))
    }

    var body: some View {
        let b = value("black"), m = value("mid"), w = value("white")
        VStack(alignment: .leading, spacing: 8) {
            Picker("", selection: $channel) {
                Text("RGB").tag(0)
                Text("R").tag(1)
                Text("G").tag(2)
                Text("B").tag(3)
            }
            .pickerStyle(.segmented)
            .labelsHidden()

            GeometryReader { geo in
                let size = geo.size
                let histH = size.height - 22
                Canvas { ctx, sz in
                    let hs = CGSize(width: sz.width, height: histH)
                    drawGrid(&ctx, size: hs)
                    drawHistogram(&ctx, size: hs, hist: histogram, channel: channel)
                    if let curve = curves[channel] {
                        var path = Path()
                        for (k, y) in curve.enumerated() {
                            let p = CGPoint(x: CGFloat(k) / CGFloat(curve.count - 1) * hs.width,
                                            y: (1 - CGFloat(y)) * hs.height)
                            if k == 0 { path.move(to: p) } else { path.addLine(to: p) }
                        }
                        ctx.stroke(path, with: .color(channelColors[channel].opacity(0.8)), lineWidth: 1.5)
                    }
                    let xs = [b, b + m * (w - b), w]
                    let fills: [Color] = [.black, .gray, .white]
                    for (k, x) in xs.enumerated() {
                        let px = CGFloat(min(1, max(0, x))) * sz.width
                        var tri = Path()
                        tri.move(to: CGPoint(x: px, y: histH + 2))
                        tri.addLine(to: CGPoint(x: px - 7, y: sz.height - 2))
                        tri.addLine(to: CGPoint(x: px + 7, y: sz.height - 2))
                        tri.closeSubpath()
                        ctx.fill(tri, with: .color(fills[k]))
                        ctx.stroke(tri, with: .color(.gray), lineWidth: 1)
                    }
                }
                #if os(iOS)
                // moved sideways; up or down scrolls the panel
                .overlay {
                    TouchPad(sideways: true, began: { touchStart = $0 },
                             moved: { _, to in
                                 drag(from: touchStart.x, to: to.x, width: size.width, b: value("black"), m: value("mid"), w: value("white"))
                             },
                             ended: { dragging = nil })
                }
                #else
                .contentShape(Rectangle())
                .gesture(
                    DragGesture(minimumDistance: 0)
                        .onChanged { v in
                            drag(from: v.startLocation.x, to: v.location.x, width: size.width, b: value("black"), m: value("mid"), w: value("white"))
                        }
                        .onEnded { _ in dragging = nil }
                )
                #endif
            }
            .frame(height: isMobilePlatform ? 140 : 200)
            .overlay(RoundedRectangle(cornerRadius: 4).stroke(Color.gray.opacity(0.4)))

            Grid(alignment: .leading, horizontalSpacing: 10, verticalSpacing: 6) {
                GridRow {
                    Text(L("黒点"))
                    numberField("black")
                    Text(L("中間調"))
                    numberField("mid")
                    Text(L("白点"))
                    numberField("white")
                }
            }
            .font(.callout)

            HStack {
                Button(L("自動（色を保つ）")) { auto(linked: true) }
                Button(L("自動（色ごと）")) { auto(linked: false) }
                Spacer()
                Button(L("このチャンネルをリセット")) {
                    setParam("black", 0); setParam("mid", 0.5); setParam("white", 1)
                }
            }
            Text(L("下の三角（黒点・中間調・白点）をドラッグして調整します。RGB は全体、R・G・B はカラーバランスの調整です。"))
                .font(.caption).foregroundStyle(.secondary)
                .fixedSize(horizontal: false, vertical: true)
        }
    }

    private func numberField(_ name: String) -> some View {
        TextField("", text: Binding(get: { params.get(name + suffix) },
                                    set: { params.set(name + suffix, $0) }))
            .frame(width: 64)
            .multilineTextAlignment(.trailing)
    }

    private func drag(from startX: CGFloat, to nowX: CGFloat, width: CGFloat, b: Double, m: Double, w: Double) {
        let x = Double(min(1, max(0, nowX / max(1, width))))
        if dragging == nil {
            let xs = [b, b + m * (w - b), w].map { min(1, max(0, $0)) }
            let start = Double(startX / max(1, width))
            var best = 0
            for k in 1..<3 where abs(xs[k] - start) < abs(xs[best] - start) { best = k }
            guard abs(xs[best] - start) * Double(width) < (isMobilePlatform ? 30 : 16) else { return }
            dragging = best
        }
        switch dragging {
        case 0?: setParam("black", min(x, w - 0.002))
        case 2?: setParam("white", max(x, b + 0.002))
        case 1?: setParam("mid", min(0.999, max(0.001, (x - b) / max(1e-6, w - b))))
        default: break
        }
    }

    private func auto(linked: Bool) {
        guard let input else { return }
        let a = input.autoStretch(linked: linked)
        if linked {
            setParam("black", a.black[1], suffix: ""); setParam("mid", a.mid[1], suffix: ""); setParam("white", a.white[1], suffix: "")
            for s in ["R", "G", "B"] { setParam("black", 0, suffix: s); setParam("mid", 0.5, suffix: s); setParam("white", 1, suffix: s) }
        } else {
            for (k, s) in ["R", "G", "B"].enumerated() {
                setParam("black", a.black[k], suffix: s); setParam("mid", a.mid[k], suffix: s); setParam("white", a.white[k], suffix: s)
            }
            setParam("black", 0, suffix: ""); setParam("mid", 0.5, suffix: ""); setParam("white", 1, suffix: "")
        }
    }
}

// MARK: - transfer curve display (pinpoint, digital development, auto stretch...)

struct TransferCurveView: View {
    let curves: [Int: [Float]]
    let histogram: [[UInt32]]

    var body: some View {
        Canvas { ctx, sz in
            drawGrid(&ctx, size: sz)
            drawHistogram(&ctx, size: sz, hist: histogram, channel: 0)
            let master = curves[0]
            for ch in [1, 2, 3] {
                guard let c = curves[ch], let m = master, c != m else { continue }
                stroke(&ctx, c, sz, channelColors[ch].opacity(0.7))
            }
            if let m = master { stroke(&ctx, m, sz, .primary) }
        }
        .overlay(RoundedRectangle(cornerRadius: 4).stroke(Color.gray.opacity(0.4)))
    }

    private func stroke(_ ctx: inout GraphicsContext, _ curve: [Float], _ sz: CGSize, _ color: Color) {
        var path = Path()
        for (k, y) in curve.enumerated() {
            let p = CGPoint(x: CGFloat(k) / CGFloat(max(1, curve.count - 1)) * sz.width, y: (1 - CGFloat(y)) * sz.height)
            if k == 0 { path.move(to: p) } else { path.addLine(to: p) }
        }
        ctx.stroke(path, with: .color(color), lineWidth: 2)
    }
}

/// Draggable divider between the preview and the settings panel of an editor window
struct PanelDivider: View {
    @Binding var width: Double
    var range: ClosedRange<Double> = 300...700
    @State private var start: Double?
    @State private var hovering = false

    var body: some View {
        Rectangle()
            .fill(Color.astroSeparator)
            .frame(width: 1)
            .padding(.horizontal, 3)
            .frame(maxHeight: .infinity)
            .contentShape(Rectangle())
            .onHover { inside in
                guard inside != hovering else { return }
                hovering = inside
                if inside { PlatformCursor.resizeLeftRight.push() } else { PlatformCursor.pop() }
            }
            .gesture(
                DragGesture(minimumDistance: 1, coordinateSpace: .global)
                    .onChanged { v in
                        if start == nil { start = width }
                        let w = (start ?? width) - Double(v.translation.width)
                        width = min(range.upperBound, max(range.lowerBound, w))
                    }
                    .onEnded { _ in start = nil }
            )
            .help(L("ドラッグして設定欄の幅を変えます"))
    }
}
