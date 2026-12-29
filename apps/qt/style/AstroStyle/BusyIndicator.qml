import QtQuick
import QtQuick.Templates as T
import AstroCore

T.BusyIndicator {
    id: control
    implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset, implicitContentWidth + leftPadding + rightPadding)
    implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset, implicitContentHeight + topPadding + bottomPadding)
    padding: 2
    contentItem: Item {
        implicitWidth: 24
        implicitHeight: 24
        opacity: control.running ? 1 : 0
        visible: opacity > 0
        Behavior on opacity { NumberAnimation { duration: 150 } }
        Repeater {
            model: 8
            Item {
                anchors.fill: parent
                rotation: index * 45
                Rectangle {
                    anchors.horizontalCenter: parent.horizontalCenter
                    width: Math.max(1.5, parent.width * 0.1)
                    height: parent.height * 0.28
                    radius: width / 2
                    color: Theme.text
                    opacity: 0.15 + 0.1 * index
                }
            }
        }
        RotationAnimator on rotation {
            running: control.running && control.visible
            from: 0
            to: 360
            duration: 1000
            loops: Animation.Infinite
        }
    }
}
