// A borderless button with an icon (and an optional title), like the plain buttons of the macOS app
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore

AbstractButton {
    id: root
    property string iconName
    property color tint: Theme.text
    property int iconSize: 16
    property bool on: false          // the rail: a tinted square around the chosen tool
    property string tip
    property bool showTitle: text !== ""

    implicitWidth: showTitle ? content.implicitWidth + 14 : Math.max(iconSize + 14, Theme.controlHeight)
    implicitHeight: Math.max(iconSize + 12, Theme.controlHeight)
    hoverEnabled: true
    opacity: enabled ? 1 : 0.4
    focusPolicy: Qt.NoFocus

    ToolTip.visible: tip !== "" && hovered
    ToolTip.text: tip
    ToolTip.delay: 600

    background: Rectangle {
        radius: 7
        color: root.on ? Qt.rgba(root.tint.r, root.tint.g, root.tint.b, Qt.colorEqual(root.tint, Theme.text) ? 0.14 : 0.25)
                       : (root.pressed ? Qt.rgba(Theme.text.r, Theme.text.g, Theme.text.b, 0.12)
                                       : (root.hovered ? Qt.rgba(Theme.text.r, Theme.text.g, Theme.text.b, 0.06) : "transparent"))
        border.color: root.on && !Qt.colorEqual(root.tint, Theme.text) ? root.tint : "transparent"
        border.width: 1.5
    }
    contentItem: Item {
        implicitWidth: content.implicitWidth
        implicitHeight: content.implicitHeight
        RowLayout {
            id: content
            anchors.centerIn: parent
            spacing: 5
            Icon {
                name: root.iconName
                color: root.tint
                implicitWidth: root.iconSize
                implicitHeight: root.iconSize
                visible: root.iconName !== ""
            }
            Label {
                text: root.text
                visible: root.showTitle
                color: Theme.text
            }
        }
    }
}
