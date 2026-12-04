import AppKit
import Foundation
import ImageIO
import UniformTypeIdentifiers

// Export (JPEG / PNG / TIFF / BMP / FITS) and AstroStudio documents (.astrostudio) of the workspace.

struct DepthOption: Identifiable {
    let value: Int
    let label: String
    var id: Int { value }
}

enum ExportFormat: String, CaseIterable, Identifiable {
    case jpeg, png, tiff, bmp, fits
    var id: String { rawValue }

    var label: String {
        switch self {
        case .jpeg: return "JPEG"
        case .png: return "PNG"
        case .tiff: return "TIFF"
        case .bmp: return "BMP"
        case .fits: return "FITS"
        }
    }

    var fileExtension: String {
        switch self {
        case .jpeg: return "jpg"
        case .png: return "png"
        case .tiff: return "tif"
        case .bmp: return "bmp"
        case .fits: return "fits"
        }
    }

    /// bit depths (FITS: BITPIX)
    var depths: [DepthOption] {
        switch self {
        case .jpeg, .bmp: return [DepthOption(value: 8, label: "8 bit")]
        case .png: return [DepthOption(value: 8, label: "8 bit"), DepthOption(value: 16, label: "16 bit")]
        case .tiff:
            return [DepthOption(value: 8, label: "8 bit"), DepthOption(value: 16, label: "16 bit"),
                    DepthOption(value: 32, label: L("32 bit 浮動小数点"))]
        case .fits:
            return [DepthOption(value: 8, label: L("8 bit 整数")), DepthOption(value: 16, label: L("16 bit 整数")),
                    DepthOption(value: 32, label: L("32 bit 整数")), DepthOption(value: -32, label: L("32 bit 浮動小数点")),
                    DepthOption(value: -64, label: L("64 bit 浮動小数点"))]
        }
    }

    var defaultDepth: Int {
        switch self {
        case .jpeg, .bmp: return 8
        case .png, .tiff: return 16
        case .fits: return -32
        }
    }

    /// formats that can keep the values as they are (linear data)
    var canKeepValues: Bool { self == .tiff || self == .fits }

    var contentType: UTType {
        switch self {
        case .jpeg: return .jpeg
        case .png: return .png
        case .tiff: return .tiff
        case .bmp: return .bmp
        case .fits: return UTType(filenameExtension: "fits") ?? .data
        }
    }
}

struct ExportOptions {
    var format: ExportFormat = .jpeg
    var depth = 8
    var quality = 0.9            // JPEG
    var asDisplayed = true       // false: values as they are (TIFF / FITS)
    var maxDimension: Int?       // nil: original size
}

extension WorkspaceModel {
    static let documentType = UTType(filenameExtension: "astrostudio", conformingTo: .data) ?? .data

    // MARK: export

    func chooseExportDestination(_ o: ExportOptions) {
        guard current != nil else { return }
        let panel = NSSavePanel()
        let stem = ((documentTitle.isEmpty ? "image" : documentTitle) as NSString).deletingPathExtension
        panel.nameFieldStringValue = stem + "_adjusted." + o.format.fileExtension
        panel.allowedContentTypes = [o.format.contentType]
        panel.canCreateDirectories = true
        panel.message = o.format.label + L(" で書き出します")
        guard panel.runModal() == .OK, let url = panel.url else { return }
        export(o, to: url)
    }

    func export(_ o: ExportOptions, to url: URL) {
        OpLog.write(L("画像の調整"), L("書き出し: %@", url.path))
        guard let image = current?.image, !busy else { return }
        busy = true
        status = L("書き出し中…")
        queue.async {
            var failure = ""
            do {
                var img = image
                if let m = o.maxDimension {
                    let z = image.pixelSize
                    if CGFloat(m) < max(z.width, z.height), let small = AstroImage.preview(of: image, maxDimension: m) {
                        img = small
                    }
                }
                try WorkspaceModel.write(img, o, to: url)
            } catch {
                failure = error.localizedDescription
            }
            DispatchQueue.main.async {
                self.busy = false
                self.status = failure.isEmpty ? L("書き出しました: ") + url.lastPathComponent : ""
                self.message = failure
                self.runIdleActions()
            }
        }
    }

    static func write(_ img: AstroImage, _ o: ExportOptions, to url: URL) throws {
        let stretch = o.asDisplayed || !o.format.canKeepValues ? 1 : 0
        switch o.format {
        case .fits:
            try img.exportFITS(path: url.path, bitpix: o.depth, stretch: stretch)
        case .tiff:
            try img.saveTIFF(path: url.path, bits: o.depth, stretch: stretch)
        case .jpeg, .png, .bmp:
            // rendered like the 16 bit TIFF (sRGB profile), then converted with ImageIO
            let tmp = URL(fileURLWithPath: NSTemporaryDirectory())
                .appendingPathComponent("astrostudio_export_\(UUID().uuidString).tif")
            defer { try? FileManager.default.removeItem(at: tmp) }
            try img.saveTIFF(path: tmp.path, bits: o.format == .png && o.depth == 16 ? 16 : 8, stretch: 1)
            guard let src = CGImageSourceCreateWithURL(tmp as CFURL, nil),
                  let cg = CGImageSourceCreateImageAtIndex(src, 0, nil) else {
                throw CoreError(message: L("画像を変換できません"))
            }
            if o.format == .bmp {
                guard let data = NSBitmapImageRep(cgImage: cg).representation(using: .bmp, properties: [:]) else {
                    throw CoreError(message: L("BMP に変換できません"))
                }
                try data.write(to: url, options: .atomic)
                return
            }
            let type = (o.format == .jpeg ? UTType.jpeg : UTType.png).identifier as CFString
            guard let dest = CGImageDestinationCreateWithURL(url as CFURL, type, 1, nil) else {
                throw CoreError(message: L("書き込めません: ") + url.path)
            }
            var props: [CFString: Any] = [:]
            if o.format == .jpeg { props[kCGImageDestinationLossyCompressionQuality] = o.quality }
            CGImageDestinationAddImage(dest, cg, props as CFDictionary)
            guard CGImageDestinationFinalize(dest) else { throw CoreError(message: L("書き込めません: ") + url.path) }
        }
    }

    // MARK: AstroStudio document

    /// Saves the original image with all adjustments (re-adjustable when opened again)
    func saveDocument(saveAs: Bool = false) {
        OpLog.write(L("画像の調整"), saveAs ? L("別名で保存") : L("保存"))
        guard let orig = original?.image, !busy else { return }
        let url: URL
        if !saveAs, let p = documentPath {
            url = URL(fileURLWithPath: p)
        } else {
            let panel = NSSavePanel()
            let stem = ((documentTitle.isEmpty ? "image" : documentTitle) as NSString).deletingPathExtension
            panel.nameFieldStringValue = stem + ".astrostudio"
            panel.allowedContentTypes = [WorkspaceModel.documentType]
            panel.canCreateDirectories = true
            panel.message = L("AstroStudio 形式：元の画像と調整（処理・マスク・レイヤー・切り抜き）をまとめて保存します。開くと再調整できます")
            guard panel.runModal() == .OK, let u = panel.url else { return }
            url = u
        }
        let doc = WorkspaceDocument(title: documentTitle, source: sourcePath,
                                    saved: ISO8601DateFormatter().string(from: Date()), items: items,
                                    display: display.rawValue)
        let enc = JSONEncoder()
        enc.outputFormatting = [.prettyPrinted, .sortedKeys]
        guard let data = try? enc.encode(doc), let json = String(data: data, encoding: .utf8) else {
            message = L("保存する内容を作れません")
            return
        }
        let result = current?.image
        // layers from image files: their images go into the file too (it opens anywhere)
        let fileLayers = items.filter(\.isFileLayer)
        let store = layerImages
        busy = true
        status = L("保存中…")
        queue.async {
            var failure = ""
            var missing: [String] = []
            do {
                var extra: [(name: String, image: AstroImage)] = []
                for l in fileLayers {
                    if let img = try? store.image(layer: l.id, path: l.params["path"] ?? "") {
                        extra.append((name: WorkspaceModel.layerEntryName(l.id), image: img))
                    } else {
                        missing.append(l.title)
                    }
                }
                let jpeg = result.flatMap { WorkspaceModel.previewJPEG($0) }
                try AstroImage.saveDocument(path: url.path, json: json, original: orig, preview: jpeg, extra: extra)
            } catch {
                failure = error.localizedDescription
            }
            DispatchQueue.main.async {
                self.busy = false
                if failure.isEmpty {
                    self.setDocumentPath(url.path)
                    self.status = L("保存しました: ") + url.lastPathComponent
                        + (missing.isEmpty ? "" : L("（画像が見つからないレイヤー「") + missing.joined(separator: L("」「"))
                            + L("」はファイルの場所だけを保存）"))
                    NSDocumentController.shared.noteNewRecentDocumentURL(url)
                } else {
                    self.status = ""
                }
                self.message = failure
                self.runIdleActions()
            }
        }
    }

    func openDocument(path: String) {
        OpLog.write(L("画像の調整"), L("AstroStudio ファイルを開く: %@", path))
        busy = true
        status = L("読み込み中…")
        queue.async {
            do {
                let (img, json) = try AstroImage.loadDocument(path: path)
                let doc = try JSONDecoder().decode(WorkspaceDocument.self, from: Data(json.utf8))
                // the images of the file layers stored with it (older files: read from the files again)
                var layers: [UUID: AstroImage] = [:]
                for l in doc.items where l.isFileLayer {
                    if let li = try? AstroImage.loadDocumentImage(path: path, name: WorkspaceModel.layerEntryName(l.id)) {
                        layers[l.id] = li
                    }
                }
                DispatchQueue.main.async {
                    self.busy = false
                    if let d = doc.display.flatMap({ EditorDisplay(rawValue: $0) }), d != self.display { self.display = d }
                    let title = doc.title.isEmpty ? (path as NSString).lastPathComponent : doc.title
                    self.start(img, title: title, source: doc.source, items: doc.items, document: path, layers: layers)
                    NSDocumentController.shared.noteNewRecentDocumentURL(URL(fileURLWithPath: path))
                }
            } catch {
                DispatchQueue.main.async {
                    self.busy = false
                    self.status = ""
                    self.message = L("開けません: ") + error.localizedDescription
                }
            }
        }
    }

    /// entry of a layer's image in the AstroStudio file
    static func layerEntryName(_ id: UUID) -> String { "layers/" + id.uuidString + ".fits" }

    /// small picture of the result stored in the document (quick look, other apps)
    static func previewJPEG(_ img: AstroImage) -> Data? {
        guard let pv = AstroImage.preview(of: img, maxDimension: 1024) else { return nil }
        let size = pv.pixelSize
        guard let cg = pv.renderRegion(CGRect(origin: .zero, size: size), width: Int(size.width), height: Int(size.height),
                                       color: true, stretch: pv.displayStretch(color: true, stretch: .automatic)) else {
            return nil
        }
        return NSBitmapImageRep(cgImage: cg).representation(using: .jpeg, properties: [.compressionFactor: 0.85])
    }

    // MARK: pixel map

    /// ピクセルマッピング: the map of the current settings as a text file
    func savePixelMap() {
        let panel = NSSavePanel()
        panel.nameFieldStringValue = "pixelmap.txt"
        panel.allowedContentTypes = [.plainText]
        panel.message = L("欠陥画素のマップを保存します（ピクセルマッピングの「マップファイル」で読み込めます）")
        guard panel.runModal() == .OK, let url = panel.url else { return }
        let p = params
        queue.async {
            var text = ""
            var failure = ""
            do {
                let n = try ComponentCatalog.savePixelMap(params: p, path: url.path)
                text = L("マップを保存しました（%@ 件）: ", n) + url.lastPathComponent
            } catch {
                failure = error.localizedDescription
            }
            DispatchQueue.main.async {
                self.status = text
                self.message = failure
            }
        }
    }

    // MARK: library files

    func exportSet(_ set: ProcessSet) {
        let panel = NSSavePanel()
        panel.nameFieldStringValue = set.name + ".astroset"
        panel.allowedContentTypes = [UTType(filenameExtension: "astroset", conformingTo: .json) ?? .json]
        panel.message = L("処理セットをファイルに書き出します（ほかの Mac の AstroStudio で読み込めます）")
        guard panel.runModal() == .OK, let url = panel.url else { return }
        do {
            try library.export(set, to: url)
            status = L("書き出しました: ") + url.lastPathComponent
        } catch {
            message = error.localizedDescription
        }
    }

    func importSet() {
        let panel = NSOpenPanel()
        panel.allowsMultipleSelection = true
        panel.canChooseDirectories = false
        panel.message = L("処理セットのファイル（.astroset）を選んでください")
        guard panel.runModal() == .OK else { return }
        var names: [String] = []
        for url in panel.urls {
            do { names.append(try library.importSet(from: url).name) } catch { message = error.localizedDescription }
        }
        if !names.isEmpty { status = L("ライブラリに追加しました: ") + names.joined(separator: L("、")) }
    }
}
