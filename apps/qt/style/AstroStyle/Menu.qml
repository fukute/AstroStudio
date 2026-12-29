import QtQuick
import QtQuick.Window
import QtQuick.Templates as T
import QtQuick.Controls.impl
import AstroCore

T.Menu {
    id: control
    implicitWidth: {
        let w = implicitBackgroundWidth  // (as wide as the longest item)
        for (let i = 0; i < count; ++i) { const it = itemAt(i); if (it) w = Math.max(w, it.implicitWidth + leftPadding + rightPadding) }
        return Math.min(w, 460)
    }
    implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset, contentHeight + topPadding + bottomPadding)
    margins: 8
    padding: 5
    overlap: 1
    delegate: MenuItem {}
    contentItem: ListView {
        implicitHeight: contentHeight
        model: control.contentModel
        interactive: Window.window ? contentHeight + control.topPadding + control.bottomPadding + 16 > Window.window.height : false
        clip: true
        currentIndex: control.currentIndex
        T.ScrollBar.vertical: ScrollBar {}
    }
    background: PopupBackground { implicitWidth: 180 }
    enter: Transition { NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 90 } }
    exit: Transition { NumberAnimation { property: "opacity"; from: 1; to: 0; duration: 90 } }
    T.Overlay.modal: Rectangle { color: Qt.rgba(0, 0, 0, 0.35) }
    T.Overlay.modeless: Rectangle { color: "transparent" }
}
