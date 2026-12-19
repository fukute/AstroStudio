// The icon rail on the left of the Image Adjustment (ToolRail of the macOS app): 効果, ライブラリ, crop,
// masks, layers, the categories of processes, then channel combination and multi-file composites.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore

Rectangle {
    id: root
    property string panel: ""        // the open panel (FunctionPanel)
    property var groups: []
    property bool historyButton: false  // phones: "履歴" first (the history in the place of the panel)
    signal panelChosen(string panel)
    signal channelsRequested()
    signal compositeRequested()

    implicitWidth: 48
    color: Qt.rgba(Theme.panel.r, Theme.panel.g, Theme.panel.b, 0.6)

    readonly property var activeComp: Adjust.activeId !== "" ? Catalog.component(Adjust.activeId) : null

    function isOn(p) {
        if (root.activeComp) {
            const id = Adjust.activeId
            if (p === "masks") return id === "mask.shape" || id === "mask.create"
            if (p.indexOf("cat:") === 0) {
                const c = p.substring(4)
                return root.activeComp.category === c || (id === "tone.curves" && root.panel === p)
            }
            return false
        }
        return root.panel === p
    }
    function choose(p) {
        if (isOn(p) && Adjust.activeId === "") {
            root.panelChosen("")
        } else {
            if (Adjust.activeId !== "") Adjust.leaveActive()
            root.panelChosen(p)
        }
    }

    component Divider: Rectangle {
        Layout.alignment: Qt.AlignHCenter
        Layout.topMargin: 2
        Layout.bottomMargin: 2
        implicitWidth: 30
        implicitHeight: 1
        color: Theme.separator
    }

    component RailButton: IconButton {
        property string panelId
        Layout.alignment: Qt.AlignHCenter
        implicitWidth: 36
        implicitHeight: 32
        iconSize: 17
        on: root.isOn(panelId)
        onClicked: root.choose(panelId)
    }

    Flickable {
        anchors.fill: parent
        contentHeight: col.implicitHeight + 16
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        ColumnLayout {
            id: col
            x: 6
            y: 8
            width: 36
            spacing: 4
            IconButton {
                visible: root.historyButton
                Layout.alignment: Qt.AlignHCenter
                implicitWidth: 36
                implicitHeight: 32
                iconSize: 17
                iconName: "clock"
                tint: Theme.text
                on: root.panel === "" && Adjust.activeId === ""
                tip: I18n.t("履歴")
                onClicked: {
                    if (Adjust.activeId !== "") Adjust.leaveActive()
                    root.panelChosen("")
                }
            }
            Divider { visible: root.historyButton }
            RailButton { panelId: "effects"; iconName: "sparkles"; tint: "#ff9500"; tip: I18n.t("効果（ビビッド・暖かい …）") }
            RailButton { panelId: "library"; iconName: "books"; tint: "#a2845e"; tip: I18n.t("ライブラリ（保存した処理セット）") }
            Divider {}
            IconButton {  // crop: its own tool (the frame on the image)
                Layout.alignment: Qt.AlignHCenter
                implicitWidth: 36
                implicitHeight: 32
                iconSize: 17
                iconName: "crop"
                tint: Theme.stepColor("geometry.crop")
                on: Adjust.activeId === "geometry.crop"
                enabled: Adjust.hasImage
                tip: I18n.t("切り抜き・回転（傾き補正・90° 回転・反転）")
                onClicked: {
                    if (on) { Adjust.cancel(); return }
                    root.panelChosen("")
                    Adjust.selectCrop()
                }
            }
            RailButton { panelId: "masks"; iconName: "masks"; tint: Theme.stepColor("mask.shape"); tip: I18n.t("マスク（範囲・グラデーション・ブラシ）") }
            RailButton {
                panelId: "layers"
                iconName: "layers"
                tint: Theme.stepColor("layer.group")
                tip: I18n.t("レイヤー（複製・ほかの画像を比較（明）・比較（暗）などで重ねる）")
            }
            Divider {}
            Repeater {
                model: root.groups
                delegate: RailButton {
                    panelId: "cat:" + modelData.category
                    iconName: modelData.icon
                    tint: Theme.stepColor(modelData.tintId)
                    tip: modelData.title
                }
            }
            Divider {}
            IconButton {
                Layout.alignment: Qt.AlignHCenter
                implicitWidth: 36
                implicitHeight: 32
                iconSize: 17
                iconName: "palette"
                tint: Theme.stepColor("input.channels")
                tip: I18n.t("チャンネル合成（RGB・LRGB・ナローバンド）")
                onClicked: root.channelsRequested()
            }
            IconButton {
                Layout.alignment: Qt.AlignHCenter
                implicitWidth: 36
                implicitHeight: 32
                iconSize: 17
                iconName: "layers"
                tint: Theme.stepColor("compose.blend")
                tip: I18n.t("複数ファイルの合成（比較明・平均・被写界深度・超解像 …）")
                onClicked: root.compositeRequested()
            }
        }
    }
}
