// The system's dialog that opens files or a folder. Phones: the picker of the system asked by the app itself —
// Qt's FileDialog on Android forgets the documents of other apps than the device's own storage (Google Drive,
// OneDrive …: nothing was chosen, without a word).
import QtQuick
import QtQuick.Dialogs
import AstroCore

Item {
    id: root
    property string title: ""
    property bool multiple: false
    property bool folder: false
    property var nameFilters: []
    property var selectedFiles: []
    readonly property url selectedFile: selectedFiles.length > 0 ? selectedFiles[0] : ""
    readonly property url selectedFolder: selectedFile
    signal accepted()
    visible: false

    function open() {
        if (Files.ownPicker) Files.pick(folder, multiple, function(urls) { root.chosen(urls) })
        else if (folder) folderDialog.open()
        else fileDialog.open()
    }
    function chosen(urls) {
        selectedFiles = urls
        if (urls.length > 0) accepted()
    }

    FileDialog {
        id: fileDialog
        title: root.title
        fileMode: root.multiple ? FileDialog.OpenFiles : FileDialog.OpenFile
        nameFilters: root.nameFilters
        onAccepted: root.chosen(root.multiple ? selectedFiles.slice() : [selectedFile])
    }
    FolderDialog {
        id: folderDialog
        title: root.title
        onAccepted: root.chosen([selectedFolder])
    }
}
