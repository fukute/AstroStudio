// 調整: the recipe of the time-lapse at the keyframes (TLRecipePanel of the macOS app). Without keyframes the
// same for every photo; at a keyframe its values; between keyframes interpolated (a change makes a keyframe).
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore

ScrollView {
    id: root
    contentWidth: availableWidth
    clip: true
    ScrollBar.vertical.policy: ScrollBar.AlwaysOn  // longer than the window: the bar always shown
    signal copyRequested(string onlyStep)

    readonly property int sel: Timelapse.selection + 1

    ColumnLayout {
        x: 10
        width: root.availableWidth - 20
        spacing: 12
        Item { implicitHeight: 2 }

        Section {
            Layout.fillWidth: true
            RowLayout {
                Layout.fillWidth: true
                spacing: 6
                Label {
                    text: Timelapse.keyframes.length === 0 ? "▤" : (Timelapse.editingKeyframe ? "◆" : "↔")
                    color: Timelapse.editingKeyframe ? "#ff9500" : Theme.secondary
                    Layout.alignment: Qt.AlignTop
                }
                Label {
                    text: Timelapse.keyframes.length === 0 ? I18n.t("キーフレームなし — すべてのフレームに同じ調整をします")
                          : Timelapse.editingKeyframe ? I18n.t("フレーム %@ はキーフレームです。ここで調整します", [root.sel])
                          : I18n.t("フレーム %@ の値は前後のキーフレームから補間されています。変更するとキーフレームになります", [root.sel])
                    color: Timelapse.editingKeyframe ? "#ff9500" : Theme.secondary
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
            }
            Button {
                visible: Timelapse.keyframes.length > 0
                text: I18n.t("この調整を他のキーフレームへコピー…")
                enabled: { Timelapse.revision; return Timelapse.copyTargets(Timelapse.selection).length > 0 }
                onClicked: root.copyRequested("")
            }
            RowLayout {
                Label { text: I18n.t("フレーム間の変化") }
                ComboBox {
                    readonly property var values: ["smooth", "linear", "hold"]
                    model: [I18n.t("なめらか"), I18n.t("直線"), I18n.t("次のキーフレームまで保持")]
                    currentIndex: { Timelapse.revision; return Math.max(0, values.indexOf(Timelapse.setting("interpolation"))) }
                    onActivated: function(i) { Timelapse.setSetting("interpolation", values[i]) }
                    Layout.fillWidth: true
                    Layout.preferredWidth: 150
                }
            }
        }

        Section {
            title: I18n.t("現像（すべてのフレーム）")
            Layout.fillWidth: true
            component Choice: RowLayout {
                property string label
                property string key
                property var values: []
                property var labels: []
                property string tip
                Layout.fillWidth: true
                Label { text: parent.label; Layout.minimumWidth: Math.min(implicitWidth, 140); Layout.preferredWidth: Layout.minimumWidth; elide: Text.ElideRight }
                ComboBox {
                    Layout.fillWidth: true
                    Layout.preferredWidth: 120
                    model: parent.labels
                    currentIndex: { Timelapse.revision; return Math.max(0, parent.values.indexOf(Timelapse.setting(parent.key))) }
                    onActivated: function(i) { Timelapse.setSetting(parent.key, parent.values[i]) }
                    ToolTip.visible: hovered && parent.tip !== ""
                    ToolTip.delay: 600
                    ToolTip.text: parent.tip
                }
            }
            Choice { label: I18n.t("カラー現像"); key: "develop.debayer"; values: ["rcd", "bilinear"]; labels: [I18n.t("RCD（高画質）"), I18n.t("バイリニア（速い）")] }
            Choice { label: I18n.t("ホワイトバランス"); key: "develop.wb"; values: ["camera", "none"]; labels: [I18n.t("撮影時の設定"), I18n.t("補正しない（色温度で調整）")] }
            WrapCheckBox {
                text: I18n.t("カメラのカラーマトリクス")
                checked: { Timelapse.revision; return Timelapse.setting("develop.matrix") === true }
                onToggled: Timelapse.setSetting("develop.matrix", checked)
            }
            Choice {
                label: I18n.t("白飛びした部分")
                key: "develop.highlights"
                values: ["clip", "none"]
                labels: [I18n.t("白のまま（推奨）"), I18n.t("そのまま（紫になることがあります）")]
                tip: I18n.t("センサーが飽和した明かりは、ホワイトバランスをかけると赤と青だけが強くなり紫色になります。「白のまま」で白く保ちます")
            }
            WrapCheckBox {
                text: I18n.t("解像度に応じて高速現像")
                checked: { Timelapse.revision; return Timelapse.setting("develop.fast") === true }
                onToggled: Timelapse.setSetting("develop.fast", checked)
                ToolTip.visible: hovered
                ToolTip.delay: 600
                ToolTip.text: I18n.t("動画に必要な画素数が写真の半分以下の時は、2×2 画素をまとめて現像します（デモザイクなし。細かさは動画と同じで数倍速い）")
            }
        }

        Repeater {
            model: Timelapse.steps
            delegate: ColumnLayout {
                id: stepBox
                Layout.fillWidth: true
                spacing: 6
                property bool expanded: true
                readonly property int stepIndex: index
                readonly property var step: modelData
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 6
                    IconButton {
                        iconName: "chevronRight"
                        rotation: stepBox.expanded ? 90 : 0
                        tint: Theme.secondary
                        iconSize: 11
                        onClicked: stepBox.expanded = !stepBox.expanded
                    }
                    CheckBox {
                        padding: 0
                        checked: stepBox.step.enabled
                        onToggled: Timelapse.setStepEnabled(stepBox.stepIndex, checked)
                    }
                    Icon { name: stepBox.step.icon; color: Theme.stepColor(stepBox.step.componentId); implicitWidth: 16; implicitHeight: 16 }
                    Label { text: stepBox.step.name; font.bold: true; elide: Text.ElideRight; Layout.fillWidth: true }
                    IconButton {
                        iconName: "ellipsis"
                        tint: Theme.secondary
                        onClicked: stepMenu.popup()
                        Menu {
                            id: stepMenu
                            MenuItem { text: I18n.t("値を戻す"); onTriggered: Timelapse.resetStep(stepBox.stepIndex) }
                            MenuItem {
                                text: I18n.t("この処理の値をすべてのキーフレームにコピー")
                                enabled: Timelapse.keyframes.length > 1
                                onTriggered: Timelapse.copyStepToAllKeyframes(stepBox.stepIndex)
                            }
                            MenuItem {
                                text: I18n.t("この処理だけ選んでコピー…")
                                enabled: Timelapse.keyframes.length > 0
                                onTriggered: root.copyRequested(stepBox.step.id)
                            }
                            MenuSeparator {}
                            MenuItem { text: I18n.t("上へ"); enabled: stepBox.stepIndex > 0; onTriggered: Timelapse.moveStep(stepBox.stepIndex, -1) }
                            MenuItem { text: I18n.t("下へ"); enabled: stepBox.stepIndex < Timelapse.steps.length - 1; onTriggered: Timelapse.moveStep(stepBox.stepIndex, 1) }
                            MenuSeparator {}
                            MenuItem { text: I18n.t("削除"); onTriggered: Timelapse.removeStep(stepBox.stepIndex) }
                        }
                    }
                }
                Rectangle {
                    visible: stepBox.expanded && stepBox.step.enabled
                    Layout.fillWidth: true
                    implicitHeight: params.implicitHeight + 20
                    radius: 6
                    color: Theme.panel
                    border.color: Theme.separator
                    ColumnLayout {
                        id: params
                        x: 10
                        y: 10
                        width: parent.width - 20
                        spacing: 10
                        Label {
                            readonly property bool measures: { Timelapse.adaptiveSummary; return Timelapse.stepMeasures(stepBox.stepIndex) }
                            readonly property bool fixed: { Timelapse.adaptiveSummary; return Timelapse.stepUnsmoothable(stepBox.stepIndex) }
                            readonly property bool on: { Timelapse.revision; return Timelapse.setting("deflicker.smoothAdjust") === true }
                            visible: measures
                            text: fixed ? I18n.t("写真ごとに画像全体を測る処理ですが、測定値をなめらかにできません。動画がちらつく原因になります")
                                  : on ? I18n.t("写真ごとに画像全体を測る処理です。タイムラプスでは測定値を前後 %@ 枚でなめらかにして使います（明るさタブの「調整のちらつき防止」）",
                                                [Timelapse.setting("deflicker.smoothWindow")])
                                  : I18n.t("写真ごとに画像全体を測る処理です。動画がちらつく原因になります（明るさタブの「調整のちらつき防止」をオンにしてください）")
                            color: fixed || !on ? Theme.warning : Theme.secondary
                            font.pixelSize: 11
                            wrapMode: Text.WordWrap
                            Layout.fillWidth: true
                        }
                        Repeater {
                            model: stepBox.step.params
                            delegate: ParamEditor {
                                spec: modelData
                                step: stepBox.stepIndex
                                target: Timelapse
                                histogram: Timelapse.inputHistograms[stepBox.step.id] || []
                                Layout.fillWidth: true
                            }
                        }
                    }
                }
            }
        }

        Section {
            Layout.fillWidth: true
            Button {
                text: "+ " + I18n.t("処理を追加")
                onClicked: addMenu.popup()
                Menu {
                    id: addMenu
                    // (a Repeater cannot make menus: Instantiator adds them)
                    Instantiator {
                        model: Timelapse.addableGroups
                        delegate: Menu {
                            id: groupMenu
                            title: modelData.title
                            readonly property var groupItems: modelData.items
                            Instantiator {
                                model: groupMenu.groupItems
                                delegate: MenuItem {
                                    text: modelData.name
                                    onTriggered: Timelapse.addStep(modelData.id)
                                }
                                onObjectAdded: function(i, o) { groupMenu.insertItem(i, o) }
                                onObjectRemoved: function(i, o) { groupMenu.removeItem(o) }
                            }
                        }
                        onObjectAdded: function(i, o) { addMenu.insertMenu(i, o) }
                        onObjectRemoved: function(i, o) { addMenu.removeMenu(o) }
                    }
                }
            }
            Label {
                text: I18n.t("処理は上から順に適用されます。「表示用の階調」より前は光の量（リニア）、後は見た目の明るさに対する調整です")
                color: Theme.secondary
                font.pixelSize: 11
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
        }
        Item { implicitHeight: 8 }
    }
}
