#if os(macOS)
#if os(macOS)
import AppKit
#endif
#endif
import SwiftUI
import UniformTypeIdentifiers

/// Editor of the "input.files" step: one list per frame type.
struct FileInputView: View {
    @EnvironmentObject var model: StudioModel
    let stepID: StepItem.ID
    @State private var role: FrameRole = .light

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            Picker("", selection: $role) {
                ForEach(FrameRole.allCases) { r in
                    Text("\(r.label) (\(model.files(stepID, r.paramKey).count))").tag(r)
                }
            }
            .pickerStyle(.segmented)
            .labelsHidden()

            FileListEditor(title: role.label, stepID: stepID, key: role.paramKey)
                .id(role)

            Text(hint(role)).font(.caption).foregroundStyle(.secondary)
                .fixedSize(horizontal: false, vertical: true)

            Toggle(L("整合性チェック（サイズ・露出・温度・ISO）"),
                   isOn: Binding(get: { model.value(stepID, "check") == "true" },
                                 set: { model.setValue(stepID, "check", $0 ? "true" : "false") }))
        }
    }

    private func hint(_ r: FrameRole) -> String {
        switch r {
        case .light: return L("対象を撮影したフレーム。カメラRAW（各社。富士フイルムのX-Transは未対応）・DNG・FITS・TIFF・JPEG・PNG を指定できます。フォルダのドロップにも対応。")
        case .dark: return L("ライトと同じ露出時間・温度・ISO（ゲイン）で、レンズキャップをして撮影したフレーム。")
        case .flat: return L("均一な光源（フラットパネル・薄明の空など）を、ライトと同じ光学系・ピント・回転角で撮影したフレーム。")
        case .bias: return L("最短露出で遮光して撮影したフレーム。ダークフラットがない場合のフラットのオフセットに使います。")
        case .darkFlat: return L("フラットと同じ露出時間で遮光して撮影したフレーム（フラットのオフセット）。")
        }
    }
}

/// List of files stored in a FileList parameter (newline separated paths).
struct FileListEditor: View {
    @EnvironmentObject var model: StudioModel
    let title: String
    let stepID: StepItem.ID
    let key: String
    @State private var selection = Set<String>()
    @State private var dropTargeted = false

    var body: some View {
        let files = model.files(stepID, key)
        VStack(alignment: .leading, spacing: 6) {
            List(selection: $selection) {
                ForEach(files, id: \.self) { path in
                    FileRow(path: path)
                        .tag(path)
                        #if os(iOS)
                        // (a list selects only in edit mode on iPhone / iPad: a tap selects and shows the file)
                        .contentShape(Rectangle())
                        .onTapGesture { selection = [path] }
                        .listRowBackground(selection.contains(path) ? Color.accentColor.opacity(0.18) : nil)
                        #endif
                }
                #if os(iOS)
                .onDelete { rows in
                    model.removeFiles(Set(rows.map { files[$0] }), from: stepID, key: key)
                    selection.removeAll()
                }
                #endif
            }
            .frame(minHeight: 220)
            .overlay {
                if files.isEmpty {
                    VStack(spacing: 6) {
                        Image(systemName: "tray.and.arrow.down").font(.title)
                        Text(isMobilePlatform ? L("「追加…」で%@ファイルを選びます", title)
                                              : L("%@ファイルをここにドロップ\nまたは「追加…」", title))
                            .multilineTextAlignment(.center)
                    }
                    .foregroundStyle(.secondary)
                }
            }
            .overlay(RoundedRectangle(cornerRadius: 6).stroke(Color.accentColor, lineWidth: dropTargeted ? 2 : 0))
            .onDrop(of: [UTType.fileURL], isTargeted: $dropTargeted, perform: handleDrop)
            .onChange(of: selection) { sel in
                if sel.count == 1, let p = sel.first { model.show(.file(p)) }
            }
            .onAppear { model.loadHeaders(files) }

            HStack {
                Button(L("追加…"), action: addFiles)
                #if os(iOS)
                // (the picker of iPhone / iPad chooses files or a folder, not both)
                Button(L("フォルダを追加…"), action: addFolder)
                #endif
                Button(L("削除")) {
                    model.removeFiles(selection, from: stepID, key: key)
                    selection.removeAll()
                }
                .disabled(selection.isEmpty)
                Button(L("すべて削除")) {
                    model.clearFiles(stepID, key: key)
                    selection.removeAll()
                }
                .disabled(files.isEmpty)
                Spacer()
                Text(L("%@ 枚", files.count)).foregroundStyle(.secondary)
            }
        }
    }

    private func addFiles() {
        FilePanel.open(message: L("%@ファイル（またはフォルダ）を選択", title), multiple: true, files: true,
                       directories: true, photos: true) { urls in model.addFiles(urls, to: stepID, key: key) }
    }

    private func addFolder() {
        FilePanel.open(message: L("%@ファイル（またはフォルダ）を選択", title), files: false,
                       directories: true) { urls in model.addFiles(urls, to: stepID, key: key) }
    }

    private func handleDrop(_ providers: [NSItemProvider]) -> Bool {
        let group = DispatchGroup()
        var urls: [URL] = []
        let lock = NSLock()
        for p in providers where p.hasItemConformingToTypeIdentifier(UTType.fileURL.identifier) {
            group.enter()
            _ = p.loadObject(ofClass: URL.self) { url, _ in
                if let url { lock.lock(); urls.append(url); lock.unlock() }
                group.leave()
            }
        }
        group.notify(queue: .main) {
            model.addFiles(urls.sorted { $0.path.localizedStandardCompare($1.path) == .orderedAscending },
                           to: stepID, key: key)
        }
        return true
    }
}

private struct FileRow: View {
    @EnvironmentObject var model: StudioModel
    let path: String

    var body: some View {
        VStack(alignment: .leading, spacing: 2) {
            Text((path as NSString).lastPathComponent).lineLimit(1)
            if let h = model.headers[path] {
                Text(h.summary).font(.caption).foregroundStyle(.secondary).lineLimit(1)
            } else if let e = model.headerErrors[path] {
                Text(e).font(.caption).foregroundStyle(.red).lineLimit(1)
            } else {
                Text(L("読み込み中…")).font(.caption).foregroundStyle(.tertiary)
            }
        }
        .help(path)
    }
}
