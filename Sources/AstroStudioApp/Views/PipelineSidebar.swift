import SwiftUI

/// The processing sequence drawn as connected boxes.
///  * "+" on a connector inserts a new box at that position
///  * drag a box onto another box (or onto the end) to reorder
///  * boxes that are applied per frame are fused and drawn with a bar on the left
///  * the run panel at the bottom executes the sequence
struct PipelineSidebar: View {
    @EnvironmentObject var model: StudioModel

    var body: some View {
        VStack(spacing: 0) {
            HStack {
                Image(systemName: "list.bullet.rectangle.portrait").foregroundStyle(Color.accentColor)
                Text(L("処理シーケンス")).font(.headline)
                if model.isRunning {
                    Text(L("実行中")).font(.caption.bold()).foregroundStyle(.white)
                        .padding(.horizontal, 6).padding(.vertical, 1)
                        .background(Capsule().fill(Color.accentColor))
                }
                Spacer()
                Menu {
                    Button(L("処理フローを開く…")) { model.openPipeline() }
                    Button(L("処理フローを保存…")) { model.savePipeline() }
                    Divider()
                    Section(L("プリセットに置き換える")) {
                        ForEach(StudioModel.presets) { p in
                            Button(p.title) { model.loadPreset(p.id) }
                        }
                    }
                    #if os(iOS)
                    Divider()
                    MobileMoreMenuItems()  // (the Mac: in the menu bar)
                    #endif
                } label: {
                    Image(systemName: "ellipsis.circle")
                }
                .borderlessMenuStyle()
                .fixedSize()
                .disabled(model.isRunning)
            }
            .padding(.horizontal, 12)
            .padding(.vertical, 8)
            Divider()

            ScrollViewReader { proxy in
                ScrollView {
                    VStack(spacing: 0) {
                        Terminal(text: L("開始"), systemImage: "flag")
                        ForEach(Array(model.steps.enumerated()), id: \.element.id) { index, step in
                            Connector(position: index, fused: isFused(index), dropTarget: step.id)
                            StepBox(index: index, step: step, perFrameGroup: isPerFrame(index))
                                .id(step.id)
                        }
                        Connector(position: model.steps.count, fused: false, dropTarget: nil)
                        AddBox()
                    }
                    .padding(8)
                }
                .onChange(of: model.selection) { id in
                    if let id, !model.isRunning { withAnimation { proxy.scrollTo(id) } }
                }
                .onChange(of: model.runningStepID) { id in
                    // follow the execution
                    if let id { withAnimation(.easeInOut(duration: 0.35)) { proxy.scrollTo(id, anchor: .center) } }
                }
            }

            Divider()
            RunPanel()
        }
        .background(Color.astroWindowBackground)
    }

    /// enabled transform steps that will be executed together (frame by frame)
    private func isPerFrame(_ i: Int) -> Bool {
        model.steps[i].descriptor?.isTransform == true
    }

    /// connector between two per-frame steps (only disabled steps in between)
    private func isFused(_ i: Int) -> Bool {
        guard i > 0, isPerFrame(i), model.steps[i].enabled else { return false }
        var j = i - 1
        while j >= 0 && !model.steps[j].enabled { j -= 1 }
        return j >= 0 && isPerFrame(j)
    }
}

// MARK: - boxes

private struct StepBox: View {
    @EnvironmentObject var model: StudioModel
    @Environment(\.astroOpenWindow) private var openWindow
    let index: Int
    let step: StepItem
    let perFrameGroup: Bool
    @State private var dropHover = false

    var body: some View {
        let selected = model.selection == step.id
        let status = model.stepStatus[step.id] ?? .none
        let tint = stepColor(step.componentId)
        let singleImage = model.steps.contains(where: { $0.componentId == "input.image" })
        HStack(spacing: 0) {
            Rectangle()
                .fill(tint.opacity(step.enabled ? 0.9 : 0.35))
                .frame(width: 4)
            HStack(alignment: .center, spacing: 7) {
                ZStack {
                    Circle().fill(step.enabled ? tint.opacity(0.9) : Color.gray.opacity(0.4))
                    Text("\(index + 1)").font(.caption2.bold().monospacedDigit()).foregroundStyle(.white)
                }
                .frame(width: 18, height: 18)

                VStack(alignment: .leading, spacing: 1) {
                    HStack(spacing: 4) {
                        Image(systemName: componentIcon(step.componentId)).font(.caption).foregroundStyle(tint)
                        Text(step.descriptor?.name ?? step.componentId)
                            .strikethrough(!step.enabled)  // (of Text: a view has it since macOS 13)
                            .font(.caption.weight(.semibold))
                            .lineLimit(1)
                        if perFrameGroup && !singleImage {
                            Image(systemName: "square.stack.3d.down.right")
                                .font(.system(size: 9))
                                .foregroundStyle(Color.accentColor)
                                .help(L("各フレームに適用（スタックの前に1枚ずつ）"))
                        }
                    }
                    let summary = model.summary(step)
                    Text(summary.isEmpty ? (step.descriptor?.categoryTitle ?? "") : summary)
                        .font(.caption2)
                        .foregroundStyle(.secondary)
                        .lineLimit(1)
                        .truncationMode(.tail)
                }
                Spacer(minLength: 2)
                StatusIcon(status: status)
                Toggle("", isOn: Binding(get: { step.enabled }, set: { model.setEnabled(step.id, $0) }))
                    .labelsHidden()
                    .checkboxToggleStyle()
                    .controlSize(.small)
                    .help(L("この処理を実行する"))
                    .disabled(model.isRunning)
            }
            .padding(.horizontal, 7)
            .padding(.vertical, 5)
        }
        .background(
            RoundedRectangle(cornerRadius: 7)
                .fill(Color.astroControlBackground)
                .overlay(RoundedRectangle(cornerRadius: 7).fill(boxFill(status, tint)))
        )
        .overlay(
            RoundedRectangle(cornerRadius: 7)
                .strokeBorder(boxBorder(selected: selected, status: status, tint: tint),
                              lineWidth: selected || dropHover || status == .running ? 2.5 : 1.5)
        )
        // (no shadow: the clip below would cut it away, and each box would cost an extra pass on slow GPUs)
        .clipShape(RoundedRectangle(cornerRadius: 7))
        .opacity(step.enabled ? 1 : 0.6)
        .animation(.easeInOut(duration: 0.25), value: status)
        .contentShape(Rectangle())
        .onTapGesture(count: 2) {
            model.selection = step.id
            showWindow("step-editor", value: step.id, openWindow)
        }
        .onTapGesture { model.selection = step.id }
        .textDraggable(step.id.uuidString)
        .textDropDestination { items, _ in
            guard !model.isRunning, let s = items.first, let id = UUID(uuidString: s) else { return false }
            model.moveStep(id, before: step.id)
            return true
        } isTargeted: { dropHover = $0 }
        .contextMenu {
            Button(L("調整ウィンドウを開く")) { showWindow("step-editor", value: step.id, openWindow) }
            Button(step.enabled ? L("無効にする") : L("有効にする")) { model.setEnabled(step.id, !step.enabled) }
            Button(L("上へ移動")) { model.moveStep(step.id, by: -1) }.disabled(index == 0)
            Button(L("下へ移動")) { model.moveStep(step.id, by: 1) }.disabled(index == model.steps.count - 1)
            Divider()
            Button(L("削除"), role: .destructive) { model.removeStep(step.id) }
        }
    }

    /// light color while running / after running
    private func boxFill(_ status: StepRunStatus, _ tint: Color) -> Color {
        switch status {
        case .running: return tint.opacity(0.22)
        case .done: return tint.opacity(0.07)
        case .failed: return Color.red.opacity(0.15)
        default: return .clear
        }
    }

    private func boxBorder(selected: Bool, status: StepRunStatus, tint: Color) -> Color {
        if dropHover { return Color.accentColor.opacity(0.8) }
        if selected { return Color.accentColor }
        if status == .failed { return .red }
        if status == .running { return tint }
        return tint.opacity(step.enabled ? 0.55 : 0.25)
    }

    private var icon: String {
        switch step.componentId {
        case "input.files", "input.image": return "folder"
        case let id where id.hasPrefix("master."): return "square.stack.3d.up"
        case let id where id.hasPrefix("output."): return "square.and.arrow.down"
        case "register.stars": return "scope"
        case "stack.integrate": return "square.stack"
        case let id where id.hasPrefix("tone."): return "chart.xyaxis.line"
        case let id where id.hasPrefix("mask."): return "theatermasks"
        case let id where id.hasPrefix("background."): return "square.3.layers.3d.down.left"
        case let id where id.hasPrefix("filter."): return "camera.filters"
        case let id where id.hasPrefix("color."): return "paintpalette"
        default: return step.descriptor?.isTransform == true ? "wand.and.stars" : "gearshape"
        }
    }
}

private struct StatusIcon: View {
    let status: StepRunStatus

    var body: some View {
        switch status {
        case .running: ProgressView().controlSize(.small)
        case .done: Image(systemName: "checkmark.circle.fill").foregroundStyle(.green).help(L("完了"))
        case .skipped: Image(systemName: "minus.circle").foregroundStyle(.secondary).help(L("スキップ"))
        case .failed: Image(systemName: "xmark.octagon.fill").foregroundStyle(.red).help(L("エラー"))
        case .none: Color.clear.frame(width: 16, height: 16)
        }
    }
}

/// Arrow between boxes with a "+" menu to insert a step at this position.
private struct Connector: View {
    @EnvironmentObject var model: StudioModel
    let position: Int
    let fused: Bool
    let dropTarget: StepItem.ID?
    @State private var hover = false
    @State private var dropHover = false

    var body: some View {
        ZStack {
            VStack(spacing: 0) {
                Rectangle()
                    .fill(fused ? Color.accentColor.opacity(0.8) : Color.gray.opacity(0.5))
                    .frame(width: fused ? 3 : 1.5)
                Image(systemName: "arrowtriangle.down.fill")
                    .font(.system(size: 6))
                    .foregroundStyle(fused ? Color.accentColor : Color.gray)
            }
            if dropHover {
                Capsule().fill(Color.accentColor).frame(height: 3)
            }
            if hover && !model.isRunning {
                AddMenu(position: position) {
                    Image(systemName: "plus.circle.fill")
                        .font(.system(size: 13))
                        .foregroundStyle(Color.accentColor)
                        .background(Circle().fill(Color.astroWindowBackground))
                }
                .offset(x: 34)
            }
        }
        .frame(maxWidth: .infinity)
        .frame(height: 16)
        .contentShape(Rectangle())
        .onHover { hover = $0 }
        .textDropDestination { items, _ in
            guard !model.isRunning, let s = items.first, let id = UUID(uuidString: s) else { return false }
            model.moveStep(id, before: dropTarget)
            return true
        } isTargeted: { dropHover = $0 }
        .help(L("＋で処理を挿入 / 処理をドラッグしてここへ移動"))
    }
}

/// Menu listing all components, grouped by category.
private struct AddMenu<MenuLabel: View>: View {
    @EnvironmentObject var model: StudioModel
    let position: Int
    @ViewBuilder let label: () -> MenuLabel

    var body: some View {
        Menu {
            ForEach(ComponentCatalog.byCategory) { group in
                Section(group.title) {
                    ForEach(group.items) { c in
                        Button { model.insertStep(c.id, at: position) } label: {
                            Label(c.name, systemImage: componentIcon(c.id))
                        }
                    }
                }
            }
        } label: {
            label()
        }
        .borderlessMenuStyle()
        .menuIndicator(.hidden)
        .fixedSize()
    }
}

private struct AddBox: View {
    @EnvironmentObject var model: StudioModel

    var body: some View {
        AddMenu(position: model.steps.count) {
            HStack {
                Image(systemName: "plus")
                Text(L("処理を追加"))
            }
            .font(.caption)
            .frame(maxWidth: .infinity)
            .padding(.vertical, 5)
        }
        .frame(maxWidth: .infinity)
        .background(
            RoundedRectangle(cornerRadius: 8)
                .strokeBorder(style: StrokeStyle(lineWidth: 1, dash: [4, 3]))
                .foregroundStyle(.secondary)
        )
        .disabled(model.isRunning)
    }
}

private struct Terminal: View {
    let text: String
    let systemImage: String

    var body: some View {
        Label(text, systemImage: systemImage)
            .font(.caption2.weight(.semibold))
            .foregroundStyle(.secondary)
            .padding(.horizontal, 10)
            .padding(.vertical, 2)
            .background(Capsule().stroke(Color.gray.opacity(0.5)))
    }
}

// MARK: - run panel

private struct RunPanel: View {
    @EnvironmentObject var model: StudioModel

    var body: some View {
        VStack(alignment: .leading, spacing: 8) {
            HStack(spacing: 6) {
                Image(systemName: "folder").foregroundStyle(.secondary)
                Text(model.outputDirectory.isEmpty ? L("出力フォルダ未設定")
                                                    : (model.outputDirectory as NSString).lastPathComponent)
                    .lineLimit(1).truncationMode(.middle)
                    .foregroundStyle(model.outputDirectory.isEmpty ? Color.orange : Color.primary)
                    .help(model.outputDirectory)
                Spacer()
                #if os(macOS)  // (iPhone / iPad: always the app's folder)
                Button(L("変更…")) { model.chooseOutputDirectory() }
                    .controlSize(.small)
                    .disabled(model.isRunning)
                #endif
            }
            .font(.caption)
            HStack(spacing: 6) {
                Image(systemName: "doc.on.doc").foregroundStyle(.secondary)
                Text(L("同じ名前のファイル:")).foregroundStyle(.secondary)
                Picker("", selection: Binding(get: { model.outputMode }, set: { model.outputMode = $0 })) {
                    ForEach(StudioModel.outputModes) { Text($0.label).tag($0.id) }
                }
                .labelsHidden()
                .controlSize(.small)
                .disabled(model.isRunning)
            }
            .font(.caption)

            if model.isRunning {
                ProgressView(value: model.progress)
                Text(model.statusText)
                    .font(.caption).foregroundStyle(.secondary)
                    .lineLimit(2)
                Button(role: .cancel) { model.cancel() } label: {
                    Label(L("中止"), systemImage: "stop.fill").frame(maxWidth: .infinity)
                }
                .controlSize(.large)
            } else {
                Button { model.run() } label: {
                    Label(L("シーケンスを実行"), systemImage: "play.fill").frame(maxWidth: .infinity)
                }
                .buttonStyle(.borderedProminent)
                .controlSize(.large)
                .help("⌘R")
                Text(model.statusText)
                    .font(.caption).foregroundStyle(.secondary)
                    .lineLimit(2)
            }
        }
        .padding(12)
    }
}

/// Color of a group of processes (box border, number, icon)
func stepColor(_ componentId: String) -> Color {
    switch componentId.split(separator: ".").first.map(String.init) ?? "" {
    case "input": return Color(red: 0.25, green: 0.55, blue: 0.95)
    case "master", "calib": return Color(red: 0.95, green: 0.58, blue: 0.18)
    case "register", "stack": return Color(red: 0.62, green: 0.42, blue: 0.92)
    case "color": return Color(red: 0.22, green: 0.72, blue: 0.4)
    case "tone": return Color(red: 0.92, green: 0.36, blue: 0.62)
    case "background": return Color(red: 0.78, green: 0.62, blue: 0.28)
    case "filter": return Color(red: 0.18, green: 0.7, blue: 0.78)
    case "mask": return Color(red: 0.9, green: 0.3, blue: 0.3)
    case "output": return Color(red: 0.5, green: 0.55, blue: 0.62)
    case "compose": return Color(red: 0.95, green: 0.74, blue: 0.2)
    case "adjust": return Color(red: 0.98, green: 0.48, blue: 0.33)
    case "geometry": return Color(red: 0.45, green: 0.6, blue: 0.85)
    case "snapshot", "blend", "math": return Color(red: 0.62, green: 0.45, blue: 0.9)
    case "repair": return Color(red: 0.35, green: 0.72, blue: 0.62)
    case "layer": return Color(red: 0.38, green: 0.42, blue: 0.98)
    default: return Color.accentColor
    }
}
