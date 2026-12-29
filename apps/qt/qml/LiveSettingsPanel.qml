// The settings of the live stack (LiveSettingsSidebar of the macOS app): the camera or the folder, alignment,
// the frames left out, how frames are combined, calibration, and the stack
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore

Rectangle {
    id: root
    color: Theme.window
    signal chooseFolder()
    signal chooseCaptureFolder()
    signal chooseMaster(string kind)
    signal saveRequested()
    signal openInAdjust()

    readonly property var o: Live.options
    readonly property var st: Live.settings

    component Header: RowLayout {
        property string title
        property string icon
        spacing: 7
        Icon { name: parent.icon; color: Theme.text; implicitWidth: 17; implicitHeight: 17 }
        Label { text: parent.title; font.bold: true; font.pixelSize: 14 }
    }
    component Divider: Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.separator }
    component Note: Label {
        color: Theme.secondary
        font.pixelSize: 11
        wrapMode: Text.WordWrap
        Layout.fillWidth: true
    }
    component Tip: ToolTip {
        visible: parent.hovered && text !== ""
        delay: 600
    }
    // a check of the processing (applied by 始める / リセット)
    component OptionCheck: WrapCheckBox {
        property string key
        property string tip
        checked: root.o[key] === true
        onToggled: Live.setOption(key, checked)
        ToolTip.visible: hovered && tip !== ""
        ToolTip.delay: 600
        ToolTip.text: tip
    }
    // a big button with an icon (始める / 撮影開始 …)
    component BigButton: Button {
        property string iconName
        implicitHeight: 34
        contentItem: RowLayout {
            spacing: 6
            Item { Layout.fillWidth: true }
            Icon {
                name: parent.parent.iconName
                color: parent.parent.highlighted ? "white" : Theme.text
                implicitWidth: 14
                implicitHeight: 14
            }
            Label { text: parent.parent.text; color: parent.parent.highlighted ? "white" : Theme.text; font.bold: true }
            Item { Layout.fillWidth: true }
        }
    }
    component SquareButton: Button {
        property string iconName
        property string tip
        implicitWidth: 38
        implicitHeight: 34
        contentItem: Item {
            Icon {
                anchors.centerIn: parent
                name: parent.parent.iconName
                color: parent.parent.checked ? Theme.accent : Theme.text
                implicitWidth: 15
                implicitHeight: 15
            }
        }
        ToolTip.visible: hovered && tip !== ""
        ToolTip.delay: 600
        ToolTip.text: tip
    }

    ScrollView {
        id: scroll
        anchors.fill: parent
        contentWidth: availableWidth
        clip: true
        ColumnLayout {
            x: 14
            width: scroll.availableWidth - 28
            spacing: 14
            Item { implicitHeight: 0 }

            Segmented {
                Layout.fillWidth: true
                stretch: true
                enabled: !Live.watching && !Live.cameraBusy
                model: [{ value: "camera", text: I18n.t("カメラで撮る") }, { value: "folder", text: I18n.t("フォルダを見る") }]
                current: Live.source
                onActivated: function(v) { Live.source = v }
            }

            LiveCameraPanel {
                visible: Live.source === "camera"
                Layout.fillWidth: true
                onChooseCaptureFolder: root.chooseCaptureFolder()
            }

            // ---------------------------------------------------------------- the folder
            ColumnLayout {
                visible: Live.source === "folder"
                Layout.fillWidth: true
                spacing: 6
                enabled: !Live.watching
                RowLayout {
                    Layout.fillWidth: true
                    Header { title: I18n.t("見るフォルダ"); icon: "folder" }
                    Item { Layout.fillWidth: true }
                    Button { text: I18n.t("選ぶ…"); onClicked: root.chooseFolder() }
                }
                Label {
                    text: root.st.folder !== "" ? Live.folderTitle(root.st.folder) : I18n.t("撮影ソフト（SharpCap・NINA・APT・ASIAIR など）の保存先")
                    color: root.st.folder !== "" ? Theme.text : Theme.secondary
                    font.pixelSize: 11
                    wrapMode: Text.WrapAnywhere
                    maximumLineCount: 3
                    elide: Text.ElideMiddle
                    Layout.fillWidth: true
                }
                WrapCheckBox {
                    text: I18n.t("今あるファイルも重ねる")
                    checked: root.st.includeExisting === true
                    onToggled: Live.setSetting("includeExisting", checked)
                    ToolTip.visible: hovered
                    ToolTip.delay: 600
                    ToolTip.text: I18n.t("オフ：始めた後に保存されたフレームだけ。オン：フォルダにすでにあるフレームから（撮影順）")
                }
                WrapCheckBox {
                    visible: !Files.mobile
                    text: I18n.t("サブフォルダも見る")
                    checked: root.st.includeSubfolders === true
                    onToggled: Live.setSetting("includeSubfolders", checked)
                    ToolTip.visible: hovered
                    ToolTip.delay: 600
                    ToolTip.text: I18n.t("日付・対象ごとにフォルダを分けて保存する撮影ソフトのとき")
                }
            }
            RowLayout {
                visible: Live.source === "folder"
                Layout.fillWidth: true
                spacing: 6
                BigButton {
                    visible: Live.watching
                    Layout.fillWidth: true
                    text: I18n.t("止める")
                    iconName: "stop"
                    onClicked: Live.stop()
                }
                BigButton {
                    visible: !Live.watching
                    Layout.fillWidth: true
                    text: I18n.t("始める")
                    iconName: "play"
                    highlighted: true
                    enabled: root.st.folder !== ""
                    onClicked: Live.start()
                }
                SquareButton {
                    iconName: "pause"
                    checkable: true
                    checked: Live.paused
                    enabled: Live.watching
                    onToggled: Live.paused = checked
                    tip: I18n.t("一時停止：新しいフレームは待たせておき、再開したら重ねます（雲が通る間など）")
                }
                SquareButton {
                    iconName: "reset"
                    onClicked: Live.reset()
                    tip: I18n.t("リセット：重ねた像を捨てて、次のフレームから新しく重ねます（構図を変えたとき・設定を変えたとき）")
                }
            }

            Divider {}
            // ---------------------------------------------------------------- alignment
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 6
                Header { title: I18n.t("位置合わせ"); icon: "scope" }
                OptionCheck { key: "align"; text: I18n.t("星で位置を合わせる") }
                OptionCheck { key: "rotation"; text: I18n.t("回転も合わせる（経緯台・視野回転）"); enabled: root.o.align === true }
                Note { text: I18n.t("最初に重ねたフレームが基準になります") }
            }
            Divider {}
            // ---------------------------------------------------------------- frames left out
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 4
                Header { title: I18n.t("外すフレーム"); icon: "funnel" }
                OptionCheck {
                    key: "filterFwhm"
                    text: I18n.t("星がぼけたフレーム（基準の %@ 倍より太い）", [Number(root.o.maxFwhmRatio).toFixed(1)])
                    tip: I18n.t("風・ピントずれ・追尾の失敗")
                }
                Slider {
                    id: fwhmSlider
                    Layout.fillWidth: true
                    from: 1.2
                    to: 3
                    stepSize: 0.1
                    Binding on value { value: root.o.maxFwhmRatio; when: !fwhmSlider.pressed; restoreMode: Binding.RestoreNone }
                    enabled: root.o.filterFwhm === true
                    onMoved: Live.setOption("maxFwhmRatio", Math.round(value * 10) / 10)
                }
                OptionCheck {
                    key: "filterStars"
                    text: I18n.t("星が少ないフレーム（基準の %@% 未満）", [Math.round(root.o.minStarsRatio * 100)])
                    tip: I18n.t("雲・夜露・明るくなった空")
                }
                Slider {
                    id: starsSlider
                    Layout.fillWidth: true
                    from: 0.1
                    to: 0.9
                    stepSize: 0.05
                    Binding on value { value: root.o.minStarsRatio; when: !starsSlider.pressed; restoreMode: Binding.RestoreNone }
                    enabled: root.o.filterStars === true
                    onMoved: Live.setOption("minStarsRatio", Math.round(value * 20) / 20)
                }
            }
            Divider {}
            // ---------------------------------------------------------------- how frames are combined
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 4
                Header { title: I18n.t("重ね方"); icon: "stackUp" }
                OptionCheck {
                    key: "sigmaClip"
                    text: I18n.t("飛び出した値を外す（κ %@）", [Number(root.o.kappa).toFixed(1)])
                    tip: I18n.t("人工衛星・飛行機・宇宙線を、5 枚目から外します。オフ：ただの平均")
                }
                Slider {
                    id: kappaSlider
                    Layout.fillWidth: true
                    from: 1.5
                    to: 4
                    stepSize: 0.1
                    Binding on value { value: root.o.kappa; when: !kappaSlider.pressed; restoreMode: Binding.RestoreNone }
                    enabled: root.o.sigmaClip === true
                    onMoved: Live.setOption("kappa", Math.round(value * 10) / 10)
                }
                OptionCheck { key: "matchBackground"; text: I18n.t("空の明るさをそろえる"); tip: I18n.t("薄明・月明かりで空の明るさが変わっても、むらにしません") }
                OptionCheck { key: "hotPixels"; text: I18n.t("ホットピクセルを除く"); tip: I18n.t("ダークがないとき、ぽつんと明るい画素を周りの値で置き換えます") }
            }
            Divider {}
            // ---------------------------------------------------------------- calibration
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 6
                Header { title: I18n.t("キャリブレーション"); icon: "slider" }
                Repeater {
                    model: [{ kind: "dark", label: I18n.t("ダーク") }, { kind: "flat", label: I18n.t("フラット") },
                            { kind: "bias", label: I18n.t("バイアス") }]
                    delegate: RowLayout {
                        Layout.fillWidth: true
                        enabled: Live.makingMaster === ""
                        readonly property string path: root.o[modelData.kind] || ""
                        Label { text: modelData.label; Layout.preferredWidth: 60 }
                        Label {
                            text: parent.path !== "" ? parent.path.split(/[\\/]/).pop() : I18n.t("なし")
                            color: parent.path !== "" ? Theme.text : Theme.secondary
                            font.pixelSize: 11
                            elide: Text.ElideMiddle
                            Layout.fillWidth: true
                            ToolTip.visible: pathArea.containsMouse && parent.path !== ""
                            ToolTip.text: parent.path
                            MouseArea { id: pathArea; anchors.fill: parent; hoverEnabled: true }
                        }
                        IconButton {
                            visible: parent.path !== ""
                            iconName: "closeFill"
                            tint: Theme.secondary
                            onClicked: Live.setMaster(modelData.kind, "")
                        }
                        Button { text: I18n.t("選ぶ…"); onClicked: root.chooseMaster(modelData.kind) }
                    }
                }
                Note { text: I18n.t("マスターフレーム（同じカメラ・同じ大きさ）。ダークを引き、フラット（バイアスを引いたもの）で割ってから重ねます") }
                LiveMasterCapture { visible: Live.source === "camera"; Layout.fillWidth: true }
                Label {
                    visible: Live.optionsPending
                    text: "⚠ " + I18n.t("設定を変えました。「リセット」で反映します（それまでは前の設定で重ねます）")
                    color: "#ff9500"
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
            }
            Divider {}
            // ---------------------------------------------------------------- the stack
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 6
                Header { title: I18n.t("重ねた像"); icon: "save" }
                WrapCheckBox {
                    text: I18n.t("止めたときに自動で保存（FITS）")
                    checked: root.st.autoSave === true
                    onToggled: Live.setSetting("autoSave", checked)
                    ToolTip.visible: hovered
                    ToolTip.delay: 600
                    ToolTip.text: I18n.t("撮影したフレームの保存先、または見ているフォルダの中の「%@」フォルダへ", ["LiveStack"])
                }
                RowLayout {
                    enabled: Live.hasStack
                    Button {
                        text: I18n.t("保存…")
                        onClicked: root.saveRequested()
                        ToolTip.visible: hovered
                        ToolTip.delay: 600
                        ToolTip.text: I18n.t("FITS・TIFF：重ねたデータのまま（後で処理する）。PNG・JPEG：画面の見え方のまま")
                    }
                    Button { text: I18n.t("画像の調整で開く"); onClicked: root.openInAdjust() }
                }
            }
            Item { implicitHeight: 8 }
        }
    }
}
