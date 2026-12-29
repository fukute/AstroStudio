import QtQuick
import QtQuick.Templates as T
import AstroCore

T.ProgressBar {
    id: control
    implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset, implicitContentWidth + leftPadding + rightPadding)
    implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset, implicitContentHeight + topPadding + bottomPadding)
    contentItem: Item {
        implicitWidth: 120
        implicitHeight: 5
        clip: true
        Rectangle {
            visible: !control.indeterminate
            width: Math.max(parent.height, control.visualPosition * parent.width)
            height: parent.height
            radius: height / 2
            color: Theme.accent
        }
        Rectangle {
            visible: control.indeterminate
            width: parent.width * 0.35
            height: parent.height
            radius: height / 2
            color: Theme.accent
            NumberAnimation on x {
                running: control.indeterminate && control.visible
                loops: Animation.Infinite
                from: -control.width * 0.35
                to: control.width
                duration: 1200
            }
        }
    }
    background: Rectangle { implicitWidth: 120; implicitHeight: 5; y: (control.height - height) / 2; height: 5; radius: 2.5; color: Theme.fill(0.14) }
}
