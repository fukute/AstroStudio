// The main window: the screens on the left, the menus, the status line
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore

ApplicationWindow {
    id: window
    // phones and tablets (Files.mobile: also the tests on the desktop, ASTRO_FILES_TEST)
    readonly property bool mobile: Qt.platform.os === "android" || Qt.platform.os === "ios" || Files.mobile
    // phones (and tablets upright): the screens one above the other, the screens as tabs at the bottom, the
    // menus behind "…" (tablets across: the desktop layout)
    readonly property bool compact: mobile && (width < 1000 || height < 560)
    readonly property bool compactLow: compact && height < 560  // (phones across: the screens in the header)
    width: 1440
    height: 900
    minimumWidth: mobile ? 0 : 980
    minimumHeight: mobile ? 0 : 620
    visible: true
    title: "AstroStudio"

    property int page: 0
    // another screen: the frames of the last processing run let go when memory is short
    onPageChanged: if (page !== 0) Studio.pageLeft()

    // Android: the back button goes back (the steps of the processing, the panel of the adjustment, the first
    // screen) before it closes the app
    onClosing: function(close) {
        if (Qt.platform.os !== "android") return
        if (page === 0 && compact && processingPage.section > 0) {
            processingPage.section = 0
        } else if (page === 1 && (Adjust.activeId !== "" || adjustPage.panel !== "")) {
            if (Adjust.activeId !== "") Adjust.leaveActive()
            adjustPage.panel = ""
        } else if (page !== 0) {
            page = 0
        } else {
            return
        }
        close.accepted = false
    }
    readonly property var processingPage: processingPageItem
    readonly property var adjustPage: adjustPageItem
    readonly property var timelapsePage: timelapsePageItem
    readonly property var livePage: livePageItem
    readonly property var polarPage: polarPageItem
    readonly property var pages: [
        { title: I18n.t("画像処理"), short: I18n.t("画像処理"), icon: "stackUp", summary: "" },
        { title: I18n.t("画像の調整"), short: I18n.t("調整"), icon: "wand",
          summary: I18n.t("1枚の画像に処理・フィルターを重ねて、プレビューを見ながら仕上げます。") },
        { title: I18n.t("月・惑星"), short: I18n.t("月・惑星"), icon: "moon",
          summary: I18n.t("動画（SER・AVI）や画像の連続から良いフレームを選んでスタックし、ウェーブレットで仕上げます。") },
        { title: I18n.t("タイムラプス"), short: I18n.t("タイムラプス"), icon: "film",
          summary: I18n.t("連続写真に処理を揃えてかけ、明るさのちらつきを抑えた動画にします。") },
        { title: I18n.t("ライブスタック"), short: I18n.t("ライブ"), icon: "sparkles",
          summary: I18n.t("カメラ（ZWO・Player One・QHY・ASCOM・INDI など）や監視フォルダの画像を、撮りながら位置合わせしてスタックします。") },
        { title: I18n.t("極軸合わせ"), short: I18n.t("極軸"), icon: "scope",
          summary: I18n.t("カメラの画像から星の位置を解析し、極軸のずれを表示します。") }
    ]

    // a screen in the side bar, or in the bar at the bottom of phones: its icon above its name
    component PageButton: AbstractButton {
        id: pageButton
        property var page
        property string title
        property bool chosen: false
        property bool bar: false
        width: parent ? parent.width : 0
        implicitHeight: 58
        hoverEnabled: true
        focusPolicy: Qt.NoFocus
        background: Rectangle {
            radius: 10
            color: pageButton.bar ? "transparent"
                 : pageButton.chosen ? Qt.rgba(Theme.accent.r, Theme.accent.g, Theme.accent.b, Theme.dark ? 0.24 : 0.14)
                 : Theme.fill(pageButton.down ? 0.1 : pageButton.hovered ? 0.05 : 0)
        }
        contentItem: Item {
            Column {
                anchors.centerIn: parent
                width: parent.width
                spacing: 4
                Icon {
                    anchors.horizontalCenter: parent.horizontalCenter
                    width: 23
                    height: 23
                    name: pageButton.page.icon
                    color: pageButton.chosen ? Theme.accent : Theme.secondary
                }
                Label {
                    width: parent.width
                    horizontalAlignment: Text.AlignHCenter
                    elide: Text.ElideRight
                    text: pageButton.title
                    font.pixelSize: pageButton.bar ? 10 : 11
                    font.weight: pageButton.chosen ? Font.DemiBold : Font.Normal
                    color: pageButton.chosen ? (pageButton.bar ? Theme.accent : Theme.text) : Theme.secondary
                }
            }
        }
    }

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

    // the commands of the menus (the menu bar; phones: the "…" menu)
    Action {
        id: openFlowAction
        text: I18n.t("処理フローを開く…")
        shortcut: StandardKey.Open
        onTriggered: flowDialogs.openFlow()
    }
    Action {
        id: saveFlowAction
        text: I18n.t("処理フローを保存…")
        shortcut: StandardKey.Save
        onTriggered: flowDialogs.saveFlow()
    }
    Action {
        id: runAction
        text: I18n.t("実行")
        shortcut: "Ctrl+R"
        enabled: !Studio.running
        onTriggered: { window.page = 0; Studio.run() }
    }
    Action {
        id: cancelAction
        text: I18n.t("中止")
        shortcut: "Ctrl+."
        enabled: Studio.running
        onTriggered: Studio.cancel()
    }
    Action {
        id: aboutAction
        text: I18n.t("AstroStudio について")
        onTriggered: aboutDialog.open()
    }
    readonly property var languages: [
        { id: "system", title: "System / システム" },  // i18n: key
        { id: "ja", title: "日本語" },                  // i18n: key
        { id: "en", title: "English" }                  // i18n: key
    ]
    readonly property var appearances: [
        { id: "system", title: I18n.t("外観: システムに合わせる") },
        { id: "light", title: I18n.t("外観: ライト") },
        { id: "dark", title: I18n.t("外観: ダーク") }
    ]
    function chooseLanguage(id) {
        if (I18n.choice !== id) {
            I18n.choose(id)
            restartDialog.open()
        }
    }

    menuBar: MenuBar {
        visible: !window.compact
        Menu {
            title: I18n.t("ファイル")
            MenuItem { action: openFlowAction }
            MenuItem { action: saveFlowAction }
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
            MenuItem { action: runAction }
            MenuItem { action: cancelAction }
        }
        Menu {
            id: languageMenu
            title: "Language / 言語" // i18n: key
            Instantiator {
                model: window.languages
                delegate: MenuItem {
                    text: modelData.title
                    checkable: true
                    checked: I18n.choice === modelData.id
                    onTriggered: window.chooseLanguage(modelData.id)
                }
                onObjectAdded: function(index, object) { languageMenu.insertItem(index, object) }
                onObjectRemoved: function(index, object) { languageMenu.removeItem(object) }
            }
        }
        Menu {
            id: appearanceMenu
            title: I18n.t("表示")
            Instantiator {
                model: window.appearances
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
            MenuItem { action: aboutAction }
        }
    }

    // phones: the screen's name, "実行" of the processing, the menus behind "…"
    header: ToolBar {
        visible: window.compact
        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 12
            anchors.rightMargin: 4
            Label {
                visible: !window.compactLow
                text: window.pages[window.page].title
                font.bold: true
                font.pixelSize: 16
                elide: Text.ElideRight
                Layout.fillWidth: true
            }
            Repeater {  // (phones across: the screens here, not as tabs at the bottom)
                model: window.compactLow ? window.pages : []
                IconButton {
                    iconName: modelData.icon
                    iconSize: 20
                    tint: window.page === index ? Theme.accent : Theme.secondary
                    on: window.page === index
                    onClicked: window.page = index
                }
            }
            Label { visible: window.compactLow; text: window.pages[window.page].title; font.weight: Font.DemiBold; leftPadding: 6 }
            Item { visible: window.compactLow; Layout.fillWidth: true }
            ToolButton {
                visible: window.page === 0
                text: Studio.running ? I18n.t("中止") : "▶ " + I18n.t("実行")
                onClicked: Studio.running ? Studio.cancel() : Studio.run()
            }
            ToolButton {
                text: "⋯" // i18n: key
                font.pixelSize: 20
                onClicked: compactMenu.popup()
                Menu {
                    id: compactMenu
                    MenuItem { action: openFlowAction }
                    MenuItem { action: saveFlowAction }
                    Menu {
                        id: compactPresetMenu
                        title: I18n.t("プリセットに置き換える")
                        Instantiator {
                            model: Studio.presets
                            delegate: MenuItem {
                                text: modelData.title
                                onTriggered: Studio.loadPreset(modelData.id)
                            }
                            onObjectAdded: function(index, object) { compactPresetMenu.insertItem(index, object) }
                            onObjectRemoved: function(index, object) { compactPresetMenu.removeItem(object) }
                        }
                    }
                    MenuSeparator {}
                    Menu {
                        id: compactLanguageMenu
                        title: "Language / 言語" // i18n: key
                        Instantiator {
                            model: window.languages
                            delegate: MenuItem {
                                text: modelData.title
                                checkable: true
                                checked: I18n.choice === modelData.id
                                onTriggered: window.chooseLanguage(modelData.id)
                            }
                            onObjectAdded: function(index, object) { compactLanguageMenu.insertItem(index, object) }
                            onObjectRemoved: function(index, object) { compactLanguageMenu.removeItem(object) }
                        }
                    }
                    Menu {
                        id: compactAppearanceMenu
                        title: I18n.t("表示")
                        Instantiator {
                            model: window.appearances
                            delegate: MenuItem {
                                text: modelData.title
                                checkable: true
                                checked: Theme.appearance === modelData.id
                                onTriggered: Theme.appearance = modelData.id
                            }
                            onObjectAdded: function(index, object) { compactAppearanceMenu.insertItem(index, object) }
                            onObjectRemoved: function(index, object) { compactAppearanceMenu.removeItem(object) }
                        }
                    }
                    MenuSeparator {}
                    MenuItem { action: aboutAction }
                }
            }
        }
    }

    RowLayout {
        anchors.fill: parent
        spacing: 0

        // the screens (phones: the tabs at the bottom)
        Rectangle {
            visible: !window.compact
            Layout.fillHeight: true
            Layout.preferredWidth: 100
            color: Theme.sidebar
            Column {
                anchors.fill: parent
                anchors.margins: 6
                spacing: 4
                Repeater {
                    model: window.pages
                    delegate: PageButton { page: modelData; title: modelData.title; chosen: window.page === index; onClicked: window.page = index }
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
            ProcessingPage { id: processingPageItem }
            AdjustPage { id: adjustPageItem }
            PlanetaryPage {}
            TimelapsePage { id: timelapsePageItem }
            LivePage { id: livePageItem }
            PolarPage { id: polarPageItem }
        }
    }

    footer: ColumnLayout {
        spacing: 0
        ToolBar {
            visible: !window.compact || window.page === 0  // (phones: the processing's status on its screen)
            Layout.fillWidth: true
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
                    Layout.preferredWidth: window.compact ? 100 : 220
                }
            }
        }
        // phones: the screens
        Rectangle {
            visible: window.compact && !window.compactLow
            Layout.fillWidth: true
            implicitHeight: 58
            color: Theme.sidebar
            Rectangle { width: parent.width; height: 1; color: Theme.separator }
            Row {
                anchors.fill: parent
                anchors.topMargin: 1
                Repeater {
                    model: window.pages
                    PageButton {
                        width: parent.width / window.pages.length
                        height: parent.height
                        bar: true
                        page: modelData
                        title: modelData.short
                        chosen: window.page === index
                        onClicked: window.page = index
                    }
                }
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
        width: Math.min(window.width - 40, 380)
        property int seconds: 0
        onAboutToShow: seconds = 0
        Timer { interval: 1000; repeat: true; running: filesBusy.visible; onTriggered: filesBusy.seconds += 1 }
        contentItem: ColumnLayout {
            spacing: 10
            RowLayout {
                spacing: 12
                BusyIndicator { running: filesBusy.visible; implicitWidth: 32; implicitHeight: 32 }
                ColumnLayout {
                    spacing: 2
                    Label { text: Files.busyText; font.weight: Font.DemiBold; Layout.fillWidth: true; wrapMode: Text.WordWrap }
                    Label {
                        visible: text !== ""
                        text: Files.busyFile
                        color: Theme.secondary
                        font.pixelSize: 12
                        elide: Text.ElideMiddle
                        Layout.fillWidth: true
                    }
                }
            }
            ProgressBar { Layout.fillWidth: true; indeterminate: Files.busyFraction < 0; value: Math.max(0, Files.busyFraction) }
            Label {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                color: Theme.secondary
                font.pixelSize: 12
                text: Files.busyFraction >= 0 ? Files.busyAmount + "  (" + Math.round(Files.busyFraction * 100) + "%)"
                      : Files.busyAmount !== "" ? Files.busyAmount
                      : I18n.t("ファイルを待っています（クラウドのファイルは先にダウンロードされます）… %@ 秒", [filesBusy.seconds])
            }
            Button { text: I18n.t("キャンセル"); Layout.alignment: Qt.AlignRight; onClicked: Files.cancelImport() }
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
