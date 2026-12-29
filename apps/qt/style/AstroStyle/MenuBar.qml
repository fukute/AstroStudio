import QtQuick
import QtQuick.Templates as T
import AstroCore

T.MenuBar {
    id: control
    implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset, implicitContentWidth + leftPadding + rightPadding)
    implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset, implicitContentHeight + topPadding + bottomPadding)
    padding: 3
    delegate: MenuBarItem {}
    contentItem: Row {
        spacing: control.spacing
        Repeater { model: control.contentModel }
    }
    background: Rectangle { implicitHeight: 30; color: Theme.sidebar }
}
