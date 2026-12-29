import QtQuick
import QtQuick.Templates as T
import AstroCore

T.Slider {
    id: control
    implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset, implicitHandleWidth + leftPadding + rightPadding)
    implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset, implicitHandleHeight + topPadding + bottomPadding,
                             horizontal ? Theme.controlHeight - 4 : 0)
    padding: 2
    opacity: enabled ? 1 : 0.4
    handle: Rectangle {
        x: control.leftPadding + (control.horizontal ? control.visualPosition * (control.availableWidth - width) : (control.availableWidth - width) / 2)
        y: control.topPadding + (control.horizontal ? (control.availableHeight - height) / 2 : control.visualPosition * (control.availableHeight - height))
        implicitWidth: Files.mobile ? 24 : 16
        implicitHeight: implicitWidth
        radius: width / 2
        color: "white"
        border.width: control.visualFocus ? 2 : 1
        border.color: control.visualFocus ? Theme.accent : Qt.rgba(0, 0, 0, 0.2)
        scale: control.pressed ? 1.12 : 1
        Behavior on scale { NumberAnimation { duration: 90 } }
    }
    background: Rectangle {
        x: control.leftPadding + (control.horizontal ? 0 : (control.availableWidth - width) / 2)
        y: control.topPadding + (control.horizontal ? (control.availableHeight - height) / 2 : 0)
        implicitWidth: control.horizontal ? 140 : 4
        implicitHeight: control.horizontal ? 4 : 140
        width: control.horizontal ? control.availableWidth : implicitWidth
        height: control.horizontal ? implicitHeight : control.availableHeight
        radius: 2
        color: Theme.fill(0.18)
        Rectangle {
            y: control.horizontal ? 0 : control.visualPosition * parent.height
            width: control.horizontal ? control.position * parent.width : 4
            height: control.horizontal ? 4 : control.position * parent.height
            radius: 2
            color: Theme.accent
        }
    }
}
