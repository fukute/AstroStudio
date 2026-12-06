// Image adjustment: the settings of the selected process (left), the image (middle: before / after /
// compare), the histogram and the history (right). The same layout as the macOS app.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import AstroCore

Item {
    id: page

    readonly property int step: Adjust.selected
    readonly property var stepInfo: step >= 0 && step < Adjust.steps.length ? Adjust.steps[step] : null
    readonly property var comp: stepInfo ? Catalog.component(stepInfo.componentId) : null

    SplitView {
        anchors.fill: parent
        orientation: Qt.Horizontal

        // ---- the settings of the selected process
        Pane {
            SplitView.preferredWidth: 360
            SplitView.minimumWidth: 280
            padding: 0
            ScrollView {
                id: settingsScroll
                anchors.fill: parent
                contentWidth: availableWidth
                clip: true
                ColumnLayout {
                    x: 14
                    width: settingsScroll.availableWidth - 28
                    spacing: 12
                    Item { implicitHeight: 2 }
                    Label {
                        visible: page.comp === null
                        text: Adjust.hasImage ? I18n.t("右の「処理を追加」で処理を足すと、ここで設定を変えられます")
                                              : I18n.t("画像を開いてください")
                        color: Theme.secondary
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                        Layout.topMargin: 30
                    }
                    ColumnLayout {
                        visible: page.comp !== null
                        Layout.fillWidth: true
                        spacing: 4
                        Label { text: page.comp ? page.comp.categoryTitle : ""; color: Theme.secondary; font.pixelSize: 12 }
                        Label {
                            text: page.comp ? page.comp.name : ""
                            font.pixelSize: 18
                            font.bold: true
                            wrapMode: Text.WordWrap
                            Layout.fillWidth: true
                        }
                        Label {
                            text: page.comp ? page.comp.description : ""
                            visible: text !== ""
                            wrapMode: Text.WordWrap
                            color: Theme.secondary
                            Layout.fillWidth: true
                        }
                    }
                    Section {
                        visible: page.comp !== null && page.comp.params.length > 0
                        Layout.fillWidth: true
                        Repeater {
                            model: page.comp ? page.comp.params : []
                            delegate: ParamEditor {
                                spec: modelData
                                step: page.step
                                target: Adjust
                                Layout.fillWidth: true
                            }
                        }
                    }
                    RowLayout {
                        visible: page.comp !== null
                        Layout.fillWidth: true
                        Button {
                            text: I18n.t("初期値に戻す")
                            enabled: page.comp !== null && page.comp.params.length > 0
                            onClicked: Adjust.resetParams(page.step)
                        }
                        Item { Layout.fillWidth: true }
                        Button {
                            text: I18n.t("削除")
                            onClicked: Adjust.removeStep(page.step)
                        }
                    }
                    Label {
                        visible: Adjust.messages !== ""
                        text: Adjust.messages
                        color: Theme.warning
                        wrapMode: Text.WordWrap
                        font.pixelSize: 11
                        Layout.fillWidth: true
                    }
                    Item { implicitHeight: 8 }
                }
            }
        }

        // ---- the image
        ColumnLayout {
            SplitView.fillWidth: true
            SplitView.minimumWidth: 360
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
                    ToolButton { text: I18n.t("開く…"); onClicked: openDialog.open() }
                    ToolButton {
                        text: I18n.t("処理結果を開く")
                        enabled: Studio.previewImage !== null
                        onClicked: Adjust.openImage(Studio.previewImage, Studio.previewTitle)
                        ToolTip.visible: hovered
                        ToolTip.text: I18n.t("「画像処理」でプレビューしている画像を開きます")
                    }
                    ToolButton { text: I18n.t("書き出し…"); enabled: Adjust.hasImage; onClicked: exportDialog.open() }
                    ToolButton {
                        text: I18n.t("シーケンスに追加")
                        enabled: Adjust.steps.length > 0
                        onClicked: page.addToSequence()
                        ToolTip.visible: hovered
                        ToolTip.text: I18n.t("有効な処理をシーケンスの最後に追加")
                    }
                    Row {
                        spacing: 0
                        Repeater {
                            model: [{ id: "before", t: I18n.t("調整前") }, { id: "after", t: I18n.t("調整後") },
                                    { id: "compare", t: I18n.t("比較") }]
                            delegate: Button {
                                text: modelData.t
                                checkable: true
                                checked: Adjust.view === modelData.id
                                onClicked: Adjust.view = modelData.id
                                flat: !checked
                                enabled: Adjust.hasImage
                            }
                        }
                    }
                    Row {
                        spacing: 6
                        Label {
                            text: I18n.t("表示")
                            color: Theme.secondary
                            height: stretchBox.height
                            verticalAlignment: Text.AlignVCenter
                        }
                        ComboBox {
                            id: stretchBox
                            width: 200
                            model: Studio.stretchModes
                            textRole: "title"
                            valueRole: "id"
                            currentIndex: {
                                for (let i = 0; i < Studio.stretchModes.length; ++i)
                                    if (Studio.stretchModes[i].id === Adjust.stretchMode) return i
                                return 0
                            }
                            onActivated: Adjust.stretchMode = currentValue
                        }
                    }
                    Row {
                        spacing: 2
                        ToolButton { text: "−"; enabled: Adjust.hasImage; onClicked: viewer.zoomBy(1 / 1.5) }
                        Label {
                            text: Math.round(viewer.zoom * 100) + "%"
                            width: 46
                            height: stretchBox.height
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                            color: Theme.secondary
                        }
                        ToolButton { text: "+"; enabled: Adjust.hasImage; onClicked: viewer.zoomBy(1.5) }
                        ToolButton {
                            text: I18n.t("全体")
                            enabled: Adjust.hasImage
                            checked: viewer.fitting
                            onClicked: viewer.fit()
                        }
                        ToolButton { text: "1:1"; enabled: Adjust.hasImage; onClicked: viewer.actualSize() }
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
                    image: Adjust.view === "before" ? Adjust.beforeImage : Adjust.afterImage
                    compareImage: Adjust.view === "compare" ? Adjust.beforeImage : null
                    split: Adjust.view === "compare" ? 0.5 : -1
                    onHovered: function(px, py) { Adjust.hover(px, py) }
                }
                DropArea {
                    anchors.fill: parent
                    keys: ["text/uri-list"]
                    onDropped: function(d) {
                        if (d.hasUrls && d.urls.length > 0) Adjust.openFile(d.urls[0])
                        d.acceptProposedAction()
                    }
                }
                ColumnLayout {
                    anchors.centerIn: parent
                    visible: !Adjust.hasImage
                    spacing: 10
                    Label {
                        text: I18n.t("画像の調整")
                        font.pixelSize: 22
                        font.bold: true
                        Layout.alignment: Qt.AlignHCenter
                    }
                    Label {
                        text: I18n.t("FITS・TIFF・RAW をドロップするか、「開く…」または「処理結果を開く」")
                        color: Theme.secondary
                        Layout.alignment: Qt.AlignHCenter
                    }
                }
                BusyIndicator {
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: 10
                    width: 28
                    height: 28
                    running: Adjust.busy
                    visible: running
                }
            }
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: infoCol.implicitHeight + 12
                color: Theme.window
                ColumnLayout {
                    id: infoCol
                    x: 10
                    y: 6
                    width: parent.width - 20
                    spacing: 2
                    Label {
                        text: Adjust.hasImage ? Adjust.title + "   " + Adjust.imageInfo : ""
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                    }
                    Label {
                        text: Adjust.hoverText !== "" ? Adjust.hoverText : Adjust.statusText
                        color: Adjust.hoverText !== "" ? Theme.text : Theme.secondary
                        font.pixelSize: 11
                        font.family: Adjust.hoverText !== "" ? "monospace" : ""
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                    }
                }
            }
        }

        // ---- histogram and history
        Pane {
            SplitView.preferredWidth: 300
            SplitView.minimumWidth: 240
            padding: 10
            ColumnLayout {
                anchors.fill: parent
                spacing: 8
                Label { text: I18n.t("ヒストグラム"); font.bold: true }
                Histogram {
                    Layout.fillWidth: true
                    Layout.fillHeight: false
                    Layout.preferredHeight: 150
                    bins: Adjust.histogram
                }
                Label { text: I18n.t("履歴"); font.bold: true; Layout.topMargin: 6 }
                Rectangle {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    color: Theme.panel
                    border.color: Theme.separator
                    radius: 5
                    ListView {
                        id: history
                        anchors.fill: parent
                        anchors.margins: 2
                        clip: true
                        model: Adjust.steps
                        boundsBehavior: Flickable.StopAtBounds
                        ScrollBar.vertical: ScrollBar {}
                        delegate: Rectangle {
                            id: row
                            width: ListView.view.width
                            implicitHeight: rowCol.implicitHeight + 10
                            readonly property bool selected: Adjust.selected === index
                            readonly property color tint: Theme.stepColor(modelData.componentId)
                            color: selected ? Theme.accent : (rowHover.hovered ? Qt.rgba(tint.r, tint.g, tint.b, 0.08) : "transparent")
                            radius: 4
                            HoverHandler { id: rowHover }
                            TapHandler { onTapped: Adjust.selected = index }
                            TapHandler { acceptedButtons: Qt.RightButton; onTapped: rowMenu.popup() }
                            RowLayout {
                                id: rowCol
                                x: modelData.indented ? 20 : 6
                                y: 5
                                width: parent.width - x - 6
                                spacing: 6
                                Rectangle {
                                    implicitWidth: 4
                                    Layout.fillHeight: true
                                    radius: 2
                                    color: Qt.rgba(row.tint.r, row.tint.g, row.tint.b, modelData.enabled ? 0.9 : 0.35)
                                }
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 0
                                    Label {
                                        text: (modelData.maskOperation ? "◐ " : "") + modelData.name
                                        color: row.selected ? "white" : Theme.text
                                        font.strikeout: !modelData.enabled
                                        elide: Text.ElideRight
                                        Layout.fillWidth: true
                                    }
                                    Label {
                                        text: modelData.summary !== "" ? modelData.summary : modelData.categoryTitle
                                        color: row.selected ? "white" : Theme.secondary
                                        font.pixelSize: 11
                                        elide: Text.ElideRight
                                        Layout.fillWidth: true
                                    }
                                }
                                CheckBox {
                                    checked: modelData.enabled
                                    onToggled: Adjust.setEnabled(index, checked)
                                }
                            }
                            Menu {
                                id: rowMenu
                                MenuItem {
                                    text: modelData.enabled ? I18n.t("無効にする") : I18n.t("有効にする")
                                    onTriggered: Adjust.setEnabled(index, !modelData.enabled)
                                }
                                MenuItem { text: I18n.t("上へ移動"); enabled: index > 0; onTriggered: Adjust.moveStep(index, index - 1) }
                                MenuItem {
                                    text: I18n.t("下へ移動")
                                    enabled: index < Adjust.steps.length - 1
                                    onTriggered: Adjust.moveStep(index, index + 1)
                                }
                                MenuSeparator {}
                                MenuItem { text: I18n.t("削除"); onTriggered: Adjust.removeStep(index) }
                            }
                        }
                    }
                    Label {
                        anchors.centerIn: parent
                        visible: Adjust.steps.length === 0
                        text: I18n.t("処理はまだありません")
                        color: Theme.secondary
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    Button {
                        text: "+ " + I18n.t("処理を追加")
                        enabled: Adjust.hasImage
                        highlighted: true
                        Layout.fillWidth: true
                        onClicked: picker.openAt(0)
                    }
                    Button {
                        text: "↑"
                        implicitWidth: 36
                        enabled: Adjust.selected > 0
                        onClicked: Adjust.moveStep(Adjust.selected, Adjust.selected - 1)
                    }
                    Button {
                        text: "↓"
                        implicitWidth: 36
                        enabled: Adjust.selected >= 0 && Adjust.selected < Adjust.steps.length - 1
                        onClicked: Adjust.moveStep(Adjust.selected, Adjust.selected + 1)
                    }
                }
                Button {
                    text: I18n.t("すべて削除")
                    enabled: Adjust.steps.length > 0
                    flat: true
                    onClicked: Adjust.removeAll()
                }
            }
        }
    }

    function addToSequence() {
        for (const s of Adjust.enabledSteps()) {
            Studio.insertStep(s.componentId, Studio.steps.length)
            const index = Studio.steps.length - 1
            for (const key in s.params) Studio.setValue(index, key, s.params[key])
        }
    }

    ComponentPicker {
        id: picker
        transformsOnly: true
        onPicked: function(componentId) { Adjust.addStep(componentId) }
    }

    FileDialog {
        id: openDialog
        title: I18n.t("開く…")
        fileMode: FileDialog.OpenFile
        nameFilters: {
            const exts = Catalog.extensions
            return [I18n.t("画像ファイル") + " (" + exts.map(e => "*." + e).concat(exts.map(e => "*." + e.toUpperCase())).join(" ") + ")",
                    I18n.t("すべてのファイル") + " (*)"]
        }
        onAccepted: Adjust.openFile(selectedFile)
    }

    // export: the format, then the file
    Dialog {
        id: exportDialog
        anchors.centerIn: parent
        modal: true
        title: I18n.t("書き出し")
        standardButtons: Dialog.Ok | Dialog.Cancel
        readonly property var formats: [
            { id: "tiff16", t: "TIFF 16 bit", ext: "tif" }, { id: "tiff32", t: "TIFF 32 bit float", ext: "tif" },
            { id: "fits", t: "FITS 32 bit float", ext: "fits" }, { id: "png", t: "PNG 8 bit", ext: "png" },
            { id: "jpg", t: "JPEG", ext: "jpg" }
        ]
        ColumnLayout {
            spacing: 8
            RowLayout {
                Label { text: I18n.t("形式") }
                ComboBox {
                    id: formatBox
                    model: exportDialog.formats
                    textRole: "t"
                    implicitWidth: 220
                }
            }
            ComboBox {
                id: valuesBox
                visible: formatBox.currentIndex <= 2
                implicitWidth: 380
                model: [I18n.t("表示どおり（リニア画像は自動で引き伸ばす）"), I18n.t("値のまま（リニアのデータ・後処理用）")]
            }
        }
        onAccepted: saveDialog.open()
    }
    FileDialog {
        id: saveDialog
        title: I18n.t("書き出し")
        fileMode: FileDialog.SaveFile
        readonly property var format: exportDialog.formats[formatBox.currentIndex]
        defaultSuffix: format.ext
        nameFilters: [format.t + " (*." + format.ext + ")"]
        onAccepted: Adjust.exportImage(selectedFile, format.id, valuesBox.currentIndex === 0)
    }
}
