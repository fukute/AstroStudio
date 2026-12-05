// A titled group of settings
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ColumnLayout {
    id: root
    property string title
    default property alias content: body.data
    spacing: 6

    SystemPalette { id: pal }

    Label {
        text: root.title
        font.bold: true
        visible: root.title !== ""
        Layout.fillWidth: true
    }
    Rectangle {
        Layout.fillWidth: true
        implicitHeight: body.implicitHeight + 20
        radius: 6
        color: Qt.lighter(pal.window, 1.12)
        border.color: Qt.lighter(pal.window, 1.35)
        ColumnLayout {
            id: body
            x: 10
            y: 10
            width: parent.width - 20
            spacing: 10
        }
    }
}
