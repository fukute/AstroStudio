// The sequence of processes and the run panel
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore

Pane {
    id: root
    signal outputFolderRequested()
    signal stepClicked()  // (phones: then the settings of the step)
    padding: 0

    SystemPalette { id: pal }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // header
        RowLayout {
            Layout.fillWidth: true
            Layout.margins: 10
            Label {
                text: I18n.t("処理シーケンス")
                font.bold: true
            }
            Rectangle {
                visible: Studio.running
                radius: 4
                color: Theme.accent
                implicitWidth: runningLabel.implicitWidth + 10
                implicitHeight: runningLabel.implicitHeight + 4
                Label {
                    id: runningLabel
                    anchors.centerIn: parent
                    text: I18n.t("実行中")
                    color: "white"
                    font.pixelSize: 11
                    font.bold: true
                }
            }
            Item { Layout.fillWidth: true }
            ToolButton {
                text: "⋯"
                onClicked: flowMenu.popup()
                ToolTip.visible: hovered
                ToolTip.text: I18n.t("処理フロー")
                Menu {
                    id: flowMenu
                    MenuItem { text: I18n.t("処理フローを開く…"); onTriggered: flowDialogs.openFlow() }
                    MenuItem { text: I18n.t("処理フローを保存…"); onTriggered: flowDialogs.saveFlow() }
                    MenuSeparator {}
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
                }
            }
        }

        // steps
        ListView {
            id: list
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            spacing: 0
            model: Studio.steps
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar {}
            // the selected box stays in view (selected from the menu, a new step …)
            Connections {
                target: Studio
                function onSelectedChanged() {
                    if (Studio.selected >= 0) list.positionViewAtIndex(Studio.selected, ListView.Contain)
                }
            }

            header: Item {
                width: list.width
                height: 34
                Rectangle {
                    anchors.centerIn: parent
                    anchors.verticalCenterOffset: 4
                    radius: height / 2
                    width: startLabel.implicitWidth + 24
                    height: 24
                    color: Theme.panel
                    border.color: Theme.separator
                    Label {
                        id: startLabel
                        anchors.centerIn: parent
                        text: "⚑ " + I18n.t("開始")
                        font.pixelSize: 12
                    }
                }
            }

            delegate: Column {
                width: ListView.view.width
                StepConnector { onInsert: picker.openAt(index) }
                ItemDelegate {
                    id: box
                    width: parent.width - 20
                    x: 10
                    padding: 0
                    readonly property color tint: Theme.stepColor(modelData.componentId)
                    readonly property bool selected: Studio.selected === index
                    readonly property int status: modelData.status
                    function tinted(a) { return Qt.rgba(box.tint.r, box.tint.g, box.tint.b, a) }
                    onClicked: { Studio.selected = index; root.stepClicked() }
                    onPressAndHold: stepMenu.popup()
                    // the boxes of the macOS app: a stripe and a number in the color of the process, the state as fill
                    background: Rectangle {
                        radius: 7
                        color: Theme.panel
                        border.width: box.selected ? 2 : 1
                        border.color: box.selected ? Theme.accent
                                                   : (box.status === 1 ? box.tint : box.tinted(modelData.enabled ? 0.55 : 0.25))
                        Rectangle {
                            anchors.fill: parent
                            radius: 7
                            color: box.status === 1 ? box.tinted(0.22)
                                 : box.status === 2 ? box.tinted(0.07)
                                 : box.status === 4 ? Qt.rgba(Theme.failure.r, Theme.failure.g, Theme.failure.b, 0.15)
                                 : (box.hovered ? box.tinted(0.05) : "transparent")
                        }
                    }
                    TapHandler {
                        acceptedButtons: Qt.RightButton
                        onTapped: stepMenu.popup()
                    }
                    contentItem: RowLayout {
                        spacing: 7
                        Rectangle {
                            Layout.fillHeight: true
                            Layout.topMargin: 2
                            Layout.bottomMargin: 2
                            Layout.leftMargin: 2
                            implicitWidth: 4
                            radius: 2
                            color: box.tinted(modelData.enabled ? 0.9 : 0.35)
                        }
                        Rectangle {
                            implicitWidth: 18
                            implicitHeight: 18
                            radius: 9
                            color: modelData.enabled ? box.tinted(0.9) : Qt.rgba(0.5, 0.5, 0.5, 0.4)
                            Label {
                                anchors.centerIn: parent
                                text: index + 1
                                color: "white"
                                font.pixelSize: 10
                                font.bold: true
                            }
                        }
                        ColumnLayout {
                            Layout.fillWidth: true
                            Layout.topMargin: 6
                            Layout.bottomMargin: 6
                            spacing: 1
                            Label {
                                text: modelData.name
                                font.pixelSize: 12
                                font.weight: Font.DemiBold
                                elide: Text.ElideRight
                                font.strikeout: !modelData.enabled
                                opacity: modelData.enabled ? 1 : 0.6
                                Layout.fillWidth: true
                            }
                            Label {
                                text: modelData.summary !== "" ? modelData.summary : modelData.categoryTitle
                                color: Theme.secondary
                                font.pixelSize: 11
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                            }
                        }
                        StatusIcon { status: box.status }
                        CheckBox {
                            Layout.rightMargin: 2
                            checked: modelData.enabled
                            onToggled: Studio.setEnabled(index, checked)
                            ToolTip.visible: hovered
                            ToolTip.text: I18n.t("この処理を実行する")
                        }
                    }
                    Menu {
                        id: stepMenu
                        MenuItem {
                            text: modelData.enabled ? I18n.t("無効にする") : I18n.t("有効にする")
                            onTriggered: Studio.setEnabled(index, !modelData.enabled)
                        }
                        MenuItem {
                            text: I18n.t("上へ移動")
                            enabled: index > 0
                            onTriggered: Studio.moveStep(index, index - 1)
                        }
                        MenuItem {
                            text: I18n.t("下へ移動")
                            enabled: index < Studio.steps.length - 1
                            onTriggered: Studio.moveStep(index, index + 1)
                        }
                        MenuSeparator {}
                        MenuItem {
                            text: I18n.t("削除")
                            onTriggered: Studio.removeStep(index)
                        }
                    }
                }
            }

            footer: Column {
                width: list.width
                StepConnector { onInsert: picker.openAt(Studio.steps.length) }
                Button {
                    x: 10
                    width: parent.width - 20
                    text: "+ " + I18n.t("処理を追加")
                    flat: true
                    onClicked: picker.openAt(Studio.steps.length)
                }
                Item { width: 1; height: 12 }
            }
        }

        // run panel
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: runPanel.implicitHeight + 20
            color: Theme.sidebar
            ColumnLayout {
                id: runPanel
                x: 10
                y: 10
                width: parent.width - 20
                spacing: 8
                RowLayout {
                    Layout.fillWidth: true
                    Label {
                        // (phones: the app's folder — open the results in Image Adjustment to save them elsewhere)
                        text: Files.mobile ? Files.appFolderTitle
                                           : Studio.outputDirectory === "" ? I18n.t("出力フォルダ未設定") : Studio.outputDirectory
                        elide: Files.mobile ? Text.ElideNone : Text.ElideMiddle
                        wrapMode: Files.mobile ? Text.Wrap : Text.NoWrap
                        opacity: Studio.outputDirectory === "" || Files.mobile ? 0.6 : 1
                        Layout.fillWidth: true
                        ToolTip.visible: outHover.hovered && Studio.outputDirectory !== ""
                        ToolTip.text: Studio.outputDirectory
                        HoverHandler { id: outHover }
                    }
                    Button {
                        text: I18n.t("変更…")
                        visible: !Files.mobile
                        onClicked: root.outputFolderRequested()
                    }
                }
                Label { text: I18n.t("同じ名前のファイル:"); opacity: 0.7 }
                RowLayout {
                    Layout.fillWidth: true
                    ComboBox {
                        Layout.fillWidth: true
                        model: Studio.outputModes
                        textRole: "title"
                        valueRole: "id"
                        currentIndex: {
                            Studio.revision
                            const m = Studio.outputMode
                            for (let i = 0; i < Studio.outputModes.length; ++i)
                                if (Studio.outputModes[i].id === m) return i
                            return 0
                        }
                        onActivated: Studio.outputMode = currentValue
                    }
                }
                ProgressBar {
                    visible: Studio.running
                    value: Studio.progress
                    Layout.fillWidth: true
                }
                Button {
                    Layout.fillWidth: true
                    highlighted: !Studio.running
                    text: Studio.running ? "■ " + I18n.t("中止") : "▶ " + I18n.t("シーケンスを実行")
                    onClicked: Studio.running ? Studio.cancel() : Studio.run()
                }
            }
        }
    }

    ComponentPicker {
        id: picker
        onPicked: function(componentId, position) { Studio.insertStep(componentId, position) }
    }
    FlowDialogs { id: flowDialogs }

    // the line between two boxes: a "+" inserts a process there
    component StepConnector: Item {
        id: connector
        signal insert()
        width: parent ? parent.width : 0
        height: 22
        Rectangle {
            width: 2
            height: parent.height
            anchors.horizontalCenter: parent.horizontalCenter
            color: Theme.separator
        }
        RoundButton {
            anchors.centerIn: parent
            width: 20
            height: 20
            padding: 0
            text: "+"
            font.pixelSize: 12
            opacity: hovered ? 1 : (connectorHover.hovered ? 0.8 : 0)
            onClicked: connector.insert()
            ToolTip.visible: hovered
            ToolTip.text: I18n.t("ここに処理を挿入")
        }
        HoverHandler { id: connectorHover }
    }

    component StatusIcon: Item {
        id: statusIcon
        property int status: 0
        implicitWidth: 18
        implicitHeight: 18
        BusyIndicator {
            anchors.fill: parent
            running: status === 1
            visible: running
        }
        // done: a green disc with ✓, skipped: a ring with –, failed: a red disc with ✕ (the SF Symbols of macOS)
        Rectangle {
            anchors.centerIn: parent
            visible: status >= 2
            width: 16
            height: 16
            radius: 8
            color: status === 2 ? Theme.success : (status === 3 ? "transparent" : Theme.failure)
            border.width: status === 3 ? 1.5 : 0
            border.color: Theme.secondary
            Label {
                anchors.centerIn: parent
                text: status === 2 ? "✓" : (status === 3 ? "–" : "✕")
                color: status === 3 ? Theme.secondary : "white"
                font.pixelSize: 10
                font.bold: true
            }
            ToolTip.visible: statusHover.hovered
            ToolTip.text: status === 2 ? I18n.t("完了") : (status === 3 ? I18n.t("スキップ") : I18n.t("エラー"))
            HoverHandler { id: statusHover }
        }
    }
}
