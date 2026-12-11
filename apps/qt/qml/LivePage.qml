// ライブスタック, laid out like the macOS app (LiveStackView): the settings on the left (the camera or the folder,
// alignment, frames left out, stacking, calibration, the stack), the stack in the middle, the numbers, the frames
// and the display adjustments on the right, the state across the bottom. Files or a folder can be dropped.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import AstroCore

Item {
    id: page
    readonly property bool running: Live.watching || Live.cameraBusy
    property string afterFolder: ""  // what to do once the folder for saved frames is chosen
    property alias resultsTab: results.tab

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        SplitView {
            Layout.fillWidth: true
            Layout.fillHeight: true
            orientation: Qt.Horizontal

            LiveSettingsPanel {
                SplitView.preferredWidth: 320
                SplitView.minimumWidth: 290
                SplitView.maximumWidth: 420
                onChooseFolder: folderDialog.open()
                onChooseCaptureFolder: { page.afterFolder = ""; captureFolderDialog.open() }
                onChooseMaster: function(kind) { masterDialog.kind = kind; masterDialog.open() }
                onSaveRequested: saveDialog.open()
                onOpenInAdjust: page.openInAdjust()
            }

            ColumnLayout {
                SplitView.fillWidth: true
                SplitView.minimumWidth: 420
                spacing: 0
                // the view bar
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 36
                    color: Theme.window
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 10
                        anchors.rightMargin: 10
                        spacing: 8
                        Segmented {
                            model: [{ value: "stack", text: I18n.t("重ねた像") }, { value: "frame", text: I18n.t("最後のフレーム") }]
                            current: Live.viewMode
                            onActivated: function(v) { Live.viewMode = v }
                        }
                        Label { text: I18n.t("表示") }
                        ComboBox {
                            model: Studio.stretchModes
                            textRole: "title"
                            valueRole: "id"
                            currentIndex: Math.max(0, Studio.stretchModes.findIndex(m => m.id === Live.stretchMode))
                            onActivated: Live.stretchMode = currentValue
                            Layout.preferredWidth: 210
                            ToolTip.visible: hovered
                            ToolTip.delay: 600
                            ToolTip.text: I18n.t("自動のときの見え方（重ねたデータはそのまま）。細かくは右の「表示の調整」で")
                        }
                        CheckBox {
                            text: I18n.t("自動")
                            checked: Live.display.auto === true
                            onToggled: Live.setDisplayAuto(checked)
                            ToolTip.visible: hovered
                            ToolTip.delay: 600
                            ToolTip.text: I18n.t("オン：ブラック・ミッド・ホワイトを重ねた像から自動で決めます")
                        }
                        Item { Layout.fillWidth: true }
                        IconButton { iconName: "zoomOut"; tint: Theme.text; enabled: Live.image !== null; onClicked: viewer.zoomBy(1 / 1.5) }
                        Label {
                            text: Math.round(viewer.zoom * 100) + "%"
                            color: Theme.secondary
                            Layout.preferredWidth: 44
                            horizontalAlignment: Text.AlignHCenter
                        }
                        IconButton { iconName: "zoomIn"; tint: Theme.text; enabled: Live.image !== null; onClicked: viewer.zoomBy(1.5) }
                        IconButton { iconName: "fit"; tint: Theme.text; on: viewer.fitting; onClicked: viewer.fit() }
                    }
                    Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: Theme.separator }
                }
                Item {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    Rectangle { anchors.fill: parent; color: "black" }
                    AstroImageView {
                        id: viewer
                        anchors.fill: parent
                        visible: Live.image !== null
                        fillColor: "black"
                        image: Live.image
                    }
                    // nothing stacked yet
                    ColumnLayout {
                        visible: Live.image === null
                        anchors.centerIn: parent
                        width: Math.min(parent.width - 60, 520)
                        spacing: 12
                        Icon { name: "sparkles"; color: "#8e8e93"; implicitWidth: 44; implicitHeight: 44; Layout.alignment: Qt.AlignHCenter }
                        Label {
                            text: Live.source === "camera"
                                  ? (Live.capturing ? I18n.t("最初のフレームを撮っています…")
                                     : !Live.connected ? I18n.t("カメラを選んで「接続」、露出とゲインを決めて「撮影開始」を押してください")
                                     : I18n.t("露出とゲインを決めて「撮影開始」を押してください"))
                                  : Live.watching ? I18n.t("最初のフレームを待っています…")
                                  : I18n.t("撮影ソフトがフレームを保存するフォルダを選んで「始める」を押してください")
                            color: "#a0a0a5"
                            wrapMode: Text.WordWrap
                            horizontalAlignment: Text.AlignHCenter
                            Layout.fillWidth: true
                        }
                        Label {
                            text: Live.source === "camera"
                                  ? I18n.t("1 枚撮るたびに保存して、星で位置を合わせて重ね、だんだんノイズの少ない像になります")
                                  : I18n.t("新しいフレームが保存されるたびに、星で位置を合わせて重ね、だんだんノイズの少ない像になります")
                            color: "#8e8e93"
                            font.pixelSize: 11
                            wrapMode: Text.WordWrap
                            horizontalAlignment: Text.AlignHCenter
                            Layout.fillWidth: true
                        }
                        Button {
                            visible: Live.source === "camera" && !Live.connected
                            text: I18n.t("カメラを探す")
                            enabled: !Live.listing
                            Layout.alignment: Qt.AlignHCenter
                            onClicked: Live.refreshCameras()
                        }
                        RowLayout {
                            visible: Live.source === "folder" && !Live.watching
                            Layout.alignment: Qt.AlignHCenter
                            Button { text: I18n.t("フォルダを選ぶ…"); onClicked: folderDialog.open() }
                            Button {
                                text: I18n.t("始める")
                                highlighted: true
                                enabled: Live.settings.folder !== ""
                                onClicked: Live.start()
                            }
                        }
                    }
                    BusyIndicator {
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: 8
                        implicitWidth: 22
                        implicitHeight: 22
                        running: Live.working
                        opacity: running ? 1 : 0
                    }
                }
            }

            LiveResultsPanel {
                id: results
                SplitView.preferredWidth: 360
                SplitView.minimumWidth: 300
                SplitView.maximumWidth: 520
            }
        }

        // ---------------------------------------------------------------- the state
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: 30
            color: Theme.window
            Rectangle { width: parent.width; height: 1; color: Theme.separator }
            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 12
                anchors.rightMargin: 12
                spacing: 10
                Rectangle {
                    implicitWidth: 8
                    implicitHeight: 8
                    radius: 4
                    color: page.running ? (Live.paused ? "#ff9500" : "#34c759") : "#8e8e93"
                }
                Label {
                    text: Live.paused && page.running ? I18n.t("一時停止中")
                          : Live.makingMaster !== "" ? I18n.t("%@を撮影中", [{ dark: I18n.t("ダーク"), flat: I18n.t("フラット"), bias: I18n.t("バイアス") }[Live.makingMaster]])
                          : Live.capturing ? I18n.t("撮影中") : Live.watching ? I18n.t("フォルダを見ています") : I18n.t("止まっています")
                    font.pixelSize: 11
                    font.bold: true
                }
                ProgressBar {
                    visible: Live.cameraBusy && Live.exposureProgress > 0
                    value: Live.exposureProgress
                    Layout.preferredWidth: 90
                }
                Label {
                    visible: Live.cameraBusy && Live.captureNote !== ""
                    text: Live.captureNote
                    font.pixelSize: 11
                    color: Theme.secondary
                }
                Label { visible: Live.queued > 0; text: I18n.t("待ち %@ 枚", [Live.queued]); font.pixelSize: 11; color: Theme.secondary }
                Label {
                    text: Live.status
                    font.pixelSize: 11
                    color: Theme.secondary
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                }
            }
        }
    }

    // files or a folder dropped onto the window
    DropArea {
        anchors.fill: parent
        onDropped: function(drop) {
            if (drop.hasUrls) {
                Live.addFiles(drop.urls.slice().sort())
                drop.accept()
            }
        }
    }

    function openInAdjust() {
        const h = Live.stackForAdjust()
        if (!h) return
        Adjust.openImage(h, Live.adjustTitle())  // (the window shows the Image Adjustment)
    }

    Connections {
        target: Live
        function onCaptureFolderNeeded(then) { page.afterFolder = then; captureFolderDialog.open() }
    }

    FolderDialog {
        id: folderDialog
        title: I18n.t("撮影したフレームが保存されるフォルダ")
        onAccepted: Live.setFolder(selectedFolder)
    }
    FolderDialog {
        id: captureFolderDialog
        title: I18n.t("撮影したフレームを保存するフォルダ")
        onAccepted: {
            Live.setSetting("captureFolder", selectedFolder)
            const then = page.afterFolder
            page.afterFolder = ""
            if (then === "capture") Live.startCapture()
            else if (then.indexOf("master:") === 0) Live.captureMaster(then.substring(7))
        }
    }
    FileDialog {
        id: masterDialog
        property string kind: "dark"
        title: ({ dark: I18n.t("ダーク"), flat: I18n.t("フラット"), bias: I18n.t("バイアス") })[kind] + I18n.t("（マスター）")
        fileMode: FileDialog.OpenFile
        nameFilters: [I18n.t("画像") + " (" + Catalog.extensions.map(e => "*." + e).join(" ") + ")", I18n.t("すべてのファイル") + " (*)"]
        onAccepted: Live.setMaster(kind, selectedFile)
    }
    FileDialog {
        id: saveDialog
        title: I18n.t("重ねた像を保存")
        fileMode: FileDialog.SaveFile
        defaultSuffix: "fits"
        currentFile: "file:///" + Live.suggestedName("fits")
        nameFilters: ["FITS (*.fits)", "TIFF (*.tif)", "PNG (*.png)", "JPEG (*.jpg)"]
        onAccepted: Live.save(selectedFile)
    }
}
