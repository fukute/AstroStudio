import QtQuick
import QtQuick.Templates as T
import QtQuick.Controls.impl
import AstroCore

T.TabButton {
    id: control
    implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset, implicitContentWidth + leftPadding + rightPadding)
    implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset, implicitContentHeight + topPadding + bottomPadding)
    padding: 6
    spacing: 6
    icon.width: 18
    icon.height: 18
    icon.color: Theme.text
    opacity: enabled ? 1 : 0.4
    contentItem: IconLabel {
        spacing: control.spacing
        display: control.display
        icon: control.icon
        text: control.text
        font.pixelSize: control.font.pixelSize
        font.weight: control.checked ? Font.DemiBold : Font.Normal
        color: control.checked ? Theme.text : Theme.secondary
    }
    background: Rectangle {
        implicitHeight: Theme.controlHeight
        radius: Theme.radius
        color: control.checked ? Theme.segment : Theme.fill(control.hovered ? 0.05 : 0)
        border.color: control.checked && !Theme.dark ? Qt.rgba(0, 0, 0, 0.08) : "transparent"
    }
}
