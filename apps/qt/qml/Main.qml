// The main window: the screens on the left, the menus, the status line
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore

ApplicationWindow {
    id: window
    // Android, iPhone / iPad: Image Processing and Image Adjustment for now (the screens with cameras later)
    readonly property bool mobile: Qt.platform.os === "android" || Qt.platform.os === "ios"
    width: 1440
    height: 900
    minimumWidth: mobile ? 0 : 980
    minimumHeight: mobile ? 0 : 620
    visible: true
    title: "AstroStudio"

    property int page: 0
    // another screen: the frames of the last processing run let go when memory is short
    onPageChanged: if (page !== 0) Studio.pageLeft()
    readonly property var adjustPage: adjustPageItem
    readonly property var timelapsePage: timelapsePageItem
    readonly property var livePage: livePageItem
    readonly property var polarPage: polarPageItem
    readonly property var pages: [
        { title: I18n.t("画像処理"), summary: "" },
        { title: I18n.t("画像の調整"),
          summary: I18n.t("1枚の画像に処理・フィルターを重ねて、プレビューを見ながら仕上げます。") },
        { title: I18n.t("月・惑星"),
          summary: I18n.t("動画（SER・AVI）や画像の連続から良いフレームを選んでスタックし、ウェーブレットで仕上げます。") },
        { title: I18n.t("タイムラプス"),
          summary: I18n.t("連続写真に処理を揃えてかけ、明るさのちらつきを抑えた動画にします。") },
        { title: I18n.t("ライブスタック"),
          summary: I18n.t("カメラ（ZWO ASI・INDI）や監視フォルダの画像を、撮りながら位置合わせしてスタックします。") },
        { title: I18n.t("極軸合わせ"),
          summary: I18n.t("カメラの画像から星の位置を解析し、極軸のずれを表示します。") }
    ]

    SystemPalette { id: pal }
    SystemPalette { id: palOff; colorGroup: SystemPalette.Disabled }

    // the controls take the app's palette (set by Theme: the colors of macOS, light or dark)
    palette.window: pal.window
    palette.windowText: pal.windowText
    palette.base: pal.base
    palette.alternateBase: pal.alternateBase
    palette.text: pal.text
    palette.button: pal.button
    palette.buttonText: pal.buttonText
    palette.highlight: pal.highlight
    palette.highlightedText: pal.highlightedText
    palette.light: pal.light
    palette.midlight: pal.midlight
    palette.mid: pal.mid
    palette.dark: pal.dark
    palette.shadow: pal.shadow
    palette.toolTipBase: pal.toolTipBase
    palette.toolTipText: pal.toolTipText
    palette.placeholderText: Theme.secondary
    palette.brightText: "white"
    palette.disabled.windowText: palOff.windowText
    palette.disabled.text: palOff.text
    palette.disabled.buttonText: palOff.buttonText
    palette.disabled.button: palOff.button

    menuBar: MenuBar {
        Menu {
            title: I18n.t("ファイル")
            Action {
                text: I18n.t("処理フローを開く…")
                shortcut: StandardKey.Open
                onTriggered: flowDialogs.openFlow()
            }
            Action {
                text: I18n.t("処理フローを保存…")
                shortcut: StandardKey.Save
                onTriggered: flowDialogs.saveFlow()
            }
            Menu {
                id: presetMenu
                title: I18n.t("プリセットに置き換える")
                Instantiator {
                    model: Studio.presets
                    delegate: MenuItem {
                        text: modelData.title
                        onTriggered: Studio.loadPreset(modelData.id)
                    }
                    onObjectAdded: function(index, object) { presetMenu.insertItem(index, object) }
                    onObjectRemoved: function(index, object) { presetMenu.removeItem(object) }
                }
            }
            MenuSeparator {}
            Action {
                text: I18n.t("終了")
                shortcut: StandardKey.Quit
                onTriggered: Qt.quit()
            }
        }
        Menu {
            title: I18n.t("処理")
            Action {
                text: I18n.t("実行")
                shortcut: "Ctrl+R"
                enabled: !Studio.running
                onTriggered: { window.page = 0; Studio.run() }
            }
            Action {
                text: I18n.t("中止")
                shortcut: "Ctrl+."
                enabled: Studio.running
                onTriggered: Studio.cancel()
            }
        }
        Menu {
            id: languageMenu
            title: "Language / 言語" // i18n: key
            Instantiator {
                model: [
                    { id: "system", title: "System / システム" },  // i18n: key
                    { id: "ja", title: "日本語" },                  // i18n: key
                    { id: "en", title: "English" }                  // i18n: key
                ]
                delegate: MenuItem {
                    text: modelData.title
                    checkable: true
                    checked: I18n.choice === modelData.id
                    onTriggered: {
                        if (I18n.choice !== modelData.id) {
                            I18n.choose(modelData.id)
                            restartDialog.open()
                        }
                    }
                }
                onObjectAdded: function(index, object) { languageMenu.insertItem(index, object) }
                onObjectRemoved: function(index, object) { languageMenu.removeItem(object) }
            }
        }
        Menu {
            id: appearanceMenu
            title: I18n.t("表示")
            Instantiator {
                model: [
                    { id: "system", title: I18n.t("外観: システムに合わせる") },
                    { id: "light", title: I18n.t("外観: ライト") },
                    { id: "dark", title: I18n.t("外観: ダーク") }
                ]
                delegate: MenuItem {
                    text: modelData.title
                    checkable: true
                    checked: Theme.appearance === modelData.id
                    onTriggered: Theme.appearance = modelData.id
                }
                onObjectAdded: function(index, object) { appearanceMenu.insertItem(index, object) }
                onObjectRemoved: function(index, object) { appearanceMenu.removeItem(object) }
            }
        }
        Menu {
            title: I18n.t("ヘルプ")
            Action {
                text: I18n.t("AstroStudio について")
                onTriggered: aboutDialog.open()
            }
        }
    }

    RowLayout {
        anchors.fill: parent
        spacing: 0

        // the screens
        Rectangle {
            Layout.fillHeight: true
            Layout.preferredWidth: 124
            color: Theme.sidebar
            Column {
                anchors.fill: parent
                anchors.topMargin: 8
                spacing: 2
                Repeater {
                    model: window.pages
                    delegate: ItemDelegate {
                        width: parent.width
                        implicitHeight: visible ? 50 : 0
                        visible: !window.mobile || index <= 1
                        highlighted: window.page === index
                        onClicked: window.page = index
                        contentItem: Label {
                            text: modelData.title
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                            wrapMode: Text.WordWrap
                            font.bold: window.page === index
                        }
                        Rectangle {
                            visible: window.page === index
                            width: 3
                            height: parent.height - 12
                            anchors.left: parent.left
                            anchors.verticalCenter: parent.verticalCenter
                            radius: 1.5
                            color: Theme.accent
                        }
                    }
                }
            }
            Label {
                anchors.bottom: parent.bottom
                anchors.bottomMargin: 8
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                text: Catalog.version
                opacity: 0.45
                font.pixelSize: 10
            }
        }

        StackLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            currentIndex: window.page
            ProcessingPage {}
            AdjustPage { id: adjustPageItem }
            PlanetaryPage {}
            TimelapsePage { id: timelapsePageItem }
            LivePage { id: livePageItem }
            PolarPage { id: polarPageItem }
        }
    }

    footer: ToolBar {
        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 10
            anchors.rightMargin: 10
            Label {
                text: Studio.statusText
                elide: Text.ElideRight
                Layout.fillWidth: true
            }
            ProgressBar {
                visible: Studio.running
                value: Studio.progress
                Layout.preferredWidth: 220
            }
        }
    }

    FlowDialogs { id: flowDialogs }

    // phones: documents of other apps being copied into the app's storage, and what could not be read / saved
    Popup {
        id: filesBusy
        parent: Overlay.overlay
        anchors.centerIn: parent
        modal: true
        closePolicy: Popup.NoAutoClose
        visible: Files.busyText !== ""
        padding: 16
        contentItem: RowLayout {
            spacing: 12
            BusyIndicator { running: filesBusy.visible; implicitWidth: 32; implicitHeight: 32 }
            Label { text: Files.busyText }
        }
    }
    Dialog {
        id: filesMessage
        property alias text: filesMessageText.text
        anchors.centerIn: parent
        width: Math.min(520, window.width - 32)
        modal: true
        title: "AstroStudio" // i18n: key
        standardButtons: Dialog.Ok
        contentItem: Label {
            id: filesMessageText
            wrapMode: Text.Wrap
        }
    }
    Connections {
        target: Files
        function onMessage(text) {
            filesMessage.text = text
            filesMessage.open()
        }
    }

    // an image opened for adjustment (from the processing screen too): show that screen
    Connections {
        target: Adjust
        function onImageChanged() { window.page = 1 }
    }

    Dialog {
        id: restartDialog
        anchors.centerIn: parent
        modal: true
        title: "AstroStudio"
        Label {
            text: "Restart AstroStudio to change the language.\nAstroStudio を再起動すると言語が切り替わります。" // i18n: key
        }
        footer: DialogButtonBox {
            Button {
                text: "Restart / 再起動" // i18n: key
                DialogButtonBox.buttonRole: DialogButtonBox.AcceptRole
            }
            Button {
                text: "Later / あとで" // i18n: key
                DialogButtonBox.buttonRole: DialogButtonBox.RejectRole
            }
        }
        onAccepted: I18n.restart()
    }

    Dialog {
        id: aboutDialog
        anchors.centerIn: parent
        modal: true
        title: I18n.t("AstroStudio について")
        standardButtons: Dialog.Ok
        ColumnLayout {
            spacing: 8
            Label { text: "AstroStudio " + Catalog.version; font.bold: true; font.pixelSize: 18 }
            Label {
                text: I18n.t("天体写真の画像処理アプリ（MIT ライセンス）。コードは AI（Claude）が生成しています。")
                wrapMode: Text.WordWrap
                Layout.maximumWidth: 460
            }
            Label {
                text: I18n.t("RAW対応: %@", [Catalog.rawSupport ? I18n.t("有効 (LibRaw)") : I18n.t("無効（FITSのみ）")])
            }
            Label {
                text: "https://github.com/fukute/AstroStudio" // i18n: key
                color: Theme.accent
                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: Qt.openUrlExternally(parent.text)
                }
            }
        }
    }
}
