// The photos of the time-lapse (TLFrameTable of the macOS app): keyframe, number, file, time, exposure, the
// measured brightness and the corrections (Holy Grail, transition, deflicker) and the result, in EV
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore

Rectangle {
    id: root
    color: Theme.panel

    // how much of each photo is shown: 0 the name only, 1 two lines (as on iPhone), 2 all columns
    property int detail: Number(Theme.kept("timelapseTable", Files.mobile ? 1 : 2))
    TextMetrics { id: nameSize; font.pixelSize: 11; text: { Timelapse.frameCount; return Timelapse.longestName } }
    readonly property var widths: [22, 34, Math.max(100, Math.min(260, nameSize.width + 10)), 58, 124, 46, 44, 44, 58, 46]
    readonly property var titles: ["◆", "#", I18n.t("ファイル"), I18n.t("時刻"), I18n.t("露出"), I18n.t("測定"), "HG",
                                   I18n.t("移行"), I18n.t("デフリッカー"), I18n.t("結果")]
    readonly property color cMeasured: "#8e8e93"
    readonly property color cHG: "#ff9500"
    readonly property color cTransition: "#af52de"
    readonly property color cDeflicker: "#0a84ff"
    readonly property color cResult: "#34c759"
    readonly property color cKey: "#ffcc00"

    readonly property int rowHeight: Files.mobile ? 36 : 22  // (a finger)
    component Cell: Label {
        height: root.rowHeight
        font.pixelSize: 11
        font.family: "monospace"
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
        rightPadding: 4
    }

    function ev(v) { return v === undefined || v === null ? "—" : (v >= 0 ? "+" : "") + Number(v).toFixed(2) }
    function corr(v) { return v === undefined || v === null ? "—" : Math.abs(v) < 0.005 ? "0" : ev(v) }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0
        // what is shown: the keyframes only, how much of each photo
        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 8
            Layout.rightMargin: 4
            spacing: 4
            Label {
                text: Timelapse.keyframesOnly ? I18n.t("キーフレーム %@ 枚", [Timelapse.keyframes.length]) : I18n.t("写真 %@ 枚", [Timelapse.frameCount])
                font.pixelSize: 11
                font.bold: true
                color: Theme.secondary
                elide: Text.ElideRight
                Layout.fillWidth: true
            }
            IconButton {
                iconName: "funnel"
                iconSize: 15
                implicitHeight: 26
                tint: Timelapse.keyframesOnly ? Theme.accent : Theme.secondary
                on: Timelapse.keyframesOnly
                onClicked: Timelapse.keyframesOnly = !Timelapse.keyframesOnly
                tip: I18n.t("キーフレームだけを表示")
            }
            IconButton {
                iconName: "ellipsis"
                iconSize: 15
                implicitHeight: 26
                tint: Theme.secondary
                onClicked: detailMenu.popup()
                tip: I18n.t("表示する量")
                Menu {
                    id: detailMenu
                    component Choice: MenuItem {
                        property int level
                        checkable: true
                        checked: root.detail === level
                        onTriggered: { root.detail = level; Theme.keep("timelapseTable", level) }
                    }
                    Choice { level: 0; text: I18n.t("ファイル名だけ") }
                    Choice { level: 1; text: I18n.t("2 行（ファイル名・露出・明るさ）") }
                    Choice { level: 2; text: I18n.t("すべての列") }
                }
            }
        }
        Item {
            Layout.fillWidth: true
            visible: root.detail === 2
            implicitHeight: 22
            clip: true
        Row {
            x: 4 - list.contentX
            height: 22
            Repeater {
                model: root.titles
                delegate: Label {
                    width: root.widths[index]
                    height: 22
                    text: modelData
                    font.pixelSize: 11
                    font.bold: true
                    color: Theme.secondary
                    verticalAlignment: Text.AlignVCenter
                    horizontalAlignment: index >= 5 ? Text.AlignRight : Text.AlignLeft
                    rightPadding: 4
                    elide: Text.ElideRight
                }
            }
        }
        }
        Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.separator }
        ListView {
            id: list
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            model: Timelapse.frames
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar {}
            ScrollBar.horizontal: ScrollBar {}
            contentWidth: root.detail === 2 ? root.widths.reduce((a, b) => a + b, 8) : width
            flickableDirection: Flickable.AutoFlickIfNeeded
            keyNavigationEnabled: false  // (the chosen photo is the model's: a list of its own choice moved it while it was filled)
            focus: true
            Keys.onUpPressed: Timelapse.selectNeighbour(-1)
            Keys.onDownPressed: Timelapse.selectNeighbour(1)
            Connections {
                target: Timelapse
                function onSelectionChanged() { const r = Timelapse.rowOf(Timelapse.selection); if (r >= 0) list.positionViewAtIndex(r, ListView.Contain) }
            }
            delegate: Rectangle {
                width: Math.max(ListView.view.width, ListView.view.contentWidth)
                readonly property int photo: model.frame
                height: root.detail === 1 ? 42 : root.rowHeight
                color: photo === Timelapse.selection ? Qt.rgba(Theme.accent.r, Theme.accent.g, Theme.accent.b, Theme.dark ? 0.45 : 0.25)
                       : (index % 2 ? Qt.rgba(Theme.text.r, Theme.text.g, Theme.text.b, 0.03) : "transparent")
                MouseArea {
                    anchors.fill: parent
                    onClicked: { Timelapse.selection = photo; list.forceActiveFocus() }
                }
                // the name (and a second line)
                RowLayout {
                    visible: root.detail < 2
                    anchors.fill: parent
                    anchors.leftMargin: 2
                    anchors.rightMargin: 10
                    spacing: 6
                    Item {
                        implicitWidth: 28
                        Layout.fillHeight: true
                        Text {
                            anchors.centerIn: parent
                            text: model.keyframe ? "◆" : "◇"
                            color: model.keyframe ? root.cKey : Qt.rgba(0.55, 0.55, 0.58, 0.5)
                            font.pixelSize: 14
                        }
                        MouseArea { anchors.fill: parent; onClicked: Timelapse.toggleKeyframe(photo) }
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 1
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 6
                            Label { text: photo + 1; font.pixelSize: 11; font.bold: true }
                            Label { text: model.name; font.pixelSize: 12; elide: Text.ElideMiddle; Layout.fillWidth: true }
                            Label { text: model.time; font.pixelSize: 11; color: Theme.secondary }
                        }
                        RowLayout {
                            visible: root.detail === 1
                            Layout.fillWidth: true
                            spacing: 8
                            Label { text: model.exposure; font.pixelSize: 11; color: Theme.secondary; elide: Text.ElideRight; Layout.fillWidth: true }
                            Label { text: root.ev(model.measured); font.pixelSize: 11; color: root.cMeasured }
                            Label { text: root.ev(model.result); font.pixelSize: 11; color: root.cResult }
                        }
                    }
                }
                Row {
                    visible: root.detail === 2
                    x: 4
                    height: parent.height
                    Item {
                        width: root.widths[0]
                        height: parent.height
                        Text {
                            anchors.centerIn: parent
                            text: model.keyframe ? "◆" : "◇"
                            color: model.keyframe ? root.cKey : Qt.rgba(0.55, 0.55, 0.58, 0.5)
                            font.pixelSize: 12
                        }
                        MouseArea { anchors.fill: parent; onClicked: Timelapse.toggleKeyframe(photo) }
                    }
                    Cell { width: root.widths[1]; text: photo + 1 }
                    Cell { width: root.widths[2]; text: model.name; font.family: "" }
                    Cell { width: root.widths[3]; text: model.time }
                    Cell { width: root.widths[4]; text: model.exposure }
                    Cell { width: root.widths[5]; text: root.ev(model.measured); color: root.cMeasured; horizontalAlignment: Text.AlignRight }
                    Cell {
                        width: root.widths[6]
                        text: root.corr(model.hg)
                        color: root.cHG
                        opacity: model.hg !== undefined && Math.abs(model.hg) >= 0.005 ? 1 : 0.45
                        horizontalAlignment: Text.AlignRight
                    }
                    Cell {
                        width: root.widths[7]
                        text: root.corr(model.transition)
                        color: root.cTransition
                        opacity: model.transition !== undefined && Math.abs(model.transition) >= 0.005 ? 1 : 0.45
                        horizontalAlignment: Text.AlignRight
                    }
                    Cell {
                        width: root.widths[8]
                        text: root.corr(model.deflicker)
                        color: root.cDeflicker
                        opacity: model.deflicker !== undefined && Math.abs(model.deflicker) >= 0.005 ? 1 : 0.45
                        horizontalAlignment: Text.AlignRight
                    }
                    Cell { width: root.widths[9]; text: root.ev(model.result); color: root.cResult; horizontalAlignment: Text.AlignRight }
                }
            }
        }
    }
}
