import QtQuick
import QtQuick.Templates as T
import QtQuick.Controls.impl
import AstroCore

T.CheckBox {
    id: control
    implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset, implicitContentWidth + leftPadding + rightPadding)
    implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset, implicitContentHeight + topPadding + bottomPadding,
                             implicitIndicatorHeight + topPadding + bottomPadding)
    padding: 4
    spacing: 7
    opacity: enabled ? 1 : 0.4
    indicator: Rectangle {
        implicitWidth: Files.mobile ? 22 : 17
        implicitHeight: implicitWidth
        x: control.text ? control.leftPadding : control.leftPadding + (control.availableWidth - width) / 2
        y: control.topPadding + (control.availableHeight - height) / 2
        radius: 5
        color: control.checkState !== Qt.Unchecked ? Theme.accent : Theme.fill(control.hovered ? 0.1 : 0.04)
        border.width: control.visualFocus ? 2 : control.checkState !== Qt.Unchecked ? 0 : 1.5
        border.color: control.visualFocus ? Theme.text : Theme.fill(0.35)
        Behavior on color { ColorAnimation { duration: 90 } }
        Icon {
            anchors.centerIn: parent
            width: parent.width * 0.74
            height: width
            visible: control.checkState !== Qt.Unchecked
            name: control.checkState === Qt.PartiallyChecked ? "minus" : "check"
            color: "white"
        }
    }
    contentItem: CheckLabel {
        leftPadding: control.indicator.width + control.spacing
        text: control.text
        font: control.font
        color: Theme.text
    }
    background: Item { implicitHeight: Theme.controlHeight }
}
