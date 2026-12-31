// The function panel of the Image Adjustment (FunctionPanel of the macOS app): the list of the tool chosen
// on the rail (効果, ライブラリ, マスク, レイヤー or a category of processes), or the settings of the process
// being set up with キャンセル / 初期値 / 適用.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import AstroCore
import "CropMath.js" as CropMath

Rectangle {
    id: root
    property string panel: ""      // effects / library / masks / layers / cat:<category>
    property var groups: []        // Catalog.workspaceGroups()
    signal closeRequested()
    signal saveSetRequested()
    color: Theme.window

    readonly property bool processActive: Adjust.activeId !== ""
    readonly property var activeComp: processActive ? Catalog.component(Adjust.activeId) : null
    readonly property string category: panel.indexOf("cat:") === 0 ? panel.substring(4) : ""
    readonly property var group: {
        for (const g of groups) if (g.category === category) return g
        return null
    }

    function title() {
        switch (panel) {
        case "effects": return I18n.t("効果")
        case "library": return I18n.t("ライブラリ")
        case "masks": return I18n.t("マスク")
        case "layers": return I18n.t("レイヤー")
        default: return group ? group.title : ""
        }
    }
    function icon() {
        switch (panel) {
        case "effects": return "sparkles"
        case "library": return "books"
        case "masks": return "masks"
        case "layers": return "layers"
        default: return group ? group.icon : "slider"
        }
    }

    // ================================================================ a list
    ColumnLayout {
        anchors.fill: parent
        spacing: 0
        visible: !root.processActive

        RowLayout {
            Layout.fillWidth: true
            Layout.margins: 12
            spacing: 8
            Icon { name: root.icon(); color: Theme.accent; implicitWidth: 20; implicitHeight: 20 }
            Label { text: root.title(); font.pixelSize: 17; font.bold: true; Layout.fillWidth: true; elide: Text.ElideRight }
            IconButton {
                iconName: "closeFill"
                tint: Theme.secondary
                onClicked: root.closeRequested()
                tip: I18n.t("閉じる")
            }
        }
        Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.separator }
        ScrollView {
            id: listScroll
            Layout.fillWidth: true
            Layout.fillHeight: true
            contentWidth: availableWidth
            clip: true
            ColumnLayout {
                x: 10
                width: listScroll.availableWidth - 20
                spacing: 6
                Item { implicitHeight: 4 }
                Loader {
                    Layout.fillWidth: true
                    sourceComponent: root.panel === "effects" ? effectsList
                                   : root.panel === "library" ? libraryList
                                   : root.panel === "masks" ? maskList
                                   : root.panel === "layers" ? layerList
                                   : categoryList
                }
                Item { implicitHeight: 10 }
            }
        }
    }

    // the mask or layer that new processes go into
    component TargetBanner: Rectangle {
        visible: Adjust.target !== ""
        Layout.fillWidth: true
        implicitHeight: bannerRow.implicitHeight + 14
        radius: 6
        readonly property bool forLayer: Adjust.targetIsLayer
        readonly property color tint: Theme.stepColor(forLayer ? "layer.group" : "mask.shape")
        color: Qt.rgba(tint.r, tint.g, tint.b, 0.12)
        RowLayout {
            id: bannerRow
            x: 8
            y: 7
            width: parent.width - 16
            Icon { name: parent.parent.forLayer ? "layers" : "masks"; color: parent.parent.tint; implicitWidth: 15; implicitHeight: 15 }
            Label {
                text: parent.parent.forLayer ? I18n.t("レイヤー「%@」の画像に追加します", [Adjust.targetTitle])
                                          : I18n.t("マスク「%@」の中に追加します", [Adjust.targetTitle])
                font.pixelSize: 11
                font.weight: Font.DemiBold
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
            Button {
                text: I18n.t("画像全体に")
                font.pixelSize: 11
                onClicked: Adjust.setTarget("")
                ToolTip.visible: hovered
                ToolTip.delay: 600
                ToolTip.text: parent.parent.forLayer ? I18n.t("レイヤーではなく、重ねたあとの画像全体に処理を追加します")
                                                  : I18n.t("マスクを使わずに、画像全体に処理を追加します")
            }
        }
    }

    // the mask of the layer whose settings are open (LayerMaskBox of the macOS app)
    component LayerMaskBox: Rectangle {
        id: lmb
        property var entry: null  // an entry of Adjust.layers
        visible: entry !== null
        Layout.fillWidth: true
        implicitHeight: lmbColumn.implicitHeight + 16
        radius: 6
        color: Theme.panel
        border.color: Theme.separator
        ColumnLayout {
            id: lmbColumn
            x: 8
            y: 8
            width: parent.width - 16
            spacing: 6
            Label { text: I18n.t("レイヤーマスク"); font.pixelSize: 11; font.weight: Font.DemiBold }
            RowLayout {
                Layout.fillWidth: true
                spacing: 6
                Icon {
                    visible: lmb.entry !== null && lmb.entry.mask !== ""
                    name: lmb.entry && lmb.entry.maskIcon !== "" ? lmb.entry.maskIcon : "masks"
                    color: Theme.stepColor("mask.shape")
                    implicitWidth: 15
                    implicitHeight: 15
                }
                Label {
                    text: !lmb.entry ? "" : lmb.entry.mask !== ""
                          ? lmb.entry.maskName + (lmb.entry.maskOn ? "" : I18n.t("（オフ）"))
                          : I18n.t("マスクなし（画像全体に重ねる）")
                    color: lmb.entry && lmb.entry.mask !== "" ? Theme.text : Theme.secondary
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                }
                IconButton {
                    iconName: "masks"
                    tint: lmb.entry && lmb.entry.mask !== "" ? Theme.stepColor("mask.shape") : Theme.secondary
                    iconSize: 15
                    onClicked: boxMaskMenu.popup()
                    tip: I18n.t("レイヤーマスクを追加（重ねる範囲を限定）")
                    LayerMaskMenu {
                        id: boxMaskMenu
                        layerUid: lmb.entry ? lmb.entry.uid : ""
                        hasMask: lmb.entry !== null && lmb.entry.mask !== ""
                        maskOn: lmb.entry === null || lmb.entry.maskOn
                    }
                }
            }
            Label {
                text: lmb.entry && lmb.entry.mask !== ""
                      ? I18n.t("レイヤーはマスクの部分（赤）にだけ重なります。編集すると、いま変えた設定は先に適用されます。")
                      : I18n.t("空だけ・地上だけ・星だけに重ねるには、レイヤーマスクを追加します（グラデーション・ブラシ・星マスク …）。")
                color: Theme.secondary
                font.pixelSize: 10
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
        }
    }

    // a row of a list: icon, name and a short description
    component ListButton: AbstractButton {
        id: lb
        property string iconName
        property color tint: Theme.accent
        property string note
        Layout.fillWidth: true
        implicitHeight: lbRow.implicitHeight + 16
        hoverEnabled: true
        opacity: enabled ? 1 : 0.45
        background: Rectangle {
            radius: 7
            color: lb.pressed ? Qt.rgba(lb.tint.r, lb.tint.g, lb.tint.b, 0.18)
                              : (lb.hovered ? Qt.rgba(lb.tint.r, lb.tint.g, lb.tint.b, 0.10) : Theme.panel)
            border.color: Qt.rgba(lb.tint.r, lb.tint.g, lb.tint.b, 0.35)
        }
        contentItem: Item {}
        RowLayout {
            id: lbRow
            x: 8
            y: 8
            width: lb.width - 16
            spacing: 10
            Icon {
                name: lb.iconName
                color: lb.tint
                implicitWidth: 20
                implicitHeight: 20
                Layout.preferredWidth: 26
                Layout.alignment: Qt.AlignTop
            }
            ColumnLayout {
                spacing: 2
                Layout.fillWidth: true
                Label { text: lb.text; font.weight: Font.DemiBold; wrapMode: Text.WordWrap; Layout.fillWidth: true }
                Label {
                    text: lb.note
                    visible: text !== ""
                    color: Theme.secondary
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                    maximumLineCount: 2
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                }
            }
        }
    }

    Component {
        id: categoryList
        ColumnLayout {
            spacing: 6
            TargetBanner {}
            Repeater {
                model: root.group ? root.group.items : []
                delegate: ListButton {
                    text: modelData.name
                    note: modelData.description
                    iconName: modelData.icon
                    tint: Theme.stepColor(modelData.id)
                    enabled: Adjust.hasImage
                    onClicked: Adjust.select(modelData.id)
                }
            }
        }
    }

    Component {
        id: effectsList
        ColumnLayout {
            spacing: 8
            TargetBanner {}
            Label {
                text: I18n.t("効果は個別の処理として履歴に追加されるので、あとから1つずつ再調整・削除できます。")
                color: Theme.secondary
                font.pixelSize: 11
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
            GridLayout {
                columns: 2
                columnSpacing: 8
                rowSpacing: 8
                Layout.fillWidth: true
                Repeater {
                    model: Adjust.effects
                    delegate: AbstractButton {
                        id: eb
                        Layout.fillWidth: true
                        Layout.preferredWidth: 100
                        implicitHeight: 92
                        hoverEnabled: true
                        enabled: Adjust.hasImage
                        opacity: enabled ? 1 : 0.45
                        ToolTip.visible: hovered
                        ToolTip.delay: 600
                        ToolTip.text: modelData.processes
                        readonly property color tint: "#ff9500"
                        background: Rectangle {
                            radius: 8
                            color: eb.pressed ? Qt.rgba(1, 0.58, 0, 0.18) : (eb.hovered ? Qt.rgba(1, 0.58, 0, 0.10) : Theme.panel)
                            border.color: Qt.rgba(1, 0.58, 0, 0.35)
                        }
                        contentItem: ColumnLayout {
                            spacing: 3
                            Icon {
                                name: modelData.icon
                                color: eb.tint
                                implicitWidth: 24
                                implicitHeight: 24
                                Layout.alignment: Qt.AlignHCenter
                            }
                            Label {
                                text: modelData.name
                                font.weight: Font.DemiBold
                                elide: Text.ElideRight
                                horizontalAlignment: Text.AlignHCenter
                                Layout.fillWidth: true
                            }
                            Label {
                                text: modelData.note
                                color: Theme.secondary
                                font.pixelSize: 10
                                wrapMode: Text.WordWrap
                                maximumLineCount: 2
                                elide: Text.ElideRight
                                horizontalAlignment: Text.AlignHCenter
                                Layout.fillWidth: true
                            }
                        }
                        onClicked: Adjust.applyEffect(index)
                    }
                }
            }
        }
    }

    Component {
        id: libraryList
        ColumnLayout {
            spacing: 8
            RowLayout {
                Layout.fillWidth: true
                IconButton {
                    iconName: "plus"
                    text: I18n.t("現在の処理を保存…")
                    tint: Theme.accent
                    enabled: Adjust.hasItems
                    onClicked: root.saveSetRequested()
                }
                Item { Layout.fillWidth: true }
                Button { text: I18n.t("読み込み…"); onClicked: importDialog.open() }
            }
            Label {
                visible: Adjust.library.length === 0
                text: I18n.t("「現在の処理を保存」で、調整に使った処理（マスクを含む）に名前をつけて保存できます。保存したセットはどの画像にも適用できます。")
                color: Theme.secondary
                font.pixelSize: 11
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
            Repeater {
                model: Adjust.library
                delegate: Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: libRow.implicitHeight + 16
                    radius: 7
                    color: Theme.panel
                    border.color: Qt.rgba(0.6, 0.4, 0.2, 0.35)
                    RowLayout {
                        id: libRow
                        x: 8
                        y: 8
                        width: parent.width - 16
                        spacing: 8
                        Icon { name: "wand"; color: "#a2845e"; implicitWidth: 20; implicitHeight: 20; Layout.alignment: Qt.AlignTop }
                        ColumnLayout {
                            spacing: 2
                            Layout.fillWidth: true
                            Label { text: modelData.name; font.weight: Font.DemiBold; elide: Text.ElideRight; Layout.fillWidth: true }
                            Label {
                                text: modelData.note !== "" ? modelData.note : modelData.processes
                                color: Theme.secondary
                                font.pixelSize: 11
                                wrapMode: Text.WordWrap
                                maximumLineCount: 2
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                            }
                        }
                        Button {
                            text: I18n.t("適用")
                            enabled: Adjust.hasImage
                            onClicked: Adjust.applyLibrary(index)
                        }
                        IconButton {
                            iconName: "ellipsis"
                            tint: Theme.secondary
                            onClicked: setMenu.popup()
                            Menu {
                                id: setMenu
                                MenuItem { text: I18n.t("適用"); enabled: Adjust.hasImage; onTriggered: Adjust.applyLibrary(index) }
                                MenuItem {
                                    text: I18n.t("ファイルに書き出す…")
                                    onTriggered: {
                                        // (iPhone / iPad: saved in the app's folder, then "ファイルに保存")
                                        if (!Files.saveDialogs) Adjust.exportLibrary(index, Files.newOutput(modelData.name + ".json"))
                                        else { exportSetDialog.index = index; exportSetDialog.open() }
                                    }
                                }
                                MenuSeparator {}
                                MenuItem { text: I18n.t("削除"); onTriggered: Adjust.deleteFromLibrary(index) }
                            }
                        }
                    }
                }
            }
        }
    }

    Component {
        id: maskList
        ColumnLayout {
            spacing: 6
            Label {
                visible: !Adjust.targetIsLayer
                text: I18n.t("マスクを追加すると、そのあとに選んだ処理はマスクの部分だけに適用されます。マスクを削除すると、その中の処理も削除されます。")
                color: Theme.secondary
                font.pixelSize: 11
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
            // a layer is chosen: masks do not go into a layer, the mask is where the layer is blended
            Rectangle {
                visible: Adjust.targetIsLayer
                Layout.fillWidth: true
                implicitHeight: layerMaskBanner.implicitHeight + 16
                radius: 6
                readonly property color tint: Theme.stepColor("layer.group")
                color: Qt.rgba(tint.r, tint.g, tint.b, 0.12)
                ColumnLayout {
                    id: layerMaskBanner
                    x: 8
                    y: 8
                    width: parent.width - 16
                    spacing: 4
                    RowLayout {
                        Layout.fillWidth: true
                        Icon { name: "layers"; color: Theme.stepColor("layer.group"); implicitWidth: 15; implicitHeight: 15 }
                        Label {
                            text: I18n.t("レイヤー「%@」のレイヤーマスクを作ります", [Adjust.targetTitle])
                            font.pixelSize: 11
                            font.weight: Font.DemiBold
                            wrapMode: Text.WordWrap
                            Layout.fillWidth: true
                        }
                        Button {
                            text: I18n.t("画像全体のマスクに")
                            font.pixelSize: 11
                            onClicked: Adjust.setTarget("")
                            ToolTip.visible: hovered
                            ToolTip.delay: 600
                            ToolTip.text: I18n.t("レイヤーではなく、重ねたあとの画像全体の処理に使うマスクを追加します")
                        }
                    }
                    Label {
                        text: I18n.t("ここで選ぶマスクは、このレイヤーを重ねる範囲になります")
                              + (Adjust.layers.some(l => l.uid === Adjust.target && l.mask !== "")
                                 ? I18n.t("（いまのレイヤーマスクは置き換わります。描き直すには履歴の「レイヤーマスク」の行の編集ボタン）。")
                                 : I18n.t("。"))
                        color: Theme.secondary
                        font.pixelSize: 10
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }
                }
            }
            Repeater {
                model: Adjust.maskKinds
                delegate: ListButton {
                    text: modelData.name
                    note: modelData.help
                    iconName: modelData.icon
                    tint: Theme.stepColor("mask.shape")
                    enabled: Adjust.hasImage
                    onClicked: Adjust.selectMask(modelData.id)
                }
            }
            // the masks of the history: where new processes go
            Rectangle { visible: masksOfHistory.count > 0; Layout.fillWidth: true; implicitHeight: 1; color: Theme.separator; Layout.topMargin: 4 }
            Label {
                visible: masksOfHistory.count > 0
                text: I18n.t("処理を追加するマスク")
                font.bold: true
            }
            Repeater {
                id: masksOfHistory
                model: Adjust.rows.filter(r => r.isMask)
                delegate: RowLayout {
                    Layout.fillWidth: true
                    spacing: 6
                    RadioButton {
                        checked: Adjust.target === modelData.uid
                        onClicked: Adjust.setTarget(checked ? modelData.uid : "")
                    }
                    Icon { name: modelData.icon; color: Theme.stepColor("mask.shape"); implicitWidth: 15; implicitHeight: 15 }
                    Label { text: modelData.title; elide: Text.ElideRight; Layout.fillWidth: true }
                    Button {
                        text: I18n.t("形を編集")
                        font.pixelSize: 11
                        onClicked: Adjust.edit(modelData.uid)
                    }
                }
            }
            RowLayout {
                visible: masksOfHistory.count > 0
                RadioButton {
                    text: I18n.t("画像全体")
                    checked: Adjust.target === ""
                    onClicked: Adjust.setTarget("")
                }
            }
        }
    }

    Component {
        id: layerList
        ColumnLayout {
            spacing: 8
            Label {
                text: I18n.t("レイヤーは、その下の画像に重ねるもう1枚の画像です。レイヤーに入れた処理はレイヤーの画像だけにかかり、")
                      + I18n.t("描画モード（比較（明）・比較（暗）・スクリーン …）と不透明度で下の画像に重なります。目のアイコンで表示／非表示を切り替えられます。")
                color: Theme.secondary
                font.pixelSize: 11
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
            ListButton {
                text: I18n.t("今の画像を複製してレイヤーに")
                note: I18n.t("複製に処理をかけて元の画像と重ねます（例：星を強調して比較（明）、ぼかしてソフトライト）")
                iconName: "stack2"
                tint: Theme.stepColor("layer.group")
                enabled: Adjust.hasImage
                onClicked: Adjust.newLayer("")
            }
            ListButton {
                text: I18n.t("画像ファイルを重ねる…")
                note: I18n.t("別の画像（FITS・TIFF・RAW …）を比較（明）・比較（暗）などで重ねます（流星・星景の合成など）")
                iconName: "photo"
                tint: Theme.stepColor("layer.group")
                enabled: Adjust.hasImage
                onClicked: layerFileDialog.open()
            }
            // the layers of the history
            Rectangle { visible: Adjust.layers.length > 0; Layout.fillWidth: true; implicitHeight: 1; color: Theme.separator; Layout.topMargin: 4 }
            Label {
                visible: Adjust.layers.length > 0
                text: I18n.t("レイヤー（下にあるものほど上に重なります）")
                font.bold: true
            }
            Repeater {
                model: Adjust.layers
                delegate: RowLayout {
                    Layout.fillWidth: true
                    spacing: 4
                    opacity: modelData.enabled ? 1 : 0.55
                    IconButton {
                        iconName: modelData.enabled ? "eye" : "eyeSlash"
                        tint: Theme.text
                        iconSize: 15
                        onClicked: Adjust.toggle(modelData.uid)
                        tip: modelData.enabled ? I18n.t("非表示にする") : I18n.t("表示する")
                    }
                    RadioButton {
                        checkable: false  // (the binding stays: chosen again from the model)
                        checked: Adjust.target === modelData.uid
                        onClicked: Adjust.setTarget(Adjust.target === modelData.uid ? "" : modelData.uid)
                        ToolTip.visible: hovered
                        ToolTip.delay: 600
                        ToolTip.text: I18n.t("ここに処理を追加する")
                    }
                    ColumnLayout {
                        spacing: 0
                        Layout.fillWidth: true
                        Label { text: modelData.title; elide: Text.ElideRight; Layout.fillWidth: true }
                        Label {
                            text: modelData.summary
                            color: Theme.secondary
                            font.pixelSize: 10
                            elide: Text.ElideRight
                            Layout.fillWidth: true
                        }
                    }
                    IconButton {
                        iconName: "masks"
                        tint: modelData.mask !== "" && modelData.maskOn ? Theme.stepColor("mask.shape") : Theme.secondary
                        iconSize: 15
                        onClicked: listMaskMenu.popup()
                        tip: modelData.mask === "" ? I18n.t("レイヤーマスクを追加（重ねる範囲を限定）")
                             : I18n.t("レイヤーマスク: ") + modelData.maskName + (modelData.maskOn ? "" : I18n.t("（オフ）"))
                        LayerMaskMenu {
                            id: listMaskMenu
                            layerUid: modelData.uid
                            hasMask: modelData.mask !== ""
                            maskOn: modelData.maskOn
                        }
                    }
                    Button {
                        text: I18n.t("設定")
                        font.pixelSize: 11
                        onClicked: Adjust.edit(modelData.uid)
                    }
                }
            }
            RowLayout {
                visible: Adjust.layers.length > 0
                RadioButton {
                    text: I18n.t("画像全体（重ねたあと）")
                    checkable: false
                    checked: Adjust.target === ""
                    onClicked: Adjust.setTarget("")
                }
            }
        }
    }

    // ================================================================ the process being set up
    ColumnLayout {
        anchors.fill: parent
        spacing: 0
        visible: root.processActive

        RowLayout {
            Layout.fillWidth: true
            Layout.margins: 10
            spacing: 8
            IconButton {
                iconName: "chevronLeft"
                tint: Theme.text
                iconSize: 14
                onClicked: Adjust.cancel()
                tip: I18n.t("キャンセルして一覧へ戻る")
            }
            Icon {
                name: Catalog.componentIcon(Adjust.activeId)
                color: Theme.stepColor(Adjust.activeId)
                implicitWidth: 20
                implicitHeight: 20
            }
            Label {
                text: Adjust.activeTitle
                font.pixelSize: 17
                font.bold: true
                elide: Text.ElideRight
                Layout.fillWidth: true
            }
        }
        Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.separator }

        ScrollView {
            id: editScroll
            Layout.fillWidth: true
            Layout.fillHeight: true
            contentWidth: availableWidth
            clip: true
            ColumnLayout {
                x: 12
                width: editScroll.availableWidth - 24
                spacing: 12
                Item { implicitHeight: 2 }
                readonly property string cid: Adjust.activeId
                readonly property bool isMask: cid === "mask.shape" || cid === "mask.create"
                readonly property bool isCrop: cid === "geometry.crop"

                readonly property bool isLayerSettings: cid === "layer.group"
                readonly property bool isLayerMask: Adjust.editingLayerMask !== ""
                RowLayout {
                    visible: Adjust.editing
                    Layout.fillWidth: true
                    spacing: 6
                    Icon { name: "pencilCircleFill"; color: Theme.stepColor(Adjust.activeId); implicitWidth: 15; implicitHeight: 15; Layout.alignment: Qt.AlignTop }
                    Label {
                        text: parent.parent.isLayerSettings
                              ? I18n.t("レイヤーの設定を変更しています。「変更を適用」で重ね方と後に続く処理を再計算します")
                              : I18n.t("履歴の処理を再調整しています。「変更を適用」で後に続く処理も再計算します")
                        color: Theme.stepColor(Adjust.activeId)
                        font.pixelSize: 11
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }
                }
                TargetBanner {
                    visible: !Adjust.editing && Adjust.target !== "" && !parent.isMask && !parent.isCrop && !parent.isLayerSettings
                }
                Label {
                    text: root.activeComp ? root.activeComp.description : ""
                    color: Theme.secondary
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
                RowLayout {
                    visible: Adjust.activeInMask
                    spacing: 6
                    Icon { name: "masks"; color: Theme.failure; implicitWidth: 14; implicitHeight: 14 }
                    Label { text: I18n.t("マスクの部分だけに適用されます（赤い部分）"); color: Theme.failure; font.pixelSize: 11 }
                }
                // a process inside a layer: the preview shows the layer blended onto the image below
                RowLayout {
                    visible: Adjust.editing && Adjust.activeLayerTitle !== ""
                    Layout.fillWidth: true
                    spacing: 6
                    Icon { name: "layers"; color: Theme.stepColor("layer.group"); implicitWidth: 14; implicitHeight: 14; Layout.alignment: Qt.AlignTop }
                    Label {
                        text: I18n.t("レイヤー「%@」の画像に適用されます（表示はレイヤーを重ねた結果）", [Adjust.activeLayerTitle])
                        color: Theme.stepColor("layer.group")
                        font.pixelSize: 11
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }
                }
                Label {
                    visible: parent.isLayerSettings
                    text: I18n.t("比べる表示の「前」はレイヤーを重ねる前の画像、「後」は重ねた結果です。")
                    color: Theme.secondary
                    font.pixelSize: 10
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
                LayerMaskBox {
                    visible: parent.isLayerSettings && Adjust.editing && entry !== null
                    entry: {
                        for (const l of Adjust.layers) if (l.uid === Adjust.editingId) return l
                        return null
                    }
                }
                RowLayout {
                    visible: parent.isLayerMask
                    Layout.fillWidth: true
                    spacing: 6
                    Icon { name: "masks"; color: Theme.stepColor("layer.group"); implicitWidth: 14; implicitHeight: 14; Layout.alignment: Qt.AlignTop }
                    Label {
                        text: {
                            for (const l of Adjust.layers)
                                if (l.uid === Adjust.editingLayerMask)
                                    return I18n.t("レイヤー「%@」を重ねる範囲です（赤い部分にだけ重なります）。星マスク・明るさの範囲は、レイヤーの元の画像（レイヤーの中の処理の前）から作ります。", [l.title])
                            return ""
                        }
                        color: Theme.stepColor("layer.group")
                        font.pixelSize: 11
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }
                }

                Loader {
                    Layout.fillWidth: true
                    sourceComponent: parent.cid === "mask.shape" ? maskShapeEditor
                                   : parent.cid === "geometry.crop" ? cropEditor
                                   : parent.cid === "repair.heal" ? healEditor
                                   : genericEditor
                }
                Item { implicitHeight: 6 }
            }
        }
        Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.separator }
        RowLayout {
            Layout.fillWidth: true
            Layout.margins: 10
            Button { text: I18n.t("キャンセル"); onClicked: Adjust.cancel() }
            Item { Layout.fillWidth: true }
            Button { text: I18n.t("初期値"); onClicked: Adjust.resetParams() }
            Button {
                highlighted: true
                text: Adjust.editingLayerMask !== "" ? I18n.t("レイヤーマスクを設定")
                      : Adjust.editing ? I18n.t("変更を適用")
                      : (Adjust.activeId === "mask.shape" || Adjust.activeId === "mask.create") ? I18n.t("マスクを追加")
                      : Adjust.activeId === "layer.group" ? I18n.t("レイヤーを追加")
                      : Adjust.activeId === "geometry.crop" ? I18n.t("切り抜く") : I18n.t("適用")
                onClicked: Adjust.apply()
            }
        }
    }

    // the settings of most processes (tone curve, levels and transfer curves like the macOS app)
    Component {
        id: genericEditor
        ColumnLayout {
            id: ge
            spacing: 10
            readonly property string cid: Adjust.activeId
            readonly property var comp: Catalog.component(cid)
            // a layer: the file only when the image is a file (as the macOS app)
            readonly property string layerSource: { Adjust.revision; return cid === "layer.group" ? Adjust.value(0, "source") : "" }
            readonly property var specs: !comp || !comp.params ? []
                                         : cid === "layer.group" && layerSource !== "file" ? comp.params.filter(s => s.key !== "path")
                                         : comp.params
            LevelsEditor {
                visible: ge.cid === "tone.levels"
                Layout.fillWidth: true
                target: Adjust
                histogram: Adjust.inputHistogram
                autoAvailable: true
                onAutoRequested: function(linked) { Adjust.autoLevels(linked) }
            }
            TransferCurve {
                visible: ge.cid !== "tone.levels" && ge.cid !== "tone.curves" && Adjust.curves.length === 4
                         && Adjust.curves[0].length > 1
                Layout.fillWidth: true
                Layout.preferredHeight: 170
                curves: Adjust.curves
                histogram: Adjust.inputHistogram
            }
            RowLayout {
                visible: ge.specs.some(s => s.key === "point")
                spacing: 6
                Icon { name: "cursor"; color: Theme.secondary; implicitWidth: 14; implicitHeight: 14 }
                Label {
                    text: I18n.t("画像をクリックすると、その場所の明るさを指定できます")
                    color: Theme.secondary
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
            }
            RowLayout {
                visible: ge.cid === "repair.pixelmap"
                spacing: 6
                Icon { name: "cursor"; color: Theme.secondary; implicitWidth: 14; implicitHeight: 14 }
                Label {
                    text: I18n.t("画像をクリックすると、その画素を欠陥画素として追加します（拡大すると正確に指定できます）")
                    color: Theme.secondary
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
            }
            Section {
                visible: ge.cid !== "tone.levels" && ge.specs.some(s => s.type !== 8 || s.key === "curve")
                Layout.fillWidth: true
                Repeater {
                    model: ge.cid !== "tone.levels" ? ge.specs : []
                    delegate: ParamEditor {
                        spec: modelData
                        target: Adjust
                        histogram: Adjust.inputHistogram
                        Layout.fillWidth: true
                    }
                }
            }
            Label {
                visible: ge.specs.length === 0
                text: I18n.t("設定項目はありません")
                color: Theme.secondary
            }
        }
    }

    // スマート補修: the places to repair are painted on the image
    Component {
        id: healEditor
        ColumnLayout {
            id: he
            spacing: 10
            readonly property var comp: Catalog.component("repair.heal")
            readonly property bool painted: { Adjust.revision; return Adjust.value(-1, "strokes") !== "" }
            function spec(key) {
                for (const s of comp.params) if (s.key === key) return s
                return null
            }
            Segmented {
                Layout.fillWidth: true
                stretch: true
                model: [{ value: "paint", text: I18n.t("塗る") }, { value: "erase", text: I18n.t("消す") }]
                current: Adjust.maskTool === "erase" ? "erase" : "paint"
                onActivated: function(v) { Adjust.maskTool = v }
            }
            RowLayout {
                spacing: 6
                Icon { name: "bandage"; color: Theme.secondary; implicitWidth: 14; implicitHeight: 14; Layout.alignment: Qt.AlignTop }
                Label {
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    color: Theme.secondary
                    font.pixelSize: 11
                    text: Files.mobile
                          ? I18n.t("直したい部分（人工衛星の軌跡・ゴミ・ホットピクセルなど）を画像の上で 1 本の指でなぞります。2 本の指で拡大・移動できます")
                          : I18n.t("直したい部分（人工衛星の軌跡・ゴミ・ホットピクセルなど）を画像の上でなぞります（Alt を押しながらで消す）。拡大すると細かく塗れます")
                }
            }
            CheckBox {
                text: I18n.t("補修した場所（なぞった軌跡）を表示")
                checked: Adjust.showRepairStrokes
                onToggled: Adjust.showRepairStrokes = checked
            }
            Section {
                title: I18n.t("ブラシ")
                Layout.fillWidth: true
                ParamEditor { spec: he.spec("brushSize"); target: Adjust; Layout.fillWidth: true }
                ParamEditor { spec: he.spec("brushFeather"); target: Adjust; Layout.fillWidth: true }
                Flow {
                    Layout.fillWidth: true
                    spacing: 8
                    Button { text: I18n.t("最後の描画を取り消す"); enabled: he.painted; onClicked: Adjust.undoStroke() }
                    Button { text: I18n.t("描画をすべて消す"); enabled: he.painted; onClicked: Adjust.setValue(-1, "strokes", "") }
                }
            }
            Section {
                title: I18n.t("仕上がり")
                Layout.fillWidth: true
                ParamEditor { spec: he.spec("noise"); target: Adjust; Layout.fillWidth: true }
            }
            Label {
                visible: Adjust.activeInMask && !he.painted
                text: I18n.t("塗らずに適用すると、マスクの部分を補修します")
                color: Theme.secondary
                font.pixelSize: 11
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
        }
    }

    // a mask drawn on the image: shape, brush, how it acts, numbers
    Component {
        id: maskShapeEditor
        ColumnLayout {
            id: ms
            spacing: 10
            readonly property var comp: Catalog.component("mask.shape")
            readonly property string shape: { Adjust.revision; return Adjust.value(-1, "shape") }
            function spec(key) {
                for (const s of comp.params) if (s.key === key) return s
                return null
            }
            Segmented {
                Layout.fillWidth: true
                stretch: true
                model: [{ value: "ellipse", text: I18n.t("楕円") }, { value: "rect", text: I18n.t("矩形") },
                        { value: "linear", text: I18n.t("線形") }, { value: "brush", text: I18n.t("ブラシ") }]
                current: ms.shape
                onActivated: function(v) { Adjust.setValue(-1, "shape", v) }
            }
            Segmented {
                Layout.fillWidth: true
                stretch: true
                model: ms.shape === "brush"
                       ? [{ value: "paint", text: I18n.t("塗る") }, { value: "erase", text: I18n.t("消す") }]
                       : [{ value: "shape", text: I18n.t("形を編集") }, { value: "paint", text: I18n.t("ブラシで塗る") },
                          { value: "erase", text: I18n.t("ブラシで消す") }]
                current: Adjust.maskTool
                onActivated: function(v) { Adjust.maskTool = v }
            }
            RowLayout {
                spacing: 6
                Icon { name: "cursor"; color: Theme.secondary; implicitWidth: 14; implicitHeight: 14; Layout.alignment: Qt.AlignTop }
                Label {
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    color: Theme.secondary
                    font.pixelSize: 11
                    text: ms.shape === "brush" || Adjust.maskTool !== "shape"
                          ? I18n.t("画像の上をドラッグして塗ります（Alt を押しながらで反対の操作）。大きさ・ぼかしは下で変えられます")
                          : ms.shape === "linear"
                            ? I18n.t("● 始点（効果 100%）と ○ 終点（効果 0%）をドラッグ。中央の点で全体を移動します")
                            : ms.shape === "rect"
                              ? I18n.t("中をドラッグで移動、四辺の点で大きさ（Shift で正方形）、上の ○ で回転（Shift で 15° 単位）")
                              : I18n.t("中をドラッグで移動、四方の点で大きさ（Shift で正円）、上の ○ で回転（Shift で 15° 単位）")
                }
            }
            Section {
                title: I18n.t("形")
                visible: ms.shape === "ellipse" || ms.shape === "rect"
                Layout.fillWidth: true
                ParamEditor { spec: ms.spec("feather"); target: Adjust; Layout.fillWidth: true }
                ParamEditor { spec: ms.spec("angle"); target: Adjust; Layout.fillWidth: true }
            }
            Section {
                title: I18n.t("ブラシ")
                visible: ms.shape === "brush" || Adjust.maskTool !== "shape"
                Layout.fillWidth: true
                ParamEditor { spec: ms.spec("brushSize"); target: Adjust; Layout.fillWidth: true }
                ParamEditor { spec: ms.spec("brushFeather"); target: Adjust; Layout.fillWidth: true }
                ParamEditor { spec: ms.spec("brushFlow"); target: Adjust; Layout.fillWidth: true }
                RowLayout {
                    readonly property bool has: { Adjust.revision; return Adjust.value(-1, "strokes") !== "" }
                    Button { text: I18n.t("最後の描画を取り消す"); enabled: parent.has; onClicked: Adjust.undoStroke() }
                    Button { text: I18n.t("描画をすべて消す"); enabled: parent.has; onClicked: Adjust.setValue(-1, "strokes", "") }
                }
            }
            Section {
                title: I18n.t("効き方")
                Layout.fillWidth: true
                ParamEditor { spec: ms.spec("invert"); target: Adjust; Layout.fillWidth: true }
                ParamEditor { spec: ms.spec("amount"); target: Adjust; Layout.fillWidth: true }
            }
            Section {
                title: I18n.t("数値で指定")
                visible: ms.shape !== "brush"
                Layout.fillWidth: true
                Repeater {
                    model: ms.shape === "linear" ? ["x1", "y1", "x2", "y2"] : ["cx", "cy", "rx", "ry"]
                    delegate: ParamEditor {
                        spec: ms.spec(modelData)
                        target: Adjust
                        Layout.fillWidth: true
                    }
                }
            }
        }
    }

    // crop and rotation: the frame is dragged on the image
    Component {
        id: cropEditor
        GridLayout {
            id: ce
            columns: 1
            rowSpacing: 10
            readonly property bool phone: ApplicationWindow.window !== null && ApplicationWindow.window.compact === true
            readonly property var comp: Catalog.component("geometry.crop")
            function spec(key) {
                for (const s of comp.params) if (s.key === key) return s
                return null
            }
            function num(key) { Adjust.revision; const v = parseFloat(Adjust.value(-1, key)); return isNaN(v) ? 0 : v }
            function fmt(d) { return Number(d).toFixed(4).replace(/0+$/, "").replace(/\.$/, "") }
            readonly property bool inside: { Adjust.revision; return CropMath.isInside(Adjust.value(-1, "inside")) }
            function rect() { return CropMath.read(k => Adjust.value(-1, k), imageW, imageH) }
            function store(v) { for (const k in v) Adjust.setValue(-1, k, Number(v[k]).toFixed(k === "angle" ? 2 : 6)) }
            function setAspect(v) {
                Adjust.setValue(-1, "aspect", v)
                const r = CropMath.ratio(v, imageW, imageH)
                if (r > 0) store(CropMath.withRatio(rect(), r, imageW, imageH, inside))
            }
            // the angle within 45° of the nearest quarter turn
            readonly property real quarter: Math.round(num("angle") / 90) * 90
            readonly property real fine: num("angle") - quarter
            function turn(deg) { store(CropMath.turned(rect(), deg, imageW, imageH, inside)) }
            readonly property real imageW: Adjust.beforeImage ? Adjust.beforeImage.width : 1
            readonly property real imageH: Adjust.beforeImage ? Adjust.beforeImage.height : 1
            ColumnLayout {  // phones: the picture of the result here, not over the frame (as on iPhone)
                Layout.row: 0
                visible: ce.phone
                Layout.fillWidth: true
                spacing: 4
                Label { text: I18n.t("仕上がりのプレビュー"); font.pixelSize: 11; font.bold: true; color: Theme.secondary }
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 150
                    radius: 6
                    color: Qt.rgba(0, 0, 0, 0.85)
                    AstroImageView {
                        anchors.fill: parent
                        anchors.margins: 4
                        fillColor: "black"
                        image: ce.phone ? Adjust.afterImage : null
                        enabled: false
                    }
                }
            }
            RowLayout {
                Layout.row: 1
                spacing: 6
                Icon { name: "crop"; color: Theme.secondary; implicitWidth: 14; implicitHeight: 14; Layout.alignment: Qt.AlignTop }
                Label {
                    text: ce.phone ? I18n.t("画像の上で枠をドラッグ：中で移動、角・辺で大きさ、角の外の曲がった矢印で回転")
                                   : I18n.t("画像の上で枠をドラッグ：中で移動、角・辺で大きさ、角の外の曲がった矢印か枠の外で回転（Shift で 5° 単位）")
                    color: Theme.secondary
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
            }
            Section {
                Layout.row: ce.phone ? 3 : 2
                title: I18n.t("範囲")
                Layout.fillWidth: true
                RowLayout {  // 縦横比: the frame takes the ratio at once
                    Layout.fillWidth: true
                    Label { text: ce.spec("aspect").label; Layout.fillWidth: true; elide: Text.ElideRight }
                    ComboBox {
                        model: ce.spec("aspect").options
                        textRole: "label"
                        valueRole: "value"
                        implicitContentWidthPolicy: ComboBox.WidestTextWhenCompleted
                        currentIndex: {
                            Adjust.revision
                            const v = Adjust.value(-1, "aspect")
                            for (let i = 0; i < model.length; ++i) if (model[i].value === v) return i
                            return 0
                        }
                        onActivated: ce.setAspect(currentValue)
                    }
                }
                CheckBox {
                    text: ce.spec("inside").label
                    checked: ce.inside
                    onToggled: {
                        Adjust.setValue(-1, "inside", checked ? "1" : "0")
                        if (checked) ce.store(CropMath.values(ce.rect(), ce.imageW, ce.imageH, true))
                    }
                }
                RowLayout {
                    Label { text: I18n.t("切り抜き後の大きさ"); Layout.fillWidth: true }
                    Label {
                                                text: { Adjust.revision
                                return Math.round(ce.num("w") * ce.imageW) + " × " + Math.round(ce.num("h") * ce.imageH) + " px" }
                        color: Theme.secondary
                    }
                }
            }
            Section {
                Layout.row: ce.phone ? 2 : 3
                title: I18n.t("回転")
                Layout.fillWidth: true
                RowLayout {
                    Label { text: I18n.t("傾きの補正"); Layout.fillWidth: true }
                    Label { text: ce.fine.toFixed(2) + "°"; color: Theme.secondary }
                }
                Slider {
                    id: fineSlider
                    Layout.fillWidth: true
                    from: -45
                    to: 45
                    Binding on value { value: ce.fine; when: !fineSlider.pressed; restoreMode: Binding.RestoreNone }
                    property real around: 0
                    onPressedChanged: if (pressed) around = ce.quarter
                    onMoved: ce.turn((Files.mobile ? ce.quarter : around) + (Math.abs(value) < 0.3 ? 0 : Math.min(44.99, Math.max(-44.99, value))))
                    onDoubleTapped: ce.turn(ce.quarter)
                }
                RowLayout {
                    Button { text: I18n.t("左に 90°"); onClicked: ce.store(CropMath.quarter(ce.rect(), false, ce.imageW, ce.imageH, ce.inside)) }
                    Button { text: I18n.t("右に 90°"); onClicked: ce.store(CropMath.quarter(ce.rect(), true, ce.imageW, ce.imageH, ce.inside)) }
                }
                ParamEditor { spec: ce.spec("flipH"); target: Adjust; Layout.fillWidth: true }
                ParamEditor { spec: ce.spec("flipV"); target: Adjust; Layout.fillWidth: true }
            }
            Label {
                Layout.row: 4
                text: I18n.t("回転・反転の結果は「切り抜く」で画像に反映され、あとから履歴で再調整できます。")
                color: Theme.secondary
                font.pixelSize: 11
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
        }
    }

    OpenDialog {
        id: layerFileDialog
        title: I18n.t("レイヤーとして重ねる画像（FITS・TIFF・カメラRAW・DNG・JPEG・PNG）を選んでください")
        nameFilters: Files.nameFilters
                     ? [I18n.t("画像") + " (" + Catalog.extensions.map(e => "*." + e).concat(Catalog.extensions.map(e => "*." + e.toUpperCase())).join(" ") + ")",
                        I18n.t("すべてのファイル") + " (*)"]
                     : []
        // (phones: a document of another app is copied into the app's storage first)
        onAccepted: Files.importFile(selectedFile, function(path) { Adjust.newLayer(Files.toUrl(path)) })
    }
    OpenDialog {
        id: importDialog
        title: I18n.t("読み込み…")
        nameFilters: Files.nameFilters ? [I18n.t("処理セット") + " (*.json *.astroset)", I18n.t("すべてのファイル") + " (*)"] : []
        onAccepted: Adjust.importLibrary(selectedFile)
    }
    FileDialog {
        id: exportSetDialog
        property int index: -1
        title: I18n.t("ファイルに書き出す…")
        fileMode: FileDialog.SaveFile
        defaultSuffix: "json"
        nameFilters: [I18n.t("処理セット") + " (*.json)"]
        onAccepted: Adjust.exportLibrary(index, selectedFile)
    }
}
