// A titled group of settings
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore

ColumnLayout {
    id: root
    property string title
    default property alias content: body.data
    spacing: 6

    SystemPalette { id: pal }

    property color swatch: "transparent"  // a colour square before the title (the time-lapse: the colours of the graph)
    RowLayout {
        visible: root.title !== ""
        Layout.fillWidth: true
        spacing: 6
        Rectangle { visible: root.swatch.a > 0; implicitWidth: 10; implicitHeight: 10; radius: 2; color: root.swatch }
        Label {
            text: root.title
            font.bold: true
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
        }
    }
    Rectangle {
        Layout.fillWidth: true
        implicitHeight: body.implicitHeight + 20
        radius: 10
        color: Theme.panel
        border.color: Theme.dark ? "transparent" : Theme.separator
        ColumnLayout {
            id: body
            x: 10
            y: 10
            width: parent.width - 20
            spacing: 10
        }
    }
}
