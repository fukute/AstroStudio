import Foundation

/// One entry of the editable history of the image workspace.
///  - a process applied to the whole image,
///  - a mask (範囲マスク・グラデーション・ブラシ・星マスク …) with the processes applied inside it
///    (`children`). Deleting the mask deletes its processes.
///  - a layer (レイヤー): an image of its own (a copy of the image below it, or another image file)
///    with its own processes (`children`), blended onto the image below with a blend mode and an
///    opacity. `enabled` is its visibility. Deleting the layer deletes its processes.
struct HistoryItem: Identifiable, Equatable, Codable {
    var id = UUID()
    var componentId: String
    var title: String
    var params: [String: String]
    var enabled = true
    var failed = false                 // could not be applied the last time (switched off)
    var children: [HistoryItem] = []   // masks and layers: the processes applied inside

    static let layerID = "layer.group"

    var isMask: Bool { ComponentCatalog.isMaskOperation(componentId) }
    var isLayer: Bool { componentId == HistoryItem.layerID }
    /// holds processes (mask or layer)
    var isGroup: Bool { isMask || isLayer }
    /// layer from an image file (not a copy of the image below it)
    var isFileLayer: Bool { isLayer && params["source"] == "file" }

    /// レイヤーマスク: where the layer is blended onto the image below. Kept in the layer's parameters:
    /// "mask" = the mask process (mask.shape / mask.create), "m.<key>" its settings, "maskOn".
    var layerMask: (componentId: String, params: [String: String])? {
        guard isLayer, let id = params["mask"], !id.isEmpty else { return nil }
        var p: [String: String] = [:]
        for (k, v) in params where k.hasPrefix("m.") { p[String(k.dropFirst(2))] = v }
        return (id, p)
    }
    var layerMaskOn: Bool { params["maskOn"] != "false" }
    /// the mask the layer is blended with (nil: none, or switched off)
    var activeLayerMask: (componentId: String, params: [String: String])? { layerMaskOn ? layerMask : nil }
    /// "線形グラデーション" (name of the layer mask)
    var layerMaskName: String? { layerMask.map { MaskKind.name(for: $0.componentId, params: $0.params) } }

    /// key of the result after the blend of a layer (the layer's own id keys its image before)
    static func endKey(_ id: UUID) -> UUID {
        var u = id.uuid
        u.0 ^= 0xA5
        u.15 ^= 0x5A
        return UUID(uuid: u)
    }

    init(id: UUID = UUID(), componentId: String, title: String, params: [String: String], enabled: Bool = true,
         failed: Bool = false, children: [HistoryItem] = []) {
        self.id = id
        self.componentId = componentId
        self.title = title
        self.params = params
        self.enabled = enabled
        self.failed = failed
        self.children = children
    }

    enum CodingKeys: String, CodingKey { case id, componentId = "component", title, params, enabled, failed, children }

    // tolerant reading (files written by hand or by later versions)
    init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        id = (try? c.decode(UUID.self, forKey: .id)) ?? UUID()
        componentId = try c.decode(String.self, forKey: .componentId)
        title = (try? c.decode(String.self, forKey: .title)) ?? (ComponentCatalog.find(componentId)?.name ?? componentId)
        params = (try? c.decode([String: String].self, forKey: .params)) ?? [:]
        enabled = (try? c.decode(Bool.self, forKey: .enabled)) ?? true
        failed = false
        children = (try? c.decode([HistoryItem].self, forKey: .children)) ?? []
    }

    func encode(to encoder: Encoder) throws {
        var c = encoder.container(keyedBy: CodingKeys.self)
        try c.encode(id, forKey: .id)
        try c.encode(componentId, forKey: .componentId)
        try c.encode(title, forKey: .title)
        try c.encode(params, forKey: .params)
        try c.encode(enabled, forKey: .enabled)
        if !children.isEmpty { try c.encode(children, forKey: .children) }
    }

    /// copy with new identities (when a saved set is applied again)
    func withNewIDs() -> HistoryItem {
        var c = self
        c.id = UUID()
        c.failed = false
        c.children = children.map { $0.withNewIDs() }
        return c
    }

    static func process(_ id: String, _ params: [String: String] = [:], title: String? = nil) -> HistoryItem {
        let d = ComponentCatalog.find(id)
        var p: [String: String] = [:]
        for s in d?.params ?? [] { p[s.key] = s.defaultValue }
        for (k, v) in params { p[k] = v }
        return HistoryItem(componentId: id, title: title ?? d?.name ?? id, params: p)
    }
}

/// The history as a straight sequence of operations: mask entries are followed by their processes;
/// a layer is its image (start), its processes and the blend onto the image below (end)
struct ChainOp {
    let item: HistoryItem
    let parent: UUID?    // the mask or layer this process belongs to
    let active: Bool     // enabled (and its mask / layer enabled)
    var end = false      // end of a layer: its image is blended onto the image below
    /// start of a layer from a file: the crop / rotate entries before it (they apply to the file too)
    var geometry: [HistoryItem] = []

    /// key of the result after this operation (cache)
    var key: UUID { end ? HistoryItem.endKey(item.id) : item.id }
}

extension Array where Element == HistoryItem {
    var chain: [ChainOp] { chain(showing: nil) }

    /// `showing`: a hidden layer computed as if it were visible (the preview while it or one of its
    /// processes is adjusted)
    func chain(showing: UUID?) -> [ChainOp] {
        var ops: [ChainOp] = []
        var geometry: [HistoryItem] = []
        for top in self {
            let on = top.enabled || top.id == showing
            if top.isLayer {
                ops.append(ChainOp(item: top, parent: nil, active: on, geometry: geometry))
                for c in top.children { ops.append(ChainOp(item: c, parent: top.id, active: on && c.enabled)) }
                ops.append(ChainOp(item: top, parent: nil, active: on, end: true))
                continue
            }
            ops.append(ChainOp(item: top, parent: nil, active: on))
            if top.isMask {
                for c in top.children { ops.append(ChainOp(item: c, parent: top.id, active: on && c.enabled)) }
            }
            if on && ComponentCatalog.changesGeometry(top.componentId) { geometry.append(top) }
        }
        return ops
    }

    /// entry (top level or inside a mask) with this id
    func find(_ id: UUID) -> HistoryItem? {
        for t in self {
            if t.id == id { return t }
            if let c = t.children.first(where: { $0.id == id }) { return c }
        }
        return nil
    }

    /// mask or layer that contains the entry (nil: top level or not found)
    func parent(of id: UUID) -> HistoryItem? {
        first { t in t.children.contains { $0.id == id } }
    }

    /// changes an entry wherever it is
    mutating func update(_ id: UUID, _ change: (inout HistoryItem) -> Void) {
        for i in indices {
            if self[i].id == id { change(&self[i]); return }
            if let j = self[i].children.firstIndex(where: { $0.id == id }) { change(&self[i].children[j]); return }
        }
    }

    /// removes entries (a mask or layer takes its processes with it); returns what was removed
    @discardableResult
    mutating func remove(_ ids: Set<UUID>) -> [HistoryItem] {
        var removed: [HistoryItem] = []
        removed.append(contentsOf: filter { ids.contains($0.id) })
        removeAll { ids.contains($0.id) }
        for i in indices {
            removed.append(contentsOf: self[i].children.filter { ids.contains($0.id) })
            self[i].children.removeAll { ids.contains($0.id) }
        }
        return removed
    }

    var allIDs: [UUID] { chain.filter { !$0.end }.map(\.item.id) }
}

// MARK: - document file (.astrostudio)

/// document.json of an AstroStudio file
struct WorkspaceDocument: Codable {
    var format = "AstroStudio"
    var version = 1
    var title: String
    var source: String
    var saved: String
    var items: [HistoryItem]
    var display: String?
}

/// a named set of processes (ライブラリ / 効果)
struct ProcessSet: Identifiable, Codable, Equatable {
    var id = UUID()
    var name: String
    var note: String = ""
    var created: Date = Date()
    var items: [HistoryItem]
    var icon: String = "wand.and.stars"

    init(name: String, note: String = "", items: [HistoryItem], icon: String = "wand.and.stars") {
        self.name = name
        self.note = note
        self.items = items
        self.icon = icon
    }

    enum CodingKeys: String, CodingKey { case id, name, note, created, items, icon, format }

    init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        id = (try? c.decode(UUID.self, forKey: .id)) ?? UUID()
        name = try c.decode(String.self, forKey: .name)
        note = (try? c.decode(String.self, forKey: .note)) ?? ""
        created = (try? c.decode(Date.self, forKey: .created)) ?? Date()
        items = try c.decode([HistoryItem].self, forKey: .items)
        icon = (try? c.decode(String.self, forKey: .icon)) ?? "wand.and.stars"
    }

    func encode(to encoder: Encoder) throws {
        var c = encoder.container(keyedBy: CodingKeys.self)
        try c.encode("AstroStudio process set", forKey: .format)
        try c.encode(id, forKey: .id)
        try c.encode(name, forKey: .name)
        try c.encode(note, forKey: .note)
        try c.encode(created, forKey: .created)
        try c.encode(items, forKey: .items)
        try c.encode(icon, forKey: .icon)
    }
}

/// User library of process sets: ~/Library/Application Support/AstroStudio/ProcessLibrary.json
final class ProcessLibrary: ObservableObject {
    @Published private(set) var sets: [ProcessSet] = []

    static var fileURL: URL {
        let base = FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask).first
            ?? URL(fileURLWithPath: NSHomeDirectory())
        return base.appendingPathComponent("AstroStudio", isDirectory: true).appendingPathComponent("ProcessLibrary.json")
    }

    init() { load() }

    func load() {
        guard let data = try? Data(contentsOf: Self.fileURL),
              let list = try? JSONDecoder().decode([ProcessSet].self, from: data) else { return }
        sets = list
    }

    private func store() throws {
        let url = Self.fileURL
        try FileManager.default.createDirectory(at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
        let enc = JSONEncoder()
        enc.outputFormatting = [.prettyPrinted, .sortedKeys]
        try enc.encode(sets).write(to: url, options: .atomic)
    }

    func add(_ set: ProcessSet) throws {
        if let i = sets.firstIndex(where: { $0.name == set.name }) { sets[i] = set } else { sets.append(set) }
        try store()
    }

    func rename(_ id: UUID, to name: String) throws {
        guard let i = sets.firstIndex(where: { $0.id == id }) else { return }
        sets[i].name = name
        try store()
    }

    func delete(_ id: UUID) throws {
        sets.removeAll { $0.id == id }
        try store()
    }

    /// a set as a file (to give it to someone else)
    func export(_ set: ProcessSet, to url: URL) throws {
        let enc = JSONEncoder()
        enc.outputFormatting = [.prettyPrinted, .sortedKeys]
        try enc.encode(set).write(to: url, options: .atomic)
    }

    func importSet(from url: URL) throws -> ProcessSet {
        let data = try Data(contentsOf: url)
        if let set = try? JSONDecoder().decode(ProcessSet.self, from: data) {
            var s = set
            s.id = UUID()
            try add(s)
            return s
        }
        throw CoreError(message: L("処理セットのファイルではありません: ") + url.lastPathComponent)
    }
}

// MARK: - built-in effects (汎用の効果)

enum EffectPresets {
    static let all: [ProcessSet] = [
        set(L("ビビッド"), "sun.max", L("鮮やかでくっきり"), [
            .process("adjust.vibrance", ["vibrance": "40", "saturation": "10"]),
            .process("adjust.exposure", ["contrast": "15"]),
            .process("adjust.clarity", ["amount": "15"]),
        ]),
        set(L("暖かい"), "flame", L("夕方の光のような暖色"), [
            .process("adjust.white_balance", ["temperature": "7800", "tint": "6"]),
            .process("adjust.vibrance", ["vibrance": "10"]),
        ]),
        set(L("クール"), "snowflake", L("青みのある涼しい色"), [
            .process("adjust.white_balance", ["temperature": "5300", "tint": "-4"]),
            .process("adjust.vibrance", ["vibrance": "5"]),
        ]),
        set(L("高コントラスト"), "circle.lefthalf.filled", L("メリハリを強く"), [
            .process("adjust.exposure", ["contrast": "40"]),
            .process("adjust.tone", ["whites": "15", "blacks": "-15"]),
            .process("adjust.clarity", ["amount": "20"]),
        ]),
        set(L("ソフト"), "cloud", L("やわらかく明るい"), [
            .process("adjust.clarity", ["amount": "-30"]),
            .process("adjust.exposure", ["contrast": "-15"]),
            .process("adjust.tone", ["highlights": "-20", "shadows": "15"]),
        ]),
        set(L("モノクロ"), "circle.righthalf.filled", L("白黒（コントラスト強め）"), [
            .process("adjust.vibrance", ["saturation": "-100"]),
            .process("adjust.exposure", ["contrast": "20"]),
        ]),
        set(L("セピア"), "photo", L("古い写真のような色"), [
            .process("adjust.vibrance", ["saturation": "-100"]),
            .process("adjust.white_balance", ["temperature": "11000", "tint": "8"]),
            .process("adjust.exposure", ["contrast": "10"]),
        ]),
        set(L("フェード（フィルム調）"), "film", L("黒を浮かせた落ち着いた色"), [
            .process("tone.curves", ["curve": "0,0.08;0.5,0.5;1,0.94"]),
            .process("adjust.vibrance", ["saturation": "-20"]),
        ]),
        set(L("霞をとる（風景）"), "mountain.2", L("霞・光害の白っぽさを除いてくっきり"), [
            .process("adjust.dehaze", ["amount": "40"]),
            .process("adjust.clarity", ["amount": "15"]),
            .process("adjust.vibrance", ["vibrance": "15"]),
        ]),
        set(L("星空くっきり"), "sparkles", L("天の川・星景向け"), [
            .process("adjust.dehaze", ["amount": "20"]),
            .process("adjust.clarity", ["amount": "25"]),
            .process("adjust.exposure", ["contrast": "10"]),
            .process("adjust.tone", ["blacks": "-10"]),
            .process("adjust.vibrance", ["vibrance": "20"]),
        ]),
        set(L("夕景・朝焼け"), "sunset", L("空の色を豊かに"), [
            .process("adjust.white_balance", ["temperature": "8500", "tint": "10"]),
            .process("adjust.vibrance", ["vibrance": "30"]),
            .process("adjust.tone", ["highlights": "-20"]),
        ]),
        set(L("周辺減光（ビネット）"), "circle.dashed", L("四隅を暗くして中央に視線を集める"), [
            .process("adjust.lens", ["vignetting": "-40", "midpoint": "40"]),
        ]),
    ]

    private static func set(_ name: String, _ icon: String, _ note: String, _ items: [HistoryItem]) -> ProcessSet {
        ProcessSet(name: name, note: note, items: items, icon: icon)
    }
}

// MARK: - masks offered in the workspace

struct MaskKind: Identifiable {
    let id: String
    let name: String
    let icon: String
    let componentId: String
    let params: [String: String]
    let help: String

    static let all: [MaskKind] = [
        MaskKind(id: "ellipse", name: L("円形・楕円"), icon: "circle.dashed", componentId: "mask.shape",
                 params: ["shape": "ellipse", "feather": "30"], help: L("円・楕円の内側（境界をぼかせます）")),
        MaskKind(id: "radial", name: L("円形グラデーション"), icon: "circle.circle", componentId: "mask.shape",
                 params: ["shape": "ellipse", "feather": "100", "rx": "0.3", "ry": "0.3"],
                 help: L("中心から外側へなめらかに弱くなる")),
        MaskKind(id: "rect", name: L("矩形"), icon: "rectangle.dashed", componentId: "mask.shape",
                 params: ["shape": "rect", "feather": "10"], help: L("四角形の内側")),
        MaskKind(id: "linear", name: L("線形グラデーション"), icon: "square.tophalf.filled", componentId: "mask.shape",
                 params: ["shape": "linear"], help: L("始点から終点へなめらかに弱くなる（空・地上など）")),
        MaskKind(id: "brush", name: L("ブラシ（塗る）"), icon: "paintbrush.pointed", componentId: "mask.shape",
                 params: ["shape": "brush"], help: L("マウスで塗った部分（⌥ で消す）")),
        MaskKind(id: "stars", name: L("星マスク"), icon: "sparkles", componentId: "mask.create",
                 params: ["type": "stars"], help: L("検出した星（反転で星以外）")),
        MaskKind(id: "range", name: L("明るさの範囲"), icon: "circle.lefthalf.filled", componentId: "mask.create",
                 params: ["type": "range"], help: L("指定した明るさの部分")),
    ]

    /// icon of a mask entry
    static func icon(for componentId: String, params: [String: String]) -> String {
        if componentId == "mask.create" { return params["type"] == "range" ? "circle.lefthalf.filled" : "sparkles" }
        switch params["shape"] ?? "ellipse" {
        case "rect": return "rectangle.dashed"
        case "linear": return "square.tophalf.filled"
        case "brush": return "paintbrush.pointed"
        default: return (Double(params["feather"] ?? "0") ?? 0) >= 90 ? "circle.circle" : "circle.dashed"
        }
    }

    /// display name of a mask entry ("楕円 2")
    static func name(for componentId: String, params: [String: String]) -> String {
        if componentId == "mask.create" { return params["type"] == "range" ? L("明るさの範囲") : L("星マスク") }
        switch params["shape"] ?? "ellipse" {
        case "rect": return L("矩形")
        case "linear": return L("線形グラデーション")
        case "brush": return L("ブラシ")
        default: return (Double(params["feather"] ?? "0") ?? 0) >= 90 ? L("円形グラデーション") : L("楕円")
        }
    }
}
