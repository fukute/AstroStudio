// The preview of the time-lapse (TLPreview of the macOS app): the chosen photo through the recipe (before /
// after / compared; the framing of the video as a frame on the whole photo), or the small video preview
// played as a video (before / after / split / side by side)
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore

Item {
    id: root
    property bool video: false
    readonly property bool compact: ApplicationWindow.window !== null && ApplicationWindow.window.compact === true
    property bool showHistogram: !compact
    readonly property bool whole: Timelapse.framing || Timelapse.groundEditing
    property string videoCompare: "split"   // after / before / split / side
    property real videoSplit: 0.5
    readonly property var shown: Timelapse.shownFrame
    readonly property int gen: Timelapse.playerGeneration

    function source(photo, before) { return "image://tlvideo/" + photo + "/" + (before ? "b" : "a") + "/" + root.gen + "-" + Timelapse.playerCount }
    function clock(s) {
        const m = Math.floor(s / 60)
        const r = s - m * 60
        return m + ":" + (r < 10 ? "0" : "") + r.toFixed(2)
    }

    component Badge: Label {
        property color c: "black"
        font.pixelSize: 10
        font.bold: true
        color: "white"
        leftPadding: 5
        rightPadding: 5
        topPadding: 2
        bottomPadding: 2
        background: Rectangle { radius: 4; color: Qt.rgba(parent.c.r, parent.c.g, parent.c.b, 0.85) }
    }

    // one picture of the video: the photo, cross-faded into the next one
    component Frame: Item {
        property bool before: false
        Image {
            id: imgA
            anchors.fill: parent
            fillMode: Image.PreserveAspectFit
            cache: false
            source: root.shown.hasA ? root.source(root.shown.a, parent.before) : ""
        }
        Image {
            anchors.fill: parent
            fillMode: Image.PreserveAspectFit
            cache: false
            visible: root.shown.hasB === true
            opacity: root.shown.t || 0
            source: root.shown.hasB ? root.source(root.shown.b, parent.before) : ""
        }
        Label {
            anchors.centerIn: parent
            visible: !root.shown.hasA && Timelapse.playerCount > 0
            text: I18n.t("このフレームはプレビューにありません（作り直してください）")
            color: "#a0a0a5"
            font.pixelSize: 11
        }
        readonly property rect fit: Qt.rect((width - imgA.paintedWidth) / 2, (height - imgA.paintedHeight) / 2,
                                            imgA.paintedWidth, imgA.paintedHeight)
    }
    component Tag: Label {
        font.pixelSize: 11
        font.bold: true
        color: "white"
        leftPadding: 6
        rightPadding: 6
        topPadding: 2
        bottomPadding: 2
        background: Rectangle { radius: 4; color: Qt.rgba(0, 0, 0, 0.55) }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // ================================================================ the photo
        Item {
            visible: !root.video
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            Rectangle { anchors.fill: parent; color: Qt.rgba(0, 0, 0, 0.9) }
            AstroImageView {
                id: viewer
                anchors.fill: parent
                fillColor: Qt.rgba(0, 0, 0, 0.9)
                fitMargin: Timelapse.framing ? (Files.mobile ? 16 : 24) : 0  // (the handles at the edges)
                readonly property string mode: Timelapse.framing || Timelapse.groundEditing ? "after" : Timelapse.compare
                image: mode === "before" && Timelapse.beforeImage ? Timelapse.beforeImage : Timelapse.afterImage
                compareImage: mode === "split" ? Timelapse.beforeImage : null
                split: mode === "split" && Timelapse.beforeImage ? 0.5 : -1
            }
            ImageOverlays {
                anchors.fill: parent
                viewer: viewer
                target: Timelapse
                crop: Timelapse.framing
                maskShape: false
            }
            TLGroundOverlay {
                anchors.fill: parent
                viewer: viewer
                visible: Timelapse.groundEditing
                enabled: Timelapse.groundEditing
            }
            Label {
                visible: Timelapse.groundEditing
                x: 8
                y: 8
                width: Math.min(parent.width - 60, 440)
                wrapMode: Text.WordWrap
                padding: 6
                color: "white"
                font.pixelSize: 11
                text: I18n.t("稜線をクリックして点を置き、ドラッグで動かします。Alt + クリックで点を消します。オレンジの部分（地上）は、スターエンハンスとカブリ補正が処理しません")
                background: Rectangle { color: Qt.rgba(0, 0, 0, 0.6); radius: 6 }
            }
            Label {
                anchors.centerIn: parent
                visible: Timelapse.afterImage === null && Timelapse.previewMessage !== ""
                text: Timelapse.previewMessage
                color: "#a0a0a5"
                wrapMode: Text.WordWrap
                width: Math.min(parent.width - 40, 500)
                horizontalAlignment: Text.AlignHCenter
            }
            // the corrections of this photo
            ColumnLayout {
                visible: !Timelapse.framing && !Timelapse.groundEditing
                x: 8
                y: 8
                spacing: 3
                id: corrBox
                readonly property var c: Timelapse.correction
                RowLayout {
                    spacing: 4
                    Badge { visible: Math.abs(corrBox.c.hg) >= 0.005; c: "#ff9500"; text: "HG " + (corrBox.c.hg >= 0 ? "+" : "") + Number(corrBox.c.hg).toFixed(2) }
                    Badge { visible: Math.abs(corrBox.c.transition) >= 0.005; c: "#af52de"; text: I18n.t("移行") + " " + (corrBox.c.transition >= 0 ? "+" : "") + Number(corrBox.c.transition).toFixed(2) }
                    Badge { visible: Math.abs(corrBox.c.deflicker) >= 0.005; c: "#0a84ff"; text: I18n.t("デフリッカー") + " " + (corrBox.c.deflicker >= 0 ? "+" : "") + Number(corrBox.c.deflicker).toFixed(2) }
                    Badge { visible: corrBox.c.areas > 0; c: "#0a84ff"; text: I18n.t("区画 %@×%@", [corrBox.c.areas, corrBox.c.areas]) }
                    Badge {
                        visible: Math.abs(corrBox.c.hg) < 0.005 && Math.abs(corrBox.c.transition) < 0.005
                                 && Math.abs(corrBox.c.deflicker) < 0.005 && corrBox.c.areas === 0
                        text: I18n.t("明るさの補正なし")
                        font.bold: false
                    }
                }
                Badge {
                    visible: Timelapse.transitionDirty || Timelapse.deflickerDirty
                    c: "#ff9500"
                    text: "⚠ " + I18n.t("未適用の変更があります（「明るさ」の適用ボタンで反映）")
                    color: "black"
                }
            }
            Label {  // phones: which photo
                visible: root.compact && !root.whole
                anchors.left: parent.left
                anchors.bottom: parent.bottom
                anchors.margins: 6
                width: Math.min(implicitWidth, parent.width - 12)
                text: Timelapse.selectionText
                color: "white"
                font.pixelSize: 10
                elide: Text.ElideMiddle
                padding: 3
                background: Rectangle { radius: 4; color: Qt.rgba(0, 0, 0, 0.45) }
            }
            BusyIndicator {
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: 8
                implicitWidth: 22
                implicitHeight: 22
                running: Timelapse.previewBusy
                opacity: running ? 1 : 0
            }
        }
        ScrollRow {
            visible: !root.video && !root.compact
            Layout.fillWidth: true
            margin: 8
            Layout.topMargin: 3
            Layout.bottomMargin: 3
            spacing: 8
            IconButton {
                iconName: "crop"
                text: I18n.t("動画にする範囲")
                tint: Theme.accent
                on: Timelapse.framing
                onClicked: Timelapse.framing = !Timelapse.framing
                tip: I18n.t("写真全体を表示して、動画にする範囲（切り抜き・傾き）を枠で指定します")
            }
            IconButton { visible: Timelapse.framing; iconName: "chevronLeft"; text: "90°"; tint: Theme.text; onClicked: Timelapse.cropRotate90(false); tip: I18n.t("左に 90° 回転") }
            IconButton { visible: Timelapse.framing; iconName: "chevronRight"; text: "90°"; tint: Theme.text; onClicked: Timelapse.cropRotate90(true); tip: I18n.t("右に 90° 回転") }
            Button { visible: Timelapse.framing; text: I18n.t("リセット"); flat: true; onClicked: Timelapse.resetCrop() }
            IconButton {
                iconName: "mountain"
                text: Timelapse.ground.length >= 2 ? I18n.t("地上マスク ✓") : I18n.t("地上マスク")
                tint: Theme.accent
                on: Timelapse.groundEditing
                onClicked: Timelapse.groundEditing = !Timelapse.groundEditing
                tip: I18n.t("写真全体を表示して、山の稜線をなぞって地上の範囲を指定します。スターエンハンスとカブリ補正は地上を処理せず、光跡も地上には付けません")
            }
            Button {
                visible: Timelapse.groundEditing && Timelapse.ground.length > 0
                text: I18n.t("消す")
                flat: true
                onClicked: Timelapse.clearGround()
                ToolTip.visible: hovered
                ToolTip.text: I18n.t("地上マスクを消す")
            }
            Label {
                text: Timelapse.selectionText
                color: Theme.secondary
                font.pixelSize: 11
                elide: Text.ElideMiddle
                horizontalAlignment: Text.AlignRight
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                Layout.preferredWidth: 10
            }
            // (framing: the rotation needs the room; the wheel still zooms)
            IconButton { visible: !Timelapse.framing; iconName: "zoomOut"; tint: Theme.text; onClicked: viewer.zoomBy(1 / 1.5) }
            Label {
                visible: !Timelapse.framing
                text: Math.round(viewer.zoom * 100) + "%"
                color: Theme.secondary
                Layout.preferredWidth: 40
                horizontalAlignment: Text.AlignHCenter
            }
            IconButton { visible: !Timelapse.framing; iconName: "zoomIn"; tint: Theme.text; onClicked: viewer.zoomBy(1.5) }
            IconButton { iconName: "fit"; tint: Theme.text; on: viewer.fitting; onClicked: viewer.fit() }
        }
        Histogram {
            visible: !root.video && root.showHistogram
            Layout.fillWidth: true
            Layout.leftMargin: 8
            Layout.rightMargin: 8
            plotHeight: root.compact ? 48 : 64
            header: false
            options: false
            bins: Timelapse.compare === "before" && !Timelapse.framing && !Timelapse.groundEditing ? Timelapse.beforeHistogram : Timelapse.afterHistogram
            title: Timelapse.compare === "before" && !Timelapse.framing && !Timelapse.groundEditing ? I18n.t("（調整前）") : I18n.t("（調整後）")
        }

        // ================================================================ the video preview
        Item {
            id: screen
            visible: root.video
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            Rectangle { anchors.fill: parent; color: "black" }
            ColumnLayout {
                anchors.centerIn: parent
                width: Math.min(parent.width - 60, 460)
                visible: Timelapse.playerCount === 0
                spacing: 10
                Icon { name: "film"; color: "#8e8e93"; implicitWidth: 40; implicitHeight: 40; Layout.alignment: Qt.AlignHCenter }
                Label {
                    text: I18n.t("小さいサイズで全フレームを作り、動画として再生します。調整前（現像だけ）と調整後を比べられます")
                    color: "#a0a0a5"
                    wrapMode: Text.WordWrap
                    horizontalAlignment: Text.AlignHCenter
                    Layout.fillWidth: true
                }
                Button {
                    visible: !Timelapse.previewBuilding
                    text: I18n.t("動画プレビューを作る")
                    enabled: !Timelapse.busy
                    Layout.alignment: Qt.AlignHCenter
                    onClicked: Timelapse.buildVideoPreview()
                }
            }
            Item {
                anchors.fill: parent
                visible: Timelapse.playerCount > 0
                Frame {
                    anchors.fill: parent
                    visible: root.videoCompare === "after" || root.videoCompare === "before"
                    before: root.videoCompare === "before"
                    Tag { visible: root.videoCompare === "before"; x: 8; y: 8; text: I18n.t("調整前") }
                }
                Row {
                    anchors.fill: parent
                    visible: root.videoCompare === "side"
                    spacing: 4
                    Frame { width: (parent.width - 4) / 2; height: parent.height; before: true; Tag { x: 6; y: 6; text: I18n.t("調整前") } }
                    Frame { width: (parent.width - 4) / 2; height: parent.height; Tag { x: 6; y: 6; text: I18n.t("調整後") } }
                }
                Item {
                    id: splitView
                    anchors.fill: parent
                    visible: root.videoCompare === "split"
                    Frame { id: splitBefore; anchors.fill: parent; before: true }
                    readonly property real lineX: splitBefore.fit.x + splitBefore.fit.width * root.videoSplit
                    Item {
                        x: splitView.lineX
                        width: parent.width - x
                        height: parent.height
                        clip: true
                        Frame { x: -parent.x; width: splitView.width; height: splitView.height }
                    }
                    Rectangle { x: splitView.lineX - 1; y: splitBefore.fit.y; width: 2; height: splitBefore.fit.height; color: "white" }
                    Tag { x: Math.max(splitBefore.fit.x + 6, splitView.lineX - width - 8); y: splitBefore.fit.y + 8; text: I18n.t("調整前") }
                    Tag { x: Math.min(splitBefore.fit.x + splitBefore.fit.width - width - 6, splitView.lineX + 8); y: splitBefore.fit.y + 8; text: I18n.t("調整後") }
                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.SplitHCursor
                        function place(mx) { root.videoSplit = Math.min(1, Math.max(0, (mx - splitBefore.fit.x) / Math.max(1, splitBefore.fit.width))) }
                        onPressed: function(m) { place(m.x) }
                        onPositionChanged: function(m) { if (pressed) place(m.x) }
                    }
                }
            }
            Rectangle {
                visible: Timelapse.previewBuilding
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.bottom: parent.bottom
                anchors.bottomMargin: 12
                width: buildRow.implicitWidth + 20
                height: buildRow.implicitHeight + 14
                radius: 8
                color: Qt.rgba(Theme.window.r, Theme.window.g, Theme.window.b, 0.85)
                RowLayout {
                    id: buildRow
                    anchors.centerIn: parent
                    ProgressBar { value: Timelapse.progress; Layout.preferredWidth: 220 }
                    Label { text: I18n.t("%@ 枚", [Timelapse.playerCount]); font.pixelSize: 11 }
                    Button { text: I18n.t("中止"); onClicked: Timelapse.cancelVideoPreview() }
                }
            }
        }
        ColumnLayout {
            visible: root.video
            Layout.fillWidth: true
            Layout.leftMargin: 8
            Layout.rightMargin: 8
            Layout.topMargin: 4
            Layout.bottomMargin: 4
            spacing: 4
            RowLayout {
                Layout.fillWidth: true
                enabled: Timelapse.playerCount > 0
                spacing: 6
                IconButton { iconName: "chevronLeft"; tint: Theme.text; iconSize: 13; onClicked: Timelapse.step(-1) }
                Button {
                    text: Timelapse.playing ? "❚❚" : "▶"
                    flat: true
                    implicitWidth: 36
                    onClicked: Timelapse.togglePlay()
                }
                IconButton { iconName: "chevronRight"; tint: Theme.text; iconSize: 13; onClicked: Timelapse.step(1) }
                Slider {
                    Layout.fillWidth: true
                    from: 0
                    to: Math.max(1, (root.shown.frames || 1) - 1)
                    stepSize: 1
                    value: Timelapse.position
                    onMoved: { if (Timelapse.playing) Timelapse.togglePlay(); Timelapse.position = Math.round(value) }
                }
                Label {
                    text: root.clock(Timelapse.position / Math.max(1, root.shown.fps || 30)) + " / " + root.clock(Timelapse.video.seconds || 0)
                    font.pixelSize: 11
                    font.family: "monospace"
                }
                CheckBox { visible: !root.compact; text: I18n.t("繰り返し"); checked: Timelapse.loop; onToggled: Timelapse.loop = checked; font.pixelSize: 11 }
            }
            RowLayout {
                visible: !root.compact || Timelapse.playerCount === 0 || Timelapse.playerStale
                Layout.fillWidth: true
                spacing: 8
                Label {
                    visible: Timelapse.playerCount > 0 || Timelapse.playerStale
                    text: Timelapse.playerStale && !Timelapse.previewBuilding ? "⟳ " + I18n.t("設定・適用した補正が変わりました。作り直すと反映されます")
                                                                               : I18n.t("適用済みの補正で作ったプレビューです")
                    color: Timelapse.playerStale ? Theme.warning : Theme.secondary
                    font.pixelSize: 11
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                }
                Item { Layout.fillWidth: true; visible: Timelapse.playerCount === 0 && !Timelapse.playerStale }
                Label { text: I18n.t("大きさ"); font.pixelSize: 11 }
                ComboBox {
                    model: [480, 640, 960, 1280]
                    currentIndex: Math.max(0, model.indexOf(Timelapse.maxSide))
                    enabled: !Timelapse.previewBuilding
                    onActivated: function(i) { Timelapse.maxSide = model[i] }
                    implicitWidth: 90
                }
                Button {
                    visible: Timelapse.playerCount > 0 && !Timelapse.previewBuilding
                    text: I18n.t("作り直す")
                    enabled: !Timelapse.busy
                    onClicked: Timelapse.buildVideoPreview()
                }
            }
        }
        Histogram {
            visible: root.video && root.showHistogram
            Layout.fillWidth: true
            Layout.leftMargin: 8
            Layout.rightMargin: 8
            plotHeight: root.compact ? 48 : 64
            header: false
            options: false
            bins: { Timelapse.playerCount; return Timelapse.videoHistogram(root.shown.a === undefined ? -1 : root.shown.a, root.videoCompare === "before") }
            title: root.videoCompare === "before" ? I18n.t("（調整前）") : I18n.t("（調整後）")
        }

        Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.separator }
        // phones: all in one row of icons
        ScrollRow {
            visible: root.compact
            Layout.fillWidth: true
            margin: 6
            Layout.topMargin: 2
            Layout.bottomMargin: 2
            spacing: 4
            Segmented {
                visible: !root.whole
                model: [{ value: false, icon: "photo" }, { value: true, icon: "film" }]
                current: root.video
                onActivated: function(v) { root.video = v }
            }
            Segmented {
                visible: !root.video && !root.whole
                model: [{ value: "after", icon: "afterFull" }, { value: "split", icon: "compareSplit" }, { value: "before", icon: "beforeFull" }]
                current: Timelapse.compare
                onActivated: function(v) { Timelapse.compare = v }
            }
            Segmented {
                visible: root.video
                model: [{ value: "after", icon: "afterFull" }, { value: "split", icon: "compareSplit" }, { value: "side", icon: "compareSide" },
                        { value: "before", icon: "beforeFull" }]
                current: root.videoCompare
                onActivated: function(v) { root.videoCompare = v }
            }
            IconButton {
                visible: !root.video && !Timelapse.groundEditing
                iconName: "crop"
                iconSize: 18
                tint: Theme.accent
                on: Timelapse.framing
                onClicked: Timelapse.framing = !Timelapse.framing
            }
            IconButton {
                visible: !root.video && !Timelapse.framing
                iconName: "mountain"
                iconSize: 18
                tint: Theme.accent
                on: Timelapse.groundEditing || Timelapse.ground.length >= 2
                onClicked: Timelapse.groundEditing = !Timelapse.groundEditing
            }
            IconButton { visible: Timelapse.framing; iconName: "chevronLeft"; text: "90°"; tint: Theme.text; onClicked: Timelapse.cropRotate90(false) }
            IconButton { visible: Timelapse.framing; iconName: "chevronRight"; text: "90°"; tint: Theme.text; onClicked: Timelapse.cropRotate90(true) }
            Button { visible: Timelapse.framing; text: I18n.t("リセット"); flat: true; onClicked: Timelapse.resetCrop() }
            Button { visible: Timelapse.groundEditing && Timelapse.ground.length > 0; text: I18n.t("消す"); flat: true; onClicked: Timelapse.clearGround() }
            Item { Layout.fillWidth: true }
            IconButton { visible: !root.video; iconName: "fit"; tint: Theme.text; on: viewer.fitting; onClicked: viewer.fit() }
            IconButton {
                visible: !root.whole
                iconName: "histogram"
                iconSize: 18
                tint: Theme.text
                on: root.showHistogram
                onClicked: root.showHistogram = !root.showHistogram
            }
            Button {
                visible: root.whole
                text: I18n.t("完了")
                highlighted: true
                onClicked: { Timelapse.framing = false; Timelapse.groundEditing = false }
            }
        }
        // photo / video, the comparison, the histogram
        ScrollRow {
            visible: !root.compact
            Layout.fillWidth: true
            margin: 8
            Layout.topMargin: 5
            Layout.bottomMargin: 5
            spacing: 8
            Segmented {
                model: [{ value: false, text: I18n.t("写真") }, { value: true, text: I18n.t("動画プレビュー") }]
                current: root.video
                onActivated: function(v) { root.video = v }
            }
            Segmented {
                visible: !root.video && !Timelapse.framing && !Timelapse.groundEditing
                model: [{ value: "after", text: I18n.t("調整後") }, { value: "split", text: I18n.t("左右で比較") },
                        { value: "before", text: I18n.t("調整前") }]
                current: Timelapse.compare
                onActivated: function(v) { Timelapse.compare = v }
            }
            Segmented {
                visible: root.video
                model: [{ value: "after", text: I18n.t("調整後") }, { value: "before", text: I18n.t("調整前") },
                        { value: "split", text: I18n.t("左右で比較") }, { value: "side", text: I18n.t("並べて表示") }]
                current: root.videoCompare
                onActivated: function(v) { root.videoCompare = v }
            }
            Item { Layout.fillWidth: true }
            IconButton {
                iconName: "histogram"
                tint: Theme.text
                on: root.showHistogram
                onClicked: root.showHistogram = !root.showHistogram
                tip: I18n.t("ヒストグラムを表示する")
            }
        }
    }
}
