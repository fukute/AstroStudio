// Open / save a processing flow (JSON, the same files as the macOS app)
import QtQuick
import QtQuick.Dialogs
import AstroCore

Item {
    function openFlow() { openDialog.open() }
    // (iPhone / iPad: saved in the app's folder, then "ファイルに保存")
    function saveFlow() {
        if (Files.saveDialogs) saveDialog.open()
        else Studio.saveFlow(Files.newOutput(I18n.t("処理フロー") + ".json"))
    }

    FileDialog {
        id: openDialog
        title: I18n.t("処理フローを開く…")
        fileMode: FileDialog.OpenFile
        nameFilters: Files.nameFilters ? [I18n.t("処理フロー") + " (*.json)", I18n.t("すべてのファイル") + " (*)"] : []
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
