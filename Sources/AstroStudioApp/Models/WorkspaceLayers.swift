import CoreGraphics
import Foundation

/// Images of the layers that come from image files (レイヤー of the workspace).
///  - a layer keeps the image it was given (read once from its file, or from the AstroStudio file it
///    was saved in), so the document stays the same when the file is moved or changed
///  - a few files are kept for the preview while a layer's file is being chosen
/// Thread-safe (the workspace queue reads, the main thread changes the layers).
final class LayerImageStore {
    private let lock = NSLock()
    private var byLayer: [UUID: AstroImage] = [:]
    private var byPath: [String: AstroImage] = [:]
    private var pathOrder: [String] = []
    private var previews: [String: AstroImage] = [:]   // downscaled layer images (preview of a new layer)
    private var previewOrder: [String] = []

    /// the image of a layer: the one it already has, otherwise read from `path` (and kept for it)
    func image(layer: UUID?, path: String) throws -> AstroImage {
        lock.lock()
        if let layer, let img = byLayer[layer] {
            lock.unlock()
            return img
        }
        lock.unlock()
        let img = try file(path)
        if let layer {
            lock.lock()
            byLayer[layer] = img
            lock.unlock()
        }
        return img
    }

    /// what a layer has (nil: not read yet)
    func current(layer: UUID) -> AstroImage? {
        lock.lock()
        defer { lock.unlock() }
        return byLayer[layer]
    }

    /// the file of the layer changed (or the layer was deleted)
    func forget(layer: UUID) {
        lock.lock()
        byLayer[layer] = nil
        lock.unlock()
    }

    /// another document: its layers (images stored in the AstroStudio file)
    func reset(_ layers: [UUID: AstroImage]) {
        lock.lock()
        byLayer = layers
        previews = [:]
        previewOrder = []
        lock.unlock()
    }

    /// downscaled image for the preview, cached under `key` (path and the crop before the layer)
    func preview(key: String, make: () throws -> AstroImage) rethrows -> AstroImage {
        lock.lock()
        if let p = previews[key] {
            lock.unlock()
            return p
        }
        lock.unlock()
        let p = try make()
        lock.lock()
        previews[key] = p
        previewOrder.removeAll { $0 == key }
        previewOrder.append(key)
        while previewOrder.count > 4 { previews[previewOrder.removeFirst()] = nil }
        lock.unlock()
        return p
    }

    private func file(_ path: String) throws -> AstroImage {
        guard !path.isEmpty else { throw CoreError(message: L("重ねる画像ファイルを指定してください")) }
        lock.lock()
        if let img = byPath[path] {
            pathOrder.removeAll { $0 == path }
            pathOrder.append(path)
            lock.unlock()
            return img
        }
        lock.unlock()
        let img = try AstroImage.load(path: path)
        lock.lock()
        byPath[path] = img
        pathOrder.removeAll { $0 == path }
        pathOrder.append(path)
        while pathOrder.count > 3 { byPath[pathOrder.removeFirst()] = nil }  // the layers keep their own
        lock.unlock()
        return img
    }
}

extension WorkspaceModel {
    /// the mask of a layer made from its image (nil: it has none, or it is off)
    static func layerMask(of layer: HistoryItem, image: AstroImage) throws -> AstroImage? {
        guard let m = layer.activeLayerMask else { return nil }
        return try ComponentCatalog.makeMask(m.componentId, params: m.params, from: image)
    }

    /// opacity of a layer (0...1)
    static func layerOpacity(_ p: [String: String]) -> Double {
        min(1, max(0, (Double(p["opacity"] ?? "100") ?? 100) / 100))
    }

    /// The image of a layer: a copy of the image below, or its file (crop / rotate entries before the
    /// layer are applied to a file of the original's size, so it stays in register).
    /// `layer`: the layer keeps the file it read (nil: preview of a new layer).
    static func layerSource(_ params: [String: String], layer: UUID?, geometry: [HistoryItem], below: AstroImage,
                            originalSize: CGSize, store: LayerImageStore) throws -> AstroImage {
        guard params["source"] == "file" else { return below }
        var img = try store.image(layer: layer, path: params["path"] ?? "")
        if !geometry.isEmpty && img.pixelSize == originalSize {
            for g in geometry { img = try ComponentCatalog.apply(g.componentId, params: g.params, to: img) }
        }
        return img
    }

    /// the processes of a set or a sequence step list for a layer (イメージブレンド and スナップショット
    /// do the same in the processing sequence); nil: cannot be expressed there (RAW file layer)
    static func sequenceSteps(ofLayer t: HistoryItem) -> [(String, [String: String])]? {
        let kids = t.children.filter(\.enabled)
        let key = String(t.id.uuidString.prefix(8))
        let below = "layer-\(key)-below", above = "layer-\(key)"
        var list: [(String, [String: String])] = [("snapshot.take", ["name": below])]
        if t.isFileLayer {
            // a RAW file needs its own development, which the sequence cannot do for a second image
            if kids.contains(where: { $0.componentId == "color.debayer" }) { return nil }
            list.append(("math.pixel", ["expr": "s", "source": "file", "path": t.params["path"] ?? ""]))
        }
        list.append(contentsOf: kids.map { ($0.componentId, $0.params) })
        list.append(("snapshot.take", ["name": above]))
        list.append(("math.pixel", ["expr": "s", "source": "snapshot", "snapshot": below]))
        // レイヤーマスク: the blend only inside it (a star / brightness mask is made from the image
        // below there: the sequence has only one current image)
        let mask = t.activeLayerMask
        if let mask { list.append((mask.componentId, mask.params)) }
        list.append(("blend.image", ["source": "snapshot", "snapshot": above, "mode": t.params["mode"] ?? "normal",
                                     "opacity": t.params["opacity"] ?? "100"]))
        if mask != nil { list.append(("mask.clear", [:])) }
        return list
    }
}
