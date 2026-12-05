// The sequence of processes and the run panel
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore

Pane {
    id: root
    signal outputFolderRequested()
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
                color: pal.highlight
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
                    color: Qt.lighter(pal.window, 1.2)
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
                    padding: 8
                    highlighted: Studio.selected === index
                    onClicked: Studio.selected = index
                    onPressAndHold: stepMenu.popup()
                    background: Rectangle {
                        radius: 6
                        color: box.highlighted ? Qt.rgba(pal.highlight.r, pal.highlight.g, pal.highlight.b, 0.35)
                                               : (box.hovered ? Qt.lighter(pal.window, 1.25) : Qt.lighter(pal.window, 1.12))
                        border.color: box.highlighted ? pal.highlight : Qt.lighter(pal.window, 1.4)
                    }
                    TapHandler {
                        acceptedButtons: Qt.RightButton
                        onTapped: stepMenu.popup()
                    }
                    contentItem: RowLayout {
                        spacing: 8
                        StatusIcon { status: modelData.status }
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 1
                            Label {
                                text: modelData.name
                                font.bold: true
                                elide: Text.ElideRight
                                opacity: modelData.enabled ? 1 : 0.45
                                font.strikeout: !modelData.enabled
                                Layout.fillWidth: true
                            }
                            Label {
                                text: modelData.summary
                                visible: text !== ""
                                font.pixelSize: 11
                                opacity: 0.6
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                            }
                        }
                        CheckBox {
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
            color: Qt.darker(pal.window, 1.12)
            ColumnLayout {
                id: runPanel
                x: 10
                y: 10
                width: parent.width - 20
                spacing: 8
                RowLayout {
                    Layout.fillWidth: true
                    Label {
                        text: Studio.outputDirectory === "" ? I18n.t("出力フォルダ未設定") : Studio.outputDirectory
                        elide: Text.ElideMiddle
                        opacity: Studio.outputDirectory === "" ? 0.6 : 1
                        Layout.fillWidth: true
                        ToolTip.visible: outHover.hovered && Studio.outputDirectory !== ""
                        ToolTip.text: Studio.outputDirectory
                        HoverHandler { id: outHover }
                    }
                    Button {
                        text: I18n.t("変更…")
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

    ComponentPicker { id: picker }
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
            color: Qt.lighter(connectorPal.window, 1.5)
        }
        SystemPalette { id: connectorPal }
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
        SystemPalette { id: statusPal }
        implicitWidth: 18
        implicitHeight: 18
        BusyIndicator {
            anchors.fill: parent
            running: status === 1
            visible: running
        }
        Label {
            anchors.centerIn: parent
            visible: status >= 2
            text: status === 2 ? "✓" : (status === 3 ? "–" : "✕")
            color: status === 2 ? "#4cd964" : (status === 3 ? statusPal.text : "#ff5a50")
            font.bold: true
            ToolTip.visible: statusHover.hovered
            ToolTip.text: status === 2 ? I18n.t("完了") : (status === 3 ? I18n.t("スキップ") : I18n.t("エラー"))
            HoverHandler { id: statusHover }
        }
    }
}
