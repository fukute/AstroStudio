// Buttons: a soft fill (plain), the accent colour (highlighted), no fill (flat)
import QtQuick
import QtQuick.Templates as T
import QtQuick.Controls.impl
import AstroCore

T.Button {
    id: control
    implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset, implicitContentWidth + leftPadding + rightPadding)
    implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset, implicitContentHeight + topPadding + bottomPadding)
    horizontalPadding: Files.mobile ? 16 : 12
    verticalPadding: 4
    spacing: 6
    icon.width: 16
    icon.height: 16
    icon.color: ink
    readonly property color ink: highlighted ? "white" : flat ? Theme.accent : Theme.text
    opacity: enabled ? 1 : 0.4
    scale: pressed && Files.mobile ? 0.97 : 1
    Behavior on scale { NumberAnimation { duration: 90 } }

    contentItem: IconLabel {
        spacing: control.spacing
        mirrored: control.mirrored
        display: control.display
        icon: control.icon
        text: control.text
        font: control.font
        color: control.palette.buttonText !== Theme.text && !control.highlighted ? control.palette.buttonText : control.ink
    }
    background: Rectangle {
        implicitWidth: control.flat ? 28 : 52
        implicitHeight: Theme.controlHeight
        radius: Theme.radius
        color: control.highlighted ? (control.down ? Qt.darker(Theme.accent, 1.2) : control.hovered ? Qt.lighter(Theme.accent, 1.1) : Theme.accent)
             : control.checked ? Qt.rgba(Theme.accent.r, Theme.accent.g, Theme.accent.b, 0.25)
             : control.flat ? Theme.fill(control.down ? 0.14 : control.hovered ? 0.07 : 0)
             : Theme.fill(control.down ? 0.2 : control.hovered ? 0.15 : 0.1)
        border.width: control.visualFocus ? 2 : 0
        border.color: control.highlighted ? Theme.text : Theme.accent
        Behavior on color { ColorAnimation { duration: 90 } }
    }
}
