import QtQuick
import QtQuick.Templates as T
import AstroCore

T.Popup {
    id: control
    implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset, contentWidth + leftPadding + rightPadding)
    implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset, contentHeight + topPadding + bottomPadding)
    padding: 14
    background: PopupBackground {}
    T.Overlay.modal: Rectangle { color: Qt.rgba(0, 0, 0, 0.45) }
    T.Overlay.modeless: Rectangle { color: "transparent" }
}
