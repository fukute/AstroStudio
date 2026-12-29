import QtQuick
import QtQuick.Templates as T
import AstroCore

T.Frame {
    id: control
    implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset, contentWidth + leftPadding + rightPadding)
    implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset, contentHeight + topPadding + bottomPadding)
    padding: 8
    background: Rectangle { radius: Theme.radius + 3; color: Theme.panel; border.color: Theme.separator }
}
