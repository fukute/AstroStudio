// A row of controls that is moved sideways when it does not fit (phones)
import QtQuick
import QtQuick.Layouts

Flickable {
    id: root
    default property alias content: row.data
    property alias spacing: row.spacing
    property real margin: 10
    implicitHeight: row.implicitHeight
    contentWidth: row.width + 2 * margin
    contentHeight: height
    interactive: contentWidth > width + 1
    flickableDirection: Flickable.HorizontalFlick
    boundsBehavior: Flickable.StopAtBounds
    clip: true
    RowLayout {
        id: row
        x: root.margin
        width: Math.max(implicitWidth, root.width - 2 * root.margin)
        height: root.height
    }
}
