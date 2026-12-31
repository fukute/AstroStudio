#if os(macOS)
#if os(macOS)
import AppKit
#endif
#endif
import Foundation
import SwiftUI
import UniformTypeIdentifiers
#if canImport(AstroCore)
import AstroCore  // Swift Package build (Xcode: the bridging header)
#endif

/// Which list the slide-out function panel of the workspace shows
enum RailPanel: Hashable {
    case effects            // 効果（ビビッド・暖かい …）
    case library            // 保存した処理セット
    case masks              // 範囲マスク・グラデーション・ブラシ …
    case layers             // レイヤー（複製・ほかの画像を重ねる）
    case category(String)   // processes of one category
}

/// What the mouse does on the image while a mask is edited
enum MaskOperation: String, CaseIterable, Identifiable {
    case shape, paint, erase
    var id: String { rawValue }
    var label: String {
        switch self {
        case .shape: return L("形を編集")
        case .paint: return L("ブラシで塗る")
        case .erase: return L("ブラシで消す")
        }
    }
}

/// The image workspace ("画像の調整"): one image (the result of the sequence, a file or an
/// AstroStudio document) is adjusted interactively with any process.
///
/// The adjustments form an editable history (`items`): processes on the whole image, masks
/// (shapes, gradients, brush, star / brightness masks) and layers (a copy of the image or another
/// image file, blended onto the image below) that hold their own processes. Every entry can be
/// re-adjusted, switched off (a layer: hidden), deleted or moved; the following entries are
/// recomputed. Intermediate results are cached within a memory budget.
final class WorkspaceModel: ObservableObject {
    /// image and the mask of the current mask entry at one point of the history (full resolution);
    /// inside a layer: the layer's image and the image it will be blended onto (`below`)
    struct State {
        let image: AstroImage
        let mask: AstroImage?
        var below: AstroImage? = nil
        /// inside a layer: its image as it came in (before the processes inside it; a RAW file layer
        /// after its カラー現像). Star / brightness layer masks are made from it, as a mask is made from
        /// the image where it is placed: the processes inside do not move it.
        var source: AstroImage? = nil
    }

    // ---- document
    @Published private(set) var items: [HistoryItem] = [] { didSet { OpLog.history(from: oldValue, to: items) } }
    @Published var selection = Set<UUID>()
    @Published private(set) var targetMaskID: UUID?    // new processes are added into this mask or layer
    @Published private(set) var editingLayerMaskID: UUID?  // the mask of this layer is being drawn
    @Published var documentTitle = ""
    @Published var documentInfo = ""
    @Published private(set) var documentPath: String?   // .astrostudio file (nil: not saved yet)
    @Published private(set) var sourcePath = ""

    // ---- process being adjusted
    @Published private(set) var active: ComponentDescriptor?
    @Published private(set) var editingID: UUID?   // nil: a new entry
    @Published var params: [String: String] = [:]
    @Published var panel: RailPanel?
    @Published var maskOperation: MaskOperation = .shape { didSet { tool?.redraw?() } }
    /// スマート補修: show the painted places (the repair trails) over the image
    @Published var showRepairStrokes = true { didSet { tool?.redraw?() } }
    @Published private(set) var tool: CanvasTool?

    // ---- view
    @Published var content: ViewerContent?
    @Published var compare: CompareMode = .split
    @Published var display: EditorDisplay = .automatic { didSet { refreshBase() } }
    /// RAW not white balanced yet: shown with the white balance of the camera (display only, like
    /// the Finder / Preview); off: the colours of the sensor
    @Published var cameraWBDisplay = UserDefaults.standard.object(forKey: "AstroStudio.cameraWBDisplay") as? Bool ?? true {
        didSet {
            UserDefaults.standard.set(cameraWBDisplay, forKey: "AstroStudio.cameraWBDisplay")
            ComponentCatalog.setDisplayCameraWhiteBalance(cameraWBDisplay)
            refreshBase()
        }
    }
    @Published var showMask = true
    /// histogram of the part inside the mask (nil: no mask) and what it is ("マスクの中（画像の 23%）")
    @Published private(set) var maskHistogram: HistogramData?
    @Published private(set) var maskHistogramTitle = ""
    @Published var histogram: [[UInt32]] = []          // input of the active process (curves / levels editors)
    @Published var histogramData: HistogramData?       // histogram panel (result of the active process)
    @Published var curves: [Int: [Float]] = [:]
    /// crop / rotate: picture of the result (settings panel and corner of the viewer)
    @Published private(set) var resultThumbnail: CGImage?
    /// why there is no picture of the result ("": it is being made)
    @Published private(set) var resultProblem = ""
    @Published var busy = false           // recomputing, saving … (the history cannot be changed)
    @Published var previewBusy = false    // the preview of the active process is being computed
    @Published var status = ""
    @Published var message = "" {
        didSet { if !message.isEmpty && message != oldValue { OpLog.write(L("画像の調整"), L("メッセージ: ") + message) } }
    }
    @Published var displayNote = ""
    @Published var showComposite = false
    @Published var showExport = false
    @Published var showSaveSet = false

    static let previewSize = 1600
    /// memory for intermediate results of the history (the latest result is always kept)
    static var cacheBudget: Int {
        #if os(iOS)
        // iPhone / iPad: the system stops the app beyond its share of the memory (about 2 GB on a 4 GB
        // iPhone): a quarter of the share (the automatic budget is half of it)
        return min(1_600_000_000, ComponentCatalog.autoMemoryBudgetMB / 2 * 1_048_576)
        #else
        return 1_600_000_000
        #endif
    }

    let library = ProcessLibrary()
    let layerImages = LayerImageStore()
    let queue = DispatchQueue(label: "astrostudio.workspace", qos: .userInitiated)
    private let detailSerial = SerialCounter()
    private(set) var original: State?
    private(set) var current: State?        // after the last entry
    private var base: State?                // what the active process is applied to
    private var cache: [UUID: State] = [:]  // results after entries (main thread only)
    private var cacheOrder: [UUID] = []     // most recently used last
    private var preview: AstroImage?        // downscaled base image
    private var maskPreview: AstroImage?
    // inside a layer: the image below it (full size of the layer image, downscaled like `preview`) and
    // what the viewer shows (the layer blended onto it)
    private var baseLayerID: UUID?
    private var belowAligned: AstroImage?, belowPreview: AstroImage?, shownPreview: AstroImage?
    // the mask of that layer (made from the layer image of the base: full size and preview)
    private var baseMaskFull: AstroImage?, baseMaskPreview: AstroImage?
    /// inside a layer: preview of its own image (layer masks are drawn on it), when it differs from the base
    private var sourcePreview: AstroImage?
    private var baseMaskKey = ""
    private var beforeOverview: CGImage?, afterOverview: CGImage?, overlayOverview: CGImage?
    private var beforeStretch = DisplayStretchDefaults.linear, afterStretch = DisplayStretchDefaults.linear
    private var contentID = 0
    private var generation = 0
    /// crop / rotate: the picture of the result is being made; the frame was moved meanwhile
    private var geometryComputing = false, geometryAgain = false
    private var pending: DispatchWorkItem?
    private var compositeToken: CancelToken?
    private var idleActions: [() -> Void] = []
    var cropBaseSize: CGSize?               // crop size before rotating (rotation shrinks / regrows from it)

    /// downscaled image the process is applied to (automatic levels etc.)
    var previewImage: AstroImage? { preview }
    var hasImage: Bool { current != nil }
    var hasMask: Bool { base?.mask != nil }
    var isMaskProcess: Bool { active.map { ComponentCatalog.isMaskOperation($0.id) } ?? false }
    var isGeometryProcess: Bool { active.map { ComponentCatalog.changesGeometry($0.id) } ?? false }
    /// the settings of a layer (new or existing)
    var isLayerProcess: Bool { active?.id == HistoryItem.layerID }
    /// the mask of a layer is being drawn (a mask process whose result is the layer's mask)
    var isLayerMaskEditing: Bool { editingLayerMaskID != nil }
    /// the layer the active process works in (the viewer shows the layer blended onto the image below)
    var baseLayer: HistoryItem? { baseLayerID.flatMap { items.find($0) } }
    var hasOverlay: Bool { isMaskProcess || hasMask || hasLayerMaskOverlay }
    /// inside a layer with a mask (shown in red with "マスク表示", also while its processes are adjusted)
    var hasLayerMaskOverlay: Bool { base?.below != nil && baseMaskPreview != nil }
    var isEditing: Bool { editingID != nil }
    var currentImage: AstroImage? { current?.image }
    /// size of the image the active process works on (crop / mask tools)
    var baseSize: CGSize { base?.image.pixelSize ?? .zero }
    /// the mask or layer new processes go into
    var targetMask: HistoryItem? { targetMaskID.flatMap { id in items.first { $0.id == id } } }
    /// the enabled entries as steps of the processing sequence (a mask becomes
    /// 範囲マスク → its processes → マスク解除; a layer スナップショット → … → イメージブレンド)
    var sequenceSteps: [(String, [String: String])] {
        var list: [(String, [String: String])] = []
        for t in items where t.enabled {
            if t.isLayer {
                if let steps = WorkspaceModel.sequenceSteps(ofLayer: t) { list.append(contentsOf: steps) }
            } else if t.isMask {
                let kids = t.children.filter(\.enabled)
                guard !kids.isEmpty else { continue }
                list.append((t.componentId, t.params))
                list.append(contentsOf: kids.map { ($0.componentId, $0.params) })
                list.append(("mask.clear", [:]))
            } else {
                list.append((t.componentId, t.params))
            }
        }
        return list
    }

    // MARK: open

    func openFile() {
        FilePanel.open(message: L("調整する画像（FITS・TIFF・カメラRAW・DNG・JPEG・PNG）または AstroStudio ファイルを選んでください"), photos: true) { urls in
            let url = urls[0]
            if url.pathExtension.lowercased() == "astrostudio" { self.openDocument(path: url.path) } else { self.open(path: url.path) }
        }
    }

    #if os(iOS)
    /// a picture of the Photos library (copied into the app's folder: Photos)
    func openFromPhotos() {
        Task { @MainActor in
            PhotoImport.pick(multiple: false) { urls in
                if let url = urls.first { self.open(path: url.path) }
            }
        }
    }
    #endif

    func open(path: String) {
        OpLog.write(L("画像の調整"), L("画像を開く: %@", path))
        busy = true
        status = L("読み込み中…")
        queue.async {
            #if os(iOS)
            if CloudFiles.isAway(path) { DispatchQueue.main.async { self.status = L("iCloud からダウンロード中…") } }
            #endif
            do {
                let img = try AstroImage.load(path: path)
                DispatchQueue.main.async {
                    self.start(img, title: (path as NSString).lastPathComponent, source: path)
                }
            } catch {
                var message = error.localizedDescription
                #if os(iOS)
                if PhotoImport.isRawName(path) {
                    DispatchQueue.main.async { self.status = L("iOS の現像で開いています…") }
                    if let tiff = PhotoImport.developRaw(path), let img = try? AstroImage.load(path: tiff) {
                        OpLog.write(L("画像の調整"), message + " → " + tiff)
                        DispatchQueue.main.async {
                            self.start(img, title: (path as NSString).lastPathComponent, source: tiff)
                            self.message = L("この RAW は直接読めないため、iOS で現像した画像（16 ビット）を開きました")
                        }
                        return
                    }
                    message += " (" + PhotoImport.describe(path) + ")"
                }
                OpLog.write(L("画像の調整"), message)
                #endif
                DispatchQueue.main.async {
                    self.busy = false
                    self.status = ""
                    self.message = message
                }
            }
        }
    }

    /// Opens an image (e.g. the result of the sequence)
    func open(image: AstroImage, title: String) {
        OpLog.write(L("画像の調整"), L("画像を開く: %@", title))
        start(image, title: title, source: "")
    }

    /// `layers`: the images of the file layers stored in the AstroStudio file
    func start(_ img: AstroImage, title: String, source: String, items newItems: [HistoryItem] = [],
               document: String? = nil, layers: [UUID: AstroImage] = [:]) {
        endEditing()
        panel = nil
        layerImages.reset(layers)
        items = newItems
        selection = []
        targetMaskID = nil
        cache = [:]
        cacheOrder = []
        original = State(image: img, mask: nil)
        current = original
        AstroImage.clearSnapshots()
        documentTitle = title
        documentPath = document
        sourcePath = source
        busy = false
        status = ""
        message = ""
        if newItems.isEmpty {
            setBase(current)
        } else {
            replay(from: 0)
        }
    }

    // MARK: history (editable: re-adjust, switch off, delete, reorder)

    private var chain: [ChainOp] { items.chain }

    func chainIndex(of id: UUID) -> Int? { chain.firstIndex { $0.item.id == id } }

    func setDocumentPath(_ path: String?) { documentPath = path }

    /// masks, layers and crop / rotate stay on the top level (not inside a mask or layer)
    private static func topLevelOnly(_ componentId: String) -> Bool {
        componentId == HistoryItem.layerID || ComponentCatalog.isMaskOperation(componentId)
            || ComponentCatalog.changesGeometry(componentId)
    }

    /// where a new process goes: into the target mask or layer (after its processes) or at the end
    private func insertionPoint(for componentId: String?) -> (index: Int, inGroup: Bool) {
        let c = chain
        if let id = componentId, WorkspaceModel.topLevelOnly(id) { return (c.count, false) }
        if let t = targetMask {
            if t.isLayer, let e = c.firstIndex(where: { $0.end && $0.item.id == t.id }) { return (e, true) }
            if let i = c.firstIndex(where: { $0.item.id == t.id }) { return (i + 1 + t.children.count, true) }
        }
        return (c.count, false)
    }

    /// chain position of the blend of a layer
    private func endIndex(of layer: UUID) -> Int? { chain.firstIndex { $0.end && $0.item.id == layer } }

    /// Re-adjusts an entry: its settings are loaded and the preview shows the image just before it.
    /// "変更を適用" stores the new settings and recomputes the following entries.
    func edit(_ id: UUID) {
        guard !busy, let item = items.find(id), let i = chainIndex(of: id),
              let d = ComponentCatalog.find(item.componentId) else { return }
        active = d
        editingID = id
        editingLayerMaskID = nil
        var p: [String: String] = [:]
        for s in d.params { p[s.key] = item.params[s.key] ?? s.defaultValue }
        params = p
        selection = [id]
        message = ""
        showMask = true
        if item.isMask {
            targetMaskID = id
            maskOperation = p["shape"] == "brush" ? .paint : .shape
        }
        if item.componentId == "repair.heal" { maskOperation = .paint }
        cropBaseSize = nil
        updateTool()
        if item.isLayer {
            // the layer's image (with its processes) and the image below it: the preview blends them
            targetMaskID = id
            prepareBase(at: endIndex(of: id) ?? i, inGroup: true)
            return
        }
        prepareBase(at: i, inGroup: items.parent(of: id) != nil)
    }

    func toggle(_ id: UUID) {
        guard !busy, let i = chainIndex(of: id) else { return }
        items.update(id) { $0.enabled.toggle(); $0.failed = false }
        endEditing()
        replay(from: i)
    }

    func delete(_ ids: Set<UUID>) {
        guard !busy, !ids.isEmpty else { return }
        let c = chain
        guard let first = c.firstIndex(where: { ids.contains($0.item.id) }) else { return }
        var list = items
        let removed = list.remove(ids)
        items = list
        for r in removed + removed.flatMap(\.children) where r.componentId == "snapshot.take" {
            AstroImage.setSnapshot(name: r.params["name"] ?? "", image: nil)
        }
        for r in removed {
            dropCache(r.id)
            dropCache(HistoryItem.endKey(r.id))
            for ch in r.children { dropCache(ch.id) }
            if r.isLayer { layerImages.forget(layer: r.id) }
            if r.id == targetMaskID { targetMaskID = nil }
        }
        selection.subtract(ids)
        endEditing()
        replay(from: first, done: removed.count == 1 ? L("「%@」を削除しました", removed[0].title) : L("%@ 件を削除しました", removed.count))
    }

    func deleteAll() {
        guard !busy else { return }
        items = []
        selection = []
        targetMaskID = nil
        cache = [:]
        cacheOrder = []
        AstroImage.clearSnapshots()  // the snapshots of the deleted entries are gone too
        endEditing()
        current = original
        status = L("履歴をすべて削除しました")
        setBase(current)
    }

    /// Moves an entry before `target` (nil: to the end). `into`: append into this mask or layer.
    /// Masks, layers and crop / rotate stay on the top level; processes can move into and out of
    /// masks and layers.
    func move(_ id: UUID, before target: UUID?, into mask: UUID? = nil) {
        guard !busy, id != target, id != mask, let moving = items.find(id), let oldIndex = chainIndex(of: id) else { return }
        if let target, moving.isGroup, items.first(where: { $0.id == id })?.children.contains(where: { $0.id == target }) == true {
            return  // a mask / layer cannot be moved into itself
        }
        let topOnly = WorkspaceModel.topLevelOnly(moving.componentId)
        var list = items
        list.remove([id])
        if let mask, !topOnly, let g = list.firstIndex(where: { $0.id == mask && $0.isGroup }) {
            list[g].children.append(moving)
        } else if let target {
            if let t = list.firstIndex(where: { $0.id == target }) {
                list.insert(moving, at: t)
            } else if let g = list.firstIndex(where: { $0.children.contains { $0.id == target } }) {
                if topOnly {
                    list.insert(moving, at: g + 1)  // after the mask / layer that holds the target
                } else {
                    let k = list[g].children.firstIndex { $0.id == target } ?? list[g].children.count
                    list[g].children.insert(moving, at: k)
                }
            } else {
                list.append(moving)
            }
        } else {
            list.append(moving)
        }
        guard list != items else { return }
        items = list
        let newIndex = chainIndex(of: id) ?? oldIndex
        endEditing()
        replay(from: min(oldIndex, newIndex))
    }

    /// one step up / down in its list (context menu)
    func nudge(_ id: UUID, by delta: Int) {
        if let g = items.parent(of: id), let k = g.children.firstIndex(where: { $0.id == id }) {
            let j = k + delta
            if j < 0 { move(id, before: g.id) } else if j >= g.children.count {
                if let gi = items.firstIndex(where: { $0.id == g.id }), gi + 1 < items.count {
                    move(id, before: items[gi + 1].id)
                } else {
                    move(id, before: nil)
                }
            } else {
                move(id, before: delta < 0 ? g.children[j].id : (j + 1 < g.children.count ? g.children[j + 1].id : nil),
                     into: delta > 0 && j + 1 >= g.children.count ? g.id : nil)
            }
            return
        }
        guard let k = items.firstIndex(where: { $0.id == id }) else { return }
        let j = k + delta
        guard j >= 0, j < items.count else { return }
        move(id, before: delta < 0 ? items[j].id : (j + 1 < items.count ? items[j + 1].id : nil))
    }

    /// New processes go into this mask or layer (nil: the whole image)
    func setTarget(_ id: UUID?) {
        guard targetMaskID != id else { return }
        targetMaskID = id.flatMap { i in items.first(where: { $0.id == i && $0.isGroup }) != nil ? i : nil }
        if active == nil || !isEditing {
            let ins = insertionPoint(for: active?.id)
            prepareBase(at: ins.index, inGroup: ins.inGroup)
        }
    }

    /// runs `action` when no computation is running (e.g. after "apply" finished)
    func whenIdle(_ action: @escaping () -> Void) {
        if busy { idleActions.append(action) } else { action() }
    }

    func runIdleActions() {
        guard !busy, !idleActions.isEmpty else { return }
        let list = idleActions
        idleActions = []
        list.forEach { $0() }
    }

    private func endEditing() {
        active = nil
        editingID = nil
        editingLayerMaskID = nil
        curves = [:]
        tool = nil
        cropBaseSize = nil
        resultThumbnail = nil
        resultProblem = ""
    }

    /// names of the snapshots in the history (in order)
    var snapshotNames: [String] {
        items.chain.filter { $0.item.componentId == "snapshot.take" }.compactMap { $0.item.params["name"] }
    }

    private func nextSnapshotName() -> String {
        let used = Set(snapshotNames)
        var n = 1
        while used.contains("\(n)") { n += 1 }
        return "\(n)"
    }

    private func title(for d: ComponentDescriptor, _ p: [String: String]) -> String {
        if d.id == "snapshot.take" { return L("スナップショット「%@」", p["name"] ?? "") }
        return d.name
    }

    // ---- cache of intermediate results

    private func bytes(_ s: State) -> Int {
        let z = s.image.pixelSize
        let px = Int(z.width) * Int(z.height)
        let image = px * max(1, s.image.info.channels) * 4
        return image + (s.mask != nil ? px * 4 : 0) + (s.below != nil ? image : 0)
    }

    private func remember(_ id: UUID, _ s: State) {
        cache[id] = s
        cacheOrder.removeAll { $0 == id }
        cacheOrder.append(id)
        trimCache()
    }

    private func dropCache(_ id: UUID) {
        cache[id] = nil
        cacheOrder.removeAll { $0 == id }
    }

    #if os(iOS)
    /// the system says the memory is short: of the intermediate results only the latest
    func memoryWarning() {
        let lastID = chain.last(where: { $0.active })?.key
        for id in cacheOrder where id != lastID { dropCache(id) }
    }
    #endif

    /// keeps the most recently used results within the budget (the latest result is always kept)
    private func trimCache() {
        guard let any = cache.values.first else { return }
        var keep = max(1, WorkspaceModel.cacheBudget / max(1, bytes(any)))
        #if os(iOS)
        // little of the share left: only the latest result
        if ComponentCatalog.memoryForWorkMB < 600 { keep = 1 }
        #endif
        let lastID = chain.last(where: { $0.active })?.key
        while cacheOrder.count > keep, let victim = cacheOrder.first(where: { $0 != lastID }) {
            dropCache(victim)
        }
    }

    /// nearest known state before chain position `index` of `c`: (state, first position still to compute)
    private func knownState(before index: Int, in c: [ChainOp]) -> (State, Int)? {
        guard let original else { return nil }
        var j = min(index, c.count) - 1
        while j >= 0 {
            if c[j].active, let s = cache[c[j].key] { return (s, j + 1) }
            j -= 1
        }
        return (original, 0)
    }

    /// what the chain needs besides the operations (read on the main thread)
    private struct RunContext {
        let originalSize: CGSize
        let layers: LayerImageStore
    }

    private var runContext: RunContext {
        RunContext(originalSize: original?.image.pixelSize ?? .zero, layers: layerImages)
    }

    private static func run(_ op: ChainOp, on st: State, _ ctx: RunContext) throws -> State {
        let it = op.item
        if op.end {
            // the layer's image onto the image below it (only inside its mask, made from the layer's own image)
            guard let below = st.below else { return State(image: st.image, mask: nil) }
            let mask = try layerMask(of: it, image: st.source ?? st.image)
            return State(image: try AstroImage.blend(below: below, above: st.image, mode: it.params["mode"] ?? "normal",
                                                     opacity: layerOpacity(it.params), mask: mask),
                         mask: nil)
        }
        if it.isLayer {
            let src = try layerSource(it.params, layer: it.id, geometry: op.geometry, below: st.image,
                                      originalSize: ctx.originalSize, store: ctx.layers)
            return State(image: src, mask: nil, below: st.image, source: src)
        }
        if it.isMask {
            return State(image: st.image, mask: try ComponentCatalog.makeMask(it.componentId, params: it.params, from: st.image))
        }
        let mask = op.parent == nil ? nil : st.mask
        let out = try ComponentCatalog.apply(it.componentId, params: it.params, to: st.image, mask: mask)
        // a RAW file layer: its own image is the developed one
        let source = st.source.map { $0.isBayer && !out.isBayer ? out : $0 }
        return State(image: out, mask: mask, below: st.below, source: source)
    }

    /// Runs operations; a failing mask or layer skips its processes (a layer that cannot be blended
    /// leaves the image below as it is). Returns the end state, the newest results (at most `keep`,
    /// by chain key) and the entries that failed.
    private static func runAll(_ ops: [ChainOp], from start: State, keep: Int, _ ctx: RunContext,
                               progress: (Int, Int, String) -> Void)
        -> (state: State, made: [(UUID, State)], failed: [UUID], errors: [String]) {
        var st = start
        var made: [(UUID, State)] = []
        var failed: [UUID] = []
        var errors: [String] = []
        var dead = Set<UUID>()
        let count = ops.filter(\.active).count
        var k = 0
        for op in ops {
            let isSnapshot = op.item.componentId == "snapshot.take" && !op.end
            let skipped = !op.active || (op.parent.map { dead.contains($0) } ?? false) || (op.end && dead.contains(op.item.id))
            if isSnapshot && skipped {
                // a switched-off snapshot is not available to the blends after it
                AstroImage.setSnapshot(name: op.item.params["name"] ?? "", image: nil)
            }
            if skipped { if op.active { k += 1 }; continue }
            k += 1
            progress(k, count, op.end ? L("「%@」を重ねる", op.item.title) : op.item.title)
            do {
                st = try run(op, on: st, ctx)
                if isSnapshot { AstroImage.setSnapshot(name: op.item.params["name"] ?? "", image: st.image) }
                made.append((op.key, st))
                if made.count > keep { made.removeFirst() }
            } catch {
                if !failed.contains(op.item.id) { failed.append(op.item.id) }
                errors.append(op.item.title + ": " + error.localizedDescription)
                if op.item.isMask {
                    dead.insert(op.item.id)
                    st = State(image: st.image, mask: nil)
                } else if op.item.isLayer && !op.end {
                    dead.insert(op.item.id)  // its image could not be made: the image stays as it is
                } else if op.end, let below = st.below {
                    st = State(image: below, mask: nil)
                }
            }
        }
        return (st, made, failed, errors)
    }

    /// The state just before chain position `index` (computed from the nearest cached state).
    /// `showing`: a hidden layer computed as if visible.
    private func state(before index: Int, showing: UUID? = nil, _ completion: @escaping (State) -> Void) {
        let c = items.chain(showing: showing)
        guard let known = knownState(before: index, in: c) else { return }
        let (start, from) = known
        let todo = Array(c[from..<max(from, min(index, c.count))])
        if todo.allSatisfy({ !$0.active }) { completion(start); return }
        busy = true
        status = L("直前の画像を計算中…")
        let ctx = runContext
        queue.async {
            let r = WorkspaceModel.runAll(todo, from: start, keep: 2, ctx) { k, n, title in
                let text = L("直前の画像を計算中 (%@/%@) %@", k, n, title)
                DispatchQueue.main.async { self.status = text }
            }
            DispatchQueue.main.async {
                self.busy = false
                self.status = ""
                if !r.errors.isEmpty { self.message = r.errors.joined(separator: " / ") }
                let live = Set(self.chain.map(\.key))
                for (key, s) in r.made where live.contains(key) { self.remember(key, s) }
                completion(r.state)
                self.runIdleActions()
            }
        }
    }

    /// Recomputes the history from chain position `index` to the end
    private func replay(from index: Int, done: String = "") {
        let c = chain
        for op in c[min(index, c.count)...] { dropCache(op.key) }
        guard let known = knownState(before: index, in: c) else { return }
        let (start, from) = known
        let todo = Array(c[from...])
        if todo.allSatisfy({ !$0.active }) {
            current = start
            status = done
            afterReplay()
            return
        }
        let keep = max(1, WorkspaceModel.cacheBudget / max(1, bytes(start)))
        busy = true
        let ctx = runContext
        queue.async {
            let r = WorkspaceModel.runAll(todo, from: start, keep: keep, ctx) { k, n, title in
                let text = L("再計算中 (%@/%@) %@", k, n, title)
                DispatchQueue.main.async { self.status = text }
            }
            DispatchQueue.main.async {
                self.busy = false
                for id in r.failed {
                    self.items.update(id) { $0.enabled = false; $0.failed = true }
                }
                let live = Set(self.chain.map(\.key))
                for (key, s) in r.made where live.contains(key) { self.remember(key, s) }
                self.current = r.state
                self.status = done
                self.message = r.errors.isEmpty ? "" : L("適用できなかった処理を無効にしました — ") + r.errors.joined(separator: " / ")
                self.afterReplay()
                self.runIdleActions()
            }
        }
    }

    /// after recomputing: the preview shows where the next process will go
    private func afterReplay() {
        if let t = targetMaskID, items.first(where: { $0.id == t }) == nil { targetMaskID = nil }
        let ins = insertionPoint(for: nil)
        prepareBase(at: ins.index, inGroup: ins.inGroup)
    }

    /// the layer whose processes chain position `index` is among (or whose blend it is)
    private func layerContaining(_ index: Int) -> HistoryItem? {
        var open: HistoryItem?
        for op in chain.prefix(index) where op.item.isLayer && op.parent == nil {
            open = op.end ? nil : op.item
        }
        return open
    }

    /// base for the active process: the image at that position (inside a mask with the mask; inside a
    /// layer the layer's image with the image below it — a hidden layer is computed as if visible)
    private func prepareBase(at index: Int, inGroup: Bool) {
        let layer = inGroup ? layerContaining(index) : nil
        if let layer, !layer.enabled, active == nil, let cur = current {
            // a hidden layer while nothing is adjusted: the result without it
            setBase(State(image: cur.image, mask: nil))
            return
        }
        if layer == nil, index >= chain.count, let cur = current, !inGroup || cur.mask != nil {
            setBase(inGroup ? cur : State(image: cur.image, mask: nil))
            return
        }
        let showing = layer.flatMap { $0.enabled ? nil : $0.id }
        state(before: index, showing: showing) { [weak self] st in
            guard let self else { return }
            self.setBase(inGroup ? st : State(image: st.image, mask: nil), layer: layer?.id)
        }
    }

    // MARK: processes

    /// Selects a process (added at the end, or into the target mask, when applied)
    func select(_ d: ComponentDescriptor) {
        guard hasImage, !busy else { return }
        if ComponentCatalog.isMaskOperation(d.id) {
            selectMask(MaskKind.all.first { $0.componentId == d.id } ?? MaskKind.all[0])
            return
        }
        if ComponentCatalog.changesGeometry(d.id) {
            selectCrop()
            return
        }
        begin(d, params: [:])
    }

    func selectMask(_ kind: MaskKind) {
        guard hasImage, !busy else { return }
        // a layer is chosen: masks do not go into a layer, so the mask is where the layer is blended
        // (its レイヤーマスク; an existing one is replaced when the new one is set)
        if let t = targetMask, t.isLayer {
            editLayerMask(t.id, kind: kind)
            return
        }
        guard let d = ComponentCatalog.find(kind.componentId) else { return }
        begin(d, params: kind.params)
        maskOperation = kind.id == "brush" ? .paint : .shape
    }

    func selectCrop() {
        guard hasImage, !busy, let d = ComponentCatalog.find("geometry.crop") else { return }
        begin(d, params: [:])
    }

    private func begin(_ d: ComponentDescriptor, params extra: [String: String]) {
        OpLog.write(L("画像の調整"), L("調整を始める: %@", d.name))
        if developFirst(for: [d.id], at: insertionPoint(for: d.id), then: { [weak self] in self?.begin(d, params: extra) }) {
            return
        }
        active = d
        editingID = nil
        editingLayerMaskID = nil
        var p: [String: String] = [:]
        for s in d.params { p[s.key] = s.defaultValue }
        for (k, v) in extra { p[k] = v }
        if d.id == "snapshot.take" && extra["name"] == nil { p["name"] = nextSnapshotName() }
        params = p
        message = ""
        showMask = true
        cropBaseSize = nil
        resultThumbnail = nil
        resultProblem = ""
        if d.id == "repair.heal" { maskOperation = .paint }
        updateTool()
        let ins = insertionPoint(for: d.id)
        prepareBase(at: ins.index, inGroup: ins.inGroup)  // cheap when the base does not change
    }

    /// the image at chain position `index` is still the RAW mosaic (no カラー現像 before it; a
    /// switched-off one counts too: then the user decided, and the process reports the problem).
    /// カラー現像 inside a layer develops the layer's own image (a RAW file), not the image below.
    private func isBayer(before index: Int) -> Bool {
        guard let o = original, o.image.isBayer else { return false }
        let layers = Set(items.filter(\.isLayer).map(\.id))
        return !chain.prefix(index).contains {
            $0.item.componentId == "color.debayer" && !($0.parent.map { layers.contains($0) } ?? false)
        }
    }

    /// RAW: processes that mix neighbouring pixels (sharpening, deconvolution, colour …) need the
    /// developed image; on the mosaic the neighbours are other colours. A カラー現像 entry is added
    /// first (where the process goes; before the target mask), then `then` runs.
    /// false: nothing was needed.
    private func developFirst(for componentIds: [String], at ins: (index: Int, inGroup: Bool),
                              then: @escaping () -> Void) -> Bool {
        // (切り抜き・回転 can only cut a mosaic along its pixels: turning and mirroring need the developed image too)
        guard componentIds.contains(where: { !ComponentCatalog.acceptsBayer($0) || ComponentCatalog.changesGeometry($0) }),
              isBayer(before: ins.index),
              let d = ComponentCatalog.find("color.debayer") else { return false }
        var p: [String: String] = [:]
        for s in d.params { p[s.key] = s.defaultValue }
        let item = HistoryItem(componentId: d.id, title: title(for: d, p), params: p)
        if ins.inGroup, let t = targetMaskID, let g = items.firstIndex(where: { $0.id == t }) {
            items.insert(item, at: g)
        } else {
            items.append(item)
        }
        replay(from: chainIndex(of: item.id) ?? 0,
               done: L("RAW（ベイヤー配列）のままでは色が混ざるため、先に「カラー現像」を入れました（履歴から方式を変えられます）"))
        whenIdle(then)
        return true
    }

    private func updateTool() {
        guard let d = active else { tool = nil; return }
        switch d.id {
        case "mask.shape": tool = MaskShapeTool(model: self)
        case "repair.heal": tool = MaskShapeTool(model: self, brushOnly: true)
        case "geometry.crop": tool = CropTool(model: self)
        default: tool = nil
        }
    }

    /// back to the initial values of the active process
    func resetParams() {
        guard let d = active else { return }
        var p: [String: String] = [:]
        for s in d.params { p[s.key] = s.defaultValue }
        if d.id == "mask.shape" { p["shape"] = params["shape"] ?? "ellipse" }
        if d.id == HistoryItem.layerID {
            for k in ["name", "source", "path"] { p[k] = params[k] ?? p[k] }  // the layer stays the same image
        }
        params = p
        cropBaseSize = nil
        tool?.redraw?()
        update(immediate: true)
    }

    func cancel() {
        OpLog.write(L("画像の調整"), L("キャンセル") + (active.map { ": \($0.name)" } ?? ""))
        endEditing()
        afterReplay()
    }

    /// leaving the active process (another category chosen): changed settings are applied
    func leaveActive() {
        guard let d = active else { return }
        if isEditing || d.params.contains(where: { params[$0.key] != $0.defaultValue && $0.key != "shape" && $0.key != "type" })
            || isMaskProcess || isLayerProcess {
            apply()
        } else {
            cancel()
        }
    }

    func value(_ key: String) -> String { params[key] ?? "" }

    func setValue(_ key: String, _ v: String) {
        guard params[key] != v else { return }
        params[key] = v
        tool?.redraw?()
        update()
    }

    /// several values at once (tools on the image)
    func setValues(_ values: [String: String]) {
        var changed = false
        for (k, v) in values where params[k] != v {
            params[k] = v
            changed = true
        }
        if changed { tool?.redraw?(); update() }
    }

    func binding(_ key: String) -> Binding<String> {
        Binding(get: { self.value(key) }, set: { self.setValue(key, $0) })
    }

    var access: ParamAccess {
        ParamAccess(get: { [weak self] key in self?.value(key) ?? "" }, set: { [weak self] k, v in self?.setValue(k, v) })
    }

    /// Applies the active process: a new entry, or the new settings of the entry being re-adjusted
    func apply() {
        OpLog.write(L("画像の調整"), L("適用") + (active.map { ": \($0.name)" } ?? ""))
        guard let d = active, !busy, hasImage else { return }
        let p = params
        if let lid = editingLayerMaskID {
            setLayerMask(lid, componentId: d.id, params: p)
            return
        }
        if d.id == HistoryItem.layerID {
            if let id = editingID { updateLayer(id, p) } else { addLayer(p) }
            return
        }
        if let id = editingID, let i = chainIndex(of: id) {
            items.update(id) { item in
                item.params = p
                item.enabled = true
                item.failed = false
                if item.isMask { item.title = WorkspaceModel.maskTitle(d.id, p, existing: item.title) }
                if d.id == "snapshot.take" { item.title = L("スナップショット「%@」", p["name"] ?? "") }
            }
            endEditing()
            replay(from: i, done: d.name + L(" の設定を変更しました"))
            return
        }
        if ComponentCatalog.isMaskOperation(d.id) {
            let n = items.filter(\.isMask).count + 1
            let item = HistoryItem(componentId: d.id, title: MaskKind.name(for: d.id, params: p) + " \(n)", params: p)
            items.append(item)
            targetMaskID = item.id
            selection = [item.id]
            endEditing()
            replay(from: chainIndex(of: item.id) ?? 0,
                   done: L("マスク「%@」を追加しました。左の処理を選ぶと、このマスクの中に適用されます", item.title))
            return
        }
        let item = HistoryItem(componentId: d.id, title: title(for: d, p), params: p)
        let ins = insertionPoint(for: d.id)
        if ins.inGroup, let t = targetMaskID, let g = items.firstIndex(where: { $0.id == t }) {
            items[g].children.append(item)
        } else {
            items.append(item)
        }
        selection = [item.id]
        endEditing()
        replay(from: chainIndex(of: item.id) ?? ins.index, done: d.name + L(" を適用しました"))
    }

    // MARK: layers

    /// New layer: a copy of the image (path nil) or an image file. The settings open first
    /// (blend mode, opacity — the preview shows the result); "レイヤーを追加" adds it.
    func newLayer(path: String?) {
        guard hasImage, !busy else { return }
        var p: [String: String] = ["name": L("レイヤー %@", items.filter(\.isLayer).count + 1)]
        if let path {
            p["source"] = "file"
            p["path"] = path
            p["mode"] = "lighten"   // 比較（明）: the usual way to put stars / meteors of another frame on
        }
        begin(ComponentCatalog.layer, params: p)
    }

    func chooseLayerFile() {
        FilePanel.open(message: L("レイヤーとして重ねる画像（FITS・TIFF・カメラRAW・DNG・JPEG・PNG）を選んでください"), photos: true) { urls in
            if self.active != nil { self.leaveActive() }
            self.whenIdle { [weak self] in self?.newLayer(path: urls[0].path) }
        }
    }

    /// reads the file of a layer (on the queue): whether it is a RAW mosaic (then カラー現像 goes into
    /// the layer first). Errors keep the settings open.
    private func readLayerFile(_ id: UUID, _ p: [String: String], _ then: @escaping (Bool) -> Void) {
        guard p["source"] == "file" else { then(false); return }
        busy = true
        status = L("レイヤーの画像を読み込み中…")
        let store = layerImages, path = p["path"] ?? ""
        queue.async {
            var bayer = false
            var failure = ""
            do { bayer = try store.image(layer: id, path: path).isBayer } catch { failure = error.localizedDescription }
            DispatchQueue.main.async {
                self.busy = false
                self.status = ""
                if failure.isEmpty {
                    then(bayer)
                } else {
                    self.message = L("レイヤーの画像を読み込めません: ") + failure
                }
                self.runIdleActions()
            }
        }
    }

    private func addLayer(_ p: [String: String]) {
        let id = UUID()
        readLayerFile(id, p) { [weak self] bayer in
            guard let self else { return }
            var q = p
            let name = (q["name"] ?? "").trimmingCharacters(in: .whitespaces)
            if name.isEmpty { q["name"] = L("レイヤー %@", self.items.filter(\.isLayer).count + 1) }
            var item = HistoryItem(id: id, componentId: HistoryItem.layerID, title: q["name"] ?? L("レイヤー"), params: q)
            if bayer { item.children = [.process("color.debayer")] }
            self.items.append(item)
            self.targetMaskID = id
            self.selection = [id]
            self.endEditing()
            self.replay(from: self.chainIndex(of: id) ?? 0,
                        done: L("レイヤー「%@」を追加しました。左の処理を選ぶと、このレイヤーの画像に適用されます", item.title)
                            + (bayer ? L("（RAW のため、先にカラー現像を入れました）") : ""))
        }
    }

    private func updateLayer(_ id: UUID, _ p: [String: String]) {
        guard let old = items.find(id) else { return }
        let sourceChanged = old.params["source"] != p["source"] || (p["source"] == "file" && old.params["path"] != p["path"])
        if sourceChanged { layerImages.forget(layer: id) }
        let commit: (Bool) -> Void = { [weak self] bayer in
            guard let self else { return }
            var title = old.title
            self.items.update(id) { item in
                // the settings panel holds the layer's own settings: its mask stays
                var q = p
                for (k, v) in old.params where k == "mask" || k == "maskOn" || k.hasPrefix("m.") { q[k] = v }
                item.params = q
                item.failed = false
                let name = (p["name"] ?? "").trimmingCharacters(in: .whitespaces)
                if !name.isEmpty { item.title = name }
                if bayer && item.children.first?.componentId != "color.debayer" {
                    item.children.insert(.process("color.debayer"), at: 0)
                }
                title = item.title
            }
            self.endEditing()
            let start = self.chainIndex(of: id) ?? 0
            self.replay(from: sourceChanged ? start : (self.endIndex(of: id) ?? start),
                        done: L("レイヤー「%@」の設定を変更しました", title))
        }
        if sourceChanged { readLayerFile(id, p, commit) } else { commit(false) }
    }

    // MARK: layer masks

    /// Draws the mask of a layer (kind: a new mask of this kind, nil: the layer's mask as it is). The
    /// preview shows the layer blended inside the mask; "レイヤーマスクを設定" keeps it.
    func editLayerMask(_ layerID: UUID, kind: MaskKind? = nil) {
        OpLog.write(L("画像の調整"), L("レイヤーマスクを編集") + (kind.map { ": \($0.name)" } ?? ""))
        guard hasImage, !busy, let layer = items.find(layerID), layer.isLayer else { return }
        if active != nil {  // other settings open: kept first
            leaveActive()
            whenIdle { [weak self] in self?.editLayerMask(layerID, kind: kind) }
            return
        }
        let current = layer.layerMask
        let componentId = kind?.componentId ?? current?.componentId ?? "mask.shape"
        guard let d = ComponentCatalog.find(componentId) else { return }
        var p: [String: String] = [:]
        for s in d.params { p[s.key] = s.defaultValue }
        if let kind {
            for (k, v) in kind.params { p[k] = v }
        } else if let current {
            for (k, v) in current.params { p[k] = v }
        }
        active = d
        editingID = nil
        editingLayerMaskID = layerID
        params = p
        message = ""
        showMask = true
        cropBaseSize = nil
        resultThumbnail = nil
        resultProblem = ""
        targetMaskID = layerID
        maskOperation = p["shape"] == "brush" ? .paint : .shape
        updateTool()
        prepareBase(at: endIndex(of: layerID) ?? (chainIndex(of: layerID) ?? 0), inGroup: true)
    }

    private func setLayerMask(_ layerID: UUID, componentId: String, params p: [String: String]) {
        var title = ""
        items.update(layerID) { item in
            for k in item.params.keys where k.hasPrefix("m.") { item.params[k] = nil }
            item.params["mask"] = componentId
            item.params["maskOn"] = "true"
            for (k, v) in p { item.params["m." + k] = v }
            title = item.title
        }
        endEditing()
        replay(from: endIndex(of: layerID) ?? 0, done: L("レイヤー「%@」のマスクを設定しました", title))
    }

    /// removes (nil) or switches the mask of a layer on / off
    func setLayerMaskOn(_ layerID: UUID, _ on: Bool?) {
        guard !busy, let layer = items.find(layerID), layer.layerMask != nil else { return }
        items.update(layerID) { item in
            if let on {
                item.params["maskOn"] = on ? "true" : "false"
            } else {
                for k in item.params.keys where k.hasPrefix("m.") { item.params[k] = nil }
                item.params["mask"] = nil
                item.params["maskOn"] = nil
            }
        }
        endEditing()
        let what = on == nil ? L("削除しました") : (on! ? L("オンにしました") : L("オフにしました"))
        replay(from: endIndex(of: layerID) ?? 0, done: L("レイヤー「%@」のマスクを", layer.title) + what)
    }

    private static func maskTitle(_ id: String, _ p: [String: String], existing: String) -> String {
        // keep the number of the mask ("楕円 2" stays "… 2")
        let number = existing.split(separator: " ").last.flatMap { Int($0) }
        let name = MaskKind.name(for: id, params: p)
        return number.map { "\(name) \($0)" } ?? name
    }

    // MARK: effects and library

    /// Applies a set of processes (effect or library entry): into the target mask, or at the end
    func applySet(_ set: ProcessSet) {
        OpLog.write(L("画像の調整"), L("処理のセットを適用: %@", set.name))
        guard hasImage else { return }
        if active != nil { leaveActive() }
        guard !busy else { whenIdle { [weak self] in self?.applySet(set) }; return }
        // RAW: the processes of the set before its own カラー現像 (if it has one) need the developed image
        let ids = set.items.filter(\.enabled).flatMap { [$0.componentId] + $0.children.map(\.componentId) }
        let before = Array(ids.prefix(ids.firstIndex(of: "color.debayer") ?? ids.count))
        if developFirst(for: before, at: insertionPoint(for: nil), then: { [weak self] in self?.applySet(set) }) { return }
        let fresh = set.items.map { $0.withNewIDs() }
        guard !fresh.isEmpty else { return }
        let firstID = fresh[0].id
        if let t = targetMaskID, let g = items.firstIndex(where: { $0.id == t }) {
            // processes go into the mask / layer, masks and layers of the set stay on the top level
            items[g].children.append(contentsOf: fresh.filter { !WorkspaceModel.topLevelOnly($0.componentId) })
            items.append(contentsOf: fresh.filter { WorkspaceModel.topLevelOnly($0.componentId) })
        } else {
            items.append(contentsOf: fresh)
        }
        let indices = fresh.compactMap { chainIndex(of: $0.id) }
        selection = Set(fresh.map(\.id))
        replay(from: indices.min() ?? chainIndex(of: firstID) ?? 0,
               done: L("「%@」を適用しました（%@ 件。履歴から個別に再調整できます）", set.name, fresh.count))
    }

    /// Saves entries as a named set in the library (selected entries, or all enabled entries)
    func saveSet(name: String, note: String, selectedOnly: Bool) {
        var list: [HistoryItem]
        if selectedOnly && !selection.isEmpty {
            list = []
            for t in items {
                if selection.contains(t.id) {
                    list.append(t)
                } else {
                    // single processes chosen inside a mask are saved on their own
                    list.append(contentsOf: t.children.filter { selection.contains($0.id) })
                }
            }
        } else {
            list = items
        }
        list = list.filter(\.enabled).map { item in
            var c = item
            c.children = c.children.filter(\.enabled)
            return c
        }
        guard !list.isEmpty else { message = L("保存する処理がありません"); return }
        do {
            try library.add(ProcessSet(name: name, note: note, items: list, icon: "books.vertical"))
            status = L("ライブラリに「%@」を保存しました", name)
        } catch {
            message = L("ライブラリに保存できません: ") + error.localizedDescription
        }
    }

    // MARK: previews

    /// blend mode and opacity of the layer the base is in (nil: not in a layer)
    private var layerBlend: (mode: String, opacity: Double)? {
        guard let l = baseLayer else { return nil }
        return (l.params["mode"] ?? "normal", WorkspaceModel.layerOpacity(l.params))
    }

    /// the settings of an existing layer are adjusted and its image stays the same (the preview can
    /// blend the base image of the layer)
    private func isSameLayerSource(_ p: [String: String]) -> Bool {
        guard let id = editingID, let l = items.find(id), l.isLayer, belowPreview != nil else { return false }
        return l.params["source"] == p["source"] && (p["source"] != "file" || l.params["path"] == p["path"])
    }

    /// The image the process is applied to changed: new downscaled preview, overview and histogram.
    /// `layer`: the base is inside this layer (its image; `st.below` is the image below it).
    private func setBase(_ st: State?, layer: UUID? = nil) {
        baseLayerID = layer
        // the layer's mask (made from the layer image of the base)
        let maskSpec = st?.below == nil ? nil : layer.flatMap { items.find($0) }?.activeLayerMask
        let maskKey = maskSpec.map { $0.componentId + ComponentCatalog.json($0.params) } ?? ""
        if let st, let b = base, st.image === b.image, st.mask === b.mask, st.below === b.below, st.source === b.source,
           preview != nil, maskKey == baseMaskKey {
            base = st
            refreshBase()
            return
        }
        base = st
        baseMaskKey = maskKey
        guard let st else {
            preview = nil
            maskPreview = nil
            belowAligned = nil
            belowPreview = nil
            shownPreview = nil
            baseMaskFull = nil
            baseMaskPreview = nil
            sourcePreview = nil
            content = nil
            histogramData = nil
            return
        }
        documentInfo = st.image.info.summary
        let img = st.image, mask = st.mask, below = st.below
        let own = st.source.flatMap { $0 === img ? nil : $0 }  // the layer's own image (when processes changed it)
        queue.async {
            let pv = AstroImage.preview(of: img, maxDimension: WorkspaceModel.previewSize)
            let mpv = mask.flatMap { m -> AstroImage? in
                guard let p = pv else { return nil }
                // the mask preview must have exactly the size of the image preview
                let mp = AstroImage.preview(of: m, maxDimension: WorkspaceModel.previewSize)
                return mp?.crop(CGRect(origin: .zero, size: p.pixelSize))
            }
            // inside a layer: the image below in the size of the layer image (full and preview)
            var aligned: AstroImage?
            var bpv: AstroImage?
            if let below, let p = pv {
                let z = img.pixelSize
                aligned = below.pixelSize == z ? below : below.resized(width: Int(z.width), height: Int(z.height))
                bpv = aligned.flatMap { AstroImage.preview(of: $0, maxDimension: WorkspaceModel.previewSize) }
                if let b = bpv, b.pixelSize != p.pixelSize {
                    bpv = b.resized(width: Int(p.pixelSize.width), height: Int(p.pixelSize.height))
                }
            }
            let spv = own.flatMap { o -> AstroImage? in
                guard let p = pv else { return nil }
                return AstroImage.preview(of: o, maxDimension: WorkspaceModel.previewSize)?.crop(CGRect(origin: .zero, size: p.pixelSize))
            }
            var lmFull: AstroImage?, lmPv: AstroImage?
            if let maskSpec, let p = pv {
                lmFull = try? ComponentCatalog.makeMask(maskSpec.componentId, params: maskSpec.params, from: own ?? img)
                lmPv = lmFull.flatMap { AstroImage.preview(of: $0, maxDimension: WorkspaceModel.previewSize) }?
                    .crop(CGRect(origin: .zero, size: p.pixelSize))
            }
            DispatchQueue.main.async {
                guard self.base?.image === img, self.baseMaskKey == maskKey else { return }  // changed again meanwhile
                self.preview = pv
                self.maskPreview = mpv
                self.belowAligned = aligned
                self.belowPreview = bpv
                self.baseMaskFull = lmFull
                self.baseMaskPreview = lmPv
                self.sourcePreview = spv
                self.refreshBase()
            }
        }
    }

    private static func inputStretch(_ img: AstroImage, _ mode: EditorDisplay) -> ASDisplayStretch {
        switch mode {
        case .asIs: return DisplayStretchDefaults.linear
        case .stretch: return img.displayStretch(color: true, stretch: .autoLinked)
        case .automatic: return img.displayStretch(color: true, stretch: .automatic)
        }
    }

    private static func outputStretch(_ out: AstroImage, input: ASDisplayStretch, _ mode: EditorDisplay) -> ASDisplayStretch {
        switch mode {
        case .asIs: return DisplayStretchDefaults.linear
        case .stretch: return input
        case .automatic: return out.isDisplayReferred ? DisplayStretchDefaults.linear : input
        }
    }

    /// overview of the base image (the "before" picture). Inside a layer it is the layer blended onto
    /// the image below (while the layer's own settings are adjusted: the image below without it).
    private func refreshBase() {
        guard let pv = preview else { return }
        let mode = display, mask = maskPreview
        let below = belowPreview, blend = layerBlend, showBelow = isLayerProcess || isLayerMaskEditing
        let layerMask = baseMaskPreview
        // red overlay: the mask, inside a layer its layer mask (while it is drawn the new one is shown)
        let overlayMask = mask ?? (isLayerMaskEditing ? nil : layerMask)
        let insideTitle = mask != nil ? L("マスクの中") : L("レイヤーマスクの中")
        queue.async {
            var shown: AstroImage?
            if let below {
                if showBelow {
                    shown = below
                } else if let blend {
                    shown = try? AstroImage.blend(below: below, above: pv, mode: blend.mode, opacity: blend.opacity,
                                                  mask: layerMask)
                }
            }
            let view = shown ?? pv
            let st = WorkspaceModel.inputStretch(view, mode)
            let size = pv.pixelSize
            let whole = CGRect(origin: .zero, size: size)
            let cg = view.renderRegion(whole, width: Int(size.width), height: Int(size.height), color: true, stretch: st)
            let ov = overlayMask?.renderMaskOverlay(whole, width: Int(size.width), height: Int(size.height))
            let hist = pv.histogram(bins: 256)       // input of the process (curves / levels editors)
            let hist4 = view.histogram4(bins: 256)
            let inside = overlayMask.map { view.histogram4(bins: 256, mask: $0) }
            DispatchQueue.main.async {
                guard self.preview === pv else { return }
                self.shownPreview = shown
                self.beforeStretch = st
                self.beforeOverview = cg
                self.overlayOverview = ov
                self.histogram = hist
                self.displayNote = (st.linear == 1 ? L("値のまま表示")
                                    : st.camera == 1 ? L("RAW をカメラの仕上がりに近い見え方で表示")
                                    : L("リニア画像のため表示用に引き伸ばし"))
                    + (view.displaysCameraWhiteBalance ? L("・カメラの色で表示（データは未補正）") : "")
                if self.active == nil {
                    self.histogramData = hist4
                    self.setMaskHistogram(inside, insideTitle)
                    self.refreshAfter()
                } else {
                    self.update(immediate: true)
                }
            }
        }
    }

    private func setMaskHistogram(_ inside: (histogram: HistogramData, coverage: Double)?, _ title: String) {
        maskHistogram = inside?.histogram
        maskHistogramTitle = inside.map { title + String(format: L("（画像の %.0f%%）"), $0.coverage * 100) } ?? ""
    }

    /// no active process: the viewer shows the image only
    private func refreshAfter() {
        afterOverview = nil
        afterStretch = beforeStretch
        publish()
    }

    func update(immediate: Bool = false) {
        if isGeometryProcess && !immediate {
            // the frame being dragged: the picture of the result follows it (waiting for the finger to rest, it
            // stayed empty), one after the other
            if geometryComputing { geometryAgain = true; return }
            if pending != nil { return }
        }
        pending?.cancel()
        let work = DispatchWorkItem { [weak self] in
            self?.pending = nil
            self?.compute()
        }
        pending = work
        DispatchQueue.main.asyncAfter(deadline: .now() + (immediate ? 0 : 0.06), execute: work)
    }

    private func compute() {
        guard let d = active, let pv = preview else { return }
        let p = params, mask = maskPreview, mode = display
        // inside a layer the result is shown blended onto the image below
        let below = belowPreview, shownBase = shownPreview, blend = layerBlend
        let isLayer = d.id == HistoryItem.layerID
        let sameSource = isLayer && isSameLayerSource(p)
        let geometry: [HistoryItem] = !isLayer ? [] : (editingID.flatMap { id in
            chain.first { $0.item.id == id && !$0.end }?.geometry
        } ?? items.filter { $0.enabled && ComponentCatalog.changesGeometry($0.componentId) })
        let hasOwnProcesses = isLayer && !(editingID.flatMap { items.find($0) }?.children.isEmpty ?? true)
        let originalSize = original?.image.pixelSize ?? .zero
        let store = layerImages
        let layerMask = baseMaskPreview, drawingLayerMask = isLayerMaskEditing
        let ownPreview = isLayerMaskEditing ? sourcePreview : nil  // a layer mask is made from the layer's own image
        // the layer settings with another image: its mask is made from that image
        let settingsMask = isLayer ? editingID.flatMap { items.find($0) }?.activeLayerMask : nil
        generation += 1
        let gen = generation
        previewBusy = true
        let geometryChange = ComponentCatalog.changesGeometry(d.id)
        geometryComputing = geometryChange
        geometryAgain = false
        queue.async {
            let inSt = WorkspaceModel.inputStretch(shownBase ?? pv, mode)
            var after: CGImage?
            var afterSt = DisplayStretchDefaults.linear
            var overlay: CGImage?
            var msg = ""
            var curves: [Int: [Float]] = [:]
            var hist: HistogramData?
            var inside: (histogram: HistogramData, coverage: Double)?  // the part inside the mask
            var insideTitle = mask != nil ? L("マスクの中") : L("レイヤーマスクの中")
            var thumb: CGImage?
            let size = pv.pixelSize
            let whole = CGRect(origin: .zero, size: size)
            do {
                if ComponentCatalog.isMaskOperation(d.id) {
                    let m = try ComponentCatalog.makeMask(d.id, params: p, from: ownPreview ?? pv)
                    if let m {
                        overlay = m.renderMaskOverlay(whole, width: Int(size.width), height: Int(size.height))
                    }
                    if drawingLayerMask, let below, let blend {
                        // the mask of a layer: the layer blended inside it
                        let out = try AstroImage.blend(below: below, above: pv, mode: blend.mode, opacity: blend.opacity, mask: m)
                        afterSt = WorkspaceModel.outputStretch(out, input: inSt, mode)
                        after = out.renderRegion(whole, width: Int(size.width), height: Int(size.height), color: true,
                                                 stretch: afterSt)
                        hist = out.histogram4(bins: 256)
                        inside = m.map { out.histogram4(bins: 256, mask: $0) }
                        insideTitle = L("描いているレイヤーマスクの中")
                    } else {
                        hist = pv.histogram4(bins: 256)
                        inside = m.map { pv.histogram4(bins: 256, mask: $0) }
                        insideTitle = L("描いているマスクの中")
                    }
                } else if ComponentCatalog.changesGeometry(d.id) {
                    // crop / rotate: the frame is drawn over the image; the result is shown as a picture
                    let out = try ComponentCatalog.apply(d.id, params: p, to: pv)
                    hist = out.histogram4(bins: 256)
                    let st = WorkspaceModel.outputStretch(out, input: inSt, mode)
                    let z = out.pixelSize
                    thumb = out.renderRegion(CGRect(origin: .zero, size: z), width: Int(z.width), height: Int(z.height),
                                             color: true, stretch: st)
                } else if isLayer {
                    // the layer's settings: its image blended onto the image below (a new layer: onto the image)
                    let under = below ?? pv
                    let layerImage: AstroImage
                    if sameSource {
                        layerImage = pv
                    } else if p["source"] == "file" {
                        let key = (p["path"] ?? "") + "|" + geometry.map { $0.id.uuidString + ComponentCatalog.json($0.params) }.joined()
                        layerImage = try store.preview(key: key) {
                            let src = try WorkspaceModel.layerSource(p, layer: nil, geometry: geometry, below: under,
                                                                     originalSize: originalSize, store: store)
                            guard var small = AstroImage.preview(of: src, maxDimension: WorkspaceModel.previewSize) else {
                                throw CoreError(message: L("レイヤーの画像のプレビューを作れません"))
                            }
                            if small.isBayer {
                                small = try ComponentCatalog.apply("color.debayer", params: HistoryItem.process("color.debayer").params,
                                                                   to: small)
                            }
                            return small
                        }
                        if hasOwnProcesses { msg = L("プレビューは、レイヤーの中の処理をかける前の画像を重ねています") }
                    } else {
                        layerImage = under
                    }
                    var lm = sameSource ? layerMask : nil
                    if !sameSource, let settingsMask {
                        lm = try? ComponentCatalog.makeMask(settingsMask.componentId, params: settingsMask.params, from: layerImage)
                    }
                    let out = try AstroImage.blend(below: under, above: layerImage, mode: p["mode"] ?? "normal",
                                                   opacity: WorkspaceModel.layerOpacity(p), mask: lm)
                    afterSt = WorkspaceModel.outputStretch(out, input: inSt, mode)
                    after = out.renderRegion(whole, width: Int(size.width), height: Int(size.height), color: true,
                                             stretch: afterSt)
                    hist = out.histogram4(bins: 256)
                    inside = lm.map { out.histogram4(bins: 256, mask: $0) }
                    insideTitle = L("レイヤーマスクの中")
                } else {
                    var out = try ComponentCatalog.apply(d.id, params: p, to: pv, mask: mask)
                    // what the process says (e.g. why it changed nothing)
                    msg = ComponentCatalog.lastMessages().replacingOccurrences(of: "\n", with: L("　"))
                    if let below, let blend {
                        out = try AstroImage.blend(below: below, above: out, mode: blend.mode, opacity: blend.opacity,
                                                   mask: layerMask)
                    }
                    afterSt = WorkspaceModel.outputStretch(out, input: inSt, mode)
                    after = out.renderRegion(whole, width: Int(size.width), height: Int(size.height), color: true,
                                             stretch: afterSt)
                    hist = out.histogram4(bins: 256)
                    inside = (mask ?? layerMask).map { out.histogram4(bins: 256, mask: $0) }
                }
            } catch {
                msg = error.localizedDescription
            }
            for ch in 0...3 where !isLayer {
                if let c = ComponentCatalog.transferCurve(d.id, params: p, input: pv, channel: ch) { curves[ch] = c }
            }
            DispatchQueue.main.async {
                guard gen == self.generation else { return }
                self.previewBusy = false
                self.afterOverview = after
                self.afterStretch = afterSt
                if ComponentCatalog.isMaskOperation(d.id) { self.overlayOverview = overlay }
                self.geometryComputing = false
                if geometryChange && self.isGeometryProcess {
                    self.resultThumbnail = thumb
                    self.resultProblem = thumb == nil ? msg : ""
                }
                self.curves = curves
                if let hist { self.histogramData = hist }
                self.setMaskHistogram(inside, insideTitle)
                self.message = msg
                // (the frame moved: the picture below it stays the same one)
                if !geometryChange || self.content == nil || self.content?.before !== self.beforeOverview { self.publish() }
                if geometryChange && self.geometryAgain && self.isGeometryProcess { self.update() }
            }
        }
    }

    private func publish() {
        guard let st = base, beforeOverview != nil else { content = nil; return }
        contentID += 1
        content = ViewerContent(id: contentID, imageSize: st.image.pixelSize, after: afterOverview ?? beforeOverview,
                                before: beforeOverview, overlay: overlayOverview)
    }

    /// Detail tile: the visible part of the full-resolution image, processed with the current settings
    func renderDetail(_ id: Int, _ rect: CGRect, _ density: CGFloat, _ completion: @escaping (DetailTile?) -> Void) {
        guard id == contentID, let step = base else { completion(nil); return }
        let d = active.flatMap { ComponentCatalog.changesGeometry($0.id) ? nil : $0 }
        let p = params, stats = preview
        let beforeSt = beforeStretch, afterSt = afterStretch
        let belowFull = belowAligned, blend = layerBlend, maskFull = baseMaskFull
        let layerSettings = isLayerProcess, sameSource = isLayerProcess && isSameLayerSource(p)
        let drawingLayerMask = isLayerMaskEditing, ownStats = sourcePreview
        let serial = detailSerial.next()
        let counter = detailSerial
        let margin = CGFloat(d.map {
            $0.id == HistoryItem.layerID ? 0 : max(8, ComponentCatalog.contextMargin($0.id, params: p))
        } ?? 0)
        let request = rect.insetBy(dx: -margin, dy: -margin).integral
        // a layer's new file is not cut out at full size here: the overview shows it
        let overviewOnly = layerSettings && !sameSource && p["source"] == "file"
        queue.async {
            guard counter.isCurrent(serial), !overviewOnly else { DispatchQueue.main.async { completion(nil) }; return }
            guard let cut = step.image.detailRegion(request, stats: stats) else {
                DispatchQueue.main.async { completion(nil) }
                return
            }
            let crop = cut.image, region = cut.rect
            let maskCrop = step.mask?.crop(region)
            let local = rect.offsetBy(dx: -region.minX, dy: -region.minY)
            let tw = max(1, Int((rect.width * density).rounded(.up)))
            let th = max(1, Int((rect.height * density).rounded(.up)))
            // inside a layer: shown blended onto the same part of the image below
            let belowCrop = belowFull?.crop(region)
            let maskCut = maskFull?.crop(region)  // the layer's mask there
            func shown(_ img: AstroImage) -> AstroImage {
                guard let belowCrop, let blend,
                      let c = try? AstroImage.blend(below: belowCrop, above: img, mode: blend.mode, opacity: blend.opacity,
                                                    mask: maskCut) else {
                    return img
                }
                return c
            }
            var tile = DetailTile(contentID: id, rect: rect)
            tile.before = (layerSettings || drawingLayerMask ? (belowCrop ?? crop) : shown(crop))
                .renderRegion(local, width: tw, height: th, color: true, stretch: beforeSt)
            if let d {
                if d.id == HistoryItem.layerID {
                    let under = belowCrop ?? crop
                    if let out = try? AstroImage.blend(below: under, above: sameSource ? crop : under, mode: p["mode"] ?? "normal",
                                                       opacity: WorkspaceModel.layerOpacity(p), mask: sameSource ? maskCut : nil) {
                        tile.after = out.renderRegion(local, width: tw, height: th, color: true, stretch: afterSt)
                    }
                    if sameSource { tile.overlay = maskCut?.renderMaskOverlay(local, width: tw, height: th) }
                } else if ComponentCatalog.isMaskOperation(d.id) {
                    // a layer mask: made from the layer's own image (same size, the same part of it)
                    let own = drawingLayerMask ? step.source.flatMap { $0 === step.image ? nil : $0 } : nil
                    let from = own.flatMap { $0.detailRegion(request, stats: ownStats ?? stats)?.image } ?? crop
                    let m = try? ComponentCatalog.makeMask(d.id, params: p, from: from)
                    if let m {
                        tile.overlay = m.renderMaskOverlay(local, width: tw, height: th)
                    }
                    if drawingLayerMask, let belowCrop, let blend,
                       let out = try? AstroImage.blend(below: belowCrop, above: crop, mode: blend.mode, opacity: blend.opacity,
                                                       mask: m) {
                        tile.after = out.renderRegion(local, width: tw, height: th, color: true, stretch: afterSt)
                    }
                } else if let out = try? ComponentCatalog.apply(d.id, params: p, to: crop, mask: maskCrop) {
                    tile.after = shown(out).renderRegion(local, width: tw, height: th, color: true, stretch: afterSt)
                    tile.overlay = (maskCrop ?? maskCut)?.renderMaskOverlay(local, width: tw, height: th)
                }
            } else {
                tile.overlay = (maskCrop ?? maskCut)?.renderMaskOverlay(local, width: tw, height: th)
            }
            DispatchQueue.main.async { completion(tile) }
        }
    }

    /// Luminance under a click (for "point" parameters)
    func luminance(at p: CGPoint) -> Float? {
        guard let pv = preview, let step = base else { return nil }
        let full = step.image.pixelSize, size = pv.pixelSize
        guard full.width > 0, full.height > 0 else { return nil }
        return pv.luminance(x: Int(p.x * size.width / full.width), y: Int(p.y * size.height / full.height))
    }

    // MARK: multi-file composites

    /// Runs a composite of several files and opens the result
    func composite(files: [String], component: ComponentDescriptor, params: [String: String]) {
        OpLog.write(L("画像の調整"), L("複数ファイルの合成: %@  %@ 枚", component.name, files.count))
        guard !files.isEmpty || !component.isTransform, !busy else { return }
        busy = true
        status = component.name + "…"
        message = ""
        let token = CancelToken()
        compositeToken = token
        queue.async {
            let core = CorePipeline(defaultSteps: false)
            let tmp = (NSTemporaryDirectory() as NSString).appendingPathComponent("AstroStudioCompose")
            core.outputDirectory = tmp
            core.outputMode = "overwrite"
            if !files.isEmpty {
                let s0 = core.addStep("input.files", at: nil)
                core.setParam(s0, "lights", files.joined(separator: "\n"))
                core.setParam(s0, "fit", "true")  // (photos: upright and across, HEIC and RAW …)
                if params["align"] == "stars" {
                    core.addStep("register.stars", at: nil)
                }
            }
            let s1 = core.addStep(component.id, at: nil)
            for (k, v) in params { core.setParam(s1, k, v) }
            let outcome = core.run(token: token, progress: { fraction, text in
                DispatchQueue.main.async { self.status = "\(component.name)  \(Int(fraction * 100))%  \(text)" }
            }, log: { level, text in
                if level >= 1 { DispatchQueue.main.async { self.message = text } }
            })
            var result: AstroImage?
            var failure = ""
            switch outcome {
            case .ok:
                do { result = try core.image(target: resultTarget, index: 0) } catch { failure = error.localizedDescription }
            case .cancelled: failure = L("中止しました")
            case .failed(let m): failure = m
            }
            DispatchQueue.main.async {
                self.busy = false
                self.compositeToken = nil
                if let result {
                    self.start(result, title: component.name + (files.isEmpty ? "" : L("（%@ 枚）", files.count)), source: "")
                    self.status = component.name + L(" が完了しました")
                } else {
                    self.status = ""
                    self.message = failure
                    // (the line below the image is easily missed on a phone)
                    if !token.isCancelled { PlatformAlert.show(L("合成できませんでした"), failure) }
                }
            }
        }
    }

    func cancelComposite() { compositeToken?.cancel() }
}
