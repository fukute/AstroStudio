// The settings of the selected process and the common settings
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore

Pane {
    id: root
    signal outputFolderRequested()
    padding: 0

    readonly property int step: Studio.selected
    readonly property var stepInfo: step >= 0 && step < Studio.steps.length ? Studio.steps[step] : null
    readonly property var comp: stepInfo ? Catalog.component(stepInfo.componentId) : null

    SystemPalette { id: pal }

    ScrollView {
        id: scroll
        anchors.fill: parent
        contentWidth: availableWidth
        clip: true

        ColumnLayout {
            x: 14
            width: scroll.availableWidth - 28
            spacing: 14

            Item { implicitHeight: 2 }

            // the process
            ColumnLayout {
                visible: root.comp !== null
                Layout.fillWidth: true
                spacing: 4
                Label {
                    text: root.comp ? root.comp.categoryTitle : ""
                    opacity: 0.6
                    font.pixelSize: 12
                }
                Label {
                    text: root.comp ? root.comp.name : ""
                    font.pixelSize: 20
                    font.bold: true
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
                Label {
                    text: root.comp ? root.comp.description : ""
                    visible: text !== ""
                    wrapMode: Text.WordWrap
                    opacity: 0.8
                    Layout.fillWidth: true
                }
                Label {
                    visible: root.stepInfo !== null && !root.stepInfo.enabled
                    text: "⏸ " + I18n.t("この処理は無効です（実行時にスキップされます）")
                    color: Theme.warning
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
            }

            Section {
                visible: root.comp !== null
                Layout.fillWidth: true
                // levels: the editor of the macOS app (triangles on the histogram) instead of 12 numbers
                LevelsEditor {
                    visible: root.comp !== null && root.comp.id === "tone.levels"
                    Layout.fillWidth: true
                    target: Studio
                    step: root.step
                }
                Repeater {
                    model: root.comp && root.comp.id !== "tone.levels" ? root.comp.params : []
                    delegate: ParamEditor {
                        spec: modelData
                        step: root.step
                        Layout.fillWidth: true
                    }
                }
                Label {
                    visible: root.comp !== null && root.comp.params.length === 0
                    text: I18n.t("設定項目はありません")
                    opacity: 0.6
                }
            }

            RowLayout {
                visible: root.comp !== null
                Layout.fillWidth: true
                Button {
                    text: I18n.t("初期値に戻す")
                    enabled: root.comp !== null && root.comp.params.length > 0 && !Studio.running
                    onClicked: Studio.resetParams(root.step)
                }
                Item { Layout.fillWidth: true }
                Button {
                    text: "↑"
                    implicitWidth: 40
                    enabled: root.step > 0 && !Studio.running
                    onClicked: Studio.moveStep(root.step, root.step - 1)
                    ToolTip.visible: hovered
                    ToolTip.text: I18n.t("上へ移動")
                }
                Button {
                    text: "↓"
                    implicitWidth: 40
                    enabled: root.step < Studio.steps.length - 1 && !Studio.running
                    onClicked: Studio.moveStep(root.step, root.step + 1)
                    ToolTip.visible: hovered
                    ToolTip.text: I18n.t("下へ移動")
                }
                Button {
                    text: I18n.t("削除")
                    enabled: !Studio.running
                    onClicked: Studio.removeStep(root.step)
                }
            }

            Label {
                visible: root.comp === null
                text: I18n.t("左の処理フローから処理を選択してください")
                opacity: 0.6
                Layout.topMargin: 40
                Layout.alignment: Qt.AlignHCenter
            }

            // common settings
            Section {
                title: I18n.t("共通設定")
                Layout.fillWidth: true
                Layout.topMargin: 8

                RowLayout {
                    Layout.fillWidth: true
                    Label { text: I18n.t("出力フォルダ"); Layout.preferredWidth: 110 }
                    Label {
                        text: Files.mobile ? Files.appFolderTitle
                                           : Studio.outputDirectory === "" ? I18n.t("未設定") : Studio.outputDirectory
                        opacity: Studio.outputDirectory === "" ? 0.6 : 1
                        elide: Files.mobile ? Text.ElideNone : Text.ElideMiddle
                        wrapMode: Files.mobile ? Text.Wrap : Text.NoWrap
                        Layout.fillWidth: true
                    }
                    Button {
                        text: I18n.t("選択…")
                        visible: !Files.mobile
                        onClicked: root.outputFolderRequested()
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    Label { text: I18n.t("メモリ上限"); Layout.preferredWidth: 110 }
                    ComboBox {
                        id: memoryMode
                        model: [I18n.t("自動"), I18n.t("指定")]
                        currentIndex: { Studio.revision; return Studio.memoryBudgetMB === 0 ? 0 : 1 }
                        onActivated: function(i) {
                            Studio.memoryBudgetMB = i === 0 ? 0 : Math.max(1024, Math.round(Catalog.autoMemoryMB / 1024) * 1024)
                        }
                    }
                    SpinBox {
                        visible: memoryMode.currentIndex === 1
                        from: 1
                        to: Math.max(1, Math.floor(Catalog.physicalMemoryMB / 1024))
                        value: { Studio.revision; return Math.max(1, Math.round(Studio.memoryBudgetMB / 1024)) }
                        onValueModified: Studio.memoryBudgetMB = value * 1024
                        textFromValue: function(v) { return v + " GB" }
                        valueFromText: function(t) { return parseInt(t) }
                    }
                    Label {
                        visible: memoryMode.currentIndex === 0
                        text: I18n.t("%@ GB（搭載 %@ GB）", [Math.round(Catalog.autoMemoryMB / 1024),
                                                           Math.round(Catalog.physicalMemoryMB / 1024)])
                        opacity: 0.7
                    }
                    Item { Layout.fillWidth: true }
                }
                Label {
                    text: I18n.t("メモリに入る枚数はメモリ上で処理し、入りきらない分だけ作業フォルダ（_astrostudio_work）の一時ファイルを使います。")
                    wrapMode: Text.WordWrap
                    font.pixelSize: 11
                    opacity: 0.6
                    Layout.fillWidth: true
                }
                RowLayout {
                    Layout.fillWidth: true
                    CheckBox {
                        text: I18n.t("GPU で処理する")
                        checked: Catalog.gpuEnabled
                        onToggled: Catalog.gpuEnabled = checked
                    }
                    Label {
                        text: Catalog.gpuStatus
                        color: Catalog.gpuInUse ? Theme.text : Theme.secondary
                        font.pixelSize: 11
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }
                }
                Label {
                    text: I18n.t("カラー現像（RCD）・ぼかし・縮小を GPU で計算します（検査に合格した GPU だけ。結果は CPU と同じです）")
                    wrapMode: Text.WordWrap
                    font.pixelSize: 11
                    opacity: 0.6
                    Layout.fillWidth: true
                }
                Label {
                    text: I18n.t("RAW対応: %@", [Catalog.rawSupport ? I18n.t("有効 (LibRaw)") : I18n.t("無効（FITSのみ）")])
                    font.pixelSize: 11
                    opacity: 0.6
                }
            }

            Item { implicitHeight: 10 }
        }
    }
}
