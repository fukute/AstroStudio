// The mask of a layer (LayerMaskMenu of the macOS app): add one (choose the kind), edit it, change its kind,
// switch it off or delete it. popup() shows the menu that fits the layer.
import QtQuick
import QtQuick.Controls
import AstroCore

Item {
    id: root
    property string layerUid: ""
    property bool hasMask: false
    property bool maskOn: true
    implicitWidth: 0
    implicitHeight: 0

    function popup() {
        if (root.hasMask) maskMenu.popup()
        else addMenu.popup()
    }

    // no mask yet: the kinds
    Menu {
        id: addMenu
        MenuItem { text: I18n.t("レイヤーマスクを追加（重ねる範囲）"); enabled: false }
        MenuSeparator {}
        Instantiator {
            model: Adjust.maskKinds
            delegate: MenuItem {
                text: modelData.name
                onTriggered: Adjust.editLayerMask(root.layerUid, modelData.id)
            }
            onObjectAdded: function(index, object) { addMenu.insertItem(index + 2, object) }
            onObjectRemoved: function(index, object) { addMenu.removeItem(object) }
        }
    }

    // a mask: edit, another kind, on / off, delete
    Menu {
        id: maskMenu
        MenuItem { text: I18n.t("レイヤーマスクを編集…"); onTriggered: Adjust.editLayerMask(root.layerUid, "") }
        MenuItem {
            text: root.maskOn ? I18n.t("レイヤーマスクをオフにする") : I18n.t("レイヤーマスクをオンにする")
            onTriggered: Adjust.setLayerMaskOn(root.layerUid, root.maskOn ? 0 : 1)
        }
        Menu {
            id: kindMenu
            title: I18n.t("別の種類のマスクにする")
            Instantiator {
                model: Adjust.maskKinds
                delegate: MenuItem {
                    text: modelData.name
                    onTriggered: Adjust.editLayerMask(root.layerUid, modelData.id)
                }
                onObjectAdded: function(index, object) { kindMenu.insertItem(index, object) }
                onObjectRemoved: function(index, object) { kindMenu.removeItem(object) }
            }
        }
        MenuSeparator {}
        MenuItem { text: I18n.t("レイヤーマスクを削除"); onTriggered: Adjust.setLayerMaskOn(root.layerUid, -1) }
    }
}
