import QtQuick
import QtQuick.Templates as T
import AstroCore

T.SplitView {
    id: control
    implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset, implicitContentWidth + leftPadding + rightPadding)
    implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset, implicitContentHeight + topPadding + bottomPadding)
    handle: Rectangle {
        implicitWidth: control.orientation === Qt.Horizontal ? 1 : control.width
        implicitHeight: control.orientation === Qt.Horizontal ? control.height : 1
        color: T.SplitHandle.pressed || T.SplitHandle.hovered ? Theme.accent : Theme.separator
        // (a thin line, easy to take hold of)
        containmentMask: Item {
            x: control.orientation === Qt.Horizontal ? -4 : 0
            y: control.orientation === Qt.Horizontal ? 0 : -4
            width: control.orientation === Qt.Horizontal ? 9 : control.width
            height: control.orientation === Qt.Horizontal ? control.height : 9
        }
    }
}
