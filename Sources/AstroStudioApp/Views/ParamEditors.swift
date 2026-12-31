#if os(macOS)
#if os(macOS)
import AppKit
#endif
#endif
import SwiftUI

/// Generic editor for one component parameter (string-backed).
struct ParamEditor: View {
    let spec: ParamSpecInfo
    @Binding var value: String
    var stepID: StepItem.ID? = nil  // nil: image workspace (no file lists; curves edited in the panel)
    var componentId: String? = nil  // colored slider tracks (ParamGradients)

    var body: some View {
        Group {
            switch spec.type {
            case .bool:
                Toggle(spec.label, isOn: Binding(get: { value == "true" }, set: { value = $0 ? "true" : "false" }))
            case .int:
                NumberField(label: spec.label, value: $value, spec: spec, integer: true,
                            gradient: ParamGradients.gradient(componentId: componentId, key: spec.key, spec: spec))
            case .float:
                NumberField(label: spec.label, value: $value, spec: spec, integer: false,
                            gradient: ParamGradients.gradient(componentId: componentId, key: spec.key, spec: spec))
            case .enumeration:
                #if os(macOS)
                Picker(spec.label, selection: $value) {
                    ForEach(spec.options, id: \.value) { Text($0.label).tag($0.value) }
                }
                #else
                // outside a Form a menu shows only its choice: the name beside it
                LabeledContent(spec.label) {
                    Picker(spec.label, selection: $value) {
                        ForEach(spec.options, id: \.value) { Text($0.label).tag($0.value) }
                    }
                    .labelsHidden()
                }
                #endif
            case .string:
                #if os(macOS)
                TextField(spec.label, text: $value)
                #else
                LabeledContent(spec.label) {
                    TextField(spec.label, text: $value).multilineTextAlignment(.trailing)
                }
                #endif
            case .directory, .file:
                PathField(label: spec.label, value: $value, directory: spec.type == .directory)
            case .fileList:
                if let stepID {
                    FileListEditor(title: spec.label, stepID: stepID, key: spec.key)
                } else {
                    GrowingTextField(title: spec.label, text: $value)
                }
            case .curve:
                if let stepID {
                    CurveParamRow(label: spec.label, value: value, stepID: stepID)
                } else {
                    EmptyView()  // the workspace shows the curve editor above the parameters
                }
            }
        }
        .help(spec.description)
    }
}

/// Curves are edited in the step's editor window; the list only shows a small thumbnail.
private struct CurveParamRow: View {
    @Environment(\.astroOpenWindow) private var openWindow
    let label: String
    let value: String
    let stepID: StepItem.ID

    var body: some View {
        LabeledContent(label) {
            HStack {
                Canvas { ctx, sz in
                    let pts = CurveMath.parse(value)
                    var diag = Path()
                    diag.move(to: CGPoint(x: 0, y: sz.height))
                    diag.addLine(to: CGPoint(x: sz.width, y: 0))
                    ctx.stroke(diag, with: .color(.gray.opacity(0.4)), lineWidth: 1)
                    var path = Path()
                    for k in 0...40 {
                        let x = CGFloat(k) / 40
                        let p = CGPoint(x: x * sz.width, y: (1 - CurveMath.evaluate(pts, x)) * sz.height)
                        if k == 0 { path.move(to: p) } else { path.addLine(to: p) }
                    }
                    ctx.stroke(path, with: .color(.accentColor), lineWidth: 1.5)
                }
                .frame(width: 44, height: 44)
                .overlay(RoundedRectangle(cornerRadius: 3).stroke(Color.gray.opacity(0.4)))
                Button(L("調整ウィンドウで編集…")) { showWindow("step-editor", value: stepID, openWindow) }
            }
        }
    }
}

private struct NumberField: View {
    let label: String
    @Binding var value: String
    let spec: ParamSpecInfo
    let integer: Bool
    var gradient: Gradient? = nil
    @State private var text = ""

    var body: some View {
        if let gradient, spec.isBounded {
            // colored track: label and value above, the slider over the full width below
            VStack(alignment: .leading, spacing: 3) {
                HStack {
                    Text(label)
                    Spacer()
                    valueField
                }
                GradientSlider(value: Binding(get: { Double(value) ?? 0 },
                                              set: { value = integer ? String(Int($0.rounded())) : Self.format($0) }),
                               range: spec.minValue...spec.maxValue, gradient: gradient,
                               defaultValue: Double(spec.defaultValue) ?? spec.minValue)
            }
            .onAppear { text = value }
            .onDisappear(perform: commit)
        } else {
            plain
        }
    }

    private var valueField: some View {
        TextField("", text: $text)
            #if os(iOS)
            .keyboardType(.numbersAndPunctuation)
            #endif
            .frame(width: 72)
            .multilineTextAlignment(.trailing)
            .onSubmit(commit)
            .onChange(of: value) { text = $0 }
    }

    private var plain: some View {
        #if os(iOS)
        // a narrow panel: the name and the value above, the slider over the full width below (side by side they
        // were wider than an iPhone and pushed the whole screen sideways)
        VStack(alignment: .leading, spacing: 4) {
            HStack(spacing: 8) {
                Text(label).fixedSize(horizontal: false, vertical: true)
                Spacer(minLength: 8)
                TextField("", text: $text)
                    .keyboardType(.numbersAndPunctuation)
                    .frame(width: 84)
                    .multilineTextAlignment(.trailing)
                    .onSubmit(commit)
                    .onChange(of: value) { text = $0 }
                if integer {
                    Stepper("", onIncrement: { step(1) }, onDecrement: { step(-1) }).labelsHidden().fixedSize()
                }
            }
            if !integer, spec.isBounded, spec.maxValue - spec.minValue <= 1000 {
                ParamSlider(value: Binding(get: { Double(value) ?? 0 },
                                      set: { value = Self.format($0) }),
                       in: spec.minValue...spec.maxValue)
            }
        }
        .onAppear { text = value }
        .onDisappear(perform: commit)
        #else
        LabeledContent(label) {
            HStack {
                TextField("", text: $text)
                    .frame(width: 90)
                    .multilineTextAlignment(.trailing)
                    .onSubmit(commit)
                    .onChange(of: value) { text = $0 }
                if integer {
                    Stepper("", onIncrement: { step(1) }, onDecrement: { step(-1) }).labelsHidden()
                } else if spec.isBounded, spec.maxValue - spec.minValue <= 1000 {
                    Slider(value: Binding(get: { Double(value) ?? 0 },
                                          set: { value = Self.format($0) }),
                           in: spec.minValue...spec.maxValue)
                        .frame(minWidth: 100)
                }
            }
        }
        .onAppear { text = value }
        .onDisappear(perform: commit)
        #endif
    }

    private func commit() {
        // (also when the field scrolls out of sight: a value nobody edited is not written again — in a time-lapse
        // that made a keyframe of the photo shown)
        guard text != value else { return }
        guard var d = Double(text.replacingOccurrences(of: ",", with: ".")) else { text = value; return }
        if spec.isBounded { d = min(spec.maxValue, max(spec.minValue, d)) }
        value = integer ? String(Int(d.rounded())) : Self.format(d)
        text = value
    }

    private func step(_ delta: Int) {
        var v = (Int(value) ?? 0) + delta
        if spec.isBounded { v = min(Int(spec.maxValue), max(Int(spec.minValue), v)) }
        value = String(v)
    }

    static func format(_ d: Double) -> String {
        let s = String(format: "%.4f", d)
        var t = s
        while t.contains("."), t.hasSuffix("0") { t.removeLast() }
        if t.hasSuffix(".") { t.removeLast() }
        return t
    }
}

private struct PathField: View {
    @EnvironmentObject var model: StudioModel
    let label: String
    @Binding var value: String
    let directory: Bool

    var body: some View {
        LabeledContent(label) {
            HStack {
                Text(value.isEmpty ? L("未選択") : (value as NSString).lastPathComponent)
                    .lineLimit(1).truncationMode(.middle)
                    .foregroundStyle(value.isEmpty ? .secondary : .primary)
                    .help(value)
                Button(L("選択…")) {
                    FilePanel.open(message: "", files: !directory, directories: directory) { urls in
                        value = urls[0].path
                        if !directory { model.show(.file(urls[0].path)) }
                    }
                }
                if !directory && !value.isEmpty {
                    Button(L("表示")) { model.show(.file(value)) }
                }
                if !value.isEmpty {
                    Button { value = "" } label: { Image(systemName: "xmark.circle.fill") }
                        .buttonStyle(.borderless)
                        .foregroundStyle(.secondary)
                        .help(L("指定を外す"))
                }
            }
        }
    }
}
