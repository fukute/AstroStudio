// The history of the Image Adjustment (HistoryPanel of the macOS app): the applied processes in order,
// masks and layers with the processes inside them (a layer's mask: a row below the layer). Double-click:
// 再調整, check: on / off (a layer: the eye), drag the handle: order.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore

ColumnLayout {
    id: root
    spacing: 6
    property bool compact: false     // phones: the buttons beside the title, the list gets the height
    signal saveSetRequested()
    signal deleteAllRequested()

    RowLayout {
        Layout.fillWidth: true
        spacing: 6
        Icon { name: "clock"; color: Theme.text; implicitWidth: 16; implicitHeight: 16 }
        Label { text: I18n.t("履歴"); font.bold: true; font.pixelSize: 14 }
        Item { Layout.fillWidth: true }
        IconButton {
            visible: root.compact
            iconName: "slider"
            text: I18n.t("再調整")
            tint: Theme.accent
            enabled: Adjust.selection !== ""
            onClicked: Adjust.edit(Adjust.selection)
        }
        IconButton {
            visible: root.compact
            iconName: "trash"
            tint: Theme.failure
            enabled: Adjust.selection !== ""
            onClicked: Adjust.remove(Adjust.selection)
        }
        IconButton {
            iconName: "ellipsis"
            tint: Theme.secondary
            onClicked: historyMenu.popup()
            Menu {
                id: historyMenu
                MenuItem {
                    text: I18n.t("選択した処理をライブラリに保存…")
                    enabled: Adjust.hasItems
                    onTriggered: root.saveSetRequested()
                }
                MenuItem {
                    text: I18n.t("有効な処理をシーケンスの最後に追加")
                    enabled: Adjust.hasItems
                    onTriggered: {
                        for (const s of Adjust.enabledSteps()) {
                            Studio.insertStep(s.componentId, Studio.steps.length)
                            const index = Studio.steps.length - 1
                            for (const key in s.params) Studio.setValue(index, key, s.params[key])
                        }
                    }
                }
                MenuSeparator {}
                MenuItem {
                    text: I18n.t("すべて削除…")
                    enabled: Adjust.hasItems
                    onTriggered: root.deleteAllRequested()
                }
            }
        }
    }

    Rectangle {
        Layout.fillWidth: true
        Layout.fillHeight: true
        radius: 6
        color: Qt.rgba(Theme.panel.r, Theme.panel.g, Theme.panel.b, 0.5)
        border.color: Theme.separator

        ListView {
            id: list
            anchors.fill: parent
            anchors.margins: 2
            clip: true
            model: Adjust.rows
            spacing: 1
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar {}
            property int dragFrom: -1
            property int dropAt: -1

            header: RowLayout {
                visible: Adjust.hasImage
                width: ListView.view.width
                height: visible ? 28 : 0
                spacing: 6
                Item { implicitWidth: 2 }
                Icon { name: "photo"; color: Theme.stepColor("input."); implicitWidth: 16; implicitHeight: 16 }
                Label {
                    text: I18n.t("元の画像: ") + Adjust.title
                    color: Theme.secondary
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                }
            }
            footer: Item {
                width: ListView.view.width
                height: 30 + (hint.visible ? hint.height + 6 : 0)
                Label {
                    id: hint
                    visible: root.compact && Adjust.hasItems
                    x: 8
                    y: 30
                    width: parent.width - 16
                    text: hintBelow.text
                    color: Theme.secondary
                    font.pixelSize: 10
                    wrapMode: Text.WordWrap
                }
                Rectangle {
                    width: parent.width
                    height: 30
                    color: list.dropAt === Adjust.rows.length && list.dragFrom >= 0 ? Qt.rgba(Theme.accent.r, Theme.accent.g, Theme.accent.b, 0.25) : "transparent"
                }
                Label {
                    x: (parent.width - width) / 2
                    y: 8
                    text: Adjust.hasItems ? "" : I18n.t("適用した処理がここに並びます")
                    color: Theme.secondary
                    font.pixelSize: 11
                }
            }

            delegate: Rectangle {
                id: row
                width: ListView.view.width
                height: content.implicitHeight + 8
                radius: 5
                readonly property bool selected: Adjust.selection === modelData.uid
                readonly property bool isTarget: Adjust.target === modelData.uid
                readonly property bool layerMask: modelData.isLayerMask
                readonly property bool editingThis: layerMask ? modelData.editing : Adjust.editingId === modelData.uid
                readonly property bool group: modelData.isMask || modelData.isLayer
                readonly property string what: modelData.isLayer ? I18n.t("レイヤー") : I18n.t("マスク")
                readonly property color tint: Theme.stepColor(layerMask ? "mask.shape" : modelData.componentId)
                function editIt() {
                    if (layerMask) { if (!modelData.editing) Adjust.editLayerMask(modelData.layer, "") }
                    else Adjust.edit(modelData.uid)
                }
                color: selected ? Qt.rgba(Theme.accent.r, Theme.accent.g, Theme.accent.b, Theme.dark ? 0.35 : 0.18)
                       : (rowHover.hovered ? Qt.rgba(Theme.text.r, Theme.text.g, Theme.text.b, 0.05) : "transparent")
                Rectangle {  // where a dragged row goes
                    visible: list.dragFrom >= 0 && list.dropAt === index
                    width: parent.width
                    height: 2
                    color: Theme.accent
                }
                HoverHandler { id: rowHover }
                TapHandler {
                    onTapped: Adjust.selection = row.layerMask ? modelData.layer : modelData.uid
                    onDoubleTapped: row.editIt()
                }
                TapHandler {
                    acceptedButtons: Qt.RightButton
                    onTapped: {
                        Adjust.selection = row.layerMask ? modelData.layer : modelData.uid
                        if (row.layerMask) layerMaskRowMenu.popup()
                        else rowMenu.popup()
                    }
                }
                Rectangle {  // the processes of a layer / mask, and a layer's mask: a line on the left
                    visible: modelData.depth > 0
                    x: 12
                    y: 2
                    width: 2
                    height: parent.height - 4
                    color: Theme.stepColor(modelData.inLayer ? "layer.group" : "mask.shape")
                    opacity: 0.5
                }

                RowLayout {
                    id: content
                    x: 4 + modelData.depth * 18
                    y: 4
                    width: parent.width - x - 4
                    spacing: 6
                    // the handle: drag to change the order
                    Icon {
                        name: "grip"
                        color: Qt.rgba(Theme.secondary.r, Theme.secondary.g, Theme.secondary.b, 0.6)
                        implicitWidth: 12
                        implicitHeight: 12
                        opacity: row.layerMask ? 0 : 1  // (not moved: it belongs to the layer)
                        MouseArea {
                            enabled: !row.layerMask
                            anchors.fill: parent
                            anchors.margins: -4
                            cursorShape: Qt.SizeVerCursor
                            preventStealing: true
                            onPressed: list.dragFrom = index
                            onPositionChanged: function(mouse) {
                                const p = mapToItem(list.contentItem, mouse.x, mouse.y)
                                let i = list.indexAt(10, p.y)
                                if (i < 0) i = p.y < 0 ? 0 : Adjust.rows.length
                                else {
                                    const item = list.itemAtIndex(i)
                                    if (item && p.y > item.y + item.height / 2) i += 1
                                }
                                list.dropAt = i
                            }
                            onReleased: {
                                if (list.dragFrom >= 0 && list.dropAt >= 0) Adjust.moveRow(list.dragFrom, list.dropAt)
                                list.dragFrom = -1
                                list.dropAt = -1
                            }
                            ToolTip.visible: containsMouse
                            ToolTip.delay: 800
                            ToolTip.text: I18n.t("ドラッグして順番を変更")
                            hoverEnabled: true
                        }
                    }
                    CheckBox {
                        visible: !modelData.isLayer
                        checked: modelData.enabled
                        enabled: !row.layerMask || (modelData.hasMask && !modelData.editing)
                        padding: 0
                        onToggled: {
                            if (row.layerMask) Adjust.setLayerMaskOn(modelData.layer, checked ? 1 : 0)
                            else Adjust.toggle(modelData.uid)
                        }
                        ToolTip.visible: hovered
                        ToolTip.delay: 800
                        ToolTip.text: row.layerMask ? I18n.t("レイヤーマスクのオン／オフ（オフ：レイヤーを画像全体に重ねる）")
                                      : modelData.isMask ? I18n.t("このマスク（と中の処理）の有効／無効") : I18n.t("この処理の有効／無効")
                    }
                    IconButton {  // a layer: shown / hidden
                        visible: modelData.isLayer
                        iconName: modelData.enabled ? "eye" : "eyeSlash"
                        tint: Theme.text
                        iconSize: 15
                        onClicked: Adjust.toggle(modelData.uid)
                        tip: modelData.enabled ? I18n.t("このレイヤーを非表示にする") : I18n.t("このレイヤーを表示する")
                    }
                    Icon {
                        name: modelData.icon
                        color: row.tint
                        implicitWidth: 17
                        implicitHeight: 17
                        opacity: modelData.shown ? 1 : 0.45
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 0
                        Label {
                            text: modelData.title
                            font.weight: row.group ? Font.DemiBold : Font.Normal
                            elide: Text.ElideRight
                            opacity: modelData.shown ? 1 : 0.5
                            Layout.fillWidth: true
                        }
                        Label {
                            visible: modelData.summary !== ""
                            text: modelData.summary
                            color: Theme.secondary
                            font.pixelSize: 10
                            elide: Text.ElideRight
                            Layout.fillWidth: true
                        }
                    }
                    Icon {
                        visible: modelData.failed
                        name: "warningFill"
                        color: Theme.warning
                        implicitWidth: 15
                        implicitHeight: 15
                    }
                    IconButton {  // a layer without a mask: add one (a mask has its own row below)
                        visible: modelData.isLayer && !modelData.hasMask && Adjust.editingLayerMask !== modelData.uid
                                 && rowHover.hovered  // (narrow panel: when it is pointed at; also in the menu)
                        iconName: "masks"
                        tint: Theme.secondary
                        iconSize: 15
                        onClicked: addMaskMenu.popup()
                        tip: I18n.t("レイヤーマスクを追加（重ねる範囲を限定）")
                        LayerMaskMenu { id: addMaskMenu; layerUid: modelData.uid }
                    }
                    IconButton {
                        visible: row.group
                        iconName: row.isTarget ? "plusCircleFill" : "plusCircle"
                        tint: row.tint
                        iconSize: 15
                        onClicked: Adjust.setTarget(row.isTarget ? "" : modelData.uid)
                        tip: row.isTarget ? I18n.t("この%@に処理を追加中（クリックで画像全体に戻す）", [row.what])
                                          : I18n.t("この%@に処理を追加する", [row.what])
                    }
                    Icon {
                        visible: row.editingThis
                        name: "pencilCircleFill"
                        color: row.tint
                        implicitWidth: 16
                        implicitHeight: 16
                    }
                    IconButton {
                        visible: !row.editingThis
                        iconName: modelData.isMask || row.layerMask ? "brush" : (modelData.isLayer ? "slider" : "pencil")
                        tint: Theme.secondary
                        iconSize: 14
                        onClicked: row.editIt()
                        tip: row.layerMask ? I18n.t("レイヤーマスクを編集")
                             : modelData.isMask ? I18n.t("マスクの形を編集")
                             : modelData.isLayer ? I18n.t("レイヤーの設定（描画モード・不透明度・画像）") : I18n.t("再調整")
                    }
                    IconButton {
                        visible: !(row.layerMask && modelData.editing)
                        iconName: "trash"
                        tint: Theme.secondary
                        iconSize: 14
                        onClicked: {
                            if (row.layerMask) Adjust.setLayerMaskOn(modelData.layer, -1)
                            else Adjust.remove(modelData.uid)
                        }
                        tip: row.layerMask ? I18n.t("レイヤーマスクを削除（レイヤーは画像全体に重なります）")
                             : modelData.isMask ? I18n.t("マスクを削除（中の処理も削除されます）")
                             : modelData.isLayer ? I18n.t("レイヤーを削除（中の処理も削除されます）") : I18n.t("この処理を削除")
                    }
                }
                Menu {
                    id: rowMenu
                    MenuItem {
                        text: modelData.isMask ? I18n.t("マスクの形を編集…") : (modelData.isLayer ? I18n.t("レイヤーの設定…") : I18n.t("再調整"))
                        onTriggered: Adjust.edit(modelData.uid)
                    }
                    MenuItem {
                        text: modelData.isLayer ? (modelData.enabled ? I18n.t("非表示にする") : I18n.t("表示する"))
                              : (modelData.enabled ? I18n.t("無効にする") : I18n.t("有効にする"))
                        onTriggered: Adjust.toggle(modelData.uid)
                    }
                    MenuItem {
                        visible: modelData.isLayer
                        height: visible ? implicitHeight : 0
                        text: modelData.hasMask ? I18n.t("レイヤーマスクを編集…") : I18n.t("レイヤーマスクを追加（重ねる範囲）") + "…"
                        onTriggered: {
                            if (modelData.hasMask) Adjust.editLayerMask(modelData.uid, "")
                            else addMaskMenu.popup()
                        }
                    }
                    MenuItem { text: I18n.t("上へ移動"); enabled: index > 0; onTriggered: Adjust.moveRow(index, index - 1) }
                    MenuItem {
                        text: I18n.t("下へ移動")
                        enabled: index < Adjust.rows.length - 1
                        onTriggered: Adjust.moveRow(index, index + 2)
                    }
                    MenuSeparator {}
                    MenuItem { text: I18n.t("削除"); onTriggered: Adjust.remove(modelData.uid) }
                }
                // the mask row of a layer
                LayerMaskMenu {
                    id: layerMaskRowMenu
                    layerUid: row.layerMask ? modelData.layer : ""
                    hasMask: modelData.hasMask === true
                    maskOn: modelData.enabled
                }
            }
        }
    }

    RowLayout {
        visible: !root.compact
        Layout.fillWidth: true
        spacing: 8
        IconButton {
            iconName: "slider"
            text: I18n.t("再調整")
            tint: Theme.accent
            enabled: Adjust.selection !== ""
            onClicked: Adjust.edit(Adjust.selection)
        }
        IconButton {
            iconName: "trash"
            text: I18n.t("削除")
            tint: Theme.failure
            enabled: Adjust.selection !== ""
            onClicked: Adjust.remove(Adjust.selection)
            tip: I18n.t("選んだ処理（マスク・レイヤーはその中の処理ごと）を削除します（delete キーでも削除できます）")
        }
        Item { Layout.fillWidth: true }
    }
    Label {
        id: hintBelow
        visible: !root.compact
        text: Files.mobile ? I18n.t("ダブルタップで再調整、チェックで有効／無効（レイヤーは目のアイコン）、行の左端をドラッグして順番を変更（マスク・レイヤーの中へも移動できます）。")
                           : I18n.t("ダブルクリックで再調整、チェックで有効／無効（レイヤーは目のアイコン）、行の左端をドラッグして順番を変更（マスク・レイヤーの中へも移動できます）。")
        color: Theme.secondary
        font.pixelSize: 10
        wrapMode: Text.WordWrap
        Layout.fillWidth: true
    }
}
