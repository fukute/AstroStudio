// A segmented control like the macOS one: model = [{ value, text, icon }] (an icon instead of the text), current = the chosen value
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore

Rectangle {
    id: root
    property var model: []
    property var current
    property bool stretch: false  // the segments share the width
    signal activated(var value)

    implicitWidth: row.implicitWidth + 4
    implicitHeight: Files.mobile ? 34 : 28
    radius: Theme.radius
    color: Theme.fill(0.08)
    opacity: enabled ? 1 : 0.5

    RowLayout {
        id: row
        anchors.fill: parent
        anchors.margins: 2
        spacing: 0
        Repeater {
            model: root.model
            delegate: Rectangle {
                readonly property bool on: root.current === modelData.value
                Layout.fillWidth: root.stretch
                Layout.fillHeight: true
                implicitWidth: (modelData.icon ? 16 : label.implicitWidth) + (Files.mobile ? 22 : 18)
                radius: 5
                color: on ? Theme.segment : "transparent"
                border.color: on && !Theme.dark ? Qt.rgba(0, 0, 0, 0.12) : "transparent"
                Icon {
                    visible: modelData.icon !== undefined
                    anchors.centerIn: parent
                    name: modelData.icon || ""
                    color: parent.on ? Theme.text : Theme.secondary
                    implicitWidth: 18
                    implicitHeight: 18
                }
                Label {
                    visible: modelData.icon === undefined
                    id: label
                    anchors.centerIn: parent
                    width: Math.min(implicitWidth, parent.width - 6)
                    elide: Text.ElideRight
                    horizontalAlignment: Text.AlignHCenter
                    text: modelData.text || ""
                    font.pixelSize: 12
                    font.weight: parent.on ? Font.DemiBold : Font.Normal
                    color: Theme.text
                }
                MouseArea {
                    anchors.fill: parent
                    onClicked: {
                        root.current = modelData.value
                        root.activated(modelData.value)
                    }
                }
            }
        }
    }
}
