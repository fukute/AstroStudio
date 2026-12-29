import QtQuick
import QtQuick.Templates as T
import AstroCore

T.SpinBox {
    id: control
    implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset, contentItem.implicitWidth + leftPadding + rightPadding)
    implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset, implicitContentHeight + topPadding + bottomPadding)
    leftPadding: height
    rightPadding: height
    opacity: enabled ? 1 : 0.4
    validator: IntValidator { locale: control.locale.name; bottom: Math.min(control.from, control.to); top: Math.max(control.from, control.to) }
    contentItem: TextInput {
        text: control.displayText
        font: control.font
        color: Theme.text
        selectionColor: Theme.accent
        selectedTextColor: "white"
        horizontalAlignment: Qt.AlignHCenter
        verticalAlignment: Qt.AlignVCenter
        readOnly: !control.editable
        validator: control.validator
        inputMethodHints: control.inputMethodHints
        selectByMouse: true
        clip: true
    }
    component Step: Rectangle {
        property string name
        property bool down
        property bool over
        implicitWidth: Theme.controlHeight
        implicitHeight: Theme.controlHeight
        width: control.height
        height: control.height
        radius: Theme.radius
        color: Theme.fill(down ? 0.18 : over ? 0.1 : 0)
        opacity: enabled ? 1 : 0.35
        Icon { anchors.centerIn: parent; width: 12; height: 12; name: parent.name; color: Theme.text }
    }
    up.indicator: Step { x: control.width - width; name: "plus"; down: control.up.pressed; over: control.up.hovered; enabled: control.up.indicator && control.value < control.to }
    down.indicator: Step { x: 0; name: "minus"; down: control.down.pressed; over: control.down.hovered; enabled: control.down.indicator && control.value > control.from }
    background: Rectangle {
        implicitWidth: Files.mobile ? 140 : 110
        implicitHeight: Theme.controlHeight
        radius: Theme.radius
        color: Theme.fill(0.09)
        border.width: control.activeFocus ? 1.5 : 0
        border.color: Theme.accent
    }
}
