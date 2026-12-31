// タイムラプス, laid out like the macOS app (TimelapseView): the toolbar (folder, project, measuring,
// keyframes, applying the brightness, export), the photos and the brightness graph on the left, the preview in
// the middle, the settings (調整 / 明るさ / 光跡 / 出力) on the right, the progress and the video across the bottom.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import AstroCore

Item {
    id: page
    property string tab: "recipe"   // recipe / brightness / trails / output
    property alias videoMode: preview.video
    property alias section: panes.section
    property alias videoCompare: preview.videoCompare

    component Bar: Rectangle {
        Layout.fillWidth: true
        implicitHeight: Theme.controlHeight + (panes.compact ? 6 : 12)
        color: Theme.window
        default property alias content: row.content
        ScrollRow {
            id: row
            anchors.fill: parent
            spacing: 8
        }
        Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: Theme.separator }
    }
    // an apply button of the brightness: an orange dot while the settings are not applied, a check when applied
    component ApplyButton: Button {
        property bool dirty
        property bool applied
        property color c
        enabled: Timelapse.counts.measured >= 2 && !Timelapse.busy
        contentItem: RowLayout {
            spacing: 5
            Rectangle { implicitWidth: 8; implicitHeight: 8; radius: 4; color: parent.parent.c }
            Label { text: parent.parent.text; color: Theme.text }
            Label {
                visible: parent.parent.dirty || parent.parent.applied
                text: parent.parent.dirty ? "●" : "✓"
                color: parent.parent.dirty ? "#ff9500" : Theme.success
                font.pixelSize: 10
            }
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // ---------------------------------------------------------------- the toolbar
        Bar {
            Button { text: I18n.t("フォルダ…"); enabled: !Timelapse.busy; onClicked: folderDialog.open() }
            Button {
                text: I18n.t("プロジェクト")
                enabled: !Timelapse.busy
                onClicked: projectMenu.popup()
                Menu {
                    id: projectMenu
                    MenuItem { text: I18n.t("開く…"); onTriggered: openProjectDialog.open() }
                    MenuItem {
                        text: I18n.t("保存")
                        enabled: Timelapse.hasFrames
                        onTriggered: Timelapse.projectPath !== "" ? Timelapse.saveProject("") : saveProjectDialog.open()
                    }
                    MenuItem { text: I18n.t("名前を付けて保存…"); enabled: Timelapse.hasFrames; onTriggered: saveProjectDialog.open() }
                }
            }
            Rectangle { implicitWidth: 1; implicitHeight: 22; color: Theme.separator }
            Button {
                text: I18n.t("明るさを測定")
                enabled: Timelapse.hasFrames && !Timelapse.busy
                onClicked: Timelapse.analyze(false)
                ToolTip.visible: hovered
                ToolTip.delay: 600
                ToolTip.text: I18n.t("まだ測っていないフレームの明るさを測ります（明るさタブで測り直せます）")
            }
            Button { text: I18n.t("キーフレーム…"); enabled: Timelapse.hasFrames && !Timelapse.busy; onClicked: keyframeDialog.open() }
            ApplyButton {
                text: "Auto Transition"
                c: "#af52de"
                dirty: Timelapse.transitionDirty
                applied: Timelapse.counts.transitionApplied !== ""
                onClicked: Timelapse.applyTransition()
            }
            ApplyButton {
                text: I18n.t("デフリッカー")
                c: "#0a84ff"
                dirty: Timelapse.deflickerDirty
                applied: Timelapse.counts.deflickerApplied !== ""
                onClicked: Timelapse.applyDeflicker()
            }
            Rectangle { implicitWidth: 1; implicitHeight: 22; color: Theme.separator }
            IconButton {
                iconName: "chevronLeft"
                tint: Theme.text
                enabled: Timelapse.keyframes.length > 0
                onClicked: Timelapse.selectKeyframe(false)
                tip: I18n.t("前のキーフレーム")
            }
            Button {
                text: "◆"
                flat: true
                enabled: Timelapse.hasFrames
                palette.buttonText: Timelapse.editingKeyframe ? "#ffcc00" : Theme.text
                onClicked: Timelapse.toggleKeyframe(Timelapse.selection)
                ToolTip.visible: hovered
                ToolTip.delay: 600
                ToolTip.text: Timelapse.editingKeyframe ? I18n.t("キーフレームを外す") : I18n.t("このフレームをキーフレームにする")
            }
            IconButton {
                iconName: "chevronRight"
                tint: Theme.text
                enabled: Timelapse.keyframes.length > 0
                onClicked: Timelapse.selectKeyframe(true)
                tip: I18n.t("次のキーフレーム")
            }
            Button {
                text: I18n.t("コピー…")
                enabled: Timelapse.keyframes.length > 0 && !Timelapse.busy
                onClicked: { copyDialog.onlyStep = ""; copyDialog.open() }
            }
            Item { Layout.fillWidth: true }
            Button {
                text: I18n.t("書き出し…")
                highlighted: true
                enabled: Timelapse.hasFrames && !Timelapse.busy
                onClicked: page.startExport()
            }
        }

        // ---------------------------------------------------------------- empty
        ColumnLayout {
            visible: !Timelapse.hasFrames
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 12
            Item { Layout.fillHeight: true; Layout.fillWidth: true }
            Icon { name: "film"; color: Theme.secondary; implicitWidth: 56; implicitHeight: 56; Layout.alignment: Qt.AlignHCenter }
            Label { text: I18n.t("タイムラプス"); font.pixelSize: 20; font.bold: true; Layout.alignment: Qt.AlignHCenter }
            Label {
                text: I18n.join([I18n.t("連続して撮った写真（RAW・JPEG・TIFF・FITS）のフォルダを開くと、すべてに同じ調整をかけ、明るさのちらつきを除いて動画にします。"),
                                 I18n.t("夕暮れ・夜明けで露出を変えた撮影（Holy Grail）や、キーフレームで調整を変えていく仕上げもできます")])
                color: Theme.secondary
                wrapMode: Text.WordWrap
                horizontalAlignment: Text.AlignHCenter
                Layout.preferredWidth: Math.min(560, page.width - 60)
                Layout.alignment: Qt.AlignHCenter
            }
            RowLayout {
                Layout.alignment: Qt.AlignHCenter
                Button { text: I18n.t("フォルダを開く…"); highlighted: true; onClicked: folderDialog.open() }
                Button { text: I18n.t("プロジェクトを開く…"); onClicked: openProjectDialog.open() }
            }
            Label {
                visible: Timelapse.status !== ""
                text: Timelapse.status
                color: Theme.secondary
                Layout.alignment: Qt.AlignHCenter
            }
            Item { Layout.fillHeight: true }
        }

        // ---------------------------------------------------------------- photos | preview | settings
        AdaptivePanes {
            visible: Timelapse.hasFrames
            Layout.fillWidth: true
            Layout.fillHeight: true
            id: panes
            leftTitle: I18n.t("写真")
            rightTitle: I18n.t("設定")
            section: 1
            share: 0.5  // (a landscape photo is as wide as the phone, and a whole tone curve fits below)
            shareKey: "timelapse"
            pictureOnly: compact && !preview.video && (Timelapse.groundEditing || Timelapse.framing)
            leftWidth: 470
            leftMinimum: 300
            leftMaximum: 900
            centerMinimum: 360
            rightWidth: 340
            rightMinimum: 300
            rightMaximum: 480

            settingsPane: ColumnLayout {
                spacing: 0
                TLFrameTable { Layout.fillWidth: true; Layout.fillHeight: true }
                Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.separator }
                TLGraph { Layout.fillWidth: true; Layout.preferredHeight: panes.compact ? 110 : 190; visible: !panes.compact || parent.height > 260 }
            }
            picturePane: TLPreview {
                id: preview
            }
            resultsPane: Rectangle {
                color: Theme.window
                ColumnLayout {
                    anchors.fill: parent
                    spacing: 0
                    Segmented {
                        Layout.fillWidth: true
                        Layout.margins: 8
                        stretch: true
                        model: [{ value: "recipe", text: I18n.t("調整") }, { value: "brightness", text: I18n.t("明るさ") },
                                { value: "trails", text: I18n.t("光跡") }, { value: "output", text: I18n.t("出力") }]
                        current: page.tab
                        onActivated: function(v) { page.tab = v }
                    }
                    Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.separator }
                    StackLayout {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        currentIndex: ["recipe", "brightness", "trails", "output"].indexOf(page.tab)
                        TLRecipePanel { onCopyRequested: function(step) { copyDialog.onlyStep = step; copyDialog.open() } }
                        TLDeflickerPanel {}
                        TLTrailsPanel { onMaskRequested: maskDialog.open() }
                        TLOutputPanel { onExportRequested: page.startExport() }
                    }
                }
            }
        }

        // ---------------------------------------------------------------- the status
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: panes.compact && !Timelapse.busy ? 20 : 30
            color: Theme.window
            Rectangle { width: parent.width; height: 1; color: Theme.separator }
            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 10
                anchors.rightMargin: 10
                spacing: 8
                ProgressBar {
                    visible: Timelapse.busy && !Timelapse.previewBuilding
                    value: Timelapse.progress
                    Layout.preferredWidth: 180
                }
                Button {
                    visible: Timelapse.busy && !Timelapse.previewBuilding
                    text: I18n.t("中止")
                    flat: true
                    onClicked: Timelapse.cancel()
                }
                Label {
                    text: Timelapse.status
                    elide: Text.ElideRight
                    color: Theme.secondary
                    font.pixelSize: 11
                    Layout.fillWidth: true
                }
                Label {
                    visible: Timelapse.hasFrames && !panes.compact
                    readonly property var v: Timelapse.video
                    text: (v.width || 0) + "×" + (v.height || 0) + "  " + (v.fps || 0) + " fps  "
                          + I18n.t("%@ フレーム", [v.frames || 0]) + "  " + Number(v.seconds || 0).toFixed(1) + I18n.t(" 秒")
                    color: Theme.secondary
                    font.pixelSize: 11
                }
            }
        }
    }

    // (also the checks of the screens: ASTRO_EVAL="timelapsePage.openDialog('mask')")
    function openDialog(name) {
        if (name === "keyframes") keyframeDialog.open()
        else if (name === "copy") { copyDialog.onlyStep = ""; copyDialog.open() }
        else if (name === "mask") maskDialog.open()
    }

    function startExport() {
        if (Timelapse.formatUnavailable(Timelapse.setting("output.format")) !== "") {
            page.tab = "output"
            return
        }
        // phones: numbered images go into a new folder of the app (a document of another app is one file)
        if (Files.mobile && !Timelapse.video.isVideo) {
            Timelapse.exportTo(Files.newOutputFolder(Timelapse.exportName()) + "/" + encodeURIComponent(Timelapse.exportName()))
            return
        }
        exportDialog.currentFile = "file:///" + Timelapse.exportName()
        exportDialog.open()
    }

    TLKeyframeDialog { id: keyframeDialog; anchors.centerIn: parent }
    TLCopyDialog { id: copyDialog; anchors.centerIn: parent }
    TLMaskDialog { id: maskDialog; anchors.centerIn: parent }

    OpenDialog {
        folder: true
        id: folderDialog
        title: I18n.t("写真のフォルダを開く")
        onAccepted: Timelapse.openFolder(selectedFolder)
    }
    OpenDialog {
        id: openProjectDialog
        title: I18n.t("プロジェクトを開く")
        nameFilters: !Files.nameFilters ? [] : [I18n.t("タイムラプスのプロジェクト") + " (*.astrotl)", I18n.t("すべてのファイル") + " (*)"]
        onAccepted: Timelapse.openProject(selectedFile)
    }
    FileDialog {
        id: saveProjectDialog
        title: I18n.t("プロジェクトを保存")
        fileMode: FileDialog.SaveFile
        defaultSuffix: "astrotl"
        currentFile: "file:///" + Timelapse.suggestedName("astrotl")
        nameFilters: [I18n.t("タイムラプスのプロジェクト") + " (*.astrotl)"]
        onAccepted: Timelapse.saveProject(selectedFile)
    }
    // a video file, or the name of the image sequence (name_00001.tif … in the chosen folder)
    FileDialog {
        id: exportDialog
        title: Timelapse.video.isVideo ? I18n.t("動画を書き出す") : I18n.t("連番画像を書き出す（ファイル名_00001 …）")
        fileMode: FileDialog.SaveFile
        readonly property var fmt: { Timelapse.revision; return Timelapse.formats.find(f => f.id === Timelapse.setting("output.format")) || { ext: "mp4", label: "", video: true } }
        defaultSuffix: fmt.video ? fmt.ext : ""
        nameFilters: fmt.video ? [fmt.label + " (*." + fmt.ext + ")"] : [fmt.label + " (*)"]
        onAccepted: Timelapse.exportTo(selectedFile)
    }
}
