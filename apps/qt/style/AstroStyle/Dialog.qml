import QtQuick
import QtQuick.Templates as T
import AstroCore

T.Dialog {
    id: control
    implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset, contentWidth + leftPadding + rightPadding,
                            implicitHeaderWidth, implicitFooterWidth)
    implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset,
                             contentHeight + topPadding + bottomPadding
                             + (implicitHeaderHeight > 0 ? implicitHeaderHeight + spacing : 0)
                             + (implicitFooterHeight > 0 ? implicitFooterHeight + spacing : 0))
    padding: 18
    topPadding: 8
    header: Text {
        text: control.title
        visible: control.title !== ""
        elide: Text.ElideRight
        font.pixelSize: 17
        font.weight: Font.DemiBold
        color: Theme.text
        leftPadding: 18
        rightPadding: 18
        topPadding: 16
        bottomPadding: 6
    }
    footer: DialogButtonBox { visible: count > 0 }
    background: PopupBackground { radius: 14 }
    enter: Transition { NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 120 } }
    exit: Transition { NumberAnimation { property: "opacity"; from: 1; to: 0; duration: 100 } }
    T.Overlay.modal: Rectangle { color: Qt.rgba(0, 0, 0, 0.45) }
    T.Overlay.modeless: Rectangle { color: Qt.rgba(0, 0, 0, 0.15) }
}
