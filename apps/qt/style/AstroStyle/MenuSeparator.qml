import QtQuick
import QtQuick.Templates as T
import AstroCore

T.MenuSeparator {
    id: control
    implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset, implicitContentWidth + leftPadding + rightPadding)
    implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset, implicitContentHeight + topPadding + bottomPadding)
    verticalPadding: 5
    horizontalPadding: 10
    contentItem: Rectangle { implicitWidth: 160; implicitHeight: 1; color: Theme.separator }
}
