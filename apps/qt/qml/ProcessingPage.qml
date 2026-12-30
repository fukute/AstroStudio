// Image processing: the sequence of processes (left), the settings of the selected one (middle), the
// preview of the results (right)
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import AstroCore

Item {
    id: page

    // phones: the three parts one at a time (処理フロー / 設定 / プレビュー)
    readonly property bool compact: ApplicationWindow.window !== null && ApplicationWindow.window.compact === true
    property int section: 0

    Loader {
        anchors.fill: parent
        active: !page.compact
        sourceComponent: SplitView {
            orientation: Qt.Horizontal

            StepList {
                onOutputFolderRequested: page.chooseOutputFolder()
                SplitView.preferredWidth: 270
                SplitView.minimumWidth: 230
                SplitView.maximumWidth: 420
            }
            Inspector {
                onOutputFolderRequested: page.chooseOutputFolder()
                SplitView.preferredWidth: 430
                SplitView.minimumWidth: 360
            }
            PreviewPane {
                SplitView.fillWidth: true
                SplitView.minimumWidth: 320
            }
        }
    }
    Loader {
        anchors.fill: parent
        active: page.compact
        sourceComponent: ColumnLayout {
            spacing: 0
            TabBar {
                Layout.fillWidth: true
                Layout.margins: 8
                currentIndex: page.section
                TabButton { text: I18n.t("処理フロー"); implicitHeight: 40; onClicked: page.section = 0 }
                TabButton { text: I18n.t("設定"); implicitHeight: 40; onClicked: page.section = 1 }
                TabButton { text: I18n.t("プレビュー"); implicitHeight: 40; onClicked: page.section = 2 }
            }
            StackLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                currentIndex: page.section
                StepList { onStepClicked: page.section = 1 }
                Inspector {}
                PreviewPane {}
            }
        }
    }
    // phones: a run → the preview and the log
    Connections {
        target: Studio
        enabled: page.compact
        function onRunningChanged() { if (Studio.running) page.section = 2 }
    }

    // no output folder yet: choose one, then run
    FolderDialog {
        id: outputFolderDialog
        title: I18n.t("処理結果を保存するフォルダを選択してください")
        property bool runAfter: false
        onAccepted: {
            Studio.outputDirectory = Studio.urlToPath(selectedFolder)
            if (runAfter) Studio.run()
        }
    }

    Connections {
        target: Studio
        function onOutputDirectoryNeeded() {
            outputFolderDialog.runAfter = true
            outputFolderDialog.open()
        }
        function onOverwriteQuestion(existing, number) {
            overwriteDialog.existing = existing
            overwriteDialog.number = number
            overwriteDialog.open()
        }
    }

    function chooseOutputFolder() {
        outputFolderDialog.runAfter = false
        if (Studio.outputDirectory !== "") outputFolderDialog.currentFolder = Studio.pathToUrl(Studio.outputDirectory)
        outputFolderDialog.open()
    }

    // "ask" mode and outputs of the same names exist
    Dialog {
        id: overwriteDialog
        property var existing: []
        property string number: ""
        anchors.centerIn: parent
        modal: true
        title: I18n.t("出力フォルダに同じ名前のファイルがあります")
        width: Math.min(page.width - 80, 560)

        ColumnLayout {
            width: parent.width
            spacing: 8
            Label {
                Layout.fillWidth: true
                wrapMode: Text.WrapAnywhere
                text: {
                    const list = overwriteDialog.existing
                    let t = list.slice(0, 8).map(n => I18n.t("・") + n).join("\n")
                    if (list.length > 8) t += I18n.t("\n…ほか %@ 件", [list.length - 8])
                    return t
                }
            }
            Label {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                opacity: 0.8
                text: I18n.t("\n\n連番を付けると、今回の出力はすべて「_%@」付きの名前で保存されます。", [overwriteDialog.number]).trim()
            }
        }
        footer: DialogButtonBox {
            Button {
                text: I18n.t("連番を付けて保存（_%@）", [overwriteDialog.number])
                onClicked: { overwriteDialog.close(); Studio.runWithNaming("number") }
            }
            Button {
                text: I18n.t("上書き")
                onClicked: { overwriteDialog.close(); Studio.runWithNaming("overwrite") }
            }
            Button {
                text: I18n.t("キャンセル")
                DialogButtonBox.buttonRole: DialogButtonBox.RejectRole
            }
        }
    }
}
