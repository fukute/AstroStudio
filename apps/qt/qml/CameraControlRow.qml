// One camera setting (CameraControlRow of the macOS app): a choice (ISO, binning), on / off (cooler), a number
// (gain, offset, target temperature) or a reading (sensor temperature, cooler power)
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore

RowLayout {
    id: root
    property var control: ({})
    signal changed(real value)
    spacing: 6
    Layout.fillWidth: true

    function valueText(v) {
        const c = root.control
        if (c.step >= 1 || (Math.round(v) === v && Math.abs(v) >= 10)) return Number(v).toFixed(0)
        if (c.step >= 0.1) return Number(v).toFixed(1)
        return Number(v).toPrecision(3)
    }
    function commit(v) {
        const c = root.control
        let x = Math.min(Math.max(v, c.min), c.max)
        if (c.step > 0) x = c.min + Math.round((x - c.min) / c.step) * c.step
        field.text = valueText(x)
        if (Math.abs(x - c.value) > 1e-12) root.changed(x)
    }

    ToolTip.visible: hover.hovered && (root.control.help || "") !== ""
    ToolTip.delay: 600
    ToolTip.text: root.control.help || ""
    HoverHandler { id: hover }

    Label { text: root.control.name || ""; Layout.preferredWidth: 96; elide: Text.ElideRight }
    // a reading
    Label {
        visible: !root.control.writable
        text: root.valueText(root.control.value || 0) + (root.control.unit ? " " + root.control.unit : "")
        color: Theme.secondary
        font.family: "monospace"
        Layout.fillWidth: true
    }
    // a choice
    ComboBox {
        visible: root.control.writable === true && (root.control.choices || []).length > 0
        model: root.control.choices || []
        currentIndex: Math.round(root.control.value || 0)
        onActivated: function(i) { root.changed(i) }
        Layout.fillWidth: true
    }
    // on / off
    Switch {
        visible: root.control.writable === true && (root.control.choices || []).length === 0 && root.control.isSwitch === true
        checked: (root.control.value || 0) >= 0.5
        onToggled: root.changed(checked ? 1 : 0)
    }
    Item {
        visible: root.control.writable === true && (root.control.choices || []).length === 0 && root.control.isSwitch === true
        Layout.fillWidth: true
    }
    // a number
    Slider {
        id: slider
        visible: root.control.writable === true && (root.control.choices || []).length === 0 && root.control.isSwitch !== true
        from: root.control.min || 0
        to: Math.max((root.control.min || 0) + 1e-9, root.control.max || 1)
        Binding on value { value: root.control.value || 0; when: !slider.pressed; restoreMode: Binding.RestoreNone }
        Layout.fillWidth: true
        onMoved: field.text = root.valueText(value)
        onPressedChanged: if (!pressed) root.commit(value)
    }
    TextField {
        id: field
        visible: slider.visible
        implicitWidth: 58
        horizontalAlignment: Text.AlignRight
        text: root.valueText(root.control.value || 0)
        onEditingFinished: {
            const v = parseFloat(text)
            if (isNaN(v)) text = root.valueText(root.control.value)
            else root.commit(v)
        }
    }
    Label {
        visible: slider.visible && (root.control.unit || "") !== ""
        text: root.control.unit || ""
        color: Theme.secondary
        font.pixelSize: 11
    }
}
