// Image Adjustment, laid out like the macOS app (WorkspaceView): the icon rail, the function panel of the
// chosen tool, the image (open / save / export above it, the view settings, the status below) and on
// the right the histogram and the history.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import AstroCore

Item {
    id: page

    property string panel: ""                 // the tool chosen on the rail
    property real rightWidth: 300
    property bool cropResultShown: true
    onGeometryChanged: if (geometry) cropResultShown = true
    property real share: 0.57                 // phones upright: the image's part of the height (dragged)
    readonly property bool sideBySide: Adjust.activeId !== "" && !geometry && !maskProcess  // 比較 / 調整後 / 調整前
    readonly property var groups: Catalog.workspaceGroups()
    readonly property bool panelOpen: panel !== "" || Adjust.activeId !== ""
    readonly property bool geometry: Adjust.activeId === "geometry.crop"
    readonly property bool maskProcess: Adjust.activeId === "mask.shape" || Adjust.activeId === "mask.create"
    readonly property bool repair: Adjust.activeId === "repair.heal"  // painted on the result (no line to compare)
    readonly property string viewerMode: geometry || maskProcess ? "before"
                                         : Adjust.activeId === "" || repair && Adjust.compare === "split" ? "after" : Adjust.compare
    // phones (tablets upright): upright — the image above, the rail and the panel (or the history) below;
    // across — the rail, the panel (or the history), the image
    readonly property bool compact: ApplicationWindow.window !== null && ApplicationWindow.window.compact === true
    readonly property bool upright: compact && height > width
    readonly property int imageColumn: compact ? (upright ? 0 : 4) : 4

    GridLayout {
        anchors.fill: parent
        rowSpacing: 0
        columnSpacing: 0

        ToolRail {
            Layout.row: page.upright ? 1 : 0
            Layout.column: 0
            Layout.fillHeight: true
            historyButton: page.compact
            panel: page.panel
            groups: page.groups
            onPanelChosen: function(p) { page.panel = p }
            onChannelsRequested: channelDialog.open()
            onCompositeRequested: compositeDialog.open()
        }
        Rectangle { Layout.row: page.upright ? 1 : 0; Layout.column: 1; Layout.fillHeight: true; implicitWidth: 1; color: Theme.separator }

        FunctionPanel {
            Layout.row: page.upright ? 1 : 0
            Layout.column: 2
            Layout.fillHeight: true
            Layout.fillWidth: page.upright
            Layout.preferredWidth: page.compact ? (page.panelOpen ? (page.upright ? 300 : 320) : 0) : (page.panelOpen ? 340 : 0)
            visible: Layout.preferredWidth > 0
            clip: true
            panel: page.panel
            groups: page.groups
            onCloseRequested: page.panel = ""
            onSaveSetRequested: saveSetDialog.open()
            Behavior on Layout.preferredWidth { enabled: !page.compact; NumberAnimation { duration: 160; easing.type: Easing.OutCubic } }
        }
        Rectangle {
            visible: page.panelOpen && !page.upright || page.compact && !page.upright
            Layout.row: 0
            Layout.column: 3
            Layout.fillHeight: true
            implicitWidth: 1
            color: Theme.separator
        }

        // ---------------------------------------------------------------- the image
        ColumnLayout {
            Layout.row: 0
            Layout.column: page.imageColumn
            Layout.columnSpan: page.upright ? 3 : 1
            Layout.fillWidth: true
            Layout.fillHeight: !page.upright
            Layout.preferredHeight: page.upright ? Math.round(Math.max(200, Math.min(page.height - 150, page.height * page.share))) : -1
            Layout.minimumWidth: page.compact ? 0 : 420
            spacing: 0

            // open / save / export / composites (a narrow window: moved sideways)
            Flickable {
                id: topFlick
                Layout.fillWidth: true
                Layout.topMargin: 6
                implicitHeight: topBar.implicitHeight
                contentWidth: topBar.implicitWidth + 20
                interactive: contentWidth > width
                flickableDirection: Flickable.HorizontalFlick
                boundsBehavior: Flickable.StopAtBounds
                clip: true
            RowLayout {
                id: topBar
                x: 10
                width: Math.max(implicitWidth, topFlick.width - 20)
                spacing: 4
                IconButton {
                    iconName: "folder"
                    text: I18n.t("開く") + " ▾"
                    tint: Theme.accent
                    onClicked: openMenu.popup()
                    Menu {
                        id: openMenu
                        MenuItem { text: I18n.t("ファイルを開く…（画像・AstroStudio）"); onTriggered: openDialog.open() }
                        MenuItem {
                            text: I18n.t("プレビュー中の画像（結果画像など）を開く")
                            enabled: Studio.previewImage !== null
                            onTriggered: Adjust.openImage(Studio.previewImage, Studio.previewTitle)
                        }
                    }
                }
                IconButton {
                    iconName: "save"
                    text: I18n.t("保存") + " ▾"
                    tint: Theme.accent
                    enabled: Adjust.hasImage
                    tip: I18n.t("元の画像と調整（処理・マスク・切り抜き）をまとめて保存します。開くと再調整できます")
                    onClicked: saveMenu.popup()
                    Menu {
                        id: saveMenu
                        MenuItem { text: I18n.t("保存（AstroStudio 形式）"); onTriggered: page.save(false) }
                        MenuItem { text: I18n.t("別名で保存（AstroStudio 形式）…"); onTriggered: page.save(true) }
                    }
                }
                IconButton {
                    iconName: "export"
                    text: I18n.t("書き出し")
                    tint: Theme.accent
                    enabled: Adjust.hasImage
                    tip: I18n.t("JPEG・PNG・TIFF・BMP・FITS で書き出します")
                    onClicked: exportDialog.open()
                }
                Rectangle { implicitWidth: 1; implicitHeight: 18; color: Theme.separator; Layout.leftMargin: 4; Layout.rightMargin: 4 }
                IconButton {
                    iconName: "layers"
                    text: I18n.t("複数ファイルの合成")
                    tint: Theme.accent
                    onClicked: compositeDialog.open()
                }
                IconButton {
                    iconName: "palette"
                    text: I18n.t("チャンネル合成")
                    tint: Theme.accent
                    tip: I18n.t("RGB・LRGB・ナローバンド（SAO・HOO など）のモノクロ画像からカラー画像を作ります")
                    onClicked: channelDialog.open()
                }
                Item { Layout.fillWidth: true }
            }
            }

            // what is shown (phones: only what the tool in use needs; the rest is in the menu below the image)
            RowLayout {
                visible: !page.compact || page.sideBySide  // (never by what is computed: the image would change its size)
                Layout.fillWidth: true
                Layout.leftMargin: 10
                Layout.rightMargin: 10
                Layout.preferredHeight: Theme.controlHeight + 8
                Layout.fillHeight: false
                spacing: 8
                Flickable {  // the view settings (a narrow window: moved sideways; the zoom bar stays)
                    id: viewFlick
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    contentWidth: viewRow.implicitWidth
                    contentHeight: height
                    interactive: contentWidth > width
                    flickableDirection: Flickable.HorizontalFlick
                    boundsBehavior: Flickable.StopAtBounds
                    clip: true
                RowLayout {
                    id: viewRow
                    anchors.verticalCenter: parent.verticalCenter
                    width: Math.max(implicitWidth, viewFlick.width)
                    spacing: 8
                Segmented {
                    visible: page.sideBySide
                    model: (page.repair ? [] : [{ value: "split", text: I18n.t("比較") }])
                           .concat([{ value: "after", text: I18n.t("調整後") }, { value: "before", text: I18n.t("調整前") }])
                    current: page.viewerMode
                    onActivated: function(v) { Adjust.compare = v }
                }
                Label { visible: !page.compact; text: I18n.t("表示") }
                ComboBox {
                    visible: !page.compact
                    model: [{ value: "automatic", text: I18n.t("自動") }, { value: "stretch", text: I18n.t("引き伸ばす") },
                            { value: "asIs", text: I18n.t("そのまま") }]
                    textRole: "text"
                    valueRole: "value"
                    implicitContentWidthPolicy: ComboBox.WidestTextWhenCompleted
                    currentIndex: Adjust.display === "stretch" ? 1 : (Adjust.display === "asIs" ? 2 : 0)
                    onActivated: Adjust.display = currentValue
                }
                CheckBox {
                    visible: !page.compact
                    text: I18n.t("撮影時の色")
                    checked: Adjust.cameraColors
                    onToggled: Adjust.cameraColors = checked
                    ToolTip.visible: hovered
                    ToolTip.delay: 600
                    ToolTip.text: I18n.t("現像前の RAW を、カメラの色（撮影時のホワイトバランスとカメラのカラーマトリクス）で表示します。表示だけで、データには「ホワイトバランス」「カラーマトリクス」の処理で適用します。オフ：センサーの色のまま")
                }
                CheckBox {
                    visible: Adjust.maskImage !== null && !page.geometry && !page.compact
                    text: I18n.t("マスク表示")
                    checked: Adjust.showMask
                    onToggled: Adjust.showMask = checked
                    ToolTip.visible: hovered
                    ToolTip.delay: 600
                    ToolTip.text: I18n.t("マスクの部分を赤く表示します。表示だけで、結果には影響しません")
                }
                CheckBox {
                    visible: page.geometry && !page.compact
                    text: I18n.t("仕上がりを右下に表示")
                    checked: page.cropResultShown
                    onToggled: page.cropResultShown = checked
                }
                BusyIndicator {
                    implicitWidth: 20
                    implicitHeight: 20
                    running: Adjust.busy
                    opacity: running ? 1 : 0
                }
                Label {  // the process computed at full size, and for how long
                    visible: Adjust.busy && Adjust.working !== ""
                    text: Adjust.working
                    color: Theme.secondary
                    font.pixelSize: 11
                    elide: Text.ElideRight
                    Layout.maximumWidth: 280
                }
                Item { Layout.fillWidth: true }
                }
                }
                ZoomBar { visible: !page.compact; viewer: viewer; Layout.fillWidth: false; Layout.preferredWidth: 300 }
            }
            Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.separator }

            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                Rectangle { anchors.fill: parent; color: Theme.imageBackground }
                AstroImageView {
                    id: viewer
                    anchors.fill: parent
                    visible: Adjust.hasImage
                    fillColor: Theme.imageBackground
                    fitMargin: page.geometry ? (page.compact ? 16 : 24) : 0  // (the handles at the edges)
                    image: page.viewerMode === "before" ? Adjust.beforeImage : Adjust.afterImage
                    compareImage: page.viewerMode === "split" ? Adjust.beforeImage : null
                    split: page.viewerMode === "split" ? 0.5 : -1
                    overlay: Adjust.showMask && !page.geometry ? Adjust.maskImage : null
                    onHovered: function(px, py) { Adjust.hover(px, py) }
                    onClicked: function(px, py) { Adjust.pick(px, py, imageWidth, imageHeight) }
                }
                ImageOverlays {
                    id: overlays
                    anchors.fill: parent
                    viewer: viewer
                    visible: Adjust.hasImage
                }
                // what the two sides are
                RowLayout {
                    visible: Adjust.activeId !== "" && Adjust.hasImage
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: 6
                    anchors.rightMargin: 16
                    readonly property string beforeText: Adjust.editing ? I18n.t("この処理の直前") : I18n.t("調整前")
                    readonly property string afterText: Adjust.editing ? I18n.t("この処理の調整後（後の処理は適用時に再計算）") : I18n.t("調整後")
                    Badge {
                        visible: !page.compact || !page.geometry  // (over the arrow that turns the frame)
                        text: page.geometry ? I18n.t("切り抜き・回転：枠をドラッグして範囲を指定")
                              : page.maskProcess ? I18n.t("マスク：赤い部分に効果がかかります")
                              : page.viewerMode === "after" ? parent.afterText : parent.beforeText
                    }
                    Item { Layout.fillWidth: true }
                    Badge {
                        visible: page.viewerMode === "split"
                        text: parent.afterText
                    }
                }
                // the result of the crop, small, where it hides no handle of the frame
                Rectangle {
                    id: cropResult
                    visible: page.geometry && !page.compact && page.cropResultShown && Adjust.afterImage !== null  // (phones: in the settings)
                    readonly property point place: {
                        const W = parent.width, H = parent.height, m = 12
                        const spots = [[W - width - m, H - height - m], [m, H - height - m], [(W - width) / 2, H - height - m],
                                       [W - width - m, (H - height) / 2], [m, (H - height) / 2], [W - width - m, m + 24], [m, m + 24]]
                        const r = 14
                        for (const s of spots)
                            if (!overlays.cropHandles.some(p => p.x > s[0] - r && p.x < s[0] + width + r && p.y > s[1] - r && p.y < s[1] + height + r))
                                return Qt.point(s[0], s[1])
                        return Qt.point(spots[2][0], spots[2][1])
                    }
                    x: place.x
                    y: place.y
                    width: Math.min(330, parent.width * 0.45)
                    height: width * 0.79
                    radius: 8
                    color: Qt.rgba(Theme.window.r, Theme.window.g, Theme.window.b, 0.85)
                    border.color: Theme.separator
                    ColumnLayout {
                        anchors.fill: parent
                        anchors.margins: 8
                        spacing: 4
                        RowLayout {
                            Layout.fillWidth: true
                            Label {
                                text: I18n.t("仕上がり（回転・切り抜き後）")
                                font.pixelSize: 11
                                color: Theme.secondary
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                            }
                            IconButton {
                                iconName: "closeFill"
                                tint: Theme.secondary
                                implicitWidth: 22
                                implicitHeight: 20
                                onClicked: page.cropResultShown = false
                                tip: I18n.t("仕上がりを隠す")
                            }
                        }
                        AstroImageView {
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            fillColor: Theme.imageBackground
                            image: page.geometry ? Adjust.afterImage : null
                            enabled: false
                        }
                    }
                }
                // (hidden: a button in its place brings it back)
                Rectangle {
                    visible: page.geometry && !page.compact && !page.cropResultShown && Adjust.afterImage !== null
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    anchors.margins: 12
                    width: resultRow.implicitWidth + 24
                    height: 30
                    radius: height / 2
                    color: Qt.rgba(0, 0, 0, 0.7)
                    border.color: Qt.rgba(1, 1, 1, 0.45)
                    RowLayout {
                        id: resultRow
                        anchors.centerIn: parent
                        spacing: 6
                        Icon { name: "eye"; color: "white"; implicitWidth: 17; implicitHeight: 17 }
                        Label { text: I18n.t("仕上がりを表示"); color: "white"; font.pixelSize: 12 }
                    }
                    MouseArea { anchors.fill: parent; anchors.margins: -6; onClicked: page.cropResultShown = true }
                }
                // phones: what is being computed and what it says, over the image (lines that come and go below it
                // changed its size: the picture grew and shrank by itself)
                ColumnLayout {
                    visible: page.compact && Adjust.hasImage
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    anchors.margins: 8
                    anchors.leftMargin: overlaySwitch.visible ? overlaySwitch.width + 16 : 8
                    spacing: 4
                    Badge {
                        visible: !page.sideBySide && Adjust.busy && Adjust.working !== ""
                        text: Adjust.working
                        Layout.alignment: Qt.AlignRight
                        Layout.maximumWidth: parent.width
                    }
                    Badge {
                        visible: Adjust.message !== ""
                        text: Adjust.message
                        wrapMode: Text.WordWrap
                        maximumLineCount: 3
                        Layout.alignment: Qt.AlignRight
                        Layout.maximumWidth: parent.width
                    }
                }
                // phones: what is drawn over the image, on / off (the switches of the bar above are off its side)
                Rectangle {
                    id: overlaySwitch
                    readonly property bool forMask: !page.geometry && !page.repair && Adjust.maskImage !== null
                    readonly property bool on: page.repair ? Adjust.showRepairStrokes : Adjust.showMask
                    visible: page.compact && Adjust.hasImage && (page.repair || forMask)
                    anchors.left: parent.left
                    anchors.bottom: parent.bottom
                    anchors.margins: 8
                    width: overlayRow.implicitWidth + 20
                    height: 36
                    radius: 18
                    color: Qt.rgba(0, 0, 0, 0.6)
                    border.color: Qt.rgba(1, 1, 1, 0.3)
                    RowLayout {
                        id: overlayRow
                        anchors.centerIn: parent
                        spacing: 6
                        Icon { name: overlaySwitch.on ? "eye" : "eyeSlash"; color: "white"; implicitWidth: 17; implicitHeight: 17 }
                        Label {
                            text: page.repair ? I18n.t("なぞった跡") : I18n.t("マスク表示")
                            color: "white"
                            font.pixelSize: 12
                        }
                    }
                    MouseArea {
                        anchors.fill: parent
                        onClicked: {
                            if (page.repair) Adjust.showRepairStrokes = !Adjust.showRepairStrokes
                            else Adjust.showMask = !Adjust.showMask
                        }
                    }
                }
                ColumnLayout {
                    anchors.centerIn: parent
                    width: Math.min(parent.width - 40, 560)
                    visible: !Adjust.hasImage
                    spacing: 12
                    Icon { visible: !page.upright; name: "wand"; color: Theme.secondary; implicitWidth: 44; implicitHeight: 44; Layout.alignment: Qt.AlignHCenter }
                    Label {
                        text: I18n.t("「開く」から画像（FITS・TIFF・RAW）や AstroStudio ファイルを選ぶか、メインウインドウのプレビュー中の画像を開いてください")
                        color: Theme.secondary
                        wrapMode: Text.WordWrap
                        horizontalAlignment: Text.AlignHCenter
                        Layout.fillWidth: true
                    }
                    GridLayout {
                        columns: page.compact ? 1 : 3
                        Layout.alignment: Qt.AlignHCenter
                        Button { Layout.fillWidth: true; highlighted: true; text: I18n.t("ファイルを開く…"); onClicked: openDialog.open() }
                        Button {
                            Layout.fillWidth: true
                            visible: !page.compact || enabled
                            text: I18n.t("プレビュー中の画像を開く")
                            enabled: Studio.previewImage !== null
                            onClicked: Adjust.openImage(Studio.previewImage, Studio.previewTitle)
                        }
                        Button { Layout.fillWidth: true; text: I18n.t("複数ファイルの合成…"); onClicked: compositeDialog.open() }
                    }
                }
                DropArea {
                    anchors.fill: parent
                    keys: ["text/uri-list"]
                    onDropped: function(d) {
                        if (d.hasUrls && d.urls.length > 0) Adjust.openFile(d.urls[0])
                        d.acceptProposedAction()
                    }
                }
            }
            Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.separator }

            CropDial {  // turning with the finger below the picture, not on it
                visible: page.compact && page.geometry
                Layout.fillWidth: true
                Layout.leftMargin: 6
                Layout.rightMargin: 6
                Layout.preferredHeight: 58
                Layout.fillHeight: false
            }
            RowLayout {
                visible: page.compact && Adjust.hasImage && !page.geometry
                Layout.fillWidth: true
                Layout.leftMargin: 10
                Layout.rightMargin: 6
                spacing: 2
                ZoomBar { viewer: viewer; small: true; Layout.fillWidth: true }
                IconButton {
                    iconName: "histogram"
                    tint: phoneHistogram.folded ? Theme.text : Theme.accent
                    onClicked: phoneHistogram.folded = !phoneHistogram.folded
                    tip: I18n.t("ヒストグラムを表示")
                }
                IconButton {
                    iconName: "eye"
                    tint: Theme.text
                    onClicked: viewMenu.popup()
                    tip: I18n.t("表示")
                    Menu {
                        id: viewMenu
                        MenuItem { text: I18n.t("表示：自動"); checkable: true; checked: Adjust.display !== "stretch" && Adjust.display !== "asIs"; onTriggered: Adjust.display = "automatic" }
                        MenuItem { text: I18n.t("表示：引き伸ばす"); checkable: true; checked: Adjust.display === "stretch"; onTriggered: Adjust.display = "stretch" }
                        MenuItem { text: I18n.t("表示：そのまま"); checkable: true; checked: Adjust.display === "asIs"; onTriggered: Adjust.display = "asIs" }
                        MenuSeparator {}
                        MenuItem { text: I18n.t("撮影時の色"); checkable: true; checked: Adjust.cameraColors; onTriggered: Adjust.cameraColors = !Adjust.cameraColors }
                    }
                }
            }
            Histogram {  // phones: below the image, shown / hidden with its title
                id: phoneHistogram
                visible: page.compact && Adjust.hasImage && !folded && !page.geometry
                foldable: true
                folded: true
                plotHeight: 56
                Layout.fillWidth: true
                Layout.leftMargin: 10
                Layout.rightMargin: 6
                bins: page.compact ? Adjust.histogram : []
                title: Adjust.activeId !== "" ? I18n.t("（%@ の結果）", [Adjust.activeTitle]) : ""
            }
            // the status: the image, the display, then two lines of messages (always the same height)
            ColumnLayout {
                Layout.fillWidth: true
                Layout.leftMargin: 10
                Layout.rightMargin: 10
                Layout.topMargin: page.compact ? 1 : 5
                Layout.bottomMargin: page.compact ? 1 : 5
                spacing: page.compact ? 0 : 2
                RowLayout {
                    Layout.fillWidth: true
                    Label {
                        text: page.compact && Adjust.busy && Adjust.statusText !== "" ? Adjust.statusText
                              : Adjust.hoverText !== "" ? Adjust.hoverText : Adjust.imageInfo
                        font.family: Adjust.hoverText !== "" ? "monospace" : ""
                        color: Theme.secondary
                        font.pixelSize: 11
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                    }
                    Label {
                        visible: Adjust.documentPath !== ""
                        text: Adjust.documentPath.split(/[\\/]/).pop()
                        color: Theme.secondary
                        font.pixelSize: 11
                    }
                    Label {
                        text: Adjust.hasImage ? Adjust.displayNote : ""
                        color: Theme.secondary
                        font.pixelSize: 11
                        elide: Text.ElideRight
                        Layout.maximumWidth: 260
                    }
                }
                Item {
                    Layout.fillWidth: true
                    visible: !page.compact  // (phones: over the image)
                    implicitHeight: 30
                    ColumnLayout {
                        anchors.fill: parent
                        spacing: 1
                        Label {
                            visible: Adjust.statusText !== ""
                            text: Adjust.statusText
                            font.pixelSize: 11
                            elide: Text.ElideRight
                            Layout.fillWidth: true
                        }
                        Label {
                            visible: Adjust.message !== ""
                            text: Adjust.message
                            color: Theme.warning
                            font.pixelSize: 11
                            elide: Text.ElideRight
                            maximumLineCount: Adjust.statusText === "" ? 2 : 1
                            wrapMode: Text.WordWrap
                            Layout.fillWidth: true
                            ToolTip.visible: messageHover.hovered
                            ToolTip.text: Adjust.message
                            HoverHandler { id: messageHover }
                        }
                        Item { Layout.fillHeight: true }
                    }
                }
            }
            Rectangle {  // phones upright: the edge of the image, dragged
                visible: page.upright
                Layout.fillWidth: true
                implicitHeight: 14
                color: Theme.window
                Rectangle { anchors.centerIn: parent; width: 36; height: 4; radius: 2; color: Theme.fill(0.3) }
                Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: Theme.separator }
                MouseArea {
                    anchors.fill: parent
                    anchors.topMargin: -6
                    anchors.bottomMargin: -8
                    preventStealing: true
                    property real startY
                    property real startShare
                    onPressed: function(m) { startY = mapToItem(page, m.x, m.y).y; startShare = page.share }
                    onPositionChanged: function(m) {
                        page.share = Math.max(0.3, Math.min(0.8, startShare + (mapToItem(page, m.x, m.y).y - startY) / page.height))
                    }
                }
            }
        }

        // ---------------------------------------------------------------- the right column
        Rectangle {  // drag to change the width of the right column
            visible: !page.compact
            Layout.row: 0
            Layout.column: 5
            Layout.fillHeight: true
            implicitWidth: 1
            color: Theme.separator
            MouseArea {
                anchors.fill: parent
                anchors.leftMargin: -4
                anchors.rightMargin: -4
                cursorShape: Qt.SplitHCursor
                property real startX
                property real startWidth
                onPressed: function(m) { startX = mapToItem(page, m.x, 0).x; startWidth = page.rightWidth }
                onPositionChanged: function(m) {
                    const x = mapToItem(page, m.x, 0).x
                    page.rightWidth = Math.max(260, Math.min(560, startWidth - (x - startX)))
                }
            }
        }
        // (phones: in the place of the panel when none is open)
        ColumnLayout {
            visible: !page.compact || !page.panelOpen
            Layout.row: page.upright ? 1 : 0
            Layout.column: page.compact ? 2 : 6
            Layout.fillHeight: true
            Layout.fillWidth: page.upright
            Layout.preferredWidth: page.compact ? (page.upright ? 300 : 320) : page.rightWidth
            Layout.maximumWidth: page.upright ? Number.POSITIVE_INFINITY : (page.compact ? 320 : page.rightWidth)
            spacing: 0
            Histogram {
                visible: !page.compact
                Layout.fillWidth: true
                Layout.margins: 10
                bins: Adjust.histogram
                title: Adjust.activeId !== "" ? I18n.t("（%@ の結果）", [Adjust.activeTitle]) : ""
            }
            Rectangle { visible: !page.compact; Layout.fillWidth: true; implicitHeight: 1; color: Theme.separator }
            HistoryPanel {
                compact: page.compact
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.margins: 10
                onSaveSetRequested: saveSetDialog.open()
                onDeleteAllRequested: deleteAllDialog.open()
            }
        }
    }

    component Badge: Label {
        font.pixelSize: page.compact ? 11 : 10
        font.bold: true
        color: "white"
        leftPadding: 6
        rightPadding: 6
        topPadding: 2
        bottomPadding: 2
        background: Rectangle { radius: height / 2; color: Qt.rgba(0, 0, 0, 0.55) }
    }

    Shortcut {
        sequences: [StandardKey.Delete, "Backspace"]
        enabled: page.visible && Adjust.selection !== "" && Adjust.activeId === ""
        onActivated: Adjust.remove(Adjust.selection)
    }
    Shortcut {
        sequence: "Return"
        enabled: page.visible && Adjust.activeId !== ""
        onActivated: Adjust.apply()
    }
    Shortcut {
        sequence: "Escape"
        enabled: page.visible && Adjust.activeId !== ""
        onActivated: Adjust.cancel()
    }

    function save(saveAs) {
        if (!saveAs && Adjust.canSaveInPlace) Adjust.saveDocument("")
        else if (Files.saveDialogs) saveDocDialog.open()
        else Adjust.saveDocument(Files.newOutput(Adjust.suggestedName("astrostudio")))  // (iPhone / iPad: then "ファイルに保存")
    }

    OpenDialog {
        id: openDialog
        title: I18n.t("ファイルを開く…")
        nameFilters: {
            if (!Files.nameFilters) return []  // (phones: the pickers know few of the formats)
            const exts = Catalog.extensions.concat(["astrostudio"])
            return [I18n.t("画像・AstroStudio ファイル") + " (" + exts.map(e => "*." + e).concat(exts.map(e => "*." + e.toUpperCase())).join(" ") + ")",
                    I18n.t("すべてのファイル") + " (*)"]
        }
        onAccepted: Adjust.openFile(selectedFile)
    }
    FileDialog {
        id: saveDocDialog
        title: I18n.t("別名で保存（AstroStudio 形式）…")
        fileMode: FileDialog.SaveFile
        defaultSuffix: "astrostudio"
        currentFile: Adjust.suggestedName("astrostudio")
        nameFilters: [I18n.t("AstroStudio ファイル") + " (*.astrostudio)"]
        onAccepted: Adjust.saveDocument(selectedFile)
    }

    // export: the format, then the file
    Dialog {
        id: exportDialog
        anchors.centerIn: parent
        modal: true
        title: I18n.t("書き出し")
        standardButtons: Dialog.Ok | Dialog.Cancel
        // (as on Mac and iPhone: format, bits, quality, values, size)
        readonly property var formats: [
            { id: "jpg", t: "JPEG", ext: "jpg", depths: [8], depth: 8 },
            { id: "png", t: "PNG", ext: "png", depths: [8, 16], depth: 16 },
            { id: "tiff", t: "TIFF", ext: "tif", depths: [8, 16, 32], depth: 16 },
            { id: "bmp", t: "BMP", ext: "bmp", depths: [8], depth: 8 },
            { id: "fits", t: "FITS", ext: "fits", depths: [8, 16, 32, -32, -64], depth: -32 }
        ]
        property int chosen: 0
        property int depth: 8
        property real quality: 90
        readonly property var format: formats[chosen]
        readonly property bool keepsValues: format.id === "tiff" || format.id === "fits"
        function depthName(d) {
            if (format.id === "fits") return d < 0 ? I18n.t("%@ bit 浮動小数点", [-d]) : I18n.t("%@ bit 整数", [d])
            return format.id === "tiff" && d === 32 ? I18n.t("%@ bit 浮動小数点", [d]) : d + " bit"
        }
        function write(url) {
            Adjust.exportImage(url, format.id, depth, valuesBox.currentIndex === 0, Math.round(quality),
                               smaller.checked ? Math.max(16, parseInt(sideField.text) || 2048) : 0)
        }
        width: Math.min(parent ? parent.width - 24 : 440, 440)
        ColumnLayout {
            width: parent.width
            spacing: 10
            Segmented {
                Layout.fillWidth: true
                model: exportDialog.formats.map((f, i) => ({ value: i, text: f.t }))
                current: exportDialog.chosen
                onActivated: function(v) { exportDialog.chosen = v; exportDialog.depth = exportDialog.formats[v].depth }
            }
            RowLayout {
                Label { text: I18n.t("ビット深度"); Layout.fillWidth: true }
                ComboBox {
                    implicitWidth: 190
                    enabled: count > 1
                    model: exportDialog.format.depths.map(d => ({ value: d, text: exportDialog.depthName(d) }))
                    textRole: "text"
                    valueRole: "value"
                    currentIndex: exportDialog.format.depths.indexOf(exportDialog.depth)
                    onActivated: exportDialog.depth = currentValue
                }
            }
            LabeledSlider {
                visible: exportDialog.format.id === "jpg"
                label: I18n.t("画質")
                suffix: ""
                from: 40
                to: 100
                value: exportDialog.quality
                onMoved: function(v) { exportDialog.quality = v }
            }
            ComboBox {
                id: valuesBox
                visible: exportDialog.keepsValues
                Layout.fillWidth: true
                model: [I18n.t("表示どおり（リニア画像は自動で引き伸ばす）"), I18n.t("値のまま（リニアのデータ・後処理用）")]
            }
            Label {
                visible: !exportDialog.keepsValues
                text: I18n.t("画面の表示どおり（sRGB）で書き出します")
                color: Theme.secondary
                font.pixelSize: 11
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
            RowLayout {
                CheckBox { id: smaller; text: I18n.t("縮小する"); Layout.fillWidth: true }
                Label { visible: smaller.checked; text: I18n.t("長辺") }
                TextField {
                    id: sideField
                    visible: smaller.checked
                    text: "2048"
                    implicitWidth: 80
                    horizontalAlignment: Text.AlignRight
                    inputMethodHints: Qt.ImhDigitsOnly
                    validator: IntValidator { bottom: 16; top: 60000 }
                }
                Label { visible: smaller.checked; text: "px" }
            }
        }
        onAccepted: {
            if (Files.saveDialogs) saveDialog.open()
            else write(Files.newOutput(Adjust.suggestedName(format.ext)))  // (iPhone / iPad: saved in the app's folder, then "ファイルに保存")
        }
    }
    FileDialog {
        id: saveDialog
        title: I18n.t("書き出し")
        fileMode: FileDialog.SaveFile
        readonly property var format: exportDialog.format
        defaultSuffix: format.ext
        currentFile: Adjust.suggestedName(format.ext)
        nameFilters: [format.t + " (*." + format.ext + ")"]
        onAccepted: exportDialog.write(selectedFile)
    }

    // ライブラリに保存
    Dialog {
        id: saveSetDialog
        anchors.centerIn: parent
        modal: true
        title: I18n.t("ライブラリに保存")
        standardButtons: Dialog.Save | Dialog.Cancel
        onOpened: { setName.text = ""; setNote.text = ""; setName.forceActiveFocus() }
        ColumnLayout {
            spacing: 8
            Label {
                text: I18n.t("調整に使った処理（マスクを含む）に名前をつけて保存します。保存したセットはどの画像にも適用できます。")
                wrapMode: Text.WordWrap
                color: Theme.secondary
                Layout.preferredWidth: 380
            }
            TextField { id: setName; placeholderText: I18n.t("名前"); Layout.fillWidth: true }
            TextField { id: setNote; placeholderText: I18n.t("メモ（任意）"); Layout.fillWidth: true }
            CheckBox {
                id: onlySelected
                text: I18n.t("選択した処理だけを保存する")
                enabled: Adjust.selection !== ""
                checked: false
            }
        }
        onAccepted: Adjust.saveToLibrary(setName.text, setNote.text, onlySelected.checked)
    }

    Dialog {
        id: deleteAllDialog
        anchors.centerIn: parent
        modal: true
        title: I18n.t("すべて削除")
        standardButtons: Dialog.Yes | Dialog.Cancel
        Label { text: I18n.t("履歴の処理をすべて削除して、開いたときの画像に戻しますか？") }
        onAccepted: Adjust.removeAll()
    }

    CompositeDialog { id: compositeDialog; anchors.centerIn: parent }
    ChannelDialog { id: channelDialog; anchors.centerIn: parent }
}
