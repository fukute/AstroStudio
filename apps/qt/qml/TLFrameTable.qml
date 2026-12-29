// The photos of the time-lapse (TLFrameTable of the macOS app): keyframe, number, file, time, exposure, the
// measured brightness and the corrections (Holy Grail, transition, deflicker) and the result, in EV
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore

Rectangle {
    id: root
    color: Theme.panel

    readonly property var widths: [22, 34, 100, 58, 124, 46, 44, 44, 58, 46]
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
        Item {
            Layout.fillWidth: true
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
            currentIndex: Timelapse.selection
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar {}
            ScrollBar.horizontal: ScrollBar {}
            contentWidth: root.widths.reduce((a, b) => a + b, 8)
            flickableDirection: Flickable.AutoFlickIfNeeded
            keyNavigationEnabled: true
            focus: true
            onCurrentIndexChanged: if (currentIndex !== Timelapse.selection) Timelapse.selection = currentIndex
            Connections {
                target: Timelapse
                function onSelectionChanged() { list.positionViewAtIndex(Timelapse.selection, ListView.Contain) }
            }
            delegate: Rectangle {
                width: Math.max(ListView.view.width, ListView.view.contentWidth)
                height: root.rowHeight
                color: index === Timelapse.selection ? Qt.rgba(Theme.accent.r, Theme.accent.g, Theme.accent.b, Theme.dark ? 0.45 : 0.25)
                       : (index % 2 ? Qt.rgba(Theme.text.r, Theme.text.g, Theme.text.b, 0.03) : "transparent")
                MouseArea {
                    anchors.fill: parent
                    onClicked: { Timelapse.selection = index; list.forceActiveFocus() }
                }
                Row {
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
                        MouseArea { anchors.fill: parent; onClicked: Timelapse.toggleKeyframe(index) }
                    }
                    Cell { width: root.widths[1]; text: index + 1 }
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
