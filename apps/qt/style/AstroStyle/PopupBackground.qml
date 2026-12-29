// The surface of menus, lists and dialogs: raised, with a soft shadow
import QtQuick
import AstroCore

Rectangle {
    radius: Theme.radius + 4
    color: Theme.elevated
    border.color: Theme.separator
    Repeater {  // (a shadow without the effects module)
        model: 5
        Rectangle {
            z: -1
            anchors.fill: parent
            anchors.margins: -(index + 1) * 2
            anchors.topMargin: -(index + 1) * 2 + 4
            anchors.bottomMargin: -(index + 1) * 2 - 4
            radius: parent.radius + (index + 1) * 2
            color: Qt.rgba(0, 0, 0, Theme.dark ? 0.07 : 0.025)
        }
    }
}
