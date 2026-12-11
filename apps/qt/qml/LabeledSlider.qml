// A slider with its title and value above it (LabeledSlider of the macOS app)
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore

ColumnLayout {
    id: root
    property string label
    property real value
    property real from: 0
    property real to: 100
    property int decimals: 0
    property string suffix: " %"
    signal moved(real value)
    spacing: 0
    Layout.fillWidth: true
    opacity: enabled ? 1 : 0.45

    RowLayout {
        Layout.fillWidth: true
        Label { text: root.label; Layout.fillWidth: true; elide: Text.ElideRight }
        Label { text: Number(root.value).toFixed(root.decimals) + root.suffix; color: Theme.secondary }
    }
    Slider {
        id: slider
        Layout.fillWidth: true
        from: root.from
        to: root.to
        // (a Binding: moving the slider would end a plain binding, and a reset must move it back)
        Binding on value { value: root.value; when: !slider.pressed; restoreMode: Binding.RestoreNone }
        onMoved: root.moved(value)
    }
}
