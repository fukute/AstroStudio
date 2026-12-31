#if os(macOS)
import AppKit
#endif
import SwiftUI

// Panels of the image workspace: the slide-out function panel (lists and settings), the history
// with masks and layers, export and library sheets.

// MARK: - function panel (slides out next to the icon rail)

struct FunctionPanel: View {
    @EnvironmentObject var ws: WorkspaceModel

    var body: some View {
        VStack(spacing: 0) {
            if let d = ws.active {
                ProcessEditorPanel(descriptor: d)
            } else if let p = ws.panel {
                header(title(p), icon: icon(p))
                Divider()
                ScrollView {
                    VStack(alignment: .leading, spacing: 6) {
                        switch p {
                        case .effects: EffectsList()
                        case .library: LibraryList(library: ws.library)
                        case .masks: MaskList()
                        case .layers: LayerList()
                        case .category(let c): CategoryList(category: c)
                        }
                    }
                    .padding(10)
                }
            }
        }
        .background(Color.astroWindowBackground)
    }

    private func header(_ text: String, icon: String) -> some View {
        HStack(spacing: 8) {
            Image(systemName: icon).font(.title3).foregroundStyle(Color.accentColor)
            Text(text).font(.title3.bold())
            Spacer()
            Button { ws.panel = nil } label: { Image(systemName: "xmark.circle.fill").foregroundStyle(.secondary) }
                .buttonStyle(.plain)
                .help(L("閉じる"))
        }
        .padding(.horizontal, 12)
        .padding(.vertical, 10)
    }

    private func title(_ p: RailPanel) -> String {
        switch p {
        case .effects: return L("効果")
        case .library: return L("ライブラリ")
        case .masks: return L("マスク")
        case .layers: return L("レイヤー")
        case .category(let c): return categoryName(c)
        }
    }

    private func icon(_ p: RailPanel) -> String {
        switch p {
        case .effects: return "sparkles"
        case .library: return "books.vertical"
        case .masks: return "theatermasks"
        case .layers: return componentIcon(HistoryItem.layerID)
        case .category(let c): return categoryIcon(c)
        }
    }
}

/// where new processes go (shown above the lists)
private struct TargetBanner: View {
    @EnvironmentObject var ws: WorkspaceModel

    var body: some View {
        if let m = ws.targetMask {
            let tint = stepColor(m.isLayer ? HistoryItem.layerID : "mask.shape")
            HStack(spacing: 6) {
                Image(systemName: m.isLayer ? componentIcon(HistoryItem.layerID) : "theatermasks.fill").foregroundStyle(tint)
                Text(m.isLayer ? L("レイヤー「%@」の画像に追加します", m.title) : L("マスク「%@」の中に追加します", m.title))
                    .font(.caption)
                Spacer()
                Button(L("画像全体に")) { ws.setTarget(nil) }
                    .font(.caption)
                    .help(m.isLayer ? L("レイヤーではなく、重ねたあとの画像全体に処理を追加します")
                                    : L("マスクを使わずに、画像全体に処理を追加します"))
            }
            .padding(8)
            .background(RoundedRectangle(cornerRadius: 6).fill(tint.opacity(0.12)))
        }
    }
}

private struct CategoryList: View {
    @EnvironmentObject var ws: WorkspaceModel
    let category: String

    var body: some View {
        TargetBanner()
        if let g = WorkspaceCatalog.processGroups.first(where: { $0.category == category }) {
            ForEach(g.items) { d in
                Button { ws.select(d) } label: {
                    HStack(alignment: .top, spacing: 10) {
                        Image(systemName: componentIcon(d.id))
                            .font(.system(size: 18))
                            .foregroundStyle(stepColor(d.id))
                            .frame(width: 26)
                        VStack(alignment: .leading, spacing: 2) {
                            Text(d.name).font(.body.weight(.semibold))
                            Text(d.description).font(.caption).foregroundStyle(.secondary).lineLimit(2)
                        }
                        Spacer(minLength: 0)
                    }
                    .padding(8)
                    .background(RoundedRectangle(cornerRadius: 7).fill(Color.astroControlBackground))
                    .overlay(RoundedRectangle(cornerRadius: 7).stroke(stepColor(d.id).opacity(0.35), lineWidth: 1))
                    .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .disabled(!ws.hasImage || ws.busy)
            }
        }
    }
}

private struct MaskList: View {
    @EnvironmentObject var ws: WorkspaceModel

    var body: some View {
        if let t = ws.targetMask, t.isLayer {
            let tint = stepColor(HistoryItem.layerID)
            VStack(alignment: .leading, spacing: 4) {
                HStack(spacing: 6) {
                    Image(systemName: componentIcon(HistoryItem.layerID)).foregroundStyle(tint)
                    Text(L("レイヤー「%@」のレイヤーマスクを作ります", t.title)).font(.caption.weight(.semibold))
                    Spacer()
                    Button(L("画像全体のマスクに")) { ws.setTarget(nil) }
                        .font(.caption)
                        .help(L("レイヤーではなく、重ねたあとの画像全体の処理に使うマスクを追加します"))
                }
                Text(L("ここで選ぶマスクは、このレイヤーを重ねる範囲になります")
                     + (t.layerMask != nil ? L("（いまのレイヤーマスクは、設定すると置き換わります。描き直すには下の「編集」）。") : L("。")))
                    .font(.caption2).foregroundStyle(.secondary)
                    .fixedSize(horizontal: false, vertical: true)
            }
            .padding(8)
            .background(RoundedRectangle(cornerRadius: 6).fill(tint.opacity(0.12)))
        } else {
            Text(L("マスクを追加すると、そのあとに選んだ処理はマスクの部分だけに適用されます。マスクを削除すると、その中の処理も削除されます。"))
                .font(.caption).foregroundStyle(.secondary)
                .fixedSize(horizontal: false, vertical: true)
        }
        ForEach(MaskKind.all) { k in
            Button { ws.selectMask(k) } label: {
                HStack(spacing: 10) {
                    Image(systemName: k.icon).font(.system(size: 18)).foregroundStyle(stepColor("mask.shape")).frame(width: 26)
                    VStack(alignment: .leading, spacing: 2) {
                        Text(k.name).font(.body.weight(.semibold))
                        Text(k.help).font(.caption).foregroundStyle(.secondary)
                    }
                    Spacer(minLength: 0)
                }
                .padding(8)
                .background(RoundedRectangle(cornerRadius: 7).fill(Color.astroControlBackground))
                .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .disabled(!ws.hasImage || ws.busy)
        }
        let masks = ws.items.filter(\.isMask)
        if !masks.isEmpty {
            Divider().padding(.vertical, 4)
            Text(L("処理を追加するマスク")).font(.headline)
            ForEach(masks) { m in
                HStack {
                    Image(systemName: m.id == ws.targetMaskID ? "largecircle.fill.circle" : "circle")
                        .foregroundStyle(stepColor("mask.shape"))
                    Text(m.title)
                    Text(L("（処理 %@ 件）", m.children.count)).font(.caption).foregroundStyle(.secondary)
                    Spacer()
                    Button(L("形を編集")) { ws.edit(m.id) }.font(.caption)
                }
                .contentShape(Rectangle())
                .onTapGesture { ws.setTarget(m.id == ws.targetMaskID ? nil : m.id) }
            }
        }
        let layers = ws.items.filter(\.isLayer)
        if !layers.isEmpty {
            Divider().padding(.vertical, 4)
            Text(L("レイヤーマスク（レイヤーを重ねる範囲）")).font(.headline)
            ForEach(layers) { l in
                HStack(spacing: 6) {
                    Image(systemName: l.layerMask.map { MaskKind.icon(for: $0.componentId, params: $0.params) } ?? "theatermasks")
                        .foregroundStyle(l.layerMask == nil ? Color.secondary : stepColor("mask.shape"))
                        .frame(width: 18)
                    Text(l.title).lineLimit(1)
                    Text(l.layerMaskName.map { L("：") + $0 + (l.layerMaskOn ? "" : L("（オフ）")) } ?? L("：なし"))
                        .font(.caption).foregroundStyle(.secondary).lineLimit(1)
                    Spacer()
                    if l.layerMask != nil {
                        Button(L("編集")) { ws.editLayerMask(l.id) }.font(.caption).disabled(ws.busy)
                    }
                    LayerMaskMenu(layer: l)
                }
                .contentShape(Rectangle())
                .onTapGesture(count: 2) { if l.layerMask != nil { ws.editLayerMask(l.id) } }
            }
        }
    }
}

/// レイヤー: a copy of the image or another image file, with its own processes, blended onto the
/// image below it (比較（明）・比較（暗）・スクリーン …); the eye shows / hides it
private struct LayerList: View {
    @EnvironmentObject var ws: WorkspaceModel

    var body: some View {
        Text(L("レイヤーは、その下の画像に重ねるもう1枚の画像です。レイヤーに入れた処理はレイヤーの画像だけにかかり、")
             + L("描画モード（比較（明）・比較（暗）・スクリーン …）と不透明度で下の画像に重なります。目のアイコンで表示／非表示を切り替えられます。"))
            .font(.caption).foregroundStyle(.secondary)
            .fixedSize(horizontal: false, vertical: true)
        button("square.on.square", L("今の画像を複製してレイヤーに"),
               L("複製に処理をかけて元の画像と重ねます（例：星を強調して比較（明）、ぼかしてソフトライト）")) {
            ws.newLayer(path: nil)
        }
        button("photo.on.rectangle.angled", L("画像ファイルを重ねる…"),
               L("別の画像（FITS・TIFF・RAW …）を比較（明）・比較（暗）などで重ねます（流星・星景の合成など）")) {
            ws.chooseLayerFile()
        }
        let layers = ws.items.filter(\.isLayer)
        if !layers.isEmpty {
            Divider().padding(.vertical, 4)
            Text(L("レイヤー（下にあるものほど上に重なります）")).font(.headline)
            ForEach(layers) { l in
                HStack(spacing: 6) {
                    Button { ws.toggle(l.id) } label: { Image(systemName: l.enabled ? "eye" : "eye.slash") }
                        .buttonStyle(.borderless)
                        .help(l.enabled ? L("非表示にする") : L("表示する"))
                        .disabled(ws.busy)
                    Image(systemName: l.id == ws.targetMaskID ? "largecircle.fill.circle" : "circle")
                        .foregroundStyle(stepColor(HistoryItem.layerID))
                        .help(L("ここに処理を追加する"))
                    VStack(alignment: .leading, spacing: 1) {
                        Text(l.title).lineLimit(1)
                        Text(LayerText.summary(l)).font(.caption2).foregroundStyle(.secondary).lineLimit(1)
                    }
                    Spacer()
                    LayerMaskMenu(layer: l)
                    Button(L("設定")) { ws.edit(l.id) }.font(.caption).disabled(ws.busy)
                }
                .opacity(l.enabled ? 1 : 0.55)
                .contentShape(Rectangle())
                .onTapGesture { ws.setTarget(l.id == ws.targetMaskID ? nil : l.id) }
            }
        }
    }

    private func button(_ icon: String, _ title: String, _ help: String, _ action: @escaping () -> Void) -> some View {
        Button(action: action) {
            HStack(spacing: 10) {
                Image(systemName: icon).font(.system(size: 18)).foregroundStyle(stepColor(HistoryItem.layerID)).frame(width: 26)
                VStack(alignment: .leading, spacing: 2) {
                    Text(title).font(.body.weight(.semibold))
                    Text(help).font(.caption).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
                }
                Spacer(minLength: 0)
            }
            .padding(8)
            .background(RoundedRectangle(cornerRadius: 7).fill(Color.astroControlBackground))
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .disabled(!ws.hasImage || ws.busy)
    }
}

/// texts about a layer (history, layer list)
enum LayerText {
    static func modeName(_ mode: String) -> String {
        ComponentCatalog.layer.params.first { $0.key == "mode" }?.options.first { $0.value == mode }?.label ?? mode
    }

    /// "比較（明） · 100% · IMG_0012.NEF · 処理 2 件"
    static func summary(_ l: HistoryItem) -> String {
        var parts = [modeName(l.params["mode"] ?? "normal"), "\(Int((WorkspaceModel.layerOpacity(l.params) * 100).rounded()))%"]
        parts.append(l.isFileLayer ? ((l.params["path"] ?? "") as NSString).lastPathComponent : L("複製"))
        parts.append(l.children.isEmpty ? L("処理なし") : L("処理 %@ 件", l.children.count))
        if let m = l.layerMaskName { parts.append(L("マスク: ") + m + (l.layerMaskOn ? "" : L("（オフ）"))) }
        if !l.enabled { parts.append(L("非表示")) }
        return parts.joined(separator: " · ")
    }
}

/// the mask of a layer: add (choose the kind), edit, switch off, delete
struct LayerMaskMenu: View {
    @EnvironmentObject var ws: WorkspaceModel
    let layer: HistoryItem

    var body: some View {
        Menu {
            if layer.layerMask != nil {
                Button(L("レイヤーマスクを編集…")) { ws.editLayerMask(layer.id) }
                Button(layer.layerMaskOn ? L("レイヤーマスクをオフにする") : L("レイヤーマスクをオンにする")) {
                    ws.setLayerMaskOn(layer.id, !layer.layerMaskOn)
                }
                Menu(L("別の種類のマスクにする")) { kinds }
                Divider()
                Button(L("レイヤーマスクを削除"), role: .destructive) { ws.setLayerMaskOn(layer.id, nil) }
            } else {
                Section(L("レイヤーマスクを追加（重ねる範囲）")) { kinds }
            }
        } label: {
            Image(systemName: layer.layerMask == nil ? "theatermasks" : (layer.layerMaskOn ? "theatermasks.fill" : "theatermasks"))
                .foregroundStyle(layer.layerMask == nil ? Color.secondary : stepColor("mask.shape"))
        }
        .borderlessMenuStyle()
        .menuIndicator(.hidden)
        .fixedSize()
        .disabled(ws.busy)
        .help(layer.layerMask == nil ? L("レイヤーマスクを追加（重ねる範囲を限定）")
                                     : L("レイヤーマスク: ") + (layer.layerMaskName ?? "") + (layer.layerMaskOn ? "" : L("（オフ）")))
    }

    @ViewBuilder private var kinds: some View {
        ForEach(MaskKind.all) { k in
            Button { ws.editLayerMask(layer.id, kind: k) } label: { Label(k.name, systemImage: k.icon) }
        }
    }
}

/// in the layer settings: its mask
struct LayerMaskBox: View {
    @EnvironmentObject var ws: WorkspaceModel
    let layerID: UUID

    var body: some View {
        if let l = ws.items.find(layerID) {
            GroupBox {
                VStack(alignment: .leading, spacing: 6) {
                    if let name = l.layerMaskName {
                        HStack {
                            Image(systemName: "theatermasks.fill").foregroundStyle(stepColor("mask.shape"))
                            Text(name + (l.layerMaskOn ? "" : L("（オフ）")))
                            Spacer()
                            LayerMaskMenu(layer: l)
                        }
                        Text(L("レイヤーはマスクの部分（赤）にだけ重なります。編集すると、いま変えた設定は先に適用されます。"))
                            .font(.caption2).foregroundStyle(.secondary)
                            .fixedSize(horizontal: false, vertical: true)
                    } else {
                        HStack {
                            Text(L("マスクなし（画像全体に重ねる）")).foregroundStyle(.secondary)
                            Spacer()
                            LayerMaskMenu(layer: l)
                        }
                        Text(L("空だけ・地上だけ・星だけに重ねるには、レイヤーマスクを追加します（グラデーション・ブラシ・星マスク …）。"))
                            .font(.caption2).foregroundStyle(.secondary)
                            .fixedSize(horizontal: false, vertical: true)
                    }
                }
            } label: {
                Text(L("レイヤーマスク")).font(.caption.weight(.semibold))
            }
        }
    }
}

private struct EffectsList: View {
    @EnvironmentObject var ws: WorkspaceModel
    private let columns = [GridItem(.flexible(), spacing: 8), GridItem(.flexible(), spacing: 8)]

    var body: some View {
        TargetBanner()
        Text(L("効果は個別の処理として履歴に追加されるので、あとから1つずつ再調整・削除できます。"))
            .font(.caption).foregroundStyle(.secondary)
            .fixedSize(horizontal: false, vertical: true)
        LazyVGrid(columns: columns, spacing: 8) {
            ForEach(EffectPresets.all) { set in
                Button { ws.applySet(set) } label: {
                    VStack(spacing: 4) {
                        Image(systemName: set.icon).font(.system(size: 22)).foregroundStyle(.orange)
                        Text(set.name).font(.callout.weight(.semibold)).lineLimit(1)
                        Text(set.note).font(.caption2).foregroundStyle(.secondary).lineLimit(2)
                            .multilineTextAlignment(.center)
                    }
                    .frame(maxWidth: .infinity, minHeight: 86)
                    .padding(6)
                    .background(RoundedRectangle(cornerRadius: 8).fill(Color.astroControlBackground))
                    .overlay(RoundedRectangle(cornerRadius: 8).stroke(Color.orange.opacity(0.35), lineWidth: 1))
                    .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .help(set.items.map(\.title).joined(separator: " → "))
                .disabled(!ws.hasImage)
            }
        }
    }
}

private struct LibraryList: View {
    @EnvironmentObject var ws: WorkspaceModel
    @ObservedObject var library: ProcessLibrary
    @State private var renaming: ProcessSet?
    @State private var newName = ""

    var body: some View {
        VStack(alignment: .leading, spacing: 6) {
            TargetBanner()
            HStack {
                Button { ws.showSaveSet = true } label: { Label(L("現在の処理を保存…"), systemImage: "plus") }
                    .disabled(ws.items.isEmpty)
                Spacer()
                Button(L("読み込み…")) { ws.importSet() }
            }
            if library.sets.isEmpty {
                Text(L("「現在の処理を保存」で、調整に使った処理（マスクを含む）に名前をつけて保存できます。保存したセットはどの画像にも適用できます。"))
                    .font(.caption).foregroundStyle(.secondary)
                    .fixedSize(horizontal: false, vertical: true)
                    .padding(.top, 6)
            }
            ForEach(library.sets) { set in
                HStack(alignment: .top, spacing: 10) {
                    Image(systemName: "books.vertical").foregroundStyle(.brown).frame(width: 22)
                    VStack(alignment: .leading, spacing: 2) {
                        Text(set.name).font(.body.weight(.semibold))
                        Text(set.items.map(\.title).joined(separator: " → ")).font(.caption).foregroundStyle(.secondary)
                            .lineLimit(2)
                        if !set.note.isEmpty { Text(set.note).font(.caption2).foregroundStyle(.secondary) }
                    }
                    Spacer(minLength: 0)
                    Button(L("適用")) { ws.applySet(set) }
                        .disabled(!ws.hasImage)
                }
                .padding(8)
                .background(RoundedRectangle(cornerRadius: 7).fill(Color.astroControlBackground))
                .contextMenu {
                    Button(L("適用")) { ws.applySet(set) }
                    Button(L("名前を変更…")) { newName = set.name; renaming = set }
                    Button(L("ファイルに書き出す…")) { ws.exportSet(set) }
                    Divider()
                    Button(L("削除"), role: .destructive) { try? library.delete(set.id) }
                }
            }
        }
        .sheet(item: $renaming) { set in
            VStack(alignment: .leading, spacing: 12) {
                Text(L("名前を変更")).font(.headline)
                TextField(L("名前"), text: $newName).frame(width: 280)
                HStack {
                    Spacer()
                    Button(L("キャンセル")) { renaming = nil }.keyboardShortcut(.cancelAction)
                    Button(L("変更")) {
                        try? library.rename(set.id, to: newName.trimmingCharacters(in: .whitespaces))
                        renaming = nil
                    }
                    .keyboardShortcut(.defaultAction)
                    .disabled(newName.trimmingCharacters(in: .whitespaces).isEmpty)
                }
            }
            .padding(18)
        }
    }
}

// MARK: - settings of the active process

private struct ProcessEditorPanel: View {
    @EnvironmentObject var ws: WorkspaceModel
    let descriptor: ComponentDescriptor

    var body: some View {
        VStack(spacing: 0) {
            HStack(spacing: 8) {
                Button { ws.cancel() } label: { Image(systemName: "chevron.left") }
                    .buttonStyle(.borderless)
                    .help(L("キャンセルして一覧へ戻る"))
                Image(systemName: componentIcon(descriptor.id))
                    .font(.title3)
                    .foregroundStyle(stepColor(descriptor.id))
                Text(title).font(.title3.bold()).lineLimit(1)
                Spacer()
            }
            .padding(.horizontal, 12)
            .padding(.vertical, 10)
            Divider()
            ScrollView {
                VStack(alignment: .leading, spacing: 12) {
                    if ws.isEditing {
                        Label(ws.isLayerProcess ? L("レイヤーの設定を変更しています。「変更を適用」で重ね方と後に続く処理を再計算します")
                                                : L("履歴の処理を再調整しています。「変更を適用」で後に続く処理も再計算します"),
                              systemImage: "pencil.circle")
                            .font(.caption)
                            .foregroundStyle(stepColor(descriptor.id))
                            .fixedSize(horizontal: false, vertical: true)
                    } else if !ws.isMaskProcess && !ws.isGeometryProcess && !ws.isLayerProcess {
                        TargetBanner()
                    }
                    Text(descriptor.description).font(.caption).foregroundStyle(.secondary)
                        .fixedSize(horizontal: false, vertical: true)
                    if ws.hasMask && !ws.isMaskProcess && !ws.isGeometryProcess {
                        Label(L("マスクの部分だけに適用されます（赤い部分）"), systemImage: "theatermasks")
                            .font(.caption).foregroundStyle(.red)
                    }
                    if let l = ws.baseLayer, ws.isEditing, !ws.isLayerProcess, !ws.isMaskProcess, !ws.isGeometryProcess {
                        Label(L("レイヤー「%@」の画像に適用されます（表示はレイヤーを重ねた結果）", l.title),
                              systemImage: componentIcon(HistoryItem.layerID))
                            .font(.caption).foregroundStyle(stepColor(HistoryItem.layerID))
                            .fixedSize(horizontal: false, vertical: true)
                    }
                    if ws.isLayerProcess {
                        Text(L("比べる表示の「前」はレイヤーを重ねる前の画像、「後」は重ねた結果です。"))
                            .font(.caption2).foregroundStyle(.secondary)
                            .fixedSize(horizontal: false, vertical: true)
                        if ws.isEditing, let id = ws.editingID { LayerMaskBox(layerID: id) }
                    }
                    if ws.isLayerMaskEditing, let l = ws.editingLayerMaskID.flatMap({ ws.items.find($0) }) {
                        Label(L("レイヤー「%@」を重ねる範囲です（赤い部分にだけ重なります）。星マスク・明るさの範囲は、レイヤーの元の画像（レイヤーの中の処理の前）から作ります。", l.title),
                              systemImage: "theatermasks")
                            .font(.caption).foregroundStyle(stepColor(HistoryItem.layerID))
                            .fixedSize(horizontal: false, vertical: true)
                    }
                    switch descriptor.id {
                    case "mask.shape": MaskShapeEditor(descriptor: descriptor)
                    case "geometry.crop": CropEditor(descriptor: descriptor)
                    case "repair.heal": HealEditor(descriptor: descriptor)
                    case "repair.pixelmap":
                        PixelMapExtras()
                        GenericEditor(descriptor: descriptor)
                    default: GenericEditor(descriptor: descriptor)
                    }
                }
                .padding(12)
            }
            Divider()
            HStack {
                Button(L("キャンセル")) { ws.cancel() }
                    .keyboardShortcut(.cancelAction)
                Spacer()
                Button(L("初期値")) { ws.descriptorIsCrop ? ws.resetCrop() : ws.resetParams() }
                Button(applyTitle) { ws.apply() }
                    .keyboardShortcut(.defaultAction)
                    .disabled(ws.busy)
            }
            .padding(10)
        }
    }

    private var title: String {
        if ws.isLayerMaskEditing { return L("レイヤーマスク：") + MaskKind.name(for: descriptor.id, params: ws.params) }
        if descriptor.id == "mask.shape" || descriptor.id == "mask.create" {
            return ws.isEditing ? L("マスクを編集") : L("マスクを追加：") + MaskKind.name(for: descriptor.id, params: ws.params)
        }
        if ws.isLayerProcess { return ws.isEditing ? L("レイヤーの設定") : L("レイヤーを追加") }
        return descriptor.name
    }

    private var applyTitle: String {
        if ws.isLayerMaskEditing { return L("レイヤーマスクを設定") }
        if ws.isEditing { return L("変更を適用") }
        if ws.isMaskProcess { return L("マスクを追加") }
        if ws.isLayerProcess { return L("レイヤーを追加") }
        if ws.isGeometryProcess { return L("切り抜く") }
        return L("適用")
    }
}

extension WorkspaceModel {
    var descriptorIsCrop: Bool { active?.id == "geometry.crop" }
}

private struct GenericEditor: View {
    @EnvironmentObject var ws: WorkspaceModel
    let descriptor: ComponentDescriptor

    var body: some View {
        switch descriptor.id {
        case "tone.curves":
            CurveEditorView(params: ws.access, histogram: ws.histogram)
        case "tone.levels":
            LevelsEditorView(params: ws.access, histogram: ws.histogram, curves: ws.curves, input: ws.previewImage)
        default:
            if !ws.curves.isEmpty {
                TransferCurveView(curves: ws.curves, histogram: ws.histogram).frame(height: 170)
            }
        }
        if descriptor.params.contains(where: { $0.key == "point" }) {
            Label(L("画像をクリックすると、その場所の明るさを指定できます"), systemImage: "hand.tap")
                .font(.caption).foregroundStyle(.secondary)
        }
        let specs = descriptor.params.filter { $0.type != .curve && visible($0) }
        if descriptor.id != "tone.levels" && !specs.isEmpty {
            SettingsForm {
                ForEach(specs) { spec in
                    if spec.key == "snapshot" {
                        SnapshotPicker(value: ws.binding(spec.key), names: ws.snapshotNames)
                    } else {
                        ParamEditor(spec: spec, value: ws.binding(spec.key), componentId: descriptor.id)
                        if spec.key.hasPrefix("expr"), let err = ComponentCatalog.checkExpression(ws.value(spec.key)) {
                            Text(err).font(.caption).foregroundStyle(.orange)
                        }
                    }
                }
            }
        } else if specs.isEmpty && descriptor.id != "tone.curves" {
            Text(L("設定項目はありません")).foregroundStyle(.secondary)
        }
        if descriptor.id == "math.pixel" { PixelMathHelp() }
    }

    private func isOn(_ key: String) -> Bool { ws.value(key) == "1" || ws.value(key) == "true" }

    /// blend / pixel math: show only the settings that matter for the current choice
    private func visible(_ s: ParamSpecInfo) -> Bool {
        guard descriptor.id == "blend.image" || descriptor.id == "math.pixel" || descriptor.id == HistoryItem.layerID else {
            return true
        }
        switch s.key {
        case "snapshot": return ws.value("source") == "snapshot"
        case "path": return ws.value("source") == "file"
        case "exprR", "exprG", "exprB": return isOn("separate")
        case "expr": return !isOn("separate")
        default: return true
        }
    }
}

/// choice of a snapshot of the history (イメージブレンド / ピクセル演算)
struct SnapshotPicker: View {
    @Binding var value: String
    let names: [String]

    var body: some View {
        if names.isEmpty {
            LabeledContent(L("スナップショット")) {
                Text(L("履歴にスナップショットがありません（「演算・ブレンド」→「スナップショット」で追加）"))
                    .font(.caption).foregroundStyle(.orange)
                    .fixedSize(horizontal: false, vertical: true)
            }
        } else {
            MenuPicker(title: L("スナップショット"), selection: $value) {
                ForEach(names, id: \.self) { Text(L("「%@」", $0)).tag($0) }
                if !names.contains(value) { Text(value.isEmpty ? L("（未選択）") : L("「%@」（見つかりません）", value)).tag(value) }
            }
        }
    }
}

private struct PixelMathHelp: View {
    var body: some View {
        DisclosureGroup(L("式の書き方")) {
            VStack(alignment: .leading, spacing: 4) {
                Text(L("t：計算中の色の値、r g b：画素の色、l：輝度、s：もう1枚の画像（sr sg sb sl）"))
                Text(L("x y：位置（0〜1）、w h：画像の大きさ、med mad mean：画像の中央値・MAD・平均"))
                Text(L("+ - * / ^、比較 < > <= >= == !=、&& || !、条件 a ? b : c"))
                Text(L("abs sqrt exp ln log10 sin cos pow min max clamp floor round mix(a,b,t) iif(条件,a,b) mtf(m,t) smoothstep(e0,e1,t)"))
                Divider()
                Text(L("例：t*1.2 ／ max(t, s) ／ iif(l > 0.7, s, t) ／ mtf(0.15, t) ／ mix(t, s, 0.5) ／ t - med + 0.1"))
            }
            .font(.caption)
            .foregroundStyle(.secondary)
            .textSelection(.enabled)
        }
    }
}

// MARK: - smart repair

private struct HealEditor: View {
    @EnvironmentObject var ws: WorkspaceModel
    let descriptor: ComponentDescriptor

    private func spec(_ key: String) -> ParamSpecInfo? { descriptor.params.first { $0.key == key } }

    @ViewBuilder
    private func editor(_ key: String) -> some View {
        if let s = spec(key) { ParamEditor(spec: s, value: ws.binding(key), componentId: descriptor.id) }
    }

    var body: some View {
        Picker(L("マウス"), selection: $ws.maskOperation) {
            Text(L("塗る")).tag(MaskOperation.paint)
            Text(L("消す")).tag(MaskOperation.erase)
        }
        .pickerStyle(.segmented)
        Label(L("直したい部分（人工衛星の軌跡・ゴミ・ホットピクセルなど）を画像の上でなぞります（⌥ で消す）。拡大すると細かく塗れます"),
              systemImage: "bandage")
            .font(.caption).foregroundStyle(.secondary)
            .fixedSize(horizontal: false, vertical: true)
        Toggle(isOn: $ws.showRepairStrokes) {
            Label(L("補修した場所（なぞった軌跡）を表示"), systemImage: ws.showRepairStrokes ? "eye" : "eye.slash")
        }
        .help(L("オフにすると赤い軌跡を隠して、補修の仕上がりだけを確認できます（なぞっている間の線は表示されます）"))
        SettingsForm {
            Section(L("ブラシ")) {
                editor("brushSize")
                editor("brushFeather")
                HStack {
                    Button(L("最後の描画を取り消す")) { ws.undoLastStroke() }
                    Button(L("すべて消す")) { ws.setValue("strokes", "") }
                }
                .disabled(ws.value("strokes").isEmpty)
            }
            Section(L("仕上がり")) {
                editor("noise")
            }
        }
        if ws.targetMask?.isMask == true && ws.value("strokes").isEmpty {
            Text(L("塗らずに適用すると、マスク「%@」の部分を補修します", ws.targetMask?.title ?? ""))
                .font(.caption).foregroundStyle(.secondary)
        }
    }
}

// MARK: - pixel mapping

private struct PixelMapExtras: View {
    @EnvironmentObject var ws: WorkspaceModel

    private var pointCount: Int { ws.value("points").split(separator: ";").filter { !$0.isEmpty }.count }

    var body: some View {
        Label(L("画像をクリックすると、その画素を欠陥画素として追加します（拡大すると正確に指定できます）"), systemImage: "hand.tap")
            .font(.caption).foregroundStyle(.secondary)
            .fixedSize(horizontal: false, vertical: true)
        HStack {
            Text(L("クリックで追加した画素: %@ 個", pointCount)).font(.caption)
            Spacer()
            Button(L("最後の点を取り消す")) {
                var list = ws.value("points").split(separator: ";").map(String.init)
                if !list.isEmpty { list.removeLast() }
                ws.setValue("points", list.joined(separator: ";"))
            }
            .disabled(pointCount == 0)
            Button(L("点をすべて消す")) { ws.setValue("points", "") }
                .disabled(pointCount == 0)
        }
        .font(.caption)
        Button { ws.savePixelMap() } label: { Label(L("マップをファイルに保存…"), systemImage: "square.and.arrow.down") }
            .help(L("ダーク・フラットから見つけた欠陥とクリックした画素をテキストファイルに保存します。次からは「マップファイル」で読み込めます"))
    }
}

/// picture of the result of the crop / rotation (the frame is drawn over the original)
struct ResultThumbnail: View {
    let image: CGImage?
    var title = L("仕上がりのプレビュー")
    var height: CGFloat = 210
    /// why there is no picture (said instead of waiting for it)
    var problem = ""

    var body: some View {
        VStack(alignment: .leading, spacing: 4) {
            Text(title).font(.caption.bold()).foregroundStyle(.secondary)
            ZStack {
                RoundedRectangle(cornerRadius: 6).fill(Color.black.opacity(0.85))
                if let image {
                    Image(decorative: image, scale: 1)
                        .resizable()
                        .interpolation(.high)
                        .aspectRatio(contentMode: .fit)
                        .padding(4)
                } else if !problem.isEmpty {
                    Text(problem).font(.caption).foregroundStyle(.white).multilineTextAlignment(.center).padding(8)
                } else {
                    ProgressView().controlSize(.small)
                }
            }
            .frame(height: height)
        }
    }
}

// MARK: - mask editor

private struct MaskShapeEditor: View {
    @EnvironmentObject var ws: WorkspaceModel
    let descriptor: ComponentDescriptor

    private var shape: String { ws.value("shape") }
    private func spec(_ key: String) -> ParamSpecInfo? { descriptor.params.first { $0.key == key } }

    @ViewBuilder
    private func editor(_ key: String) -> some View {
        if let s = spec(key) { ParamEditor(spec: s, value: ws.binding(key), componentId: descriptor.id) }
    }

    var body: some View {
        Picker(L("形"), selection: Binding(get: { shape }, set: { v in
            ws.setValue("shape", v)
            ws.maskOperation = v == "brush" ? .paint : .shape
        })) {
            Text(L("楕円")).tag("ellipse")
            Text(L("矩形")).tag("rect")
            Text(L("線形")).tag("linear")
            Text(L("ブラシ")).tag("brush")
        }
        .pickerStyle(.segmented)
        if shape == "brush" {
            Picker(L("マウス"), selection: $ws.maskOperation) {
                Text(L("塗る")).tag(MaskOperation.paint)
                Text(L("消す")).tag(MaskOperation.erase)
            }
            .pickerStyle(.segmented)
        } else {
            Picker(L("マウス"), selection: $ws.maskOperation) {
                ForEach(MaskOperation.allCases) { Text($0.label).tag($0) }
            }
            .pickerStyle(.segmented)
        }
        Label(instructions, systemImage: "cursorarrow.motionlines")
            .font(.caption).foregroundStyle(.secondary)
            .fixedSize(horizontal: false, vertical: true)
        SettingsForm {
            if shape == "ellipse" || shape == "rect" {
                Section(L("形")) {
                    editor("feather")
                    editor("angle")
                    MaskTiltRows(host: ws, imageSize: ws.baseSize)
                }
            } else if shape == "linear" {
                Section(L("形")) { MaskTiltRows(host: ws, imageSize: ws.baseSize) }
            }
            if shape == "brush" || ws.maskOperation != .shape {
                Section(L("ブラシ")) {
                    editor("brushSize")
                    editor("brushFeather")
                    editor("brushFlow")
                    HStack {
                        Button(L("最後の描画を取り消す")) { ws.undoLastStroke() }
                        Button(L("描画をすべて消す")) { ws.setValue("strokes", "") }
                    }
                    .disabled(ws.value("strokes").isEmpty)
                }
            }
            Section(L("効き方")) {
                editor("invert")
                editor("amount")
            }
            Section(L("数値で指定")) {
                if shape == "linear" {
                    editor("x1"); editor("y1"); editor("x2"); editor("y2")
                } else if shape != "brush" {
                    editor("cx"); editor("cy"); editor("rx"); editor("ry")
                }
            }
        }
    }

    private var instructions: String {
        if shape == "brush" || ws.maskOperation != .shape {
            return L("画像の上をドラッグして塗ります（⌥ を押しながらで反対の操作）。大きさ・ぼかしは下で変えられます")
        }
        switch shape {
        case "linear": return L("● 始点（効果 100%）と ○ 終点（効果 0%）をドラッグ。中央の点で全体を移動します")
        case "rect": return L("中をドラッグで移動、四辺の点で大きさ（⇧ で正方形）、上の ○ で回転（⇧ で 15° 単位）")
        default: return L("中をドラッグで移動、四方の点で大きさ（⇧ で正円）、上の ○ で回転（⇧ で 15° 単位）")
        }
    }
}

// MARK: - crop editor

private struct CropEditor: View {
    @EnvironmentObject var ws: WorkspaceModel
    let descriptor: ComponentDescriptor

    /// angle within ±45° of the nearest quarter turn
    private var fineAngle: Double {
        let a = Double(ws.value("angle")) ?? 0
        return a - (a / 90).rounded() * 90
    }

    private func setFine(_ f: Double) {
        let a = Double(ws.value("angle")) ?? 0
        ws.setCropAngle((a / 90).rounded() * 90 + f)
    }

    var body: some View {
        ResultThumbnail(image: ws.resultThumbnail, problem: ws.resultProblem)
        Label(isMobilePlatform ? L("画像の上で枠をドラッグ：中で移動、角・辺で大きさ、角の外の曲がった矢印で回転")
              : L("画像の上で枠をドラッグ：中で移動、角・辺で大きさ、角の外の曲がった矢印か枠の外で回転（⇧ で 5° 単位）"), systemImage: "crop")
            .font(.caption).foregroundStyle(.secondary)
            .fixedSize(horizontal: false, vertical: true)
        SettingsForm {
            Section(L("範囲")) {
                MenuPicker(title: L("縦横比"), selection: Binding(get: { ws.value("aspect") }, set: { ws.setCropAspect($0) })) {
                    ForEach(descriptor.params.first(where: { $0.key == "aspect" })?.options ?? [], id: \.value) { o in
                        Text(o.label).tag(o.value)
                    }
                }
                Toggle(L("回転したとき画像の内側に収める"), isOn: Binding(get: { ws.cropInside }, set: { on in
                    ws.setValue("inside", on ? "1" : "0")
                    if on { ws.setCropRect(ws.cropRect) }
                }))
                let z = ws.cropOutputSize
                LabeledContent(L("切り抜き後の大きさ"), value: "\(Int(z.width)) × \(Int(z.height)) px")
            }
            Section(L("回転")) {
                VStack(alignment: .leading, spacing: 4) {
                    HStack {
                        Text(L("傾きの補正"))
                        Spacer()
                        Text(String(format: "%.2f°", fineAngle)).monospacedDigit()
                    }
                    GradientSlider(value: Binding(get: { fineAngle }, set: { setFine($0) }), range: -45...45,
                                   gradient: Gradient(colors: [Color(white: 0.6), Color(white: 0.9), Color(white: 0.6)]),
                                   defaultValue: 0)
                }
                HStack {
                    Button { ws.cropRotate90(clockwise: false) } label: { Label(L("左に 90°"), systemImage: "rotate.left") }
                    Button { ws.cropRotate90(clockwise: true) } label: { Label(L("右に 90°"), systemImage: "rotate.right") }
                }
                HStack {
                    Toggle(L("左右反転"), isOn: Binding(get: { ws.value("flipH") == "1" || ws.value("flipH") == "true" },
                                                 set: { ws.setValue("flipH", $0 ? "1" : "0") }))
                    Toggle(L("上下反転"), isOn: Binding(get: { ws.value("flipV") == "1" || ws.value("flipV") == "true" },
                                                 set: { ws.setValue("flipV", $0 ? "1" : "0") }))
                }
            }
        }
        Text(L("回転・反転の結果は「切り抜く」で画像に反映され、あとから履歴で再調整できます。"))
            .font(.caption).foregroundStyle(.secondary)
            .fixedSize(horizontal: false, vertical: true)
    }
}

// MARK: - history

/// The applied processes, masks and layers. Click to select (⌘ / ⇧ for several), double-click to
/// re-adjust, check box to switch off (a layer: the eye to hide it), drag the rows to change the
/// order (also into / out of masks and layers).
struct HistoryPanel: View {
    @EnvironmentObject var ws: WorkspaceModel
    @EnvironmentObject var model: StudioModel
    @State private var confirmDeleteAll = false
    @FocusState private var focused: Bool
    @State private var endHover = false

    private var flatIDs: [UUID] { ws.items.allIDs }

    var body: some View {
        VStack(alignment: .leading, spacing: 6) {
            HStack {
                Label(L("履歴"), systemImage: "clock.arrow.circlepath").font(.headline)
                Spacer()
                Menu {
                    Button(L("選択した処理をライブラリに保存…")) { ws.showSaveSet = true }.disabled(ws.items.isEmpty)
                    Button(L("有効な処理をシーケンスの最後に追加")) { model.appendSteps(ws.sequenceSteps) }
                        .disabled(ws.sequenceSteps.isEmpty)
                    Divider()
                    Button(L("すべて削除…"), role: .destructive) { confirmDeleteAll = true }.disabled(ws.items.isEmpty)
                } label: {
                    Image(systemName: "ellipsis.circle")
                }
                .borderlessMenuStyle()
                .fixedSize()
            }
            ScrollView {
                VStack(spacing: 1) {
                    if ws.hasImage {
                        HStack(spacing: 6) {
                            Image(systemName: "photo").foregroundStyle(stepColor("input.")).frame(width: 18)
                            Text(L("元の画像: ") + ws.documentTitle).lineLimit(1).foregroundStyle(.secondary)
                            Spacer()
                        }
                        .font(.callout)
                        .padding(.vertical, 4)
                        .padding(.horizontal, 6)
                    }
                    ForEach(ws.items) { item in
                        HistoryRow(item: item, parentID: nil, select: select)
                        if item.isLayer && (item.layerMask != nil || ws.editingLayerMaskID == item.id) {
                            LayerMaskRow(layer: item)
                        }
                        if item.isGroup {
                            ForEach(item.children) { c in
                                HistoryRow(item: c, parentID: item.id, select: select)
                            }
                            MaskDropZone(mask: item)
                        }
                    }
                    // drop here: to the end
                    Rectangle()
                        .fill(endHover ? Color.accentColor.opacity(0.25) : Color.clear)
                        .frame(height: 26)
                        .overlay(Text(ws.items.isEmpty ? L("適用した処理がここに並びます") : "").font(.caption).foregroundStyle(.secondary))
                        .textDropDestination { list, _ in
                            guard let s = list.first, let id = UUID(uuidString: s) else { return false }
                            ws.move(id, before: nil)
                            return true
                        } isTargeted: { endHover = $0 }
                }
                .padding(.vertical, 2)
            }
            .focusableOnMac()
            .focused($focused)
            .onDeleteKey { ws.delete(ws.selection) }
            .background(RoundedRectangle(cornerRadius: 6).fill(Color.astroTextBackground.opacity(0.5)))
            HStack(spacing: 8) {
                Button {
                    if let id = ws.selection.first, ws.selection.count == 1 { ws.edit(id) }
                } label: {
                    Label(L("再調整"), systemImage: "slider.horizontal.3")
                }
                .disabled(ws.selection.count != 1 || ws.busy)
                Button(role: .destructive) { ws.delete(ws.selection) } label: {
                    Label(ws.selection.count > 1 ? L("%@ 件を削除", ws.selection.count) : L("削除"), systemImage: "trash")
                }
                .disabled(ws.selection.isEmpty || ws.busy)
                .help(L("選んだ処理（マスク・レイヤーはその中の処理ごと）を削除します（delete キーでも削除できます）"))
                Spacer()
            }
            .labelStyle(.titleAndIcon)
            // (a small screen: the hint only while the history is empty, the room is for the list)
            if !isMobilePlatform || ws.items.isEmpty {
            Text(isMobilePlatform
                 ? L("ダブルタップで再調整、チェックで有効／無効、目のアイコンでレイヤーの表示／非表示、行をドラッグして順番を変更（マスク・レイヤーの中へも移動できます）。レイヤーマスクはレイヤーのすぐ下の行です。")
                 : L("ダブルクリックで再調整、チェックで有効／無効、目のアイコンでレイヤーの表示／非表示、行をドラッグして順番を変更（マスク・レイヤーの中へも移動できます）。レイヤーマスクはレイヤーのすぐ下の行です。"))
                .font(.caption2).foregroundStyle(.secondary)
                .fixedSize(horizontal: false, vertical: true)
            }
        }
        .padding(10)
        .confirmationDialog(L("履歴の処理をすべて削除して、開いたときの画像に戻しますか？"), isPresented: $confirmDeleteAll) {
            Button(L("すべて削除"), role: .destructive) { ws.deleteAll() }
        }
    }

    /// click selection (⌘: add / remove, ⇧: range)
    private func select(_ id: UUID) {
        focused = true
        let flags = PlatformModifiers.current
        if flags.contains(.command) {
            if ws.selection.contains(id) { ws.selection.remove(id) } else { ws.selection.insert(id) }
        } else if flags.contains(.shift), let anchor = ws.selection.first, let a = flatIDs.firstIndex(of: anchor),
                  let b = flatIDs.firstIndex(of: id) {
            ws.selection = Set(flatIDs[min(a, b)...max(a, b)])
        } else {
            ws.selection = [id]
        }
        // new processes go where the selection is: into a mask or layer, or onto the whole image
        if let item = ws.items.find(id) {
            if item.isGroup { ws.setTarget(id) } else { ws.setTarget(ws.items.parent(of: id)?.id) }
        }
    }
}

private struct HistoryRow: View {
    @EnvironmentObject var ws: WorkspaceModel
    let item: HistoryItem
    let parentID: UUID?
    let select: (UUID) -> Void
    @State private var dropHover = false

    var body: some View {
        let selected = ws.selection.contains(item.id)
        let isTarget = item.id == ws.targetMaskID
        let tint = stepColor(item.componentId)
        let parent = parentID.flatMap { ws.items.find($0) }
        let shown = item.enabled && (parent?.enabled ?? true)
        HStack(spacing: 6) {
            Image(systemName: "line.3.horizontal")
                .font(.caption)
                .foregroundStyle(.tertiary)
                .help(L("ドラッグして順番を変更"))
            if item.isLayer {
                Button { ws.toggle(item.id) } label: {
                    Image(systemName: item.enabled ? "eye" : "eye.slash").frame(width: 16)
                }
                .buttonStyle(.borderless)
                .help(item.enabled ? L("このレイヤーを非表示にする") : L("このレイヤーを表示する"))
            } else {
                Toggle("", isOn: Binding(get: { item.enabled }, set: { _ in ws.toggle(item.id) }))
                    .checkboxToggleStyle()
                    .labelsHidden()
                    .help(item.isMask ? L("このマスク（と中の処理）の有効／無効") : L("この処理の有効／無効"))
            }
            Image(systemName: item.isMask ? maskIcon : componentIcon(item.componentId))
                .foregroundStyle(tint)
                .frame(width: 18)
            VStack(alignment: .leading, spacing: 1) {
                Text(item.title).font(item.isGroup ? .callout.weight(.semibold) : .callout).lineLimit(1)
                if let note = summary {
                    Text(note).font(.caption2).foregroundStyle(.secondary).lineLimit(1)
                }
            }
            Spacer(minLength: 2)
            if item.failed {
                Image(systemName: "exclamationmark.triangle.fill").foregroundStyle(.orange)
                    .help(L("前回、この処理を適用できませんでした"))
            }
            if item.isLayer && item.layerMask == nil && ws.editingLayerMaskID != item.id {
                LayerMaskMenu(layer: item)  // add one (an existing mask has its own row below)
            }
            if item.isGroup {
                let what = item.isLayer ? L("レイヤー") : L("マスク")
                Button { ws.setTarget(isTarget ? nil : item.id) } label: {
                    Image(systemName: isTarget ? "plus.circle.fill" : "plus.circle")
                }
                .buttonStyle(.borderless)
                .foregroundStyle(tint)
                .help(isTarget ? L("この%@に処理を追加中（クリックで画像全体に戻す）", what) : L("この%@に処理を追加する", what))
            }
            if ws.editingID == item.id {
                Image(systemName: "pencil.circle.fill").foregroundStyle(tint)
            } else {
                Button { ws.edit(item.id) } label: {
                    Image(systemName: item.isMask ? "pencil.and.outline" : (item.isLayer ? "slider.horizontal.3" : "pencil"))
                }
                .buttonStyle(.borderless)
                .help(item.isMask ? L("マスクの形を編集") : (item.isLayer ? L("レイヤーの設定（描画モード・不透明度・画像）") : L("再調整")))
            }
            Button { ws.delete([item.id]) } label: { Image(systemName: "trash") }
                .buttonStyle(.borderless)
                .help(item.isMask ? L("マスクを削除（中の処理も削除されます）")
                                  : (item.isLayer ? L("レイヤーを削除（中の処理も削除されます）") : L("この処理を削除")))
        }
        .padding(.vertical, 3)
        .padding(.leading, parentID == nil ? 6 : 26)
        .padding(.trailing, 6)
        .background(
            RoundedRectangle(cornerRadius: 5)
                .fill(selected ? Color.accentColor.opacity(0.2) : (isTarget ? tint.opacity(0.1) : Color.clear))
        )
        .overlay(alignment: .top) {
            if dropHover { Capsule().fill(Color.accentColor).frame(height: 2) }
        }
        .overlay(alignment: .leading) {
            if parentID != nil {
                Rectangle().fill(stepColor(parent?.isLayer == true ? HistoryItem.layerID : "mask.shape").opacity(0.5))
                    .frame(width: 2).padding(.leading, 14)
            }
        }
        .opacity(shown ? 1 : 0.5)
        .contentShape(Rectangle())
        .onTapGesture(count: 2) { ws.edit(item.id) }
        .onTapGesture { select(item.id) }
        .textDraggable(item.id.uuidString)
        .textDropDestination { list, _ in
            guard let s = list.first, let id = UUID(uuidString: s) else { return false }
            ws.move(id, before: item.id)
            return true
        } isTargeted: { dropHover = $0 }
        .contextMenu {
            Button(item.isMask ? L("マスクの形を編集…") : (item.isLayer ? L("レイヤーの設定…") : L("再調整…"))) { ws.edit(item.id) }
            if item.isLayer {
                Button(item.enabled ? L("非表示にする") : L("表示する")) { ws.toggle(item.id) }
                if item.layerMask != nil {
                    Button(L("レイヤーマスクを編集…")) { ws.editLayerMask(item.id) }
                    Button(item.layerMaskOn ? L("レイヤーマスクをオフにする") : L("レイヤーマスクをオンにする")) {
                        ws.setLayerMaskOn(item.id, !item.layerMaskOn)
                    }
                    Button(L("レイヤーマスクを削除")) { ws.setLayerMaskOn(item.id, nil) }
                } else {
                    Menu(L("レイヤーマスクを追加")) {
                        ForEach(MaskKind.all) { k in Button(k.name) { ws.editLayerMask(item.id, kind: k) } }
                    }
                }
            } else {
                Button(item.enabled ? L("無効にする") : L("有効にする")) { ws.toggle(item.id) }
            }
            if item.isGroup {
                Button(isTarget ? L("画像全体に処理を追加する") : (item.isLayer ? L("このレイヤーに処理を追加する") : L("このマスクに処理を追加する"))) {
                    ws.setTarget(isTarget ? nil : item.id)
                }
            }
            Divider()
            Button(L("上へ移動")) { ws.nudge(item.id, by: -1) }
            Button(L("下へ移動")) { ws.nudge(item.id, by: 1) }
            Divider()
            Button(item.isMask ? L("マスクを削除（中の処理も削除）") : (item.isLayer ? L("レイヤーを削除（中の処理も削除）") : L("削除")),
                   role: .destructive) {
                let ids = ws.selection.contains(item.id) ? ws.selection : [item.id]
                ws.delete(ids)
            }
        }
    }

    private var maskIcon: String { MaskKind.icon(for: item.componentId, params: item.params) }

    /// settings that differ from the initial values ("色温度 5200 · 色かぶり 10")
    private var summary: String? {
        if item.isLayer { return LayerText.summary(item) }
        if item.isMask {
            let n = item.children.count
            var parts = [n == 0 ? L("処理なし") : L("処理 %@ 件", n)]
            if item.params["invert"] == "1" || item.params["invert"] == "true" { parts.append(L("反転")) }
            if let a = item.params["amount"], let v = Double(a), v < 100 { parts.append(L("強さ %@%", Int(v))) }
            return parts.joined(separator: " · ")
        }
        guard let d = ComponentCatalog.find(item.componentId) else { return nil }
        let changed = d.params.compactMap { spec -> String? in
            guard let v = item.params[spec.key], v != spec.defaultValue,
                  spec.type == .float || spec.type == .int || spec.type == .bool || spec.type == .enumeration else { return nil }
            if item.componentId == "geometry.crop" && !["angle", "flipH", "flipV"].contains(spec.key) { return nil }
            let label = spec.label.components(separatedBy: CharacterSet(charactersIn: "（(")).first ?? spec.label // i18n: key
            switch spec.type {
            case .bool: return label + (v == "true" || v == "1" ? L(" オン") : L(" オフ"))
            case .enumeration: return label + " " + (spec.options.first { $0.value == v }?.label ?? v)
            default: return label + " " + v
            }
        }
        return changed.isEmpty ? nil : changed.prefix(4).joined(separator: " · ")
    }
}

/// the mask of a layer, as the first row inside it: where the layer is blended onto the image below.
/// Double click / pencil: draw it again; check: on / off; trash: delete (the layer covers everything).
private struct LayerMaskRow: View {
    @EnvironmentObject var ws: WorkspaceModel
    let layer: HistoryItem

    var body: some View {
        let tint = stepColor("mask.shape")
        let editing = ws.editingLayerMaskID == layer.id
        // while it is drawn: the kind being drawn
        let spec: (componentId: String, params: [String: String])? =
            editing ? (componentId: ws.active?.id ?? "mask.shape", params: ws.params) : layer.layerMask
        let name = spec.map { MaskKind.name(for: $0.componentId, params: $0.params) } ?? ""
        HStack(spacing: 6) {
            Image(systemName: "line.3.horizontal").font(.caption).hidden()  // (not moved: it belongs to the layer)
            Toggle("", isOn: Binding(get: { layer.layerMaskOn }, set: { ws.setLayerMaskOn(layer.id, $0) }))
                .checkboxToggleStyle()
                .labelsHidden()
                .disabled(layer.layerMask == nil || editing || ws.busy)
                .help(L("レイヤーマスクのオン／オフ（オフ：レイヤーを画像全体に重ねる）"))
            Image(systemName: spec.map { MaskKind.icon(for: $0.componentId, params: $0.params) } ?? "theatermasks")
                .foregroundStyle(tint)
                .frame(width: 18)
            VStack(alignment: .leading, spacing: 1) {
                Text(L("レイヤーマスク：") + name).font(.callout).lineLimit(1)
                Text(note(spec, editing: editing)).font(.caption2).foregroundStyle(.secondary).lineLimit(1)
            }
            Spacer(minLength: 2)
            if editing {
                Image(systemName: "pencil.circle.fill").foregroundStyle(tint)
            } else {
                Menu {
                    Button(L("レイヤーマスクを編集…")) { ws.editLayerMask(layer.id) }
                    Menu(L("別の種類のマスクにする")) {
                        ForEach(MaskKind.all) { k in
                            Button { ws.editLayerMask(layer.id, kind: k) } label: { Label(k.name, systemImage: k.icon) }
                        }
                    }
                } label: {
                    Image(systemName: "pencil.and.outline")
                } primaryAction: {
                    ws.editLayerMask(layer.id)
                }
                .borderlessMenuStyle()
                .menuIndicator(.hidden)
                .fixedSize()
                .disabled(ws.busy)
                .help(L("レイヤーマスクを編集（長押しで別の種類に）"))
                Button { ws.setLayerMaskOn(layer.id, nil) } label: { Image(systemName: "trash") }
                    .buttonStyle(.borderless)
                    .disabled(ws.busy)
                    .help(L("レイヤーマスクを削除（レイヤーは画像全体に重なります）"))
            }
        }
        .padding(.vertical, 3)
        .padding(.leading, 26)
        .padding(.trailing, 6)
        .background(RoundedRectangle(cornerRadius: 5).fill(editing ? tint.opacity(0.15) : Color.clear))
        .overlay(alignment: .leading) {
            Rectangle().fill(stepColor(HistoryItem.layerID).opacity(0.5)).frame(width: 2).padding(.leading, 14)
        }
        .opacity(layer.enabled && (layer.layerMaskOn || editing) ? 1 : 0.5)
        .contentShape(Rectangle())
        .onTapGesture(count: 2) { if !editing { ws.editLayerMask(layer.id) } }
        .help(L("レイヤー「%@」を重ねる範囲（ダブルクリックで編集）", layer.title))
        .contextMenu {
            Button(L("レイヤーマスクを編集…")) { ws.editLayerMask(layer.id) }
            Menu(L("別の種類のマスクにする")) {
                ForEach(MaskKind.all) { k in Button(k.name) { ws.editLayerMask(layer.id, kind: k) } }
            }
            if layer.layerMask != nil {
                Button(layer.layerMaskOn ? L("レイヤーマスクをオフにする") : L("レイヤーマスクをオンにする")) {
                    ws.setLayerMaskOn(layer.id, !layer.layerMaskOn)
                }
                Divider()
                Button(L("レイヤーマスクを削除"), role: .destructive) { ws.setLayerMaskOn(layer.id, nil) }
            }
        }
    }

    /// "重ねる範囲 · 反転 · 強さ 50%"
    private func note(_ spec: (componentId: String, params: [String: String])?, editing: Bool) -> String {
        if editing && layer.layerMask == nil { return L("編集中（「レイヤーマスクを設定」で決定）") }
        var parts = [editing ? L("編集中") : L("重ねる範囲")]
        if let p = spec?.params {
            if p["invert"] == "1" || p["invert"] == "true" { parts.append(L("反転")) }
            if let a = p["amount"], let v = Double(a), v < 100 { parts.append(L("強さ %@%", Int(v))) }
        }
        if !editing && !layer.layerMaskOn { parts.append(L("オフ（画像全体に重ねる）")) }
        return parts.joined(separator: " · ")
    }
}

/// drop zone at the end of a mask or layer: drag processes here to put them into it
private struct MaskDropZone: View {
    @EnvironmentObject var ws: WorkspaceModel
    let mask: HistoryItem
    @State private var hover = false

    var body: some View {
        let what = mask.isLayer ? L("レイヤー") : L("マスク")
        HStack(spacing: 4) {
            Image(systemName: "arrow.turn.down.right").font(.caption2)
            Text(mask.children.isEmpty ? L("処理を選ぶか、ここへドラッグして%@に追加", what) : L("ここへドラッグして%@に追加", what))
                .font(.caption2)
            Spacer()
        }
        .foregroundStyle(.secondary)
        .padding(.leading, 30)
        .padding(.vertical, 2)
        .background(RoundedRectangle(cornerRadius: 4)
            .fill(hover ? stepColor(mask.isLayer ? HistoryItem.layerID : "mask.shape").opacity(0.2) : Color.clear))
        .textDropDestination { list, _ in
            guard let s = list.first, let id = UUID(uuidString: s) else { return false }
            ws.move(id, before: nil, into: mask.id)
            return true
        } isTargeted: { hover = $0 }
    }
}

// MARK: - export

struct ExportSheet: View {
    @EnvironmentObject var ws: WorkspaceModel
    @Environment(\.dismiss) private var dismiss
    @AppStorage("AstroStudio.export.format") private var formatRaw = ExportFormat.jpeg.rawValue
    @AppStorage("AstroStudio.export.quality") private var quality = 0.9
    @State private var depth = 8
    @State private var asDisplayed = true
    @State private var resize = false
    @State private var maxDim = 2048

    private var format: ExportFormat { ExportFormat(rawValue: formatRaw) ?? .jpeg }

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            Label(L("書き出し"), systemImage: "square.and.arrow.up").font(.title2.bold())
            Form {
                Picker(L("形式"), selection: $formatRaw) {
                    ForEach(ExportFormat.allCases) { Text($0.label).tag($0.rawValue) }
                }
                .pickerStyle(.segmented)
                Picker(L("ビット深度"), selection: $depth) {
                    ForEach(format.depths) { Text($0.label).tag($0.value) }
                }
                if format == .jpeg {
                    LabeledContent(L("画質")) {
                        HStack {
                            ParamSlider(value: $quality, in: 0.4...1.0)
                            Text("\(Int(quality * 100))").monospacedDigit().frame(width: 34)
                        }
                    }
                }
                if format.canKeepValues {
                    Picker(L("階調"), selection: $asDisplayed) {
                        Text(L("表示どおり（リニア画像は自動で引き伸ばす）")).tag(true)
                        Text(L("値のまま（リニアのデータ・後処理用）")).tag(false)
                    }
                    .radioGroupPickerStyle()
                } else {
                    Text(L("画面の表示どおり（sRGB）で書き出します")).font(.caption).foregroundStyle(.secondary)
                }
                Toggle(L("縮小する"), isOn: $resize)
                if resize {
                    LabeledContent(L("長辺")) {
                        HStack {
                            TextField("", value: $maxDim, format: .number).frame(width: 80)
                            Text("px")
                        }
                    }
                }
                if let img = ws.currentImage {
                    let z = img.pixelSize
                    LabeledContent(L("元の大きさ"), value: "\(Int(z.width)) × \(Int(z.height)) px")
                }
            }
            .groupedFormStyle()
            HStack {
                Text(L("調整をあとで再調整したいときは「保存（AstroStudio 形式）」を使ってください"))
                    .font(.caption).foregroundStyle(.secondary)
                Spacer()
                Button(L("キャンセル")) { dismiss() }
                    .keyboardShortcut(.cancelAction)
                Button(L("書き出す…")) {
                    let o = ExportOptions(format: format, depth: depth, quality: quality, asDisplayed: asDisplayed,
                                          maxDimension: resize ? max(16, maxDim) : nil)
                    dismiss()
                    DispatchQueue.main.async { ws.chooseExportDestination(o) }
                }
                .keyboardShortcut(.defaultAction)
            }
        }
        .padding(18)
        .macWidth(560)
        .onAppear { depth = format.defaultDepth }
        .onChange(of: formatRaw) { _ in depth = format.defaultDepth }
    }
}

// MARK: - save a set into the library

struct SaveSetSheet: View {
    @EnvironmentObject var ws: WorkspaceModel
    @Environment(\.dismiss) private var dismiss
    @State private var name = ""
    @State private var note = ""
    @State private var selectedOnly = false

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            Label(L("ライブラリに保存"), systemImage: "books.vertical").font(.title2.bold())
            Form {
                TextField(L("名前"), text: $name)
                TextField(L("メモ"), text: $note)
                Picker(L("保存する処理"), selection: $selectedOnly) {
                    Text(L("有効な処理すべて（%@ 件）", ws.items.filter(\.enabled).count)).tag(false)
                    Text(L("選択した処理（%@ 件）", ws.selection.count)).tag(true)
                }
                .radioGroupPickerStyle()
                .disabled(ws.selection.isEmpty)
            }
            .groupedFormStyle()
            Text(L("マスク・レイヤーも中の処理ごと保存されます（ファイルのレイヤーはファイルの場所を保存）。同じ名前のセットは置き換えます。"))
                .font(.caption).foregroundStyle(.secondary)
            HStack {
                Spacer()
                Button(L("キャンセル")) { dismiss() }
                    .keyboardShortcut(.cancelAction)
                Button(L("保存")) {
                    ws.saveSet(name: name.trimmingCharacters(in: .whitespaces), note: note, selectedOnly: selectedOnly)
                    dismiss()
                }
                .keyboardShortcut(.defaultAction)
                .disabled(name.trimmingCharacters(in: .whitespaces).isEmpty)
            }
        }
        .padding(18)
        .macWidth(460)
        .onAppear { selectedOnly = ws.selection.count > 0 && ws.selection.count < ws.items.allIDs.count }
    }
}
