import QtQuick
import QtQuick.Templates as T
import QtQuick.Controls.impl
import AstroCore

T.MenuBarItem {
    id: control
    implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset, implicitContentWidth + leftPadding + rightPadding)
    implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset, implicitContentHeight + topPadding + bottomPadding)
    horizontalPadding: 10
    verticalPadding: 3
    contentItem: IconLabel { alignment: Qt.AlignLeft; text: control.text; font: control.font; color: Theme.text }
    background: Rectangle {
        implicitWidth: 30
        implicitHeight: 24
        radius: Theme.radius - 1
        color: Theme.fill(control.down || control.highlighted ? 0.12 : 0)
    }
}
