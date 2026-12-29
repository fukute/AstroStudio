import QtQuick
import QtQuick.Templates as T
import AstroCore

T.ToolBar {
    id: control
    implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset, implicitContentWidth + leftPadding + rightPadding)
    implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset, implicitContentHeight + topPadding + bottomPadding)
    background: Rectangle {
        implicitHeight: Files.mobile ? 52 : 30
        color: Theme.sidebar
        Rectangle {
            width: parent.width
            height: 1
            y: control.position === T.ToolBar.Header ? parent.height - 1 : 0
            color: Theme.separator
        }
    }
}
