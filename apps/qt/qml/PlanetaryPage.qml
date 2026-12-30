// Moon and planets, laid out like the macOS app (PlanetaryView): the settings on the left (video, grading,
// stacking, finishing, result), the frames or the result in the middle with the frame scrubber and the
// quality of every frame below, the status across the bottom.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import AstroCore

Item {
    id: page
    property string viewMode: "frame"     // frame / result
    property string resultShow: "compare"  // compare / after / before
    readonly property var wavelet: Catalog.component("planetary.wavelet")

    Connections {
        target: Planetary
        function onResultChanged() { if (Planetary.hasResult) page.viewMode = "result" }
        function onOpenedChanged() { page.viewMode = "frame" }
    }
    onViewModeChanged: Planetary.show = viewMode === "frame" ? "frame" : resultShow
    onResultShowChanged: if (viewMode === "result") Planetary.show = resultShow

    // the frames from the best to the worst
    readonly property var ranking: {
        const q = Planetary.quality
        let idx = []
        for (let i = 0; i < q.length; ++i) if (q[i] > 0) idx.push(i)
        idx.sort((a, b) => q[b] - q[a])
        return idx
    }
    function stepRank(d) {
        const r = ranking
        if (r.length === 0) return
        let k = r.indexOf(Planetary.frameIndex)
        k = k < 0 ? 0 : Math.max(0, Math.min(r.length - 1, k + d))
        Planetary.frameIndex = r[k]
    }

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

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        AdaptivePanes {
            Layout.fillWidth: true
            Layout.fillHeight: true
            id: panes
            leftTitle: I18n.t("設定")
            leftWidth: 330
            leftMinimum: 300
            leftMaximum: 440
            centerMinimum: 520

            // ---------------------------------------------------------------- the settings
            settingsPane: Rectangle {
                color: Theme.window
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

                        // 動画・画像
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 6
                            RowLayout {
                                Layout.fillWidth: true
                                Header { title: I18n.t("動画・画像"); icon: "film" }
                                Item { Layout.fillWidth: true }
                                Button { text: I18n.t("開く…"); enabled: !Planetary.running; onClicked: openDialog.open() }
                            }
                            Label {
                                visible: Planetary.opened
                                text: Planetary.description
                                wrapMode: Text.WordWrap
                                Layout.fillWidth: true
                            }
                            RowLayout {
                                visible: Planetary.opened && Planetary.mono
                                Label { text: I18n.t("カメラのモザイク"); Layout.fillWidth: true }
                                ComboBox {
                                    model: [I18n.t("なし（モノクロ）"), "RGGB", "BGGR", "GRBG", "GBRG"]
                                    currentIndex: Planetary.bayer
                                    enabled: !Planetary.running
                                    onActivated: function(i) { Planetary.bayer = i }
                                    ToolTip.visible: hovered
                                    ToolTip.delay: 600
                                    ToolTip.text: I18n.t("カラーカメラで「モノクロ（RAW）」として撮った動画は、ここでモザイクを指定するとカラーになります")
                                }
                            }
                            Note {
                                visible: !Planetary.opened
                                text: I18n.t("SER・無圧縮の AVI、または連写した画像（FITS・TIFF・RAW など、複数選択）")
                            }
                        }
                        Divider {}

                        // 評価
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 6
                            enabled: Planetary.opened
                            Header { title: I18n.t("評価"); icon: "histogram" }
                            RowLayout {
                                Label { text: I18n.t("写っているもの"); Layout.fillWidth: true }
                                ComboBox {
                                    model: [I18n.t("惑星"), I18n.t("月・太陽の表面")]
                                    currentIndex: Planetary.target === "planet" ? 0 : 1
                                    onActivated: function(i) { Planetary.target = i === 0 ? "planet" : "surface" }
                                }
                            }
                            RowLayout {
                                Layout.fillWidth: true
                                Button {
                                    text: Planetary.analyzed ? I18n.t("評価し直す") : I18n.t("評価")
                                    enabled: !Planetary.running
                                    highlighted: !Planetary.analyzed
                                    onClicked: Planetary.analyze()
                                }
                                Label {
                                    visible: Planetary.analyzed
                                    text: I18n.t("使えるフレーム %@ / %@ 枚", [page.ranking.length, Planetary.frameCount])
                                          + (Planetary.damaged > 0 ? I18n.t("（壊れた %@ 枚を除外）", [Planetary.damaged]) : "")
                                    color: Theme.secondary
                                    font.pixelSize: 11
                                    wrapMode: Text.WordWrap
                                    Layout.fillWidth: true
                                }
                            }
                        }
                        Divider {}

                        // 重ね合わせ
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 8
                            enabled: Planetary.analyzed
                            Header { title: I18n.t("重ね合わせ"); icon: "layers" }
                            ColumnLayout {
                                spacing: 2
                                Layout.fillWidth: true
                                Label {
                                    text: I18n.t("良いフレームの上位 %@%", [Math.round(Planetary.keepPercent)])
                                          + (Planetary.analyzed ? I18n.t("（%@ 枚）", [Planetary.keepCount]) : "")
                                }
                                Slider {
                                    Layout.fillWidth: true
                                    from: 1
                                    to: 100
                                    stepSize: 1
                                    value: Planetary.keepPercent
                                    onMoved: Planetary.keepPercent = value
                                }
                            }
                            RowLayout {
                                Label { text: I18n.t("合わせる点の大きさ"); Layout.fillWidth: true }
                                ComboBox {
                                    readonly property var sizes: [0, 24, 32, 48, 64, 96, 128, 192]
                                    model: sizes.map(v => v === 0 ? I18n.t("使わない（全体だけ）") : v + " px")
                                    currentIndex: Math.max(0, sizes.indexOf(Planetary.apSize))
                                    onActivated: function(i) { Planetary.apSize = sizes[i] }
                                    ToolTip.visible: hovered
                                    ToolTip.delay: 600
                                    ToolTip.text: I18n.t("大気のゆらぎで場所ごとにずれる像を、この大きさの枠ごとに合わせます。小さいほど細かく合わせますが、模様の少ない所は合いにくくなります")
                                }
                            }
                            CheckBox {
                                text: I18n.t("点ごとに良いフレームを選ぶ")
                                checked: Planetary.localSelection
                                enabled: Planetary.apSize > 0
                                onToggled: Planetary.localSelection = checked
                                ToolTip.visible: hovered
                                ToolTip.delay: 600
                                ToolTip.text: I18n.t("場所ごとに、そこがシャープなフレームを選んで重ねます（候補は上位の 2 倍の枚数）")
                            }
                            RowLayout {
                                Label { text: I18n.t("大きさ"); Layout.fillWidth: true }
                                ComboBox {
                                    readonly property var scales: [1, 1.5, 2]
                                    model: [I18n.t("そのまま"), I18n.t("1.5 倍"), I18n.t("2 倍")]
                                    currentIndex: Math.max(0, scales.indexOf(Planetary.scale))
                                    onActivated: function(i) { Planetary.scale = scales[i] }
                                    ToolTip.visible: hovered
                                    ToolTip.delay: 600
                                    ToolTip.text: I18n.t("細かくずれた多くのフレームから、元より細かい格子に重ねます（ドリズルと同じ考え方。枚数が多いときに）")
                                }
                            }
                            CheckBox {
                                text: I18n.t("明るさをそろえる（薄雲・かすみ）")
                                checked: Planetary.normalize
                                onToggled: Planetary.normalize = checked
                            }
                            Button {
                                Layout.fillWidth: true
                                enabled: !Planetary.running
                                highlighted: Planetary.analyzed && !Planetary.hasResult
                                onClicked: Planetary.stack()
                                contentItem: RowLayout {
                                    spacing: 6
                                    Item { Layout.fillWidth: true }
                                    Icon { name: "layers"; color: Theme.text; implicitWidth: 15; implicitHeight: 15 }
                                    Label { text: I18n.t("重ねる") }
                                    Item { Layout.fillWidth: true }
                                }
                            }
                        }
                        Divider {}

                        // 仕上げ
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 8
                            enabled: Planetary.hasResult
                            RowLayout {
                                Layout.fillWidth: true
                                Header { title: I18n.t("仕上げ"); icon: "wand" }
                                Item { Layout.fillWidth: true }
                                Button {
                                    text: I18n.t("初期値")
                                    font.pixelSize: 11
                                    onClicked: { for (const p of page.wavelet.params) Planetary.setValue(0, p.key, p.defaultValue) }
                                }
                            }
                            CheckBox {
                                text: I18n.t("RGB のずれ補正（大気の分散）")
                                checked: Planetary.rgbAlign
                                onToggled: Planetary.rgbAlign = checked
                                ToolTip.visible: hovered
                                ToolTip.delay: 600
                                ToolTip.text: I18n.t("低い空で赤と青がずれて写った（縁が赤・青になる）のを直します")
                            }
                            CheckBox {
                                text: I18n.t("ウェーブレット")
                                checked: Planetary.waveletOn
                                onToggled: Planetary.waveletOn = checked
                            }
                            // each layer: the gain, and below it the noise removed first (the macOS layout)
                            Repeater {
                                model: ["1", "2", "4", "8", "16", "32"]
                                delegate: ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 0
                                    enabled: Planetary.waveletOn
                                    readonly property string gainKey: "gain" + (index + 1)
                                    readonly property string noiseKey: "denoise" + (index + 1)
                                    function num(key, d) { Planetary.revision; const v = parseFloat(Planetary.value(0, key)); return isNaN(v) ? d : v }
                                    RowLayout {
                                        Layout.fillWidth: true
                                        Label { text: modelData + " px"; font.pixelSize: 11; Layout.preferredWidth: 40 }
                                        Slider {
                                            Layout.fillWidth: true
                                            from: 0
                                            to: 10
                                            value: parent.parent.num(parent.parent.gainKey, 1)
                                            onMoved: Planetary.setValue(0, parent.parent.gainKey, value.toFixed(2))
                                        }
                                        Label {
                                            text: parent.parent.num(parent.parent.gainKey, 1).toFixed(1)
                                            font.pixelSize: 11
                                            horizontalAlignment: Text.AlignRight
                                            Layout.preferredWidth: 30
                                        }
                                    }
                                    RowLayout {
                                        Layout.fillWidth: true
                                        Label { text: I18n.t("ノイズ"); color: Theme.secondary; font.pixelSize: 10; Layout.preferredWidth: 40 }
                                        Slider {
                                            Layout.fillWidth: true
                                            implicitHeight: 18
                                            from: 0
                                            to: 1
                                            value: parent.parent.num(parent.parent.noiseKey, 0)
                                            onMoved: Planetary.setValue(0, parent.parent.noiseKey, value.toFixed(3))
                                        }
                                        Label {
                                            text: parent.parent.num(parent.parent.noiseKey, 0).toFixed(2)
                                            color: Theme.secondary
                                            font.pixelSize: 10
                                            horizontalAlignment: Text.AlignRight
                                            Layout.preferredWidth: 30
                                        }
                                    }
                                }
                            }
                            Note { text: I18n.t("倍率 1 で元のまま。細かい層（1・2 px）を上げるとノイズも増えるので、ノイズで小さな粒を先に取り除きます") }
                        }
                        Divider {}

                        // 結果
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 6
                            enabled: Planetary.hasResult
                            Header { title: I18n.t("結果"); icon: "save" }
                            RowLayout {
                                Button { text: I18n.t("保存…"); onClicked: saveDialog.open() }
                                Button {
                                    text: I18n.t("画像の調整で開く")
                                    onClicked: Adjust.openImage(Planetary.finishedImage(), Planetary.adjustTitle())
                                    ToolTip.visible: hovered
                                    ToolTip.delay: 600
                                    ToolTip.text: I18n.t("さらに処理（トーン・ノイズ低減・デコンボリューション・レイヤー…）を続けます")
                                }
                            }
                            Note { visible: Planetary.resultMessage !== ""; text: Planetary.resultMessage }
                        }
                        Item { implicitHeight: 8 }
                    }
                }
            }

            // ---------------------------------------------------------------- the frames and the result
            picturePane: ColumnLayout {
                spacing: 0
                ScrollRow {
                    Layout.fillWidth: true
                    Layout.preferredHeight: Theme.controlHeight + 10
                    Layout.fillHeight: false
                    spacing: 8
                    Segmented {
                        enabled: Planetary.opened
                        model: [{ value: "frame", text: I18n.t("フレーム") }, { value: "result", text: I18n.t("結果") }]
                        current: page.viewMode
                        onActivated: function(v) { if (v === "frame" || Planetary.hasResult) page.viewMode = v }
                    }
                    ComboBox {
                        enabled: Planetary.opened
                        readonly property var modes: ["asIs", "brighten", "stretch"]
                        model: [I18n.t("そのまま"), I18n.t("明るく"), I18n.t("引き伸ばす")]
                        currentIndex: Math.max(0, modes.indexOf(Planetary.display))
                        implicitContentWidthPolicy: ComboBox.WidestTextWhenCompleted
                        onActivated: function(i) { Planetary.display = modes[i] }
                    }
                    Segmented {
                        visible: page.viewMode === "result" && Planetary.hasResult
                        model: [{ value: "compare", text: I18n.t("比較") }, { value: "after", text: I18n.t("仕上げ後") },
                                { value: "before", text: I18n.t("仕上げ前") }]
                        current: page.resultShow
                        onActivated: function(v) { page.resultShow = v }
                    }
                    Item { Layout.fillWidth: true }
                    IconButton { iconName: "zoomOut"; tint: Theme.text; enabled: Planetary.opened; onClicked: viewer.zoomBy(1 / 1.5); tip: I18n.t("縮小") }
                    Label {
                        text: Math.round(viewer.zoom * 100) + "%"
                        color: Theme.secondary
                        horizontalAlignment: Text.AlignHCenter
                        Layout.preferredWidth: 44
                    }
                    IconButton { iconName: "zoomIn"; tint: Theme.text; enabled: Planetary.opened; onClicked: viewer.zoomBy(1.5); tip: I18n.t("拡大") }
                    IconButton {
                        iconName: "fit"
                        tint: Theme.text
                        enabled: Planetary.opened
                        on: viewer.fitting
                        onClicked: viewer.fit()
                        tip: I18n.t("全体を表示")
                    }
                    Button { text: "100%"; flat: true; enabled: Planetary.opened; onClicked: viewer.actualSize() }
                }
                Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.separator }
                Item {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Rectangle { anchors.fill: parent; color: "black" }
                    AstroImageView {
                        id: viewer
                        anchors.fill: parent
                        visible: Planetary.opened
                        fillColor: "black"
                        image: Planetary.image
                        compareImage: Planetary.show === "compare" ? Planetary.compareImage : null
                        split: Planetary.show === "compare" ? 0.5 : -1
                        onHovered: function(px, py) { Planetary.hover(px, py) }
                    }
                    DropArea {
                        anchors.fill: parent
                        keys: ["text/uri-list"]
                        onDropped: function(d) {
                            if (d.hasUrls) Planetary.open(d.urls)
                            d.acceptProposedAction()
                        }
                    }
                    ColumnLayout {
                        anchors.centerIn: parent
                        visible: Planetary.opening !== ""
                        width: parent.width - 40
                        spacing: 10
                        BusyIndicator { running: parent.visible; Layout.alignment: Qt.AlignHCenter }
                        Label {
                            text: Planetary.opening
                            color: "white"
                            wrapMode: Text.WrapAnywhere
                            horizontalAlignment: Text.AlignHCenter
                            Layout.fillWidth: true
                        }
                    }
                    ColumnLayout {
                        anchors.centerIn: parent
                        visible: !Planetary.opened && Planetary.opening === ""
                        width: Math.min(parent.width - 60, 520)
                        spacing: 12
                        Icon { name: "moon"; color: "#8e8e93"; implicitWidth: 44; implicitHeight: 44; Layout.alignment: Qt.AlignHCenter }
                        Label {
                            text: I18n.t("月・惑星の動画（SER・AVI）か、連写した画像を開いてください")
                            color: "#a0a0a5"
                            wrapMode: Text.WordWrap
                            horizontalAlignment: Text.AlignHCenter
                            Layout.fillWidth: true
                        }
                        Label {
                            text: I18n.t("すべてのフレームを評価し、良いフレームだけを位置を合わせて重ね、ウェーブレットで細部を引き出します")
                            color: "#8e8e93"
                            font.pixelSize: 11
                            wrapMode: Text.WordWrap
                            horizontalAlignment: Text.AlignHCenter
                            Layout.fillWidth: true
                        }
                        Button {
                            text: I18n.t("開く…")
                            enabled: !Planetary.running
                            Layout.alignment: Qt.AlignHCenter
                            onClicked: openDialog.open()
                        }
                    }
                }
                // the frame scrubber
                Rectangle { visible: scrubber.visible; Layout.fillWidth: true; implicitHeight: 1; color: Theme.separator }
                RowLayout {
                    id: scrubber
                    Layout.fillWidth: true
                    Layout.leftMargin: 10
                    Layout.rightMargin: 10
                    Layout.topMargin: 3
                    Layout.bottomMargin: 3
                    visible: page.viewMode === "frame" && Planetary.opened
                    spacing: 6
                    IconButton { iconName: "chevronLeft"; tint: Theme.text; iconSize: 13; onClicked: Planetary.frameIndex = Planetary.frameIndex - 1; tip: I18n.t("前のフレーム") }
                    IconButton { iconName: "chevronRight"; tint: Theme.text; iconSize: 13; onClicked: Planetary.frameIndex = Planetary.frameIndex + 1; tip: I18n.t("次のフレーム") }
                    Rectangle { implicitWidth: 1; implicitHeight: 16; color: Theme.separator }
                    IconButton { iconName: "arrowUp"; tint: Theme.text; iconSize: 14; enabled: page.ranking.length > 0; onClicked: page.stepRank(-1); tip: I18n.t("ひとつ良いフレーム") }
                    IconButton { iconName: "arrowDown"; tint: Theme.text; iconSize: 14; enabled: page.ranking.length > 0; onClicked: page.stepRank(1); tip: I18n.t("ひとつ悪いフレーム") }
                    Button {
                        text: I18n.t("最良")
                        flat: true
                        enabled: page.ranking.length > 0
                        onClicked: Planetary.frameIndex = page.ranking[0]
                    }
                    Slider {
                        Layout.fillWidth: true
                        from: 0
                        to: Math.max(1, Planetary.frameCount - 1)
                        stepSize: 1
                        value: Planetary.frameIndex
                        onMoved: Planetary.frameIndex = Math.round(value)
                    }
                    Label {
                        text: Planetary.frameNote
                        font.pixelSize: 11
                        visible: !panes.compact
                        Layout.minimumWidth: 210
                        elide: Text.ElideRight
                    }
                }
                Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.separator }
                // the quality of every frame (click: show it)
                ColumnLayout {
                    visible: !panes.compact || Planetary.quality.length > 0
                    Layout.fillWidth: true
                    Layout.preferredHeight: panes.compact ? 76 : 118
                    Layout.fillHeight: false
                    spacing: 3
                    RowLayout {
                        Layout.leftMargin: 10
                        Layout.topMargin: 4
                        spacing: 10
                        Label { text: I18n.t("フレームの良さ"); font.pixelSize: 11; font.weight: Font.DemiBold }
                        Label { text: I18n.t("■ 重ねるフレーム（上位 %@ 枚）", [Planetary.keepCount]); font.pixelSize: 10; color: "#ff9500" }
                        Label { text: I18n.t("■ ほか"); font.pixelSize: 10; color: Theme.secondary }
                        Label { visible: !panes.compact; text: I18n.t("クリックでそのフレームを表示"); font.pixelSize: 10; color: Theme.secondary }
                    }
                    QualityGraph {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        Layout.leftMargin: 8
                        Layout.rightMargin: 8
                        Layout.bottomMargin: 6
                    }
                }
            }
        }

        // the status across the bottom (a fixed height: the picture above must not move)
        Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.separator }
        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: 34
            Layout.fillHeight: false
            Layout.leftMargin: 12
            Layout.rightMargin: 12
            spacing: 10
            ProgressBar {
                visible: Planetary.running
                value: Planetary.progress
                Layout.preferredWidth: 180
            }
            Button {
                visible: Planetary.running
                text: I18n.t("中止")
                font.pixelSize: 11
                onClicked: Planetary.cancel()
            }
            Label {
                text: Planetary.hoverText !== "" ? Planetary.hoverText : Planetary.statusText
                font.family: Planetary.hoverText !== "" ? "monospace" : ""
                color: Theme.secondary
                font.pixelSize: 11
                elide: Text.ElideRight
                maximumLineCount: 2
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
        }
    }

    FileDialog {
        id: openDialog
        title: I18n.t("開く…")
        fileMode: FileDialog.OpenFiles
        nameFilters: {
            if (!Files.nameFilters) return []  // (phones: the pickers know few of the formats)
            const exts = ["ser", "avi"].concat(Catalog.extensions)
            return [I18n.t("動画・画像") + " (" + exts.map(e => "*." + e).concat(exts.map(e => "*." + e.toUpperCase())).join(" ") + ")",
                    I18n.t("すべてのファイル") + " (*)"]
        }
        onAccepted: Planetary.open(selectedFiles)
    }
    FileDialog {
        id: saveDialog
        title: I18n.t("保存…")
        fileMode: FileDialog.SaveFile
        defaultSuffix: "tif"
        currentFile: "file:///" + Planetary.suggestedName("tif")
        nameFilters: ["TIFF 16 bit (*.tif)", "FITS 32 bit float (*.fits)"]
        onAccepted: Planetary.save(selectedFile)
    }
}
