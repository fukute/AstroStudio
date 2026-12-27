// The parts that differ between the Mac app (AppKit) and the iPhone / iPad app (UIKit). The views and models
// are the same for both; where the Mac uses AppKit (open and save panels, cursors, system colors, alerts,
// windows), they call this file. On the Mac everything here is the AppKit call it replaced.
//
//  - files: FilePanel.open (NSOpenPanel / the document picker), FilePanel.save (NSSavePanel / a file in the
//    app's folder, then "ファイルに保存"); on iPhone / iPad the files and folders chosen stay readable
//    (security-scoped, remembered as bookmarks for the next start)
//  - windows: showWindow — the Mac opens a window, iPhone / iPad switch the screen or show a sheet
//  - colors, cursors, modifier keys and a few view styles that only the Mac has
import ImageIO
import Metal
import SwiftUI
import UniformTypeIdentifiers
#if os(macOS)
import AppKit

typealias PlatformColor = NSColor
typealias PlatformFont = NSFont
typealias PlatformModifiers = NSEvent.ModifierFlags
typealias PlatformCursor = NSCursor

extension NSEvent.ModifierFlags {
    /// the modifier keys held now
    static var current: NSEvent.ModifierFlags { NSEvent.modifierFlags }
}
#else
import UIKit
import CoreImage
import Photos
import PhotosUI

typealias PlatformColor = UIColor
typealias PlatformFont = UIFont

/// the modifier keys of a hardware keyboard (iPad); none on a touch screen
struct PlatformModifiers: OptionSet {
    let rawValue: UInt
    static let shift = PlatformModifiers(rawValue: 1 << 0)
    static let control = PlatformModifiers(rawValue: 1 << 1)
    static let option = PlatformModifiers(rawValue: 1 << 2)
    static let command = PlatformModifiers(rawValue: 1 << 3)

    init(rawValue: UInt) { self.rawValue = rawValue }
    init(_ flags: UIKeyModifierFlags) {
        var m: PlatformModifiers = []
        if flags.contains(.shift) { m.insert(.shift) }
        if flags.contains(.control) { m.insert(.control) }
        if flags.contains(.alternate) { m.insert(.option) }
        if flags.contains(.command) { m.insert(.command) }
        self = m
    }
    /// (no way to ask the keyboard outside an event)
    static var current: PlatformModifiers { [] }
}

/// cursors: there are none on a touch screen (the tools return them for the Mac)
final class PlatformCursor {
    static let arrow = PlatformCursor()
    static let crosshair = PlatformCursor()
    static let pointingHand = PlatformCursor()
    static let openHand = PlatformCursor()
    static let closedHand = PlatformCursor()
    static let resizeLeftRight = PlatformCursor()
    static let resizeUpDown = PlatformCursor()
    static let disappearingItem = PlatformCursor()
    func set() {}
    func push() {}
    static func pop() {}
}
#endif

// MARK: - colors

extension Color {
    /// the background of a window (Mac) / of the screen
    static var astroWindowBackground: Color {
        #if os(macOS)
        Color(nsColor: .windowBackgroundColor)
        #else
        Color(uiColor: .systemBackground)
        #endif
    }
    /// the background of controls and boxes
    static var astroControlBackground: Color {
        #if os(macOS)
        Color(nsColor: .controlBackgroundColor)
        #else
        Color(uiColor: .secondarySystemBackground)
        #endif
    }
    /// around an image
    static var astroUnderPageBackground: Color {
        #if os(macOS)
        Color(nsColor: .underPageBackgroundColor)
        #else
        Color(uiColor: .systemGray5)
        #endif
    }
    /// the background of text and lists
    static var astroTextBackground: Color {
        #if os(macOS)
        Color(nsColor: .textBackgroundColor)
        #else
        Color(uiColor: .systemBackground)
        #endif
    }
    static var astroSeparator: Color {
        #if os(macOS)
        Color(nsColor: .separatorColor)
        #else
        Color(uiColor: .separator)
        #endif
    }
}

/// the height of a line of caption text
func captionLineHeight() -> CGFloat {
    #if os(macOS)
    return NSFont.preferredFont(forTextStyle: .caption1).boundingRectForFont.height
    #else
    return UIFont.preferredFont(forTextStyle: .caption1).lineHeight
    #endif
}

/// the name of the system for the operation log ("macOS", "iPadOS")
var platformSystemName: String {
    #if os(macOS)
    return "macOS"
    #else
    return UIDevice.current.userInterfaceIdiom == .pad ? "iPadOS" : "iOS"
    #endif
}

/// true on iPhone and iPad
let isMobilePlatform: Bool = {
    #if os(macOS)
    return false
    #else
    return true
    #endif
}()

// MARK: - view styles that only the Mac has

#if os(iOS)
/// the check box of the Mac on iPhone / iPad (a switch would be too large in the lists)
struct CheckboxToggleStyle: ToggleStyle {
    func makeBody(configuration: Configuration) -> some View {
        Button {
            configuration.isOn.toggle()
        } label: {
            HStack(spacing: 6) {
                Image(systemName: configuration.isOn ? "checkmark.square.fill" : "square")
                    .foregroundStyle(configuration.isOn ? Color.accentColor : Color.secondary)
                configuration.label
            }
        }
        .buttonStyle(.plain)
    }
}
#endif

extension View {
    /// .toggleStyle(.checkbox) of the Mac
    @ViewBuilder func checkboxToggleStyle() -> some View {
        #if os(macOS)
        toggleStyle(.checkbox)
        #else
        toggleStyle(CheckboxToggleStyle())
        #endif
    }

    /// .pickerStyle(.radioGroup) of the Mac (iPhone / iPad: the choices listed)
    @ViewBuilder func radioGroupPickerStyle() -> some View {
        #if os(macOS)
        pickerStyle(.radioGroup)
        #else
        pickerStyle(.inline)
        #endif
    }

    /// the size of a sheet on the Mac; on iPhone / iPad it takes what the screen gives
    @ViewBuilder func macSheetFrame(width: CGFloat, height: CGFloat) -> some View {
        #if os(macOS)
        frame(width: width, height: height)
        #else
        frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .top)
        #endif
    }

    /// .menuStyle(.borderlessButton) of the Mac
    @ViewBuilder func borderlessMenuStyle() -> some View {
        #if os(macOS)
        menuStyle(.borderlessButton)
        #else
        self
        #endif
    }

    /// a list with alternating rows (Mac); iPhone / iPad: a plain list
    @ViewBuilder func alternatingRowsListStyle() -> some View {
        #if os(macOS)
        listStyle(.inset(alternatesRowBackgrounds: true))
        #else
        listStyle(.plain)
        #endif
    }

    /// .buttonStyle(.link) of the Mac
    @ViewBuilder func linkButtonStyle() -> some View {
        #if os(macOS)
        buttonStyle(.link)
        #else
        buttonStyle(.borderless)
        #endif
    }

    /// the delete key deletes (Mac)
    @ViewBuilder func onDeleteKey(_ action: @escaping () -> Void) -> some View {
        #if os(macOS)
        onDeleteCommand(perform: action)
        #else
        self
        #endif
    }

    /// can be focused with the keyboard (Mac)
    @ViewBuilder func focusableOnMac() -> some View {
        #if os(macOS)
        focusable()
        #else
        self
        #endif
    }

    /// .navigationSubtitle of the Mac
    @ViewBuilder func navigationSubtitleOnMac(_ text: String) -> some View {
        #if os(macOS)
        navigationSubtitle(text)
        #else
        self
        #endif
    }

    /// a fixed width on the Mac (dialogs); iPhone / iPad: as wide as the screen allows
    @ViewBuilder func macWidth(_ width: CGFloat) -> some View {
        #if os(macOS)
        frame(width: width)
        #else
        frame(maxWidth: width)
        #endif
    }

    /// a fixed size on the Mac (dialogs, sheets); iPhone / iPad: the size of the sheet
    @ViewBuilder func macFrame(width: CGFloat, height: CGFloat) -> some View {
        #if os(macOS)
        frame(width: width, height: height)
        #else
        frame(maxWidth: .infinity, maxHeight: .infinity)
        #endif
    }

    /// a smallest size on the Mac (a sheet); iPhone / iPad: the size of the sheet
    @ViewBuilder func macMinSize(width: CGFloat, height: CGFloat) -> some View {
        #if os(macOS)
        frame(minWidth: width, minHeight: height)
        #else
        self
        #endif
    }

    /// iPhone / iPad: a tap on the row does it (a list selects a row on a tap only while it is edited on some
    /// systems); the Mac: the list's own selection
    @ViewBuilder func onTapOnTouchScreen(_ action: @escaping () -> Void) -> some View {
        #if os(macOS)
        self
        #else
        contentShape(Rectangle()).onTapGesture(perform: action)
        #endif
    }

    /// a smallest width on the Mac (iPhone: none, the screen is narrower)
    @ViewBuilder func macMinWidth(_ width: CGFloat) -> some View {
        #if os(macOS)
        frame(minWidth: width)
        #else
        self
        #endif
    }

    /// frame(minWidth:maxWidth:) of the Mac; iPhone / iPad without the smallest width
    @ViewBuilder func frame(macMinWidth: CGFloat, maxWidth: CGFloat) -> some View {
        #if os(macOS)
        frame(minWidth: macMinWidth, maxWidth: maxWidth)
        #else
        frame(maxWidth: maxWidth)
        #endif
    }

    /// a row of buttons that does not fit (iPhone, iPad upright): moved sideways (the Mac: as it is)
    func scrollsSidewaysOnPhone() -> some View { modifier(SidewaysOnPhone()) }
}

struct SidewaysOnPhone: ViewModifier {
    func body(content: Content) -> some View {
        #if os(iOS)
        ViewThatFits(in: .horizontal) {
            content
            ScrollView(.horizontal, showsIndicators: false) { content }
        }
        #else
        content
        #endif
    }
}

/// Side by side on the Mac and on wide screens; one above the other on a phone (and iPad in a narrow window)
struct AdaptiveStack<Content: View>: View {
    let spacing: CGFloat?
    let content: () -> Content
    #if os(iOS)
    @Environment(\.horizontalSizeClass) private var sizeClass
    #endif

    init(spacing: CGFloat? = nil, @ViewBuilder content: @escaping () -> Content) {
        self.spacing = spacing
        self.content = content
    }

    var body: some View {
        #if os(iOS)
        if sizeClass == .compact {
            VStack(alignment: .leading, spacing: spacing, content: content)
        } else {
            HStack(alignment: .top, spacing: spacing, content: content)
        }
        #else
        HStack(alignment: .top, spacing: spacing, content: content)
        #endif
    }
}

// MARK: - effects

/// Blurred backgrounds (materials) over the picture cost much on the GPUs of older iPhones and iPads (A9, A10:
/// before MTLGPUFamilyApple4, such as the first iPad Pro): a plain, slightly see-through background there, and
/// when 視差効果を減らす / 透明度を下げる ("Reduce Transparency") is on. The Mac keeps the material.
enum UIEffects {
    #if os(iOS)
    static let plain: Bool = {
        if UIAccessibility.isReduceTransparencyEnabled { return true }
        guard let d = MTLCreateSystemDefaultDevice() else { return true }
        return !d.supportsFamily(.apple4)
    }()
    #else
    static let plain = false
    #endif
}

extension View {
    /// the background of a small panel over the picture (the result's thumbnail, the video's progress)
    @ViewBuilder
    func overPictureBackground(cornerRadius: CGFloat = 8) -> some View {
        #if os(iOS)
        if UIEffects.plain {
            background(Color(uiColor: .secondarySystemBackground).opacity(0.92), in: RoundedRectangle(cornerRadius: cornerRadius))
        } else {
            background(.ultraThinMaterial, in: RoundedRectangle(cornerRadius: cornerRadius))
        }
        #else
        background(.ultraThinMaterial, in: RoundedRectangle(cornerRadius: cornerRadius))
        #endif
    }
}

// MARK: - windows (Mac) / screens (iPhone, iPad)

#if os(iOS)
/// iPhone / iPad: one window; the screens of the Mac's windows are tabs, a step's adjustment window a sheet
final class AppScreens: ObservableObject {
    static let shared = AppScreens()

    enum Screen: Hashable {
        case processing, workspace, livestack, polar, timelapse, planetary
    }

    struct Editor: Identifiable {
        let id: UUID
    }

    @Published var screen: Screen = .processing
    @Published var editor: Editor?
}
#endif

/// opens the Mac's window `id` (iPhone / iPad: shows that screen)
func showWindow(_ id: String, value: UUID? = nil, _ openWindow: OpenWindowAction) {
    #if os(macOS)
    if let value { openWindow(id: id, value: value) } else { openWindow(id: id) }
    #else
    switch id {
    case "workspace": AppScreens.shared.screen = .workspace
    case "livestack": AppScreens.shared.screen = .livestack
    case "polar": AppScreens.shared.screen = .polar
    case "timelapse": AppScreens.shared.screen = .timelapse
    case "planetary": AppScreens.shared.screen = .planetary
    case "step-editor": if let value { AppScreens.shared.editor = AppScreens.Editor(id: value) }
    default: break
    }
    #endif
}

// MARK: - alerts

enum PlatformAlert {
    /// a message with one button (iPhone / iPad: shown over the screen)
    static func show(_ title: String, _ text: String = "") {
        #if os(macOS)
        let alert = NSAlert()
        alert.messageText = title
        alert.informativeText = text
        alert.runModal()
        #else
        Task { @MainActor in
            let a = UIAlertController(title: title, message: text.isEmpty ? nil : text, preferredStyle: .alert)
            a.addAction(UIAlertAction(title: "OK", style: .default))  // i18n: key
            topViewController()?.present(a, animated: true)
        }
        #endif
    }
}

// MARK: - files

enum FilePanel {
    /// Files (or folders) to read. completion on the main thread, not called when cancelled.
    /// iPhone / iPad: the document picker; files of any type can be chosen (the app checks them),
    /// a folder only when `files` is false.
        /// photos: pictures are asked for — iPhone / iPad offer the Photos library too (PhotoImport)
        static func open(message: String, types: [UTType] = [], multiple: Bool = false, files: Bool = true,
                     directories: Bool = false, createFolders: Bool = false, prompt: String? = nil,
                     photos: Bool = false, videos: Bool = false, directory: URL? = nil,
                     completion: @escaping ([URL]) -> Void) {
        #if os(macOS)
        let panel = NSOpenPanel()
        if let directory { panel.directoryURL = directory }
        panel.allowsMultipleSelection = multiple
        panel.canChooseFiles = files
        panel.canChooseDirectories = directories
        if createFolders { panel.canCreateDirectories = true }
        if !types.isEmpty { panel.allowedContentTypes = types }
        if let prompt { panel.prompt = prompt }
        if !message.isEmpty { panel.message = message }
        guard panel.runModal() == .OK else { return }
        let urls = multiple ? panel.urls : panel.url.map { [$0] } ?? []
        if !urls.isEmpty { completion(urls) }
        #else
        let folder = directories && !files
        Task { @MainActor in
            let fromFiles = {
                let picker = UIDocumentPickerViewController(forOpeningContentTypes: folder ? [.folder] : [.item], asCopy: false)
                picker.allowsMultipleSelection = multiple && !folder
                PickerDelegate.start(picker) { urls in
                    for u in urls { SecurityScopes.remember(u) }
                    if !urls.isEmpty { completion(urls) }
                }
            }
            guard photos && files else { fromFiles(); return }
            // where from: the Files app or the Photos library
            let pad = UIDevice.current.userInterfaceIdiom == .pad
            let ask = UIAlertController(title: message.isEmpty ? nil : message, message: nil,
                                        preferredStyle: pad ? .alert : .actionSheet)
            ask.addAction(UIAlertAction(title: L("「ファイル」App から選ぶ"), style: .default) { _ in fromFiles() })
            ask.addAction(UIAlertAction(title: L("「写真」から選ぶ"), style: .default) { _ in
                PhotoImport.pick(multiple: multiple, videos: videos) { urls in if !urls.isEmpty { completion(urls) } }
            })
            ask.addAction(UIAlertAction(title: L("キャンセル"), style: .cancel))
            topViewController()?.present(ask, animated: true)
        }
        #endif
    }

    /// where to save: the Mac asks with the save panel (nil: cancelled). iPhone / iPad: a new file in the
    /// app's folder (the Files app: このiPhone内 → AstroStudio); after writing it, finish() offers
    /// "ファイルに保存" to put a copy where the user wants.
    struct SaveTarget {
        let url: URL
        let finish: () -> Void
    }

        static func save(name: String, types: [UTType] = [], message: String, directory: URL? = nil) -> SaveTarget? {
        #if os(macOS)
        let panel = NSSavePanel()
        panel.nameFieldStringValue = name
        if let directory { panel.directoryURL = directory }
        if !types.isEmpty { panel.allowedContentTypes = types }
        panel.canCreateDirectories = true
        if !message.isEmpty { panel.message = message }
        guard panel.runModal() == .OK, let url = panel.url else { return nil }
        return SaveTarget(url: url, finish: {})
        #else
        let url = uniqueURL(in: documentsFolder, name: name)
        return SaveTarget(url: url, finish: { exportCopy(url) })
        #endif
    }

    /// A folder of pictures (time-lapse, the frames of a capture program). iPhone / iPad: a folder chosen in the
    /// Files app, or pictures chosen in the Photos library (copied into a new folder of the app, which is given).
    static func openFolder(message: String, photos: Bool = false, directory: URL? = nil,
                           completion: @escaping (URL) -> Void) {
        #if os(macOS)
        FilePanel.open(message: message, files: false, directories: true, directory: directory) { urls in
            if let u = urls.first { completion(u) }
        }
        #else
        guard photos else {
            FilePanel.open(message: message, files: false, directories: true) { urls in if let u = urls.first { completion(u) } }
            return
        }
        Task { @MainActor in
            let pad = UIDevice.current.userInterfaceIdiom == .pad
            let ask = UIAlertController(title: message.isEmpty ? nil : message, message: nil,
                                        preferredStyle: pad ? .alert : .actionSheet)
            ask.addAction(UIAlertAction(title: L("「ファイル」App からフォルダを選ぶ"), style: .default) { _ in
                FilePanel.open(message: message, files: false, directories: true) { urls in if let u = urls.first { completion(u) } }
            })
            ask.addAction(UIAlertAction(title: L("「写真」から選ぶ"), style: .default) { _ in
                let f = DateFormatter()
                f.dateFormat = "yyyyMMdd_HHmmss"
                let folder = FilePanel.uniqueURL(in: PhotoImport.folder, name: "Photos_" + f.string(from: Date()))
                try? FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
                PhotoImport.pick(multiple: true, into: folder) { urls in
                    if urls.isEmpty { try? FileManager.default.removeItem(at: folder) } else { completion(folder) }
                }
            })
            ask.addAction(UIAlertAction(title: L("キャンセル"), style: .cancel))
            topViewController()?.present(ask, animated: true)
        }
        #endif
    }

    /// A finished result (a video, a picture): the Mac shows it in the Finder; iPhone / iPad offer the share
    /// sheet (「ビデオを保存」/「画像を保存」 into Photos, 「"ファイル"に保存」, AirDrop …).
    static func share(_ url: URL) {
        #if os(macOS)
        reveal(url)
        #else
        guard FileManager.default.fileExists(atPath: url.path) else { return }
        Task { @MainActor in
            guard let top = topViewController() else { return }
            let sheet = UIActivityViewController(activityItems: [url], applicationActivities: nil)
            if let pop = sheet.popoverPresentationController {  // iPad: from the middle of the screen
                pop.sourceView = top.view
                pop.sourceRect = CGRect(x: top.view.bounds.midX, y: top.view.bounds.midY, width: 1, height: 1)
                pop.permittedArrowDirections = []
            }
            top.present(sheet, animated: true)
        }
        #endif
    }

    /// the app's own folder for results (iPhone / iPad: shown in the Files app)
    static var documentsFolder: URL {
        FileManager.default.urls(for: .documentDirectory, in: .userDomainMask)[0]
    }

    /// a name that is not taken yet in a folder ("image.tif", "image 2.tif" …)
    static func uniqueURL(in folder: URL, name: String) -> URL {
        let fm = FileManager.default
        try? fm.createDirectory(at: folder, withIntermediateDirectories: true)
        let stem = (name as NSString).deletingPathExtension, ext = (name as NSString).pathExtension
        var url = folder.appendingPathComponent(name)
        var n = 2
        while fm.fileExists(atPath: url.path) {
            url = folder.appendingPathComponent("\(stem) \(n)" + (ext.isEmpty ? "" : "." + ext))
            n += 1
        }
        return url
    }

    /// shows a file: the Mac selects it in the Finder; iPhone / iPad offer to save a copy
        static func reveal(_ url: URL, folder: URL? = nil) {
        #if os(macOS)
        if FileManager.default.fileExists(atPath: url.path) {
            NSWorkspace.shared.activateFileViewerSelecting([url])
        } else if let folder {
            NSWorkspace.shared.open(folder)
        }
        #else
        if FileManager.default.fileExists(atPath: url.path) { exportCopy(url) }
        #endif
    }

    /// opens a file with its app (iPhone / iPad: offers to save a copy)
        static func openExternally(_ url: URL) {
        #if os(macOS)
        NSWorkspace.shared.open(url)
        #else
        if FileManager.default.fileExists(atPath: url.path) { exportCopy(url) }
        #endif
    }

    /// the Mac's list of recent documents
    static func noteRecent(_ url: URL) {
        #if os(macOS)
        NSDocumentController.shared.noteNewRecentDocumentURL(url)
        #endif
    }

    #if os(iOS)
    /// "ファイルに保存": the system's picker that copies a file to a place the user chooses
        static func exportCopy(_ url: URL) {
        Task { @MainActor in
            let picker = UIDocumentPickerViewController(forExporting: [url], asCopy: true)
            PickerDelegate.start(picker) { _ in }
        }
    }
    #endif
}

extension URL {
    /// a file's place as shown to the user: the Mac its path; iPhone / iPad the place in the Files app
    /// (このiPhone内 › AstroStudio › …), or the last folders of a place elsewhere
    var shownPath: String {
        #if os(macOS)
        return path
        #else
        let docs = FilePanel.documentsFolder.resolvingSymlinksInPath().path
        let p = resolvingSymlinksInPath().path
        if p == docs || p.hasPrefix(docs + "/") {
            let rest = String(p.dropFirst(docs.count)).split(separator: "/").map(String.init)
            return (["AstroStudio"] + rest).joined(separator: " › ")
        }
        return pathComponents.suffix(3).joined(separator: " › ")
        #endif
    }
}

// MARK: - clipboard, screen

enum Clipboard {
    static func copy(_ text: String) {
        #if os(macOS)
        NSPasteboard.general.clearContents()
        NSPasteboard.general.setString(text, forType: .string)
        #else
        UIPasteboard.general.string = text
        #endif
    }
}

/// iPhone / iPad: the screen stays on (and so the app keeps running) while a capture, a live stack or an export
/// is going on; the Mac: nothing to do. Each user has its own key.
enum KeepAwake {
    #if os(iOS)
    private static var keys = Set<String>()
    #endif

    static func set(_ key: String, _ on: Bool) {
        #if os(iOS)
        Task { @MainActor in
            if on { keys.insert(key) } else { keys.remove(key) }
            UIApplication.shared.isIdleTimerDisabled = !keys.isEmpty
        }
        #endif
    }
}

// MARK: - pictures

enum ImageEncoding {
    /// JPEG of a CGImage (quality 0…1)
    static func jpeg(_ cg: CGImage, quality: Double) -> Data? {
        #if os(macOS)
        return NSBitmapImageRep(cgImage: cg).representation(using: .jpeg, properties: [.compressionFactor: quality])
        #else
        return encode(cg, .jpeg, [kCGImageDestinationLossyCompressionQuality: quality])
        #endif
    }

    /// BMP of a CGImage
    static func bmp(_ cg: CGImage) -> Data? {
        #if os(macOS)
        return NSBitmapImageRep(cgImage: cg).representation(using: .bmp, properties: [:])
        #else
        return encode(cg, .bmp, [:])
        #endif
    }

    #if os(iOS)
    private static func encode(_ cg: CGImage, _ type: UTType, _ props: [CFString: Any]) -> Data? {
        let data = NSMutableData()
        guard let dest = CGImageDestinationCreateWithData(data as CFMutableData, type.identifier as CFString, 1, nil) else {
            return nil
        }
        CGImageDestinationAddImage(dest, cg, props as CFDictionary)
        return CGImageDestinationFinalize(dest) ? data as Data : nil
    }
    #endif
}

// MARK: - iPhone / iPad: pickers, the files they give

#if os(iOS)
/// the view controller to present from (the front one of the active window)
@MainActor
func topViewController() -> UIViewController? {
    let scenes = UIApplication.shared.connectedScenes.compactMap { $0 as? UIWindowScene }
    let window = scenes.flatMap(\.windows).first { $0.isKeyWindow } ?? scenes.first?.windows.first
    var top = window?.rootViewController
    while let p = top?.presentedViewController { top = p }
    return top
}

/// Files of iCloud Drive (and other file providers) that are not on the device yet: fetched before they are read
/// (a plain read of such a file fails with an input/output error). Blocks; call it off the main thread.
enum CloudFiles {
    /// in iCloud and not (all) on the device yet
    static func isAway(_ path: String) -> Bool {
        guard let v = try? URL(fileURLWithPath: path).resourceValues(forKeys: [.isUbiquitousItemKey, .ubiquitousItemDownloadingStatusKey])
        else { return false }
        return v.isUbiquitousItem == true && v.ubiquitousItemDownloadingStatus != .current
    }

    /// one file outside the app, before it is read: waits until it is on the device; throws when it cannot be had
    static func fetch(_ path: String) throws {
        func plain(_ p: String) -> String { p.hasPrefix("/private/") ? String(p.dropFirst(8)) : p }
        guard !plain(path).hasPrefix(plain(NSHomeDirectory())) else { return }
        let url = URL(fileURLWithPath: path)
        let away = isAway(path)
        if away {
            OpLog.write(L("ファイル"), L("iCloud からダウンロードします: %@", url.lastPathComponent))
            try? FileManager.default.startDownloadingUbiquitousItem(at: url)
        }
        var error: NSError?
        var size: Int?
        NSFileCoordinator().coordinate(readingItemAt: url, options: [], error: &error) { u in
            size = (try? FileManager.default.attributesOfItem(atPath: u.path))?[.size] as? Int
        }
        if let error {
            throw CoreError(message: L("iCloud などからファイルを取り込めませんでした（通信と、「ファイル」App で開けるかを確かめてください）: %@",
                                       error.localizedDescription))
        }
        if size == 0 {
            throw CoreError(message: L("ファイルの中身が空です。保存した側の端末で iCloud へのアップロードが終わっているか確かめてください"))
        }
    }

    static func download(_ paths: [String], cancelled: () -> Bool, progress: (Int, Int) -> Void) {
        // (a folder in the list: the files in it)
        let fm = FileManager.default
        let all = paths.flatMap { p -> [URL] in
            let url = URL(fileURLWithPath: p)
            var dir: ObjCBool = false
            if fm.fileExists(atPath: p, isDirectory: &dir), dir.boolValue {
                return (try? fm.contentsOfDirectory(at: url, includingPropertiesForKeys: nil)) ?? []
            }
            return [url]
        }
        let urls = all.filter { url in
            guard let v = try? url.resourceValues(forKeys: [.isUbiquitousItemKey, .ubiquitousItemDownloadingStatusKey]),
                  v.isUbiquitousItem == true else { return false }
            return v.ubiquitousItemDownloadingStatus != .current
        }
        guard !urls.isEmpty else { return }
        OpLog.write(L("処理"), L("iCloud からダウンロードします: %@ ファイル", urls.count))
        for u in urls { try? FileManager.default.startDownloadingUbiquitousItem(at: u) }
        for (k, u) in urls.enumerated() {
            if cancelled() { return }
            progress(k, urls.count)
            // a coordinated read waits until the file is on the device
            var error: NSError?
            NSFileCoordinator().coordinate(readingItemAt: u, options: [], error: &error) { _ in }
        }
        progress(urls.count, urls.count)
    }
}

/// Pictures being fetched from Photos: a small window with how much has come (an original in iCloud takes a while), its
/// キャンセル, and why a picture could not be read
private final class ImportJob: @unchecked Sendable {
    private let lock = NSLock()
    private var parts: [Double]
    private var errors: [String] = []
    private var cancels: [() -> Void] = []
    private var stopped = false
    private var ended = false
    private var alert: UIAlertController?

    init(count: Int) { parts = Array(repeating: 0, count: max(1, count)) }

    var cancelled: Bool { lock.lock(); defer { lock.unlock() }; return stopped }
    /// the reasons, each once, for the message
    var reasons: String {
        lock.lock()
        defer { lock.unlock() }
        var seen = Set<String>()
        let list = errors.filter { seen.insert($0).inserted }.prefix(3)
        return list.isEmpty ? "" : "\n\n" + list.joined(separator: "\n")
    }

    func failed(_ why: String) {
        OpLog.write(L("ファイル"), why)
        lock.lock(); errors.append(why); lock.unlock()
    }

    func onCancel(_ f: @escaping () -> Void) {
        lock.lock()
        let now = stopped
        if !now { cancels.append(f) }
        lock.unlock()
        if now { f() }
    }

    func set(_ part: Int, _ value: Double) {
        lock.lock()
        parts[part] = max(parts[part], min(1, value))
        let p = Int(parts.reduce(0, +) / Double(parts.count) * 100)
        lock.unlock()
        DispatchQueue.main.async { self.alert?.message = "\(p) %" }
    }

    /// (after the picker is gone, and only when it takes longer)
    func show() {
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.9) {
            guard !self.ended else { return }
            let a = UIAlertController(title: L("「写真」から読み込み中…（iCloud にあるときはダウンロードします）"), message: "0 %", preferredStyle: .alert)
            a.addAction(UIAlertAction(title: L("キャンセル"), style: .cancel) { _ in
                self.lock.lock()
                self.stopped = true
                let list = self.cancels
                self.cancels = []
                self.lock.unlock()
                self.alert = nil
                list.forEach { $0() }
            })
            self.alert = a
            topViewController()?.present(a, animated: true)
        }
    }

    /// (main thread) closes the window, then goes on
    func close(_ then: @escaping () -> Void) {
        ended = true
        guard let a = alert, a.presentingViewController != nil else { then(); return }
        alert = nil
        a.dismiss(animated: true, completion: then)
    }
}

/// Pictures from the Photos library, copied into the app's folder (the Files app: AstroStudio → Photos), where the
/// processing reads them like any file and a saved flow finds them again. A RAW picture (a camera's RAW, ProRAW):
/// its original file, and so a JPEG, PNG or TIFF (read as they are). Others (HEIC …): written as TIFF (16 bit when
/// the picture has more than 8), turned upright, since the processing reads FITS, TIFF, JPEG, PNG and RAW.
enum PhotoImport {
    static var folder: URL {
        let f = FilePanel.documentsFolder.appendingPathComponent("Photos", isDirectory: true)
        try? FileManager.default.createDirectory(at: f, withIntermediateDirectories: true)
        return f
    }

    /// (one file at a time: unique names)
    private static let writing = NSLock()

    /// videos: videos can be chosen too (kept as they are); into: the folder for the files (else Photos)
    static func pick(multiple: Bool, videos: Bool = false, into: URL? = nil, completion: @escaping ([URL]) -> Void) {
        // the picker alone needs no permission, but what it gives of a RAW in iCloud Photos cannot always be read:
        // asked once, before the first use; without it the picker's copy is used
        PHPhotoLibrary.requestAuthorization(for: .readWrite) { _ in
            Task { @MainActor in present(multiple: multiple, videos: videos, into: into ?? folder, completion: completion) }
        }
    }

    @MainActor
    private static func present(multiple: Bool, videos: Bool, into folder: URL, completion: @escaping ([URL]) -> Void) {
        var config = PHPickerConfiguration(photoLibrary: .shared())
        config.filter = videos ? .any(of: [.images, .videos]) : .images
        config.selectionLimit = multiple ? 0 : 1
        config.preferredAssetRepresentationMode = .current  // the original (a RAW as RAW), not a JPEG made from it
        let picker = PHPickerViewController(configuration: config)
        PhotoPickerDelegate.start(picker) { results in
            guard !results.isEmpty else { return }
            OpLog.write(L("ファイル"), L("「写真」から %@ 枚を読み込みます", results.count))
            let job = ImportJob(count: results.count)
            job.show()
            let group = DispatchGroup()
            let lock = NSLock()
            var found: [(Int, URL)] = []
            // allowed to read the library: the original itself (fetched from iCloud Photos); else what the picker gives
            let allowed = [.authorized, .limited].contains(PHPhotoLibrary.authorizationStatus(for: .readWrite))
            for (k, r) in results.enumerated() {
                group.enter()
                let finish: (URL?) -> Void = { url in
                    if let url { lock.lock(); found.append((k, url)); lock.unlock() }
                    job.set(k, 1)
                    group.leave()
                }
                let fromPicker = { (next: @escaping (URL?) -> Void) in copy(r.itemProvider, into: folder, part: k, job: job, done: next) }
                guard let id = r.assetIdentifier else { fromPicker(finish); continue }
                let fromLibrary = { (next: @escaping (URL?) -> Void) in original(id, into: folder, part: k, job: job, done: next) }
                if allowed {
                    fromLibrary { url in if url == nil && !job.cancelled { fromPicker(finish) } else { finish(url) } }
                } else {
                    fromPicker { url in if url == nil && !job.cancelled { fromLibrary(finish) } else { finish(url) } }
                }
            }
            group.notify(queue: .main) {
                let urls = found.sorted { $0.0 < $1.0 }.map(\.1)
                job.close {
                    if urls.count < results.count && !job.cancelled {
                        PlatformAlert.show(L("「写真」から読み込めなかった画像があります（%@ 枚中 %@ 枚を読み込みました）",
                                             results.count, urls.count) + job.reasons)
                    }
                    completion(urls)
                }
            }
        }
    }

    private static let rawExtensions: Set<String> = ["dng", "cr2", "cr3", "crw", "nef", "nrw", "arw", "sr2", "raf", "orf", "rw2",
                                                     "pef", "srw", "3fr", "iiq", "rwl", "x3f"]

    /// the original of a picture of the library (its RAW first), fetched from iCloud Photos when it is not here
    private static func original(_ id: String, into folder: URL, part: Int, job: ImportJob, done: @escaping (URL?) -> Void) {
        PHPhotoLibrary.requestAuthorization(for: .readWrite) { status in
            guard let asset = PHAsset.fetchAssets(withLocalIdentifiers: [id], options: nil).firstObject else {
                job.failed(status == .authorized ? L("写真が見つかりません")
                           : L("元のファイルを読む許可がありません。設定 → アプリ → AstroStudio → 写真 を「フルアクセス」にしてください"))
                done(nil)
                return
            }
            func ext(_ r: PHAssetResource) -> String { (r.originalFilename as NSString).pathExtension.lowercased() }
            func isRaw(_ r: PHAssetResource) -> Bool {
                UTType(r.uniformTypeIdentifier)?.conforms(to: .rawImage) == true || rawExtensions.contains(ext(r))
            }
            // (HEIC is not read by the processing: only RAW, TIFF, JPEG, PNG; the picker's copy makes a TIFF of it)
            let all = PHAssetResource.assetResources(for: asset).filter { [.photo, .alternatePhoto, .fullSizePhoto].contains($0.type) }
            let readable = all.filter { r in
                isRaw(r) || UTType(r.uniformTypeIdentifier).map { t in [UTType.tiff, .jpeg, .png].contains { t.conforms(to: $0) } } == true
            }
            guard let res = readable.first(where: isRaw) ?? readable.first else {
                OpLog.write(L("ファイル"), L("「写真」から読み込めません: %@", all.map(\.uniformTypeIdentifier).joined(separator: ", ")))
                done(nil)
                return
            }
            writing.lock()
            let dest = FilePanel.uniqueURL(in: folder, name: res.originalFilename)
            FileManager.default.createFile(atPath: dest.path, contents: nil)  // (the name is taken)
            writing.unlock()
            guard let out = try? FileHandle(forWritingTo: dest) else {
                job.failed(L("アプリのフォルダーに書き込めません"))
                done(nil)
                return
            }
            let options = PHAssetResourceRequestOptions()
            options.isNetworkAccessAllowed = true
            options.progressHandler = { job.set(part, $0) }
            var writeError: Error?
            let request = PHAssetResourceManager.default().requestData(for: res, options: options, dataReceivedHandler: { data in
                if writeError == nil { do { try out.write(contentsOf: data) } catch { writeError = error } }
            }, completionHandler: { error in
                try? out.close()
                if let error = error ?? writeError {
                    if !job.cancelled { job.failed(L("iCloud 写真から読み込めません: %@", error.localizedDescription)) }
                    try? FileManager.default.removeItem(at: dest)
                    done(nil)
                } else {
                    done(dest)
                }
            })
            job.onCancel { PHAssetResourceManager.default().cancelDataRequest(request) }
        }
    }

    /// the picture as a file in the app's folder (nil: it could not be read)
    private static func copy(_ p: NSItemProvider, into folder: URL, part: Int, job: ImportJob, done: @escaping (URL?) -> Void) {
        let raw = UTType.rawImage.identifier
        let keep = [UTType.movie.identifier, raw, UTType.tiff.identifier, UTType.jpeg.identifier, UTType.png.identifier]
            .first { p.hasItemConformingToTypeIdentifier($0) }
        let type = keep ?? UTType.image.identifier
        var watch: NSKeyValueObservation?
        let progress = p.loadFileRepresentation(forTypeIdentifier: type) { url, error in
            watch?.invalidate()
            // (the file is there only during this call)
            guard let url else {
                if !job.cancelled { job.failed(L("「写真」から読み込めません: %@", error?.localizedDescription ?? type)) }
                done(nil)
                return
            }
            writing.lock()
            defer { writing.unlock() }
            let base = (p.suggestedName ?? url.deletingPathExtension().lastPathComponent)
            if keep != nil {
                let ext = url.pathExtension.isEmpty
                    ? (keep == UTType.movie.identifier ? "mov" : keep == raw ? "dng" : keep == UTType.jpeg.identifier ? "jpg"
                        : keep == UTType.png.identifier ? "png" : "tif")
                    : url.pathExtension
                let dest = FilePanel.uniqueURL(in: folder, name: base + "." + ext)
                do {
                    try FileManager.default.copyItem(at: url, to: dest)
                    // (a RAW that is not whole or something else: the original of the library is tried)
                    if keep == raw, case .failure(let e) = ImageHeaderInfo.read(path: dest.path), developable(dest) == false {
                        job.failed(L("「写真」から読み込めません: %@", e.localizedDescription + " (" + describe(dest.path) + ")"))
                        try? FileManager.default.removeItem(at: dest)
                        done(nil)
                    } else {
                        done(dest)
                    }
                } catch {
                    job.failed(L("「写真」から読み込めません: %@", error.localizedDescription))
                    done(nil)
                }
            } else {
                done(writeTIFF(from: url, name: base, into: folder))
            }
        }
        watch = progress.observe(\.fractionCompleted) { q, _ in job.set(part, q.fractionCompleted) }
        job.onCancel { progress.cancel() }
    }

    private static func developable(_ url: URL) -> Bool { CIRAWFilter(imageURL: url)?.outputImage != nil }

    static func isRawName(_ name: String) -> Bool { rawExtensions.contains((name as NSString).pathExtension.lowercased()) }

    /// A RAW that LibRaw cannot read (JPEG XL, a new camera …): developed by the system, as a 16 bit TIFF in the
    /// app's folder. nil: the system cannot read it either.
    static func developRaw(_ path: String) -> String? {
        guard let f = CIRAWFilter(imageURL: URL(fileURLWithPath: path)), let img = f.outputImage, !img.extent.isInfinite,
              img.extent.width > 1, let cs = CGColorSpace(name: CGColorSpace.sRGB) else { return nil }
        writing.lock()
        defer { writing.unlock() }
        let base = ((path as NSString).lastPathComponent as NSString).deletingPathExtension
        let dest = FilePanel.uniqueURL(in: folder, name: base + " (iOS).tif")
        do {
            try CIContext(options: [.cacheIntermediates: false])
                .writeTIFFRepresentation(of: img, to: dest, format: .RGBA16, colorSpace: cs, options: [:])
            return dest.path
        } catch {
            try? FileManager.default.removeItem(at: dest)
            return nil
        }
    }

    /// what a file that could not be read is: its size and what it begins with (for the message)
    static func describe(_ path: String) -> String {
        let size = (try? FileManager.default.attributesOfItem(atPath: path))?[.size] as? Int
        guard let size, let h = FileHandle(forReadingAtPath: path) else { return L("ファイルを開けません") }
        let d = [UInt8]((try? h.read(upToCount: 16)) ?? Data())
        try? h.close()
        let kind: String
        if d.starts(with: [0xFF, 0xD8]) { kind = "JPEG" }
        else if d.starts(with: [0x89, 0x50]) { kind = "PNG" }
        else if d.count >= 12, d[4...7].elementsEqual(Array("ftyp".utf8)) { kind = "ftyp " + String(decoding: d[8...11], as: UTF8.self) }
        else if d.starts(with: [0x49, 0x49]) || d.starts(with: [0x4D, 0x4D]) { kind = "TIFF/RAW" }
        else { kind = d.prefix(8).map { String(format: "%02X", $0) }.joined(separator: " ") }
        return String(format: "%.1f MB, ", Double(size) / 1_048_576) + kind
    }

    /// HEIC, JPEG, PNG …: upright, as TIFF (16 bit when the picture has more than 8)
    private static func writeTIFF(from url: URL, name: String, into folder: URL) -> URL? {
        guard let src = CGImageSourceCreateWithURL(url as CFURL, nil),
              let props = CGImageSourceCopyPropertiesAtIndex(src, 0, nil) as? [CFString: Any] else { return nil }
        let w = props[kCGImagePropertyPixelWidth] as? Int ?? 0, h = props[kCGImagePropertyPixelHeight] as? Int ?? 0
        let opts: [CFString: Any] = [kCGImageSourceCreateThumbnailFromImageAlways: true,
                                     kCGImageSourceCreateThumbnailWithTransform: true,
                                     kCGImageSourceThumbnailMaxPixelSize: max(w, h, 1),
                                     kCGImageSourceShouldAllowFloat: true]
        guard let img = CGImageSourceCreateThumbnailAtIndex(src, 0, opts as CFDictionary) else { return nil }
        let deep = (props[kCGImagePropertyDepth] as? Int ?? 8) > 8 || img.bitsPerComponent > 8
        var out = img
        if deep, let cs = CGColorSpace(name: CGColorSpace.sRGB),
           let ctx = CGContext(data: nil, width: img.width, height: img.height, bitsPerComponent: 16, bytesPerRow: 0,
                               space: cs, bitmapInfo: CGImageAlphaInfo.noneSkipLast.rawValue | CGBitmapInfo.byteOrder16Little.rawValue) {
            ctx.draw(img, in: CGRect(x: 0, y: 0, width: img.width, height: img.height))
            if let d = ctx.makeImage() { out = d }
        }
        let dest = FilePanel.uniqueURL(in: folder, name: name + ".tif")
        guard let d = CGImageDestinationCreateWithURL(dest as CFURL, UTType.tiff.identifier as CFString, 1, nil) else { return nil }
        CGImageDestinationAddImage(d, out, nil)
        return CGImageDestinationFinalize(d) ? dest : nil
    }
}

@MainActor
private final class PhotoPickerDelegate: NSObject, PHPickerViewControllerDelegate {
    static var current: PhotoPickerDelegate?
    let done: ([PHPickerResult]) -> Void

    private init(_ done: @escaping ([PHPickerResult]) -> Void) { self.done = done }

    static func start(_ picker: PHPickerViewController, done: @escaping ([PHPickerResult]) -> Void) {
        let d = PhotoPickerDelegate(done)
        current = d
        picker.delegate = d
        topViewController()?.present(picker, animated: true)
    }

    func picker(_ picker: PHPickerViewController, didFinishPicking results: [PHPickerResult]) {
        picker.dismiss(animated: true)
        done(results)
        PhotoPickerDelegate.current = nil
    }
}

/// keeps the delegate of a document picker until it is closed
@MainActor
private final class PickerDelegate: NSObject, UIDocumentPickerDelegate {
    static var current: PickerDelegate?
    let done: ([URL]) -> Void

    private init(_ done: @escaping ([URL]) -> Void) { self.done = done }

    static func start(_ picker: UIDocumentPickerViewController, done: @escaping ([URL]) -> Void) {
        let d = PickerDelegate(done)
        current = d
        picker.delegate = d
        topViewController()?.present(picker, animated: true)
    }

    func documentPicker(_ controller: UIDocumentPickerViewController, didPickDocumentsAt urls: [URL]) {
        done(urls)
        PickerDelegate.current = nil
    }

    func documentPickerWasCancelled(_ controller: UIDocumentPickerViewController) {
        PickerDelegate.current = nil
    }
}

/// Files and folders outside the app chosen in the picker: readable while they are "accessed". They stay
/// accessed while the app runs and are remembered as bookmarks, so a processing flow saved with them can read
/// them again after the next start.
enum SecurityScopes {
    private static let key = "AstroStudio.bookmarks"
    private static let maxCount = 400
    private static var accessed: Set<String> = []

    static func remember(_ url: URL) {
        let path = url.standardizedFileURL.path
        if !accessed.contains(path), url.startAccessingSecurityScopedResource() { accessed.insert(path) }
        guard let data = try? url.bookmarkData() else { return }
        var all = UserDefaults.standard.dictionary(forKey: key) as? [String: Data] ?? [:]
        all[path] = data
        if all.count > maxCount { all = Dictionary(uniqueKeysWithValues: all.suffix(maxCount).map { ($0.key, $0.value) }) }
        UserDefaults.standard.set(all, forKey: key)
    }

    /// at the start: access the files and folders chosen before
    static func restore() {
        let all = UserDefaults.standard.dictionary(forKey: key) as? [String: Data] ?? [:]
        var kept: [String: Data] = [:]
        for (_, data) in all {
            var stale = false
            guard let url = try? URL(resolvingBookmarkData: data, bookmarkDataIsStale: &stale) else { continue }
            let path = url.standardizedFileURL.path
            if url.startAccessingSecurityScopedResource() { accessed.insert(path) }
            kept[path] = stale ? ((try? url.bookmarkData()) ?? data) : data
        }
        UserDefaults.standard.set(kept, forKey: key)
    }
}
#endif


/// Settings in groups inside a scrolling panel. The Mac: a grouped Form. iPhone / iPad: a Form scrolls by itself
/// and gets no height inside a ScrollView (the settings would not be shown), so the same rows in a box.
struct SettingsForm<Content: View>: View {
    @ViewBuilder var content: Content

    var body: some View {
        #if os(macOS)
        Form { content }.formStyle(.grouped)
        #else
        VStack(alignment: .leading, spacing: 14) { content }
            .padding(12)
            .frame(maxWidth: .infinity, alignment: .leading)
            .background(RoundedRectangle(cornerRadius: 10).fill(Color(uiColor: .secondarySystemBackground)))
        #endif
    }
}

/// A menu of choices with its name: in a Form the Mac shows a Picker's name; iPhone / iPad outside a Form show
/// only the choice, so the name beside it there.
struct MenuPicker<Value: Hashable, Content: View>: View {
    let title: String
    @Binding var selection: Value
    @ViewBuilder var content: Content

    var body: some View {
        #if os(macOS)
        Picker(title, selection: $selection) { content }
        #else
        LabeledContent(title) {
            Picker(title, selection: $selection) { content }.labelsHidden()
        }
        #endif
    }
}
