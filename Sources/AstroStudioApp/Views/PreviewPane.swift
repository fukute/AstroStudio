import SwiftUI

struct PreviewPane: View {
    @EnvironmentObject var model: StudioModel
    @EnvironmentObject var workspace: WorkspaceModel
    @Environment(\.astroOpenWindow) private var openWindow
    @State private var lightIndex = 0
    @State private var viewer = ViewerController()  // not observed here: zoom changes redraw only the zoom bar

    var body: some View {
        VStack(spacing: 0) {
            controls
            zoomRow
            Divider()
            imageArea
            Divider()
            infoArea
            Divider()
            LogView()
                .frame(height: 150)
        }
    }

    // MARK: controls

    private var controls: some View {
        HStack(spacing: 12) {
            Menu {
                if model.processedLightCount > 0 {
                    Button(L("処理後ライト")) { model.show(.light(lightIndex)) }
                }
                ForEach(model.availablePreviewSources, id: \.self) { s in
                    Button(s.title) { model.show(s) }
                }
                if model.processedLightCount == 0 && model.availablePreviewSources.isEmpty {
                    Text(L("実行後に処理結果を表示できます"))
                }
            } label: {
                Text(model.previewSource?.title ?? L("表示する画像"))
            }
            .fixedSize()

            if case .light? = model.previewSource, model.processedLightCount > 0 {
                Stepper(value: Binding(get: { lightIndex },
                                       set: { lightIndex = $0; model.show(.light($0)) }),
                        in: 0...max(0, model.processedLightCount - 1)) {
                    Text("\(lightIndex + 1) / \(model.processedLightCount)").monospacedDigit()
                }
            }

            Spacer()
            Toggle(L("カラー表示"), isOn: $model.colorPreview)
                .help(L("ベイヤー画像を簡易カラー（2×2スーパーピクセル）で表示します"))
            Button {
                showWindow("workspace", openWindow)
                model.fetchImageForWorkspace { img, title in
                    if let img { workspace.open(image: img, title: title) }
                }
            } label: {
                Label(L("調整画面で開く"), systemImage: "wand.and.stars")
            }
            .help(L("この画像を「画像の調整」で開き、すべての処理・フィルターを個別に試せます"))
            .disabled(model.previewContent == nil)
            Picker(L("表示"), selection: $model.stretch) {
                ForEach(StretchMode.allCases) { Text($0.label).tag($0) }
            }
            .frame(width: 230)
            .help(model.stretch.help)
        }
        .padding(.horizontal, 8)
        .padding(.top, 8)
        .scrollsSidewaysOnPhone()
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

    // MARK: image

    @ViewBuilder
    private var imageArea: some View {
        ZStack {
            Color.astroUnderPageBackground
            if let content = model.previewContent {
                ZoomableImageView(content: content, controller: viewer, detail: model.renderPreviewDetail,
                                  onHover: model.hoverPreview)
            } else if model.previewSource == nil {
                VStack(spacing: 8) {
                    Image(systemName: "sparkles").font(.largeTitle)
                    Text(L("ファイルを選択するとプレビューを表示します"))
                }
                .foregroundStyle(.secondary)
            }
            if model.previewLoading {
                ProgressView().controlSize(.large)
            }
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity)
    }

    private var infoArea: some View {
        VStack(alignment: .leading, spacing: 4) {
            Text(model.previewInfo).font(.callout).textSelection(.enabled)
            if !model.previewDisplayNote.isEmpty {
                Text(model.previewDisplayNote).font(.caption).foregroundStyle(.secondary)
            }
            PixelInfoView(hover: model.hover)
            Text(model.previewStats).font(.caption.monospaced()).foregroundStyle(.secondary).textSelection(.enabled)
        }
        .frame(maxWidth: .infinity, alignment: .leading)
        .padding(8)
    }
}

struct LogView: View {
    @EnvironmentObject var model: StudioModel

    var body: some View {
        ScrollViewReader { proxy in
            List(model.log) { line in
                Text(line.text)
                    .font(.caption.monospaced())
                    .foregroundStyle(line.level == 2 ? Color.red : (line.level == 1 ? Color.orange : Color.primary))
                    .textSelection(.enabled)
                    .id(line.id)
            }
            .listStyle(.plain)
            .onChange(of: model.log.count) { _ in
                if let last = model.log.last { proxy.scrollTo(last.id, anchor: .bottom) }
            }
        }
    }
}

/// Pixel values under the mouse (observes only the hover object)
struct PixelInfoView: View {
    @ObservedObject var hover: HoverInfo

    var body: some View {
        Text(hover.text.isEmpty ? (isMobilePlatform ? L("画像をタップすると画素の値を表示します")
                                                    : L("画像の上にマウスを置くと画素の値を表示します")) : hover.text)
            .font(.caption.monospacedDigit())
            .foregroundColor(hover.text.isEmpty ? Color.secondary : Color.primary)
            .lineLimit(1)
    }
}
