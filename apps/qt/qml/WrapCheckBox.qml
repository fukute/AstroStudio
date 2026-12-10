// A check box whose text wraps within the width of its layout (long settings of the side panels)
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

CheckBox {
    id: box
    Layout.fillWidth: true
    contentItem: Text {
        leftPadding: box.indicator && box.mirrored ? 0 : (box.indicator ? box.indicator.width : 0) + box.spacing
        rightPadding: box.indicator && box.mirrored ? box.indicator.width + box.spacing : 0
        text: box.text
        font: box.font
        color: box.palette.windowText
        opacity: box.enabled ? 1 : 0.5
        wrapMode: Text.WordWrap
        verticalAlignment: Text.AlignVCenter
    }
}
