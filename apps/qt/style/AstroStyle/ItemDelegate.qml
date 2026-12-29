import QtQuick
import QtQuick.Templates as T
import QtQuick.Controls.impl
import AstroCore

T.ItemDelegate {
    id: control
    implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset, implicitContentWidth + leftPadding + rightPadding)
    implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset, implicitContentHeight + topPadding + bottomPadding,
                             implicitIndicatorHeight + topPadding + bottomPadding)
    horizontalPadding: 10
    verticalPadding: 6
    spacing: 8
    icon.width: 18
    icon.height: 18
    icon.color: ink
    readonly property color ink: highlighted ? "white" : Theme.text
    opacity: enabled ? 1 : 0.4
    contentItem: IconLabel {
        spacing: control.spacing
        display: control.display
        alignment: Qt.AlignLeft
        icon: control.icon
        text: control.text
        font: control.font
        color: control.ink
    }
    background: Rectangle {
        implicitWidth: 80
        implicitHeight: Theme.controlHeight
        radius: Theme.radius
        color: control.highlighted ? Theme.accent : Theme.fill(control.down ? 0.14 : control.hovered ? 0.07 : 0)
    }
}
