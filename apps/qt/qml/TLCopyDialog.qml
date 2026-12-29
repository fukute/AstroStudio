// コピー: copies chosen settings of a frame (the selected one or a keyframe) to other keyframes
// (CopyKeyframesSheet of the macOS app)
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore

Dialog {
    id: root
    modal: true
    title: I18n.t("調整をキーフレームへコピー")
    width: Math.min(620, parent ? parent.width - 40 : 620)
    height: Math.min(640, parent ? parent.height - 40 : 640)
    standardButtons: Dialog.NoButton
    property string onlyStep: ""  // a process chosen from its ⋯ menu: only its settings are checked
    property int source: 0
    property var sources: []
    property var items: []
    property var targets: []
    property var chosenItems: ({})
    property var chosenTargets: ({})
    property int rev: 0

    function load() {
        items = Timelapse.copyItems(source)
        targets = Timelapse.copyTargets(source)
        const ci = {}
        for (const s of items)
            for (const p of s.params) ci[p.item] = root.onlyStep === "" ? s.enabled : s.step === root.onlyStep
        chosenItems = ci
        const ct = {}
        for (const t of targets) ct[t.frame] = true
        chosenTargets = ct
        rev++
    }
    onAboutToShow: { sources = Timelapse.copySources(); source = Math.max(0, Timelapse.selection); load() }

    ColumnLayout {
        anchors.fill: parent
        spacing: 10
        RowLayout {
            Label { text: I18n.t("コピー元") }
            ComboBox {
                Layout.fillWidth: true
                model: root.sources.map(s => (s.keyframe ? "◆ " : "") + I18n.t("フレーム %@", [s.frame + 1]) + "  " + s.name)
                readonly property var frames: root.sources.map(s => s.frame)
                currentIndex: Math.max(0, frames.indexOf(root.source))
                onActivated: function(i) { root.source = frames[i]; root.load() }
            }
        }
        SplitView {
            orientation: root.width < 500 ? Qt.Vertical : Qt.Horizontal
            Layout.fillWidth: true
            Layout.fillHeight: true
            ColumnLayout {
                SplitView.preferredWidth: parent.width * 0.62
                SplitView.preferredHeight: parent.height * 0.6
                spacing: 4
                RowLayout {
                    Label { text: I18n.t("コピーする設定"); font.bold: true; Layout.fillWidth: true }
                    Button {
                        text: I18n.t("すべて"); flat: true
                        onClicked: { const c = {}; for (const s of root.items) for (const p of s.params) c[p.item] = true; root.chosenItems = c; root.rev++ }
                    }
                    Button { text: I18n.t("なし"); flat: true; onClicked: { root.chosenItems = {}; root.rev++ } }
                }
                ListView {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    model: root.items
                    spacing: 6
                    ScrollBar.vertical: ScrollBar {}
                    delegate: ColumnLayout {
                        width: ListView.view.width - 12
                        spacing: 0
                        readonly property var stepData: modelData
                        CheckBox {
                            text: stepData.name + (stepData.enabled ? "" : I18n.t("（オフ）"))
                            font.bold: true
                            tristate: true
                            checkState: {
                                root.rev
                                const on = stepData.params.filter(p => root.chosenItems[p.item]).length
                                return on === 0 ? Qt.Unchecked : on === stepData.params.length ? Qt.Checked : Qt.PartiallyChecked
                            }
                            nextCheckState: function() { return checkState === Qt.Checked ? Qt.Unchecked : Qt.Checked }
                            onClicked: {
                                const c = Object.assign({}, root.chosenItems)
                                const on = checkState === Qt.Checked
                                for (const p of stepData.params) c[p.item] = on
                                root.chosenItems = c
                                root.rev++
                            }
                        }
                        Repeater {
                            model: stepData.params
                            delegate: CheckBox {
                                Layout.leftMargin: 24
                                Layout.fillWidth: true
                                font.pixelSize: 11
                                text: modelData.label + "  —  " + modelData.value
                                checked: { root.rev; return root.chosenItems[modelData.item] === true }
                                onClicked: { root.chosenItems[modelData.item] = checked; root.rev++ }
                            }
                        }
                    }
                }
            }
            ColumnLayout {
                SplitView.fillWidth: true
                SplitView.fillHeight: true
                spacing: 4
                RowLayout {
                    Label { text: I18n.t("コピー先"); font.bold: true; Layout.fillWidth: true }
                    Button {
                        text: I18n.t("すべて"); flat: true
                        onClicked: { const c = {}; for (const t of root.targets) c[t.frame] = true; root.chosenTargets = c; root.rev++ }
                    }
                    Button { text: I18n.t("なし"); flat: true; onClicked: { root.chosenTargets = {}; root.rev++ } }
                }
                ListView {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    model: root.targets
                    ScrollBar.vertical: ScrollBar {}
                    delegate: CheckBox {
                        width: ListView.view.width - 12
                        text: "◆ " + I18n.t("フレーム %@", [modelData.frame + 1]) + "  " + modelData.name
                        checked: { root.rev; return root.chosenTargets[modelData.frame] === true }
                        onClicked: { root.chosenTargets[modelData.frame] = checked; root.rev++ }
                    }
                }
                Label {
                    visible: root.targets.length === 0
                    text: I18n.t("コピー先のキーフレームがありません")
                    color: Theme.secondary
                    font.pixelSize: 11
                }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Label {
                text: { root.rev; return I18n.t("%@ 個の設定を %@ 個のキーフレームへ", [Object.keys(root.chosenItems).filter(k => root.chosenItems[k]).length,
                                                                                    Object.keys(root.chosenTargets).filter(k => root.chosenTargets[k]).length]) }
                color: Theme.secondary
                font.pixelSize: 11
                wrapMode: Text.Wrap
                Layout.fillWidth: true
            }
            Button { text: I18n.t("キャンセル"); onClicked: root.close() }
            Button {
                text: I18n.t("コピー")
                highlighted: true
                enabled: { root.rev; return Object.keys(root.chosenItems).some(k => root.chosenItems[k]) && Object.keys(root.chosenTargets).some(k => root.chosenTargets[k]) }
                onClicked: {
                    Timelapse.copyAdjustments(root.source, Object.keys(root.chosenItems).filter(k => root.chosenItems[k]),
                                              Object.keys(root.chosenTargets).filter(k => root.chosenTargets[k]).map(k => parseInt(k)))
                    root.close()
                }
            }
        }
    }
}
