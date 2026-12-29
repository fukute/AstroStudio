import QtQuick
import QtQuick.Window
import QtQuick.Templates as T
import QtQuick.Controls.impl
import AstroCore

T.ComboBox {
    id: control
    implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset, implicitContentWidth + leftPadding + rightPadding)
    implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset, implicitContentHeight + topPadding + bottomPadding,
                             implicitIndicatorHeight + topPadding + bottomPadding)
    padding: 0
    leftPadding: 10
    rightPadding: 24
    opacity: enabled ? 1 : 0.4

    delegate: ItemDelegate {
        width: ListView.view.width
        text: control.textRole ? (Array.isArray(control.model) ? modelData[control.textRole] : model[control.textRole]) : modelData
        font.weight: control.currentIndex === index ? Font.DemiBold : Font.Normal
        highlighted: control.highlightedIndex === index
        hoverEnabled: control.hoverEnabled
    }
    indicator: Icon {
        x: control.width - width - 8
        y: (control.height - height) / 2
        width: 12
        height: 12
        rotation: -90
        name: "chevronLeft"
        color: Theme.secondary
    }
    contentItem: T.TextField {
        text: control.editable ? control.editText : control.displayText
        enabled: control.editable
        autoScroll: control.editable
        readOnly: control.down
        inputMethodHints: control.inputMethodHints
        validator: control.validator
        selectByMouse: control.selectTextByMouse
        color: Theme.text
        selectionColor: Theme.accent
        selectedTextColor: "white"
        verticalAlignment: Text.AlignVCenter
        clip: true
    }
    background: Rectangle {
        implicitWidth: 120
        implicitHeight: Theme.controlHeight
        radius: Theme.radius
        color: Theme.fill(control.down ? 0.18 : control.hovered ? 0.14 : 0.09)
        border.width: control.visualFocus ? 2 : 0
        border.color: Theme.accent
    }
    popup: T.Popup {
        y: control.height + 4
        // (the names in full, also when the box is narrow)
        width: Math.min(Math.max(control.width, 160), control.Window.width - 16)
        height: Math.min(contentItem.implicitHeight + 10, control.Window.height - topMargin - bottomMargin)
        margins: 8
        padding: 5
        contentItem: ListView {
            clip: true
            implicitHeight: contentHeight
            model: control.delegateModel
            currentIndex: control.highlightedIndex
            highlightMoveDuration: 0
            boundsBehavior: Flickable.StopAtBounds
            T.ScrollBar.vertical: ScrollBar {}
        }
        background: PopupBackground {}
    }
}
