// The site in use, chosen from the saved ones, and a button to edit them (SitePicker of the macOS app)
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore

ColumnLayout {
    id: root
    spacing: 4
    Layout.fillWidth: true
    function edit() { dialog.open() }

    RowLayout {
        Layout.fillWidth: true
        spacing: 7
        Icon { name: "pin"; color: Theme.text; implicitWidth: 17; implicitHeight: 17 }
        Label { text: I18n.t("撮影場所"); font.bold: true; font.pixelSize: 14 }
        Item { Layout.fillWidth: true }
        Button { text: I18n.t("編集…"); onClicked: root.edit() }
    }
    ComboBox {
        Layout.fillWidth: true
        model: Sites.sites.map(s => s.name)
        currentIndex: Sites.currentIndex
        onActivated: function(i) { Sites.currentIndex = i }
    }
    Label {
        text: Sites.current.summary || ""
        color: Theme.secondary
        font.pixelSize: 11
        font.family: "monospace"
        wrapMode: Text.WordWrap
        Layout.fillWidth: true
    }

    SitesDialog {
        id: dialog
        parent: Overlay.overlay
        anchors.centerIn: parent
    }
}
