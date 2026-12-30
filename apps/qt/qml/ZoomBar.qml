// The zoom of an image view: − slider + 45% whole 100% (the macOS and iPhone apps have the same)
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore

RowLayout {
    id: root
    property var viewer
    property bool small: false      // phones: without − and +
    readonly property bool usable: viewer && viewer.image !== null
    spacing: 2

    IconButton { visible: !root.small; iconName: "zoomOut"; tint: Theme.text; enabled: root.usable; onClicked: root.viewer.zoomBy(1 / 1.5); tip: I18n.t("縮小") }
    Slider {
        id: slider
        Layout.fillWidth: true
        Layout.preferredWidth: 110
        Layout.minimumWidth: 60
        enabled: root.usable
        // (logarithmic: the same move is the same factor)
        from: root.usable ? Math.log(root.viewer.minZoom) : 0
        to: root.usable ? Math.log(8) : 1
        Binding on value { value: root.usable ? Math.log(root.viewer.zoom) : 0; when: !slider.pressed; restoreMode: Binding.RestoreNone }
        onMoved: root.viewer.zoomBy(Math.exp(value) / root.viewer.zoom)
        ToolTip.visible: hovered
        ToolTip.delay: 600
        ToolTip.text: I18n.t("表示の倍率")
    }
    IconButton { visible: !root.small; iconName: "zoomIn"; tint: Theme.text; enabled: root.usable; onClicked: root.viewer.zoomBy(1.5); tip: I18n.t("拡大") }
    Label {
        text: root.usable ? Math.round(root.viewer.zoom * 100) + "%" : ""
        color: Theme.secondary
        horizontalAlignment: Text.AlignRight
        Layout.preferredWidth: 46
    }
    IconButton {
        iconName: "fit"
        tint: Theme.text
        enabled: root.usable
        on: root.usable && root.viewer.fitting
        onClicked: root.viewer.fit()
        tip: I18n.t("全体を表示")
    }
    Button { text: "100%"; flat: true; enabled: root.usable; onClicked: root.viewer.actualSize() }
}
