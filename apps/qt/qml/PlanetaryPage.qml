// Moon and planets: open a video or a burst (left), grade the frames, stack the best, finish with the RGB
// shift correction and wavelets; the frames and the result in the middle. Like the macOS app's window.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import AstroCore

Item {
    id: page

    SplitView {
        anchors.fill: parent
        orientation: Qt.Horizontal

        Pane {
            SplitView.preferredWidth: 370
            SplitView.minimumWidth: 300
            padding: 0
            ScrollView {
                id: scroll
                anchors.fill: parent
                contentWidth: availableWidth
                clip: true
                ColumnLayout {
                    x: 14
                    width: scroll.availableWidth - 28
                    spacing: 12
                    Item { implicitHeight: 2 }

                    Section {
                        title: I18n.t("動画・画像")
                        Layout.fillWidth: true
                        Button {
                            text: I18n.t("開く…")
                            enabled: !Planetary.running
                            onClicked: openDialog.open()
                        }
                        Label {
                            text: Planetary.opened ? Planetary.description
                                                   : I18n.t("SER・無圧縮の AVI、または連写した画像（FITS・TIFF・RAW など、複数選択）")
                            color: Planetary.opened ? Theme.text : Theme.secondary
                            wrapMode: Text.WordWrap
                            Layout.fillWidth: true
                        }
                        RowLayout {
                            visible: Planetary.opened && Planetary.mono
                            Label { text: I18n.t("カメラのモザイク") }
                            ComboBox {
                                model: [I18n.t("なし（モノクロ）"), "RGGB", "BGGR", "GRBG", "GBRG"]
                                currentIndex: Planetary.bayer
                                enabled: !Planetary.running
                                onActivated: function(i) { Planetary.bayer = i }
                            }
                        }
                    }

                    Section {
                        title: I18n.t("評価")
                        Layout.fillWidth: true
                        enabled: Planetary.opened
                        RowLayout {
                            Label { text: I18n.t("写っているもの") }
                            ComboBox {
                                model: [I18n.t("惑星"), I18n.t("月・太陽の表面")]
                                currentIndex: Planetary.target === "planet" ? 0 : 1
                                onActivated: function(i) { Planetary.target = i === 0 ? "planet" : "surface" }
                                Layout.fillWidth: true
                            }
                        }
                        Button {
                            text: Planetary.analyzed ? I18n.t("評価し直す") : I18n.t("評価")
                            enabled: !Planetary.running
                            highlighted: !Planetary.analyzed
                            onClicked: Planetary.analyze()
                        }
                        Label {
                            visible: Planetary.damaged > 0
                            text: I18n.t("（壊れた %@ 枚を除外）", [Planetary.damaged])
                            color: Theme.warning
                        }
                    }

                    Section {
                        title: I18n.t("重ね合わせ")
                        Layout.fillWidth: true
                        enabled: Planetary.analyzed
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
                        RowLayout {
                            Label { text: I18n.t("合わせる点の大きさ"); Layout.fillWidth: true }
                            ComboBox {
                                readonly property var sizes: [0, 24, 32, 48, 64, 96, 128, 192]
                                model: sizes.map(v => v === 0 ? I18n.t("使わない（全体だけ）") : v + " px")
                                currentIndex: Math.max(0, sizes.indexOf(Planetary.apSize))
                                onActivated: function(i) { Planetary.apSize = sizes[i] }
                            }
                        }
                        CheckBox {
                            text: I18n.t("点ごとに良いフレームを選ぶ")
                            checked: Planetary.localSelection
                            enabled: Planetary.apSize > 0
                            onToggled: Planetary.localSelection = checked
                        }
                        RowLayout {
                            Label { text: I18n.t("大きさ"); Layout.fillWidth: true }
                            ComboBox {
                                readonly property var scales: [1, 1.5, 2]
                                model: [I18n.t("そのまま"), I18n.t("1.5 倍"), I18n.t("2 倍")]
                                currentIndex: Math.max(0, scales.indexOf(Planetary.scale))
                                onActivated: function(i) { Planetary.scale = scales[i] }
                            }
                        }
                        CheckBox {
                            text: I18n.t("明るさをそろえる（薄雲・かすみ）")
                            checked: Planetary.normalize
                            onToggled: Planetary.normalize = checked
                        }
                        Button {
                            text: I18n.t("重ねる")
                            enabled: !Planetary.running
                            highlighted: Planetary.analyzed && !Planetary.hasResult
                            onClicked: Planetary.stack()
                        }
                    }

                    Section {
                        title: I18n.t("仕上げ")
                        Layout.fillWidth: true
                        enabled: Planetary.hasResult
                        CheckBox {
                            text: I18n.t("RGB のずれ補正（大気の分散）")
                            checked: Planetary.rgbAlign
                            onToggled: Planetary.rgbAlign = checked
                        }
                        CheckBox {
                            text: I18n.t("ウェーブレット")
                            checked: Planetary.waveletOn
                            onToggled: Planetary.waveletOn = checked
                        }
                        Repeater {
                            model: Planetary.waveletOn ? Catalog.component("planetary.wavelet").params : []
                            delegate: ParamEditor {
                                spec: modelData
                                step: 0
                                target: Planetary
                                Layout.fillWidth: true
                            }
                        }
                    }

                    Section {
                        title: I18n.t("結果")
                        Layout.fillWidth: true
                        enabled: Planetary.hasResult
                        Label {
                            text: Planetary.resultMessage
                            visible: text !== ""
                            wrapMode: Text.WordWrap
                            color: Theme.secondary
                            font.pixelSize: 11
                            Layout.fillWidth: true
                        }
                        RowLayout {
                            Button { text: I18n.t("保存…"); onClicked: saveDialog.open() }
                            Button {
                                text: I18n.t("画像の調整で開く")
                                onClicked: Adjust.openImage(Planetary.finishedImage(), I18n.t("月・惑星"))
                            }
                        }
                    }
                    Item { implicitHeight: 8 }
                }
            }
        }

        ColumnLayout {
            SplitView.fillWidth: true
            spacing: 0
            ToolBar {
                Layout.fillWidth: true
                contentHeight: bar.implicitHeight
                Flow {
                    id: bar
                    width: parent.width
                    leftPadding: 6
                    rightPadding: 6
                    topPadding: 3
                    bottomPadding: 3
                    spacing: 6
                    Row {
                        Repeater {
                            model: [{ id: "frame", t: I18n.t("フレーム") }, { id: "before", t: I18n.t("仕上げ前") },
                                    { id: "after", t: I18n.t("仕上げ後") }, { id: "compare", t: I18n.t("比較") }]
                            delegate: Button {
                                text: modelData.t
                                checkable: true
                                checked: Planetary.show === modelData.id
                                flat: !checked
                                enabled: modelData.id === "frame" ? Planetary.opened : Planetary.hasResult
                                onClicked: Planetary.show = modelData.id
                            }
                        }
                    }
                    Row {
                        spacing: 6
                        Label {
                            text: I18n.t("表示")
                            color: Theme.secondary
                            height: displayBox.height
                            verticalAlignment: Text.AlignVCenter
                        }
                        ComboBox {
                            id: displayBox
                            readonly property var modes: ["asIs", "brighten", "stretch"]
                            model: [I18n.t("そのまま"), I18n.t("明るく"), I18n.t("引き伸ばす")]
                            currentIndex: Math.max(0, modes.indexOf(Planetary.display))
                            onActivated: function(i) { Planetary.display = modes[i] }
                        }
                    }
                    Row {
                        spacing: 2
                        ToolButton { text: "−"; onClicked: viewer.zoomBy(1 / 1.5) }
                        Label {
                            text: Math.round(viewer.zoom * 100) + "%"
                            width: 46
                            height: displayBox.height
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                            color: Theme.secondary
                        }
                        ToolButton { text: "+"; onClicked: viewer.zoomBy(1.5) }
                        ToolButton { text: I18n.t("全体"); checked: viewer.fitting; onClicked: viewer.fit() }
                        ToolButton { text: "1:1"; onClicked: viewer.actualSize() }
                    }
                }
            }
            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true
                AstroImageView {
                    id: viewer
                    anchors.fill: parent
                    fillColor: Theme.imageBackground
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
                    visible: !Planetary.opened
                    spacing: 10
                    Label {
                        text: I18n.t("月・惑星")
                        font.pixelSize: 22
                        font.bold: true
                        Layout.alignment: Qt.AlignHCenter
                    }
                    Label {
                        text: I18n.t("すべてのフレームを評価し、良いフレームだけを位置を合わせて重ね、ウェーブレットで細部を引き出します")
                        color: Theme.secondary
                        wrapMode: Text.WordWrap
                        horizontalAlignment: Text.AlignHCenter
                        Layout.maximumWidth: 460
                        Layout.alignment: Qt.AlignHCenter
                    }
                }
            }
            // the quality of every frame (click: show it) and the frame slider
            QualityGraph {
                Layout.fillWidth: true
                Layout.preferredHeight: 70
                visible: Planetary.analyzed
            }
            RowLayout {
                Layout.fillWidth: true
                Layout.leftMargin: 8
                Layout.rightMargin: 8
                visible: Planetary.opened
                ToolButton { text: "◀"; onClicked: Planetary.frameIndex = Planetary.frameIndex - 1 }
                Slider {
                    Layout.fillWidth: true
                    from: 0
                    to: Math.max(1, Planetary.frameCount - 1)
                    stepSize: 1
                    value: Planetary.frameIndex
                    onMoved: Planetary.frameIndex = Math.round(value)
                }
                ToolButton { text: "▶"; onClicked: Planetary.frameIndex = Planetary.frameIndex + 1 }
            }
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: info.implicitHeight + 12
                color: Theme.window
                ColumnLayout {
                    id: info
                    x: 10
                    y: 6
                    width: parent.width - 20
                    spacing: 3
                    RowLayout {
                        Layout.fillWidth: true
                        Label {
                            text: Planetary.statusText
                            elide: Text.ElideRight
                            Layout.fillWidth: true
                        }
                        ProgressBar {
                            visible: Planetary.running
                            value: Planetary.progress
                            Layout.preferredWidth: 200
                        }
                        Button {
                            visible: Planetary.running
                            text: I18n.t("中止")
                            onClicked: Planetary.cancel()
                        }
                    }
                    Label {
                        text: Planetary.hoverText !== "" ? Planetary.hoverText : Planetary.frameNote
                        color: Theme.secondary
                        font.pixelSize: 11
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                    }
                }
            }
        }
    }

    FileDialog {
        id: openDialog
        title: I18n.t("開く…")
        fileMode: FileDialog.OpenFiles
        nameFilters: {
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
        nameFilters: ["TIFF 16 bit (*.tif)", "FITS 32 bit float (*.fits)"]
        onAccepted: Planetary.save(selectedFile)
    }
}
