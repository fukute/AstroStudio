// Open / save a processing flow (JSON, the same files as the macOS app)
import QtQuick
import QtQuick.Dialogs
import AstroCore

Item {
    function openFlow() { openDialog.open() }
    function saveFlow() { saveDialog.open() }

    FileDialog {
        id: openDialog
        title: I18n.t("処理フローを開く…")
        fileMode: FileDialog.OpenFile
        nameFilters: [I18n.t("処理フロー") + " (*.json)", I18n.t("すべてのファイル") + " (*)"]
        onAccepted: Studio.openFlow(selectedFile)
    }
    FileDialog {
        id: saveDialog
        title: I18n.t("処理フローを保存…")
        fileMode: FileDialog.SaveFile
        defaultSuffix: "json"
        nameFilters: [I18n.t("処理フロー") + " (*.json)"]
        onAccepted: Studio.saveFlow(selectedFile)
    }
}
