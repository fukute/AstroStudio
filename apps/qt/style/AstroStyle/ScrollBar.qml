import QtQuick
import QtQuick.Templates as T
import AstroCore

T.ScrollBar {
    id: control
    implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset, implicitContentWidth + leftPadding + rightPadding)
    implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset, implicitContentHeight + topPadding + bottomPadding)
    padding: 2
    visible: policy !== T.ScrollBar.AlwaysOff
    minimumSize: 0.08
    contentItem: Rectangle {
        implicitWidth: control.interactive && (control.hovered || control.pressed) ? 8 : 5
        implicitHeight: control.interactive && (control.hovered || control.pressed) ? 8 : 5
        radius: Math.min(width, height) / 2
        color: Theme.fill(control.pressed ? 0.5 : 0.32)
        opacity: control.size < 1 && (control.active || control.policy === T.ScrollBar.AlwaysOn) ? 1 : (control.size < 1 && !Files.mobile ? 0.45 : 0)
        Behavior on opacity { NumberAnimation { duration: 250 } }
    }
}
