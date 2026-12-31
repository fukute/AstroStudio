// 複数ファイルの合成 (CompositeSheet of the macOS app): files, the kind of composite and its settings;
// the result opens in the Image Adjustment.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore

Dialog {
    id: root
    modal: true
    title: I18n.t("複数ファイルの合成")
    width: Math.min(900, parent ? parent.width - 40 : 900)
    height: Math.min(620, parent ? parent.height - 40 : 620)
    standardButtons: Dialog.NoButton

    property var files: []
    property int current: -1
    property bool useArea: false
    readonly property var kinds: Catalog.composites()
    readonly property var comp: store.componentId !== "" ? Catalog.component(store.componentId) : null
    readonly property var areaKeys: ["areaMask", "areaMaskFile", "outside"]
    readonly property bool hasArea: comp !== null && comp.params.some(p => p.key === "areaMask")

    ParamStore { id: store; componentId: "compose.blend" }

    // (phones: documents of other apps are copied into the app's storage first)
    function add(urls) {
        Files.importImageFiles(urls, function(paths) {
            let list = root.files.slice()
            for (const p of paths) if (list.indexOf(p) < 0) list.push(p)
            root.files = list
        })
    }
    // phones: the files above the settings
    readonly property bool narrow: width < 620

    ColumnLayout {
        anchors.fill: parent
        spacing: 10
        GridLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            columns: root.narrow ? 1 : 2
            columnSpacing: 14
            rowSpacing: 10
            ColumnLayout {
                Layout.preferredWidth: root.narrow ? -1 : 320
                Layout.fillWidth: root.narrow
                Layout.fillHeight: !root.narrow
                Layout.preferredHeight: root.narrow ? 190 : -1
                spacing: 6
                Label { text: I18n.t("ファイル（%@ 枚）", [root.files.length]); font.bold: true }
                Rectangle {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    color: Theme.panel
                    border.color: Theme.separator
                    radius: 5
                    ListView {
                        anchors.fill: parent
                        anchors.margins: 2
                        clip: true
                        model: root.files
                        ScrollBar.vertical: ScrollBar {}
                        delegate: Rectangle {
                            width: ListView.view.width
                            height: 24
                            color: root.current === index ? Theme.accent : "transparent"
                            radius: 3
                            Label {
                                anchors.verticalCenter: parent.verticalCenter
                                x: 6
                                width: parent.width - 12
                                text: modelData.split(/[\\/]/).pop()
                                elide: Text.ElideMiddle
                                color: root.current === index ? "white" : Theme.text
                            }
                            MouseArea { anchors.fill: parent; onClicked: root.current = index }
                        }
                    }
                    DropArea {
                        anchors.fill: parent
                        keys: ["text/uri-list"]
                        onDropped: function(d) { if (d.hasUrls) root.add(d.urls); d.acceptProposedAction() }
                    }
                }
                Flow {
                    Layout.fillWidth: true
                    spacing: 6
                    Button { text: I18n.t("追加…"); onClicked: fileDialog.open() }
                    Button { visible: Files.folders; text: I18n.t("フォルダを追加…"); onClicked: folderDialog.open() }
                    Button {
                        text: I18n.t("削除")
                        enabled: root.current >= 0
                        onClicked: {
                            let list = root.files.slice()
                            list.splice(root.current, 1)
                            root.files = list
                            root.current = -1
                        }
                    }
                }
                Label { visible: !Files.mobile; text: I18n.t("ドラッグ＆ドロップでも追加できます"); color: Theme.secondary; font.pixelSize: 11 }
            }
            ScrollView {
                id: settingsScroll
                Layout.fillWidth: true
                Layout.fillHeight: true
                contentWidth: availableWidth
                clip: true
                ColumnLayout {
                    width: settingsScroll.availableWidth - 8
                    spacing: 10
                    RowLayout {
                        Label { text: I18n.t("合成の種類") }
                        ComboBox {
                            Layout.fillWidth: true
                            model: root.kinds
                            textRole: "name"
                            valueRole: "id"
                            currentIndex: {
                                for (let i = 0; i < root.kinds.length; ++i) if (root.kinds[i].id === store.componentId) return i
                                return 0
                            }
                            onActivated: store.componentId = currentValue
                        }
                    }
                    Label {
                        text: root.comp ? root.comp.description : ""
                        color: Theme.secondary
                        font.pixelSize: 11
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }
                    Section {
                        Layout.fillWidth: true
                        Repeater {
                            model: root.comp ? root.comp.params.filter(p => root.areaKeys.indexOf(p.key) < 0) : []
                            delegate: ParamEditor { spec: modelData; target: store; Layout.fillWidth: true }
                        }
                    }
                    Section {
                        visible: root.hasArea
                        title: I18n.t("景色（地上）を重ねない")
                        Layout.fillWidth: true
                        CheckBox {
                            text: I18n.t("合成する範囲をマスクで指定する")
                            checked: root.useArea
                            onToggled: root.useArea = checked
                        }
                        Label {
                            text: I18n.t("星空だけを合成し、地上の景色はぶれたり光跡が重なったりしないようにします。")
                                  + I18n.t("マスクは白黒の画像ファイルで指定します（白 = 合成する範囲）")
                            color: Theme.secondary
                            font.pixelSize: 11
                            wrapMode: Text.WordWrap
                            Layout.fillWidth: true
                        }
                        Repeater {
                            model: root.useArea && root.comp ? root.comp.params.filter(p => p.key === "outside" || p.key === "areaMaskFile") : []
                            delegate: ParamEditor { spec: modelData; target: store; Layout.fillWidth: true }
                        }
                    }
                }
            }
        }
        Label {
            text: I18n.t("結果は「画像の調整」で開きます。ファイルの読み込みには「ファイル読み込み」と同じ仕組み（RAW・FITS・TIFF）を使います")
            color: Theme.secondary
            font.pixelSize: 11
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        }
        RowLayout {
            Layout.fillWidth: true
            Button { text: I18n.t("キャンセル"); onClicked: root.close() }
            Item { Layout.fillWidth: true }
            Button {
                text: I18n.t("合成")
                highlighted: true
                enabled: root.files.length > 0
                onClicked: {
                    let params = store.params()
                    if (!root.useArea) for (const k of root.areaKeys) delete params[k]
                    Adjust.composite(root.files, store.componentId, params)
                    root.close()
                }
            }
        }
    }

    OpenDialog {
        id: fileDialog
        title: I18n.t("合成するファイルを選んでください")
        multiple: true
        nameFilters: {
            if (!Files.nameFilters) return []  // (phones: the pickers know few of the formats)
            const exts = Catalog.extensions
            return [I18n.t("画像ファイル") + " (" + exts.map(e => "*." + e).concat(exts.map(e => "*." + e.toUpperCase())).join(" ") + ")",
                    I18n.t("すべてのファイル") + " (*)"]
        }
        onAccepted: root.add(selectedFiles)
    }
    OpenDialog {
        id: folderDialog
        folder: true
        title: I18n.t("合成するファイルのフォルダを選んでください")
        onAccepted: root.add([selectedFolder])
    }
}
