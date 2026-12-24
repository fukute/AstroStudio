#if os(macOS)
import AppKit
#endif
import Foundation

/// 操作ログ: what was done and what happened — files and folders opened, processes added / changed /
/// removed, long jobs (start, end, 中止), messages and errors, and where the frames are when a job
/// stops. Kept in ~/Library/Logs/AstroStudio/operations.log (the one before it: operations.1.log, about
/// 2 MB each) so a problem can be looked at afterwards: ヘルプ → 操作ログを表示.
///
/// One line per event: "2026-11-29 10:21:05.123 [タイムラプス] 動画プレビューを作成（640）".
/// A value changed many times in a row (a slider, a progress text) is written once, with its last value,
/// when it settles or something else happens.
enum OpLog {
    static let folder: URL = FileManager.default.urls(for: .libraryDirectory, in: .userDomainMask)[0]
        .appendingPathComponent("Logs/AstroStudio", isDirectory: true)
    static let url = folder.appendingPathComponent("operations.log")
    static let previousURL = folder.appendingPathComponent("operations.1.log")

    private static let queue = DispatchQueue(label: "AstroStudio.OpLog", qos: .utility)
    private static var handle: FileHandle?
    private static var size: UInt64 = 0
    private static let maxSize: UInt64 = 2 << 20
    private static var pending: (key: String, line: String)?
    private static var pendingWork: DispatchWorkItem?
    private static let stamp: DateFormatter = {
        let f = DateFormatter()
        f.locale = Locale(identifier: "en_US_POSIX")
        f.dateFormat = "yyyy-MM-dd HH:mm:ss.SSS"
        return f
    }()

    /// the start of a session: the app, the Mac
    static func startSession() {
        let info = ProcessInfo.processInfo
        let v = Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? "-"
        let os = info.operatingSystemVersion
        write(L("アプリ"), L("==== 起動  AstroStudio %@（コア %@）  macOS %@.%@.%@  ", v, ComponentCatalog.version, os.majorVersion, os.minorVersion, os.patchVersion)
                .replacingOccurrences(of: "macOS", with: platformSystemName)
              + L("CPU %@ コア  メモリ %@ GB", info.activeProcessorCount, info.physicalMemory >> 30))
        #if os(iOS)
        // iPhone / iPad: the model, the address space and the free storage (temporary files stand in for memory)
        var u = utsname()
        uname(&u)
        let model = withUnsafeBytes(of: &u.machine) { String(decoding: $0.prefix { $0 != 0 }, as: UTF8.self) }
        let a = ComponentCatalog.addressSpaceMB
        let free = ((try? URL(fileURLWithPath: NSTemporaryDirectory())
            .resourceValues(forKeys: [.volumeAvailableCapacityForImportantUsageKey]))?
            .volumeAvailableCapacityForImportantUsage).map { Double($0) / 1_073_741_824 } ?? 0
        write(L("アプリ"), L("機種 %@  アドレス空間 %@ / %@ MB  ストレージの空き %@ GB", model, a.used, a.total,
                           String(format: "%.1f", free)))
        #endif
    }

    /// one event (detail: more lines, indented)
    static func write(_ area: String, _ text: String, detail: [String] = []) {
        #if os(iOS)
        // iPhone / iPad: the system stops the app beyond its share of the memory: how much each step left
        let text = text + "  " + memoryText
        #endif
        let date = Date()
        queue.async {
            flushPending()
            append(format(date, area, text))
            for d in detail where !d.isEmpty { append("        " + oneLine(d)) }
        }
    }

    /// a value that changes many times in a row: only its last value is written (when it settles for
    /// 1.5 s, or something else is written)
    static func change(_ area: String, key: String, _ text: String) {
        #if os(iOS)
        let text = text + "  " + memoryText
        #endif
        let date = Date()
        queue.async {
            if let p = pending, p.key != key { append(p.line) }
            pending = (key, format(date, area, text))
            pendingWork?.cancel()
            let w = DispatchWorkItem { flushPending() }
            pendingWork = w
            queue.asyncAfter(deadline: .now() + 1.5, execute: w)
        }
    }

    /// a status text: progress ("書き出し中… 12 / 300") is one changing value, a new kind of status a new line
    static func status(_ area: String, _ text: String) {
        guard !text.isEmpty else { return }
        let head = text.prefix { !$0.isNumber && $0 != "…" }
        change(area, key: "status." + area + "." + head, text)
    }

    /// everything written to the file (before it is shown or opened)
    #if os(iOS)
    /// the app's memory now: used and what is left of its share
    static var memoryText: String {
        let gpu = ComponentCatalog.gpuMemoryMB, file = ComponentCatalog.fileBackedMB
        var t = gpu > 0
            ? L("〔メモリ 使用 %@ MB（GPU %@ MB）・残り %@ MB", ComponentCatalog.processMemoryMB, gpu, ComponentCatalog.memoryForWorkMB)
            : L("〔メモリ 使用 %@ MB・残り %@ MB", ComponentCatalog.processMemoryMB, ComponentCatalog.memoryForWorkMB)
        // large blocks in temporary files (the share was short) and the address space they take
        if file > 0 {
            let a = ComponentCatalog.addressSpaceMB
            t += L("・一時ファイル %@ MB（アドレス空間 %@ / %@ MB）", file, a.used, a.total)
        }
        return t + L("〕")
    }
    #endif

    static func flush() {
        queue.sync {
            flushPending()
            try? handle?.synchronize()
        }
    }

    /// the Mac: in the Finder; iPhone / iPad: "ファイルに保存"
    static func reveal() {
        flush()
        FilePanel.reveal(url, folder: folder)
    }

    static func open() {
        flush()
        FilePanel.openExternally(url)
    }

    /// a value shortened for the log (long ones: brush strokes, lists of files)
    static func short(_ v: String, _ n: Int = 60) -> String {
        v.count > n ? String(v.prefix(n)) + L("…（%@ 文字）", v.count) : v
    }

    /// the fields that differ between two values of a struct ("fps 30 → 24、hold 1 → 2")
    static func differences<T>(_ a: T, _ b: T) -> String {
        let parts = zip(Mirror(reflecting: a).children, Mirror(reflecting: b).children).compactMap { p, q -> String? in
            let s = "\(p.value)", t = "\(q.value)"
            return s == t ? nil : "\(p.label ?? "?") \(short(s, 40)) → \(short(t, 40))"
        }
        return parts.isEmpty ? L("（変更）") : parts.joined(separator: L("、"))
    }

    /// the history of the image adjustment: what was added, changed, switched on / off, removed
    static func history(from old: [HistoryItem], to new: [HistoryItem]) {
        func flat(_ list: [HistoryItem], _ d: inout [UUID: HistoryItem], _ order: inout [UUID]) {
            for i in list {
                d[i.id] = i
                order.append(i.id)
                flat(i.children, &d, &order)
            }
        }
        var a: [UUID: HistoryItem] = [:], b: [UUID: HistoryItem] = [:]
        var oa: [UUID] = [], ob: [UUID] = []
        flat(old, &a, &oa)
        flat(new, &b, &ob)
        func text(_ p: [String: String]) -> String {
            short(p.sorted { $0.key < $1.key }.map { "\($0.key)=\(short($0.value, 30))" }.joined(separator: " "), 240)
        }
        var lines: [String] = []
        for id in ob {
            guard let n = b[id] else { continue }
            guard let o = a[id] else {
                lines.append(L("追加: %@  ", n.title) + text(n.params))
                continue
            }
            if o.enabled != n.enabled { lines.append((n.enabled ? L("有効に: ") : L("無効に: ")) + n.title) }
            if o.params != n.params {
                let keys = Set(o.params.keys).union(n.params.keys).filter { o.params[$0] != n.params[$0] }.sorted()
                lines.append(L("変更: %@  ", n.title) + short(keys.map {
                    "\($0) \(short(o.params[$0] ?? "-", 30)) → \(short(n.params[$0] ?? "-", 30))"
                }.joined(separator: L("、")), 240))
            } else if o.title != n.title {
                lines.append(L("名前: %@ → %@", o.title, n.title))
            }
            if n.failed && !o.failed { lines.append(L("適用できずにオフ: %@", n.title)) }
        }
        for id in oa where b[id] == nil {
            if let o = a[id] { lines.append(L("削除: %@", o.title)) }
        }
        if lines.isEmpty && oa != ob { lines.append(L("順番を変更")) }
        guard !lines.isEmpty else { return }
        if lines.count > 8 {
            write(L("画像の調整"), L("履歴: %@ 件の変更", lines.count), detail: Array(lines.prefix(8)) + ["…"])
        } else {
            for l in lines { write(L("画像の調整"), L("履歴: ") + l) }
        }
    }

    // MARK: - on the queue

    private static func format(_ date: Date, _ area: String, _ text: String) -> String {
        stamp.string(from: date) + " [" + area + "] " + oneLine(text)
    }

    private static func oneLine(_ s: String) -> String {
        s.replacingOccurrences(of: "\r", with: " ").replacingOccurrences(of: "\n", with: " / ")
    }

    private static func flushPending() {
        pendingWork?.cancel()
        pendingWork = nil
        if let p = pending {
            pending = nil
            append(p.line)
        }
    }

    private static func append(_ line: String) {
        if handle == nil { openFile() }
        guard let h = handle, let data = (line + "\n").data(using: .utf8) else { return }
        try? h.write(contentsOf: data)
        size += UInt64(data.count)
        if size > maxSize { rotate() }
    }

    private static func openFile() {
        let fm = FileManager.default
        try? fm.createDirectory(at: folder, withIntermediateDirectories: true)
        if let s = (try? fm.attributesOfItem(atPath: url.path))?[.size] as? NSNumber, s.uint64Value > maxSize {
            try? fm.removeItem(at: previousURL)
            try? fm.moveItem(at: url, to: previousURL)
        }
        if !fm.fileExists(atPath: url.path) { fm.createFile(atPath: url.path, contents: nil) }
        handle = try? FileHandle(forWritingTo: url)
        size = (try? handle?.seekToEnd()) ?? 0
    }

    private static func rotate() {
        try? handle?.close()
        handle = nil
        let fm = FileManager.default
        try? fm.removeItem(at: previousURL)
        try? fm.moveItem(at: url, to: previousURL)
        openFile()
    }
}
