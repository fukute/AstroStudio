// The results of the run (result, masters, processed lights) or a chosen file; the log below
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore

Pane {
    id: root
    padding: 0

    SystemPalette { id: pal }

    // the menu of what to show: results, masters, "processed lights"
    readonly property var sources: {
        let list = Studio.previewSources.slice()
        if (Studio.processedLightCount > 0) list.push({ key: "light", title: I18n.t("処理後ライト") })
        return list
    }
    // phones: the image as large as possible; the details and the log open when tapped
    readonly property bool compact: ApplicationWindow.window !== null && ApplicationWindow.window.compact === true
    property bool detailsOpen: false
    property bool logOpen: false
    readonly property bool showingLight: Studio.previewKey.startsWith("light:")
    readonly property int lightIndex: showingLight ? parseInt(Studio.previewKey.substring(6)) : 0

    SplitView {
        anchors.fill: parent
        orientation: Qt.Vertical
        // (phones: nothing to drag between the image and the log)

        ColumnLayout {
            SplitView.fillHeight: true
            SplitView.minimumHeight: root.compact ? 120 : 240
            spacing: 0

            // toolbar
            ToolBar {
                visible: !root.compact
                Layout.fillWidth: true
                // wraps to a second row when the pane is narrow
                contentHeight: bar.implicitHeight
                Flow {
                    id: bar
                    width: parent.width
                    leftPadding: 6
                    rightPadding: 6
                    topPadding: 3
                    bottomPadding: 3
                    spacing: 6
                    ComboBox {
                        id: sourceBox
                        enabled: root.sources.length > 0
                        width: 190
                        model: root.sources
                        textRole: "title"
                        displayText: root.sources.length === 0 ? I18n.t("表示する画像")
                                     : (Studio.previewTitle !== "" ? Studio.previewTitle : I18n.t("表示する画像"))
                        currentIndex: {
                            const k = root.showingLight ? "light" : Studio.previewKey
                            for (let i = 0; i < root.sources.length; ++i)
                                if (root.sources[i].key === k) return i
                            return -1
                        }
                        onActivated: function(i) {
                            const k = root.sources[i].key
                            Studio.show(k === "light" ? "light:0" : k)
                        }
                        ToolTip.visible: hovered && root.sources.length === 0
                        ToolTip.text: I18n.t("実行後に処理結果を表示できます")
                    }
                    SpinBox {
                        visible: root.showingLight
                        from: 1
                        to: Math.max(1, Studio.processedLightCount)
                        value: root.lightIndex + 1
                        editable: true
                        onValueModified: Studio.show("light:" + (value - 1))
                        textFromValue: function(v) { return v + " / " + Studio.processedLightCount }
                        valueFromText: function(t) { return parseInt(t) }
                        width: 130
                    }
                    CheckBox {
                        text: I18n.t("カラー表示")
                        checked: Studio.colorPreview
                        onToggled: Studio.colorPreview = checked
                        ToolTip.visible: hovered
                        ToolTip.delay: 600
                        ToolTip.text: I18n.t("ベイヤー画像を簡易カラー（2×2スーパーピクセル）で表示します")
                    }
                    ToolButton {
                        text: I18n.t("画像の調整で開く")
                        enabled: Studio.previewImage !== null
                        onClicked: Adjust.openImage(Studio.previewImage, Studio.previewTitle)
                    }
                    // the display stretch (label and menu together)
                    Row {
                        spacing: 6
                        Label {
                            text: I18n.t("表示")
                            opacity: 0.7
                            height: stretchBox.height
                            verticalAlignment: Text.AlignVCenter
                        }
                        ComboBox {
                            id: stretchBox
                            width: 210
                            model: Studio.stretchModes
                            textRole: "title"
                            valueRole: "id"
                            currentIndex: {
                                for (let i = 0; i < Studio.stretchModes.length; ++i)
                                    if (Studio.stretchModes[i].id === Studio.stretchMode) return i
                                return 0
                            }
                            onActivated: Studio.stretchMode = currentValue
                            ToolTip.visible: hovered
                            ToolTip.delay: 600
                            ToolTip.text: currentIndex >= 0 ? Studio.stretchModes[currentIndex].help : ""
                        }
                    }
                    ZoomBar { viewer: viewer; width: 330 }
                }
            }
            // phones: one row, moved sideways; the zoom is below the image
            ScrollRow {
                visible: root.compact
                Layout.fillWidth: true
                Layout.topMargin: 2
                Layout.bottomMargin: 4
                spacing: 6
                ComboBox {
                    enabled: root.sources.length > 0
                    Layout.preferredWidth: 140
                    model: root.sources
                    textRole: "title"
                    displayText: sourceBox.displayText
                    currentIndex: sourceBox.currentIndex
                    onActivated: function(i) { sourceBox.activated(i) }
                }
                SpinBox {
                    visible: root.showingLight
                    from: 1
                    to: Math.max(1, Studio.processedLightCount)
                    value: root.lightIndex + 1
                    onValueModified: Studio.show("light:" + (value - 1))
                    textFromValue: function(v) { return v + "/" + Studio.processedLightCount }
                    Layout.preferredWidth: 116
                }
                ComboBox {
                    Layout.preferredWidth: 130
                    model: Studio.stretchModes
                    textRole: "title"
                    valueRole: "id"
                    currentIndex: stretchBox.currentIndex
                    onActivated: Studio.stretchMode = currentValue
                }
                IconButton {
                    iconName: "palette"
                    iconSize: 18
                    on: Studio.colorPreview
                    tint: Studio.colorPreview ? Theme.accent : Theme.secondary
                    onClicked: Studio.colorPreview = !Studio.colorPreview
                    tip: I18n.t("カラー表示")
                }
                IconButton {
                    iconName: "wand"
                    iconSize: 18
                    tint: Theme.accent
                    text: I18n.t("調整")
                    enabled: Studio.previewImage !== null
                    onClicked: Adjust.openImage(Studio.previewImage, Studio.previewTitle)
                    tip: I18n.t("画像の調整で開く")
                }
            }

            // image
            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true
                AstroImageView {
                    id: viewer
                    anchors.fill: parent
                    image: Studio.previewImage
                    fillColor: Theme.imageBackground
                    onHovered: function(px, py) { Studio.hover(px, py) }
                }
                ColumnLayout {
                    anchors.centerIn: parent
                    visible: Studio.previewImage === null && !Studio.previewLoading
                    spacing: 8
                    Label {
                        text: "✦"
                        font.pixelSize: 36
                        opacity: 0.4
                        Layout.alignment: Qt.AlignHCenter
                    }
                    Label {
                        text: Studio.previewKey === "" ? I18n.t("ファイルを選択するとプレビューを表示します")
                                                       : Studio.previewInfo
                        opacity: 0.6
                        wrapMode: Text.WordWrap
                        horizontalAlignment: Text.AlignHCenter
                        Layout.maximumWidth: 420
                        Layout.alignment: Qt.AlignHCenter
                    }
                }
                BusyIndicator {
                    anchors.centerIn: parent
                    running: Studio.previewLoading
                    visible: running
                }
            }

            ZoomBar {
                visible: root.compact
                viewer: viewer
                small: true
                Layout.fillWidth: true
                Layout.leftMargin: 10
                Layout.rightMargin: 6
            }

            // info
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: info.implicitHeight + 14
                color: Theme.window
                TapHandler { enabled: root.compact; onTapped: root.detailsOpen = !root.detailsOpen }
                ColumnLayout {
                    id: info
                    x: 10
                    y: 7
                    width: parent.width - 20
                    spacing: 3
                    Label {
                        text: Studio.previewImage === null ? ""
                              : (root.compact ? (root.detailsOpen ? "▾ " : "▸ ") : "") + Studio.previewTitle + "   " + Studio.previewInfo
                        visible: text !== ""
                        font.pixelSize: root.compact ? 11 : 13
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                    }
                    Label {
                        text: Studio.previewNote
                        visible: text !== "" && (!root.compact || root.detailsOpen)
                        font.pixelSize: 11
                        opacity: 0.6
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }
                    Label {
                        text: Studio.hoverText !== "" ? Studio.hoverText : (Files.mobile ? I18n.t("画像をタップすると画素の値を表示します") : I18n.t("画像の上にマウスを置くと画素の値を表示します"))
                        visible: !root.compact || root.detailsOpen || Studio.hoverText !== ""
                        opacity: Studio.hoverText !== "" ? 1 : 0.5
                        font.pixelSize: 11
                        font.family: "monospace"
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                    }
                    Label {
                        text: Studio.previewStats
                        visible: text !== "" && (!root.compact || root.detailsOpen)
                        font.pixelSize: 11
                        font.family: "monospace"
                        opacity: 0.6
                        Layout.fillWidth: true
                    }
                    Label {
                        visible: !root.compact || root.detailsOpen
                        text: Files.mobile ? I18n.t("ドラッグで移動・ダブルタップで等倍／全体・2本の指で拡大縮小")
                                           : I18n.t("ドラッグで移動・ダブルクリックで等倍／全体・ホイールで拡大縮小")
                        font.pixelSize: 10
                        opacity: 0.4
                        Layout.fillWidth: true
                        elide: Text.ElideRight
                    }
                }
            }
        }

        // log
        ListView {
            id: log
            // (phones: the last line; the whole log when tapped)
            SplitView.preferredHeight: root.compact ? (root.logOpen ? root.height * 0.45 : 30) : 150
            SplitView.minimumHeight: root.compact ? 30 : 60
            interactive: !root.compact || root.logOpen
            clip: true
            model: Studio.log
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar {}
            onCountChanged: positionViewAtEnd()
            headerPositioning: root.compact ? ListView.OverlayHeader : ListView.InlineHeader
            header: Rectangle {
                z: 2
                width: ListView.view.width
                height: 30
                color: root.compact ? Theme.panel : "transparent"
                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 10
                    anchors.rightMargin: 10
                    spacing: 8
                    Label { text: I18n.t("ログ"); font.bold: true; opacity: 0.6 }
                    Label {
                        readonly property var last: Studio.log.length > 0 ? Studio.log[Studio.log.length - 1] : null
                        visible: root.compact
                        text: last && !root.logOpen ? last.text : ""
                        color: last && last.level === 2 ? Theme.failure : (last && last.level === 1 ? Theme.warning : Theme.secondary)
                        font.pixelSize: 11
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                    }
                    Icon { visible: root.compact; name: "chevronLeft"; rotation: root.logOpen ? -90 : 90; color: Theme.secondary; implicitWidth: 13; implicitHeight: 13 }
                }
                TapHandler {
                    enabled: root.compact
                    onTapped: { root.logOpen = !root.logOpen; if (root.logOpen) log.positionViewAtEnd() }
                }
            }
            delegate: Label {
                width: ListView.view.width
                leftPadding: 10
                rightPadding: 10
                text: modelData.text
                wrapMode: Text.WrapAnywhere
                font.pixelSize: 11
                font.family: "monospace"
                color: modelData.level === 2 ? Theme.failure : (modelData.level === 1 ? Theme.warning : Theme.text)
            }
            Rectangle {
                z: -1
                anchors.fill: parent
                color: Theme.panel
            }
        }
    }
}
