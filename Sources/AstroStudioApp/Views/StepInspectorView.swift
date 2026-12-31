import SwiftUI

/// Parameters of the selected step. The UI is generated from the component's
/// parameter specs, so new components need no UI code.
struct StepInspectorView: View {
    @EnvironmentObject var model: StudioModel
    @Environment(\.astroOpenWindow) private var openWindow

    var body: some View {
        VStack(spacing: 0) {
            parameters
            Divider()
            HistogramPanel()
                .background(Color.astroWindowBackground)
        }
    }

    @ViewBuilder
    private var parameters: some View {
        if let step = model.selectedStep, let desc = step.descriptor {
            ScrollView {
                VStack(alignment: .leading, spacing: 14) {
                    VStack(alignment: .leading, spacing: 4) {
                        HStack {
                            Text(desc.name).font(.title2.bold())
                            Spacer()
                            Button {
                                showWindow("step-editor", value: step.id, openWindow)
                            } label: {
                                Label(L("調整ウィンドウ"), systemImage: "slider.horizontal.3")
                            }
                            .help(L("この処理を別ウィンドウでプレビューしながら調整します（ボックスのダブルクリックでも開きます）"))
                        }
                        Text(desc.description).font(.callout).foregroundStyle(.secondary)
                            .fixedSize(horizontal: false, vertical: true)
                        if !step.enabled {
                            Label(L("この処理は無効です（実行時にスキップされます）"), systemImage: "pause.circle")
                                .font(.caption).foregroundStyle(.orange)
                        }
                    }

                    if desc.id == "input.files" {
                        FileInputView(stepID: step.id)
                    } else if desc.params.isEmpty {
                        Text(L("設定項目はありません")).foregroundStyle(.secondary)
                    } else {
                        Form {
                            ForEach(desc.params) { spec in
                                ParamEditor(spec: spec, value: model.binding(step.id, spec.key), stepID: step.id, componentId: desc.id)
                            }
                        }
                        .groupedFormStyle()
                    }

                    if desc.id == "input.files" || desc.id.hasPrefix("output.") {
                        GlobalSettingsView()
                    }
                }
                .padding(16)
                .frame(maxWidth: .infinity, alignment: .leading)
            }
            .disabled(model.isRunning)
            .id(step.id)
        } else {
            VStack(spacing: 8) {
                Image(systemName: "list.bullet.rectangle").font(.largeTitle).foregroundStyle(.secondary)
                Text(L("左の処理フローから処理を選択してください")).foregroundStyle(.secondary)
            }
            .frame(maxWidth: .infinity, maxHeight: .infinity)
        }
    }
}

/// Output folder and memory settings (belong to the pipeline, not a step)
struct GlobalSettingsView: View {
    @EnvironmentObject var model: StudioModel

    /// the most the setting allows
    private var maxMemoryBudgetMB: Int {
        #if os(iOS)
        // iPhone / iPad: the app's share of the memory, not the device's (the automatic budget is half of it)
        return max(1024, ComponentCatalog.autoMemoryBudgetMB * 2 / 1024 * 1024)
        #else
        return max(2048, ComponentCatalog.physicalMemoryMB)
        #endif
    }

    var body: some View {
        GroupBox(L("共通設定")) {
            VStack(alignment: .leading, spacing: 8) {
                HStack {
                    Text(L("出力フォルダ")).frame(width: 110, alignment: .leading)
                    #if os(iOS)
                    // (iPhone / iPad: the app's folder, seen in the Files app)
                    Text(L("「ファイル」App の AstroStudio → Processing"))
                        .font(.callout)
                        .fixedSize(horizontal: false, vertical: true)
                    Spacer()
                    #else
                    Text(model.outputDirectory.isEmpty ? L("未設定") : model.outputDirectory)
                        .lineLimit(1).truncationMode(.middle)
                        .foregroundStyle(model.outputDirectory.isEmpty ? Color.red : Color.primary)
                    Spacer()
                    Button(L("選択…")) { model.chooseOutputDirectory() }
                    #endif
                }
                HStack {
                    Text(L("メモリ上限")).frame(width: 110, alignment: .leading)
                    Picker("", selection: Binding(get: { model.memoryBudgetMB == 0 ? 0 : 1 },
                                                  set: { model.memoryBudgetMB = $0 == 0 ? 0 : ComponentCatalog.autoMemoryBudgetMB })) {
                        Text(L("自動")).tag(0)
                        Text(L("指定")).tag(1)
                    }
                    .labelsHidden()
                    .pickerStyle(.segmented)
                    .fixedSize()
                    if model.memoryBudgetMB == 0 {
                        #if os(iOS)
                        // (iPhone / iPad: less than a few GB, so with a decimal)
                        Text(L("%@ GB（搭載 %@ GB）", String(format: "%.1f", Double(ComponentCatalog.autoMemoryBudgetMB) / 1024),
                               ComponentCatalog.physicalMemoryMB / 1024))
                        #else
                        Text(L("%@ GB（搭載 %@ GB）", ComponentCatalog.autoMemoryBudgetMB / 1024, ComponentCatalog.physicalMemoryMB / 1024))
                        #endif
                    } else {
                        Stepper(value: Binding(get: { model.memoryBudgetMB }, set: { model.memoryBudgetMB = max(1024, $0) }),
                                in: 1024...maxMemoryBudgetMB, step: 1024) {
                            Text("\(model.memoryBudgetMB / 1024) GB")
                        }
                    }
                }
                Text(L("メモリに入る枚数はメモリ上で処理し、入りきらない分だけ作業フォルダ（_astrostudio_work）の一時ファイルを使います。"))
                    .font(.caption).foregroundStyle(.secondary)
                    .fixedSize(horizontal: false, vertical: true)
                Text(L("RAW対応: %@", ComponentCatalog.hasRawSupport ? L("有効 (LibRaw)") : L("無効（FITSのみ）— brew install libraw 後に再ビルド")))
                    .font(.caption).foregroundStyle(ComponentCatalog.hasRawSupport ? Color.secondary : Color.orange)
            }
            .padding(4)
        }
    }
}
