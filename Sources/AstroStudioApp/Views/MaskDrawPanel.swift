#if os(macOS)
import AppKit
#endif
import SwiftUI

// A mask (mask.shape parameters) drawn over a picture, outside the workspace:
//  - 複数ファイルの合成: the part of the sky that is composed (the landscape is not stacked)
//  - タイムラプス: where the light trails grow
// The mask is kept as fractions of the frame, so it fits every size of the same frame.

final class MaskDrawModel: ObservableObject, MaskHost {
    @Published private(set) var params: [String: String]
    @Published var maskOperation: MaskOperation = .shape { didSet { tool.redraw?() } }
    @Published private(set) var content = ViewerContent(id: 0, imageSize: .zero, after: nil, before: nil, overlay: nil)
    @Published private(set) var loading = false
    @Published private(set) var message = ""
    let controller = ViewerController()
    private(set) lazy var tool: MaskShapeTool = MaskShapeTool(model: self)

    private let descriptor = ComponentCatalog.find("mask.shape")
    private let queue = DispatchQueue(label: "AstroStudio.maskDraw", qos: .userInitiated)
    private var picture: AstroImage?   // small picture the mask is computed on
    private var loadedPath = ""
    private var generation = 0
    private var contentID = 0

    /// sky on top: composed / trails above the horizon, nothing below
    static let skyDefaults: [String: String] = ["shape": "linear", "x1": "0.5", "y1": "0.55", "x2": "0.5", "y2": "0.65"]

    init(params: [String: String] = MaskDrawModel.skyDefaults) {
        self.params = params
        if params["shape"] == "brush" { maskOperation = .paint }
    }

    // MARK: MaskHost

    func value(_ key: String) -> String {
        params[key] ?? descriptor?.params.first(where: { $0.key == key })?.defaultValue ?? ""
    }

    func setValues(_ values: [String: String]) {
        for (k, v) in values { params[k] = v }
        tool.redraw?()
        updateOverlay()
    }

    func binding(_ key: String) -> Binding<String> {
        Binding(get: { self.value(key) }, set: { self.setValues([key: $0]) })
    }

    func spec(_ key: String) -> ParamSpecInfo? { descriptor?.params.first { $0.key == key } }

    /// the parameters as the JSON stored in the composite / time-lapse settings
    var json: String { ComponentCatalog.json(params) }

    func load(json text: String) {
        guard let data = text.data(using: .utf8),
              let obj = try? JSONSerialization.jsonObject(with: data) as? [String: Any] else { return }
        var p: [String: String] = [:]
        for (k, v) in obj { p[k] = "\(v)" }
        params = p
        maskOperation = p["shape"] == "brush" ? .paint : .shape
        tool.redraw?()
        updateOverlay()
    }

    func reset() {
        params = Self.skyDefaults
        maskOperation = .shape
        tool.redraw?()
        updateOverlay()
    }

    func undoLastStroke() {
        var parts = value("strokes").components(separatedBy: "|")
        guard !parts.isEmpty else { return }
        parts.removeLast()
        setValues(["strokes": parts.joined(separator: "|")])
    }

    // MARK: picture

    /// the picture under the mask (a file: RAW / FITS / TIFF / JPEG ...)
    func showFile(_ path: String) {
        guard path != loadedPath else { return }
        loadedPath = path
        loading = true
        message = ""
        queue.async {
            var img: AstroImage?
            var err = ""
            do {
                let full = try AstroImage.load(path: path)
                img = AstroImage.preview(of: full, maxDimension: 1600) ?? full
            } catch {
                err = error.localizedDescription
            }
            let cg = img?.makePreview(maxDimension: 1600, color: true, stretch: .automatic)
            DispatchQueue.main.async {
                guard path == self.loadedPath else { return }
                self.loading = false
                self.message = err
                self.setPicture(img, cg)
            }
        }
    }

    /// a picture made by the app (time-lapse frame)
    func showImage(_ image: AstroImage?, picture cg: CGImage?) {
        loadedPath = ""
        setPicture(image, cg)
    }

    private func setPicture(_ img: AstroImage?, _ cg: CGImage?) {
        picture = img
        contentID += 1
        content = ViewerContent(id: contentID, imageSize: img?.pixelSize ?? .zero, after: cg, before: nil, overlay: nil)
        updateOverlay()
    }

    private func updateOverlay() {
        guard let pic = picture else { return }
        let p = params
        generation += 1
        let gen = generation
        queue.async {
            let size = pic.pixelSize
            var overlay: CGImage?
            if let m = try? ComponentCatalog.makeMask("mask.shape", params: p, from: pic) {
                overlay = m.renderMaskOverlay(CGRect(origin: .zero, size: size), width: Int(size.width),
                                              height: Int(size.height), opacity: 0.4)
            }
            DispatchQueue.main.async {
                guard gen == self.generation, pic === self.picture else { return }
                // a new id: the viewer redraws (the size stays, so the zoom stays)
                self.contentID += 1
                var c = self.content
                c.id = self.contentID
                c.overlay = overlay
                self.content = c
            }
        }
    }
}

/// Viewer with the mask over the picture + the mask settings
struct MaskDrawPanel: View {
    @ObservedObject var model: MaskDrawModel
    /// what the red area means
    var legend = L("赤い部分 = 合成する範囲")

    private var shape: String { model.value("shape") }

    @ViewBuilder
    private func editor(_ key: String) -> some View {
        if let s = model.spec(key) { ParamEditor(spec: s, value: model.binding(key), componentId: "mask.shape") }
    }

    /// iPhone: the settings below the picture, as wide as it
    private var settingsWidth: CGFloat {
        #if os(iOS)
        if UIDevice.current.userInterfaceIdiom == .phone { return .infinity }
        #endif
        return 270
    }

    var body: some View {
        AdaptiveStack(spacing: 10) {
            VStack(spacing: 4) {
                ZStack {
                    Color.black.opacity(0.85)
                    if model.content.after != nil {
                        ZoomableImageView(content: model.content, mode: .after, showOverlay: true,
                                          controller: model.controller, tool: model.tool)
                    } else if model.loading {
                        ProgressView(L("読み込み中…")).controlSize(.small)
                    } else {
                        Text(model.message.isEmpty ? L("ファイルを追加すると、最初のファイルが表示されます") : model.message)
                            .font(.caption).foregroundStyle(.secondary).padding()
                    }
                }
                .clipShape(RoundedRectangle(cornerRadius: 6))
                HStack {
                    Text(legend).font(.caption).foregroundStyle(.secondary)
                    Spacer()
                    ViewerZoomBar(controller: model.controller)
                }
            }
            .frame(minWidth: isMobilePlatform ? nil : 360, maxWidth: .infinity)
            VStack(alignment: .leading, spacing: 8) {
                Picker(L("形"), selection: Binding(get: { shape }, set: { v in
                    model.setValues(["shape": v])
                    model.maskOperation = v == "brush" ? .paint : .shape
                })) {
                    Text(L("線形")).tag("linear")
                    Text(L("楕円")).tag("ellipse")
                    Text(L("矩形")).tag("rect")
                    Text(L("ブラシ")).tag("brush")
                }
                .pickerStyle(.segmented)
                if shape == "brush" {
                    Picker(L("マウス"), selection: $model.maskOperation) {
                        Text(L("塗る")).tag(MaskOperation.paint)
                        Text(L("消す")).tag(MaskOperation.erase)
                    }
                    .pickerStyle(.segmented)
                } else {
                    Picker(L("マウス"), selection: $model.maskOperation) {
                        ForEach(MaskOperation.allCases) { Text($0.label).tag($0) }
                    }
                    .pickerStyle(.segmented)
                }
                Text(instructions).font(.caption).foregroundStyle(.secondary)
                    .fixedSize(horizontal: false, vertical: true)
                Form {
                    if shape == "ellipse" || shape == "rect" {
                        editor("feather")
                        editor("angle")
                    }
                    MaskTiltRows(host: model, imageSize: model.content.imageSize)
                    if shape == "brush" || model.maskOperation != .shape {
                        editor("brushSize")
                        editor("brushFeather")
                        HStack {
                            Button(L("最後の描画を取り消す")) { model.undoLastStroke() }
                            Button(L("すべて消す")) { model.setValues(["strokes": ""]) }
                        }
                        .disabled(model.value("strokes").isEmpty)
                    }
                    editor("invert")
                }
                .formStyle(.grouped)
                Button(L("初期値（空 = 上、地上 = 下）に戻す")) { model.reset() }
                    .controlSize(.small)
            }
            .frame(minWidth: 270, maxWidth: settingsWidth)
        }
    }

    private var instructions: String {
        if shape == "brush" || model.maskOperation != .shape {
            return L("画像の上をドラッグして塗ります（⌥ で反対の操作）")
        }
        switch shape {
        case "linear": return L("● 始点（100%）から ○ 終点（0%）へ。地平線の少し上に始点、少し下に終点を置きます")
        case "rect": return L("中をドラッグで移動、四辺の点で大きさ、上の ○ で回転")
        default: return L("中をドラッグで移動、四方の点で大きさ、上の ○ で回転")
        }
    }
}
