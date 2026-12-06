// チャンネル合成 (ChannelSheet of the macOS app): a colour image from monochrome images (RGB, LRGB,
// narrowband SAO / HOO …); the result opens in the Image Adjustment.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore

Dialog {
    id: root
    modal: true
    title: I18n.t("チャンネル合成（RGB・LRGB・ナローバンド）")
    width: Math.min(640, parent ? parent.width - 40 : 640)
    height: Math.min(640, parent ? parent.height - 40 : 640)
    standardButtons: Dialog.NoButton

    ParamStore { id: store; componentId: "input.channels" }
    readonly property var comp: Catalog.component("input.channels")
    function value(key) { store.revision; return store.value(0, key) }
    // the settings that matter for the chosen kind
    function visibleKey(key) {
        const mode = value("mode")
        if (key === "fileL" || key === "lWeight") return mode === "lrgb"
        if (key === "fileR" || key === "fileG" || key === "fileB") return mode !== "narrow"
        if (key === "fileHa" || key === "fileOIII" || key === "fileSII" || key === "palette") return mode === "narrow"
        if (key.indexOf("mix_") === 0) return mode === "narrow" && value("palette") === "custom"
        return true
    }
    readonly property bool ready: {
        store.revision
        const keys = value("mode") === "narrow" ? ["fileHa", "fileOIII", "fileSII"] : ["fileL", "fileR", "fileG", "fileB"]
        return keys.some(k => value(k) !== "")
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 10
        Label {
            text: root.comp ? root.comp.description : ""
            color: Theme.secondary
            font.pixelSize: 11
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        }
        ScrollView {
            id: scroll
            Layout.fillWidth: true
            Layout.fillHeight: true
            contentWidth: availableWidth
            clip: true
            Section {
                width: scroll.availableWidth - 8
                Repeater {
                    model: root.comp ? root.comp.params : []
                    delegate: ParamEditor {
                        spec: modelData
                        target: store
                        visible: { store.revision; return root.visibleKey(modelData.key) }
                        Layout.fillWidth: true
                        Layout.preferredHeight: visible ? implicitHeight : 0
                    }
                }
            }
        }
        Label {
            text: I18n.t("結果は「画像の調整」で開きます")
            color: Theme.secondary
            font.pixelSize: 11
        }
        RowLayout {
            Layout.fillWidth: true
            Button { text: I18n.t("キャンセル"); onClicked: root.close() }
            Item { Layout.fillWidth: true }
            Button {
                text: I18n.t("合成")
                highlighted: true
                enabled: root.ready
                onClicked: {
                    Adjust.composite([], "input.channels", store.params())
                    root.close()
                }
            }
        }
    }
}
