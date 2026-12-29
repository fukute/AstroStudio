import QtQuick
import QtQuick.Templates as T
import QtQuick.Controls.impl
import AstroCore

T.ToolButton {
    id: control
    implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset, implicitContentWidth + leftPadding + rightPadding)
    implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset, implicitContentHeight + topPadding + bottomPadding)
    horizontalPadding: 10
    verticalPadding: 4
    spacing: 6
    icon.width: 18
    icon.height: 18
    icon.color: Theme.text
    opacity: enabled ? 1 : 0.4

    contentItem: IconLabel {
        spacing: control.spacing
        mirrored: control.mirrored
        display: control.display
        icon: control.icon
        text: control.text
        font: control.font
        color: control.highlighted || control.checked ? Theme.accent : Theme.text
    }
    background: Rectangle {
        implicitWidth: Theme.controlHeight
        implicitHeight: Theme.controlHeight
        radius: Theme.radius
        color: Theme.fill(control.down ? 0.16 : control.checked ? 0.1 : control.hovered ? 0.07 : 0)
        border.width: control.visualFocus ? 2 : 0
        border.color: Theme.accent
    }
}
