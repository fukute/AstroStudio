// A numbered step of a method (StepRow of the macOS app): the number (a check when done), the title, and the
// contents while it is the active step
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore

RowLayout {
    id: root
    property int number: 1
    property string title
    property bool active: false
    property bool done: false
    default property alias content: body.data
    spacing: 8
    Layout.fillWidth: true

    Rectangle {
        Layout.alignment: Qt.AlignTop
        implicitWidth: 22
        implicitHeight: 22
        radius: 11
        color: root.done ? "#34c759" : root.active ? Theme.accent : Qt.rgba(Theme.secondary.r, Theme.secondary.g, Theme.secondary.b, 0.3)
        Label {
            anchors.centerIn: parent
            text: root.done ? "✓" : String(root.number)
            color: "white"
            font.bold: true
            font.pixelSize: 11
        }
    }
    ColumnLayout {
        Layout.fillWidth: true
        spacing: 6
        Label {
            text: root.title
            font.bold: true
            color: root.active || root.done ? Theme.text : Theme.secondary
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        }
        ColumnLayout {
            id: body
            visible: root.active
            Layout.fillWidth: true
            spacing: 6
        }
    }
}
