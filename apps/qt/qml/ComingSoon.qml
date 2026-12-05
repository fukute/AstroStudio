// A screen of the macOS app that this version does not have yet
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore

Item {
    id: root
    property string title
    property string summary

    ColumnLayout {
        anchors.centerIn: parent
        width: Math.min(parent.width - 48, 560)
        spacing: 12
        Label {
            text: root.title
            font.pixelSize: 24
            font.bold: true
            Layout.alignment: Qt.AlignHCenter
        }
        Label {
            text: root.summary
            wrapMode: Text.WordWrap
            horizontalAlignment: Text.AlignHCenter
            Layout.fillWidth: true
        }
        Label {
            text: I18n.t("この画面は準備中です（macOS 版では使えます）。順に移植しています。")
            opacity: 0.6
            wrapMode: Text.WordWrap
            horizontalAlignment: Text.AlignHCenter
            Layout.fillWidth: true
        }
    }
}
