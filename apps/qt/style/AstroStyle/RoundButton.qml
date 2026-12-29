import QtQuick
import QtQuick.Templates as T
import QtQuick.Controls.impl
import AstroCore

T.RoundButton {
    id: control
    implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset, implicitContentWidth + leftPadding + rightPadding)
    implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset, implicitContentHeight + topPadding + bottomPadding)
    padding: 6
    opacity: enabled ? 1 : 0.4
    contentItem: IconLabel { icon: control.icon; text: control.text; font: control.font; color: "white" }
    background: Rectangle {
        implicitWidth: Theme.controlHeight
        implicitHeight: Theme.controlHeight
        radius: control.radius
        color: control.down ? Qt.darker(Theme.accent, 1.2) : Theme.accent
    }
}
