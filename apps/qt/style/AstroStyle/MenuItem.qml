import QtQuick
import QtQuick.Templates as T
import QtQuick.Controls.impl
import AstroCore

T.MenuItem {
    id: control
    implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset, implicitContentWidth + leftPadding + rightPadding)
    implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset, implicitContentHeight + topPadding + bottomPadding,
                             implicitIndicatorHeight + topPadding + bottomPadding)
    horizontalPadding: 10
    verticalPadding: 5
    spacing: 8
    icon.width: 16
    icon.height: 16
    icon.color: ink
    readonly property color ink: highlighted ? "white" : Theme.text
    opacity: enabled ? 1 : 0.4
    contentItem: IconLabel {
        leftPadding: control.checkable ? 20 : 0
        rightPadding: control.subMenu ? 20 : 0
        spacing: control.spacing
        display: control.display
        alignment: Qt.AlignLeft
        icon: control.icon
        text: control.text
        font: control.font
        color: control.ink
    }
    indicator: Icon {
        x: control.leftPadding
        y: (control.height - height) / 2
        width: 13
        height: 13
        visible: control.checkable && control.checked
        name: "check"
        color: control.ink
    }
    arrow: Icon {
        x: control.width - width - 8
        y: (control.height - height) / 2
        width: 11
        height: 11
        visible: control.subMenu !== null
        name: "chevronRight"
        color: control.ink
    }
    background: Rectangle {
        implicitWidth: 170
        implicitHeight: Files.mobile ? 42 : 27
        radius: Theme.radius
        color: control.highlighted ? Theme.accent : "transparent"
    }
}
