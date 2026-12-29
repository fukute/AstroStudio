// A list of files of one kind (lights, darks …): add with the dialog or by dropping files and folders
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import AstroCore

ColumnLayout {
    id: root
    property string title
    property int step: -1
    property string key
    property var target: Studio
    readonly property var files: { root.target.revision; return root.target.files(step, key) }
    property int headerRevision: 0
    property var selection: ({})   // path -> true

    spacing: 6

    SystemPalette { id: pal }

    Connections {
        target: Studio
        function onHeadersChanged() { root.headerRevision++ }
    }

    function selectedPaths() {
        return files.filter(p => selection[p] === true)
    }

    function imageFilters() {
        if (!Files.nameFilters) return []  // (phones: the pickers know few of the formats — the app checks the files)
        const exts = Catalog.extensions
        const pattern = exts.map(e => "*." + e).concat(exts.map(e => "*." + e.toUpperCase())).join(" ")
        return [I18n.t("画像ファイル") + " (" + pattern + ")", I18n.t("すべてのファイル") + " (*)"]
    }

    RowLayout {
        Layout.fillWidth: true
        Label {
            text: root.title
            font.bold: true
        }
        Item { Layout.fillWidth: true }
        Label {
            text: I18n.t("%@ 枚", [root.files.length])
            opacity: 0.6
        }
    }

    Rectangle {
        Layout.fillWidth: true
        Layout.preferredHeight: root.files.length === 0 ? 90 : Math.min(240, 34 + root.files.length * 40)
        radius: 5
        color: drop.containsDrag ? Qt.rgba(Theme.accent.r, Theme.accent.g, Theme.accent.b, 0.18) : Theme.panel
        border.color: drop.containsDrag ? Theme.accent : Theme.separator

        ListView {
            id: list
            anchors.fill: parent
            anchors.margins: 2
            clip: true
            model: root.files
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar {}
            delegate: Rectangle {
                id: row
                width: ListView.view.width
                implicitHeight: rowContent.implicitHeight + 8
                readonly property string header: { root.headerRevision; return Studio.header(modelData) }
                readonly property bool selected: root.selection[modelData] === true
                color: selected ? Theme.accent
                                : (rowHover.hovered ? Qt.rgba(Theme.accent.r, Theme.accent.g, Theme.accent.b, 0.08) : "transparent")
                radius: 3
                HoverHandler { id: rowHover }
                // click: select this one (and show it); Ctrl/⌘-click: add to / remove from the selection
                TapHandler {
                    acceptedModifiers: Qt.NoModifier
                    onTapped: {
                        const s = {}
                        s[modelData] = true
                        root.selection = s
                        Studio.show("file:" + modelData)
                    }
                }
                TapHandler {
                    acceptedModifiers: Qt.ControlModifier
                    onTapped: {
                        const s = Object.assign({}, root.selection)
                        if (s[modelData] === true) delete s[modelData]
                        else s[modelData] = true
                        root.selection = s
                    }
                }
                ColumnLayout {
                    id: rowContent
                    x: 8
                    y: 4
                    width: parent.width - 16
                    spacing: 0
                    Label {
                        text: Studio.fileName(modelData)
                        color: row.selected ? "white" : Theme.text
                        elide: Text.ElideMiddle
                        Layout.fillWidth: true
                    }
                    Label {
                        text: row.header.startsWith("!") ? row.header.substring(1) : row.header
                        visible: text !== ""
                        color: row.header.startsWith("!") ? (row.selected ? "white" : Theme.failure)
                                                          : (row.selected ? "white" : Theme.secondary)
                        font.pixelSize: 11
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                    }
                }
            }
        }

        Label {
            anchors.centerIn: parent
            visible: root.files.length === 0
            text: Files.mobile ? I18n.t("「追加…」で%@ファイルを選びます", [root.title])
                               : I18n.t("%@ファイルをここにドロップ\nまたは「追加…」", [root.title])
            horizontalAlignment: Text.AlignHCenter
            opacity: 0.55
        }

        DropArea {
            id: drop
            anchors.fill: parent
            keys: ["text/uri-list"]
            onDropped: function(d) {
                if (d.hasUrls) root.target.addFiles(root.step, root.key, d.urls)
                d.acceptProposedAction()
            }
        }
    }

    RowLayout {
        Layout.fillWidth: true
        Button {
            text: I18n.t("追加…")
            onClicked: fileDialog.open()
        }
        Button {
            text: I18n.t("フォルダを追加…")
            visible: Files.folders
            onClicked: folderDialog.open()
        }
        Item { Layout.fillWidth: true }
        Button {
            text: I18n.t("削除")
            enabled: root.selectedPaths().length > 0
            onClicked: {
                root.target.removeFiles(root.step, root.key, root.selectedPaths())
                root.selection = ({})
            }
        }
        Button {
            text: I18n.t("すべて削除")
            enabled: root.files.length > 0
            onClicked: {
                root.target.clearFiles(root.step, root.key)
                root.selection = ({})
            }
        }
    }

    // (the folder picker of Android lists only the storage apps that offer folders)
    Label {
        visible: Files.mobile
        text: I18n.t("Dropbox・OneDrive などがフォルダの選択に出ないときは、「追加…」のファイルの選択を使ってください（複数まとめて選べます）")
        color: Theme.secondary
        font.pixelSize: 11
        wrapMode: Text.Wrap
        Layout.fillWidth: true
    }

    FileDialog {
        id: fileDialog
        title: I18n.t("%@ファイル（またはフォルダ）を選択", [root.title])
        fileMode: FileDialog.OpenFiles
        nameFilters: root.imageFilters()
        onAccepted: root.target.addFiles(root.step, root.key, selectedFiles)
    }
    FolderDialog {
        id: folderDialog
        title: I18n.t("%@ファイル（またはフォルダ）を選択", [root.title])
        onAccepted: root.target.addFiles(root.step, root.key, [selectedFolder])
    }
}
