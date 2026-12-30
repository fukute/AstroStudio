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

    // phones and tablets: a finger that scrolls the panel starts on a slider now and then. The value changes only
    // after a clearly sideways move, by the distance moved (the knob does not jump under the finger).
    signal doubleTapped()
    MouseArea {
        id: finger
        anchors.fill: parent
        visible: Files.mobile && control.horizontal
        enabled: visible && control.enabled
        property bool sliding: false
        property real startX
        property real startY
        property real startValue
        preventStealing: sliding
        function end() {
            if (!sliding) return
            sliding = false
            control.pressed = false
        }
        onPressed: function(m) { startX = m.x; startY = m.y; sliding = false }
        onPositionChanged: function(m) {
            const dx = m.x - startX, dy = m.y - startY
            if (!sliding) {
                if (Math.abs(dx) < 8 || Math.abs(dx) < 1.5 * Math.abs(dy)) return
                sliding = true
                startX = m.x
                startValue = control.value
                control.pressed = true
                return
            }
            const length = Math.max(20, control.availableWidth - control.handle.width)
            let v = startValue + (control.mirrored ? -1 : 1) * (m.x - startX) / length * (control.to - control.from)
            if (control.stepSize > 0) v = control.from + Math.round((v - control.from) / control.stepSize) * control.stepSize
            v = Math.min(Math.max(v, Math.min(control.from, control.to)), Math.max(control.from, control.to))
            if (v === control.value) return
            Files.setSliderValue(control, v)  // (an assignment here would end the binding of the page)
            control.moved()
        }
        onReleased: end()
        onCanceled: end()
        onDoubleClicked: control.doubleTapped()
    }
}
