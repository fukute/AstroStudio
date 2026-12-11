// The right side of the live stack (LiveResultsPanel of the macOS app): the numbers, then the frames (the histogram
// of the stack, FWHM and stars of every frame, the list) or the display adjustments
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore

Rectangle {
    id: root
    color: Theme.window
    property string tab: "frames"
    property double now: Date.now()

    function elapsed(since) {
        const s = Math.max(0, Math.floor((root.now - since) / 1000))
        const two = v => (v < 10 ? "0" : "") + v
        return s >= 3600 ? Math.floor(s / 3600) + ":" + two(Math.floor(s % 3600 / 60)) + ":" + two(s % 60)
                         : Math.floor(s / 60) + ":" + two(s % 60)
    }
    Timer { interval: 1000; repeat: true; running: Live.startedAt > 0 && root.visible; onTriggered: root.now = Date.now() }

    component Stat: ColumnLayout {
        property string title
        property string value
        property color tint: Theme.text
        spacing: 0
        Layout.fillWidth: true
        Label { text: parent.title; color: Theme.secondary; font.pixelSize: 10 }
        Label { text: parent.value; color: parent.tint; font.pixelSize: 17; font.bold: true }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 10
        spacing: 10

        GridLayout {
            Layout.fillWidth: true
            columns: 2
            columnSpacing: 14
            rowSpacing: 4
            Stat { title: I18n.t("重ねた"); value: I18n.t("%@ 枚", [Live.stacked]) }
            Stat { title: I18n.t("外した"); value: I18n.t("%@ 枚", [Live.rejected]); tint: Live.rejected > 0 ? "#ff9500" : Theme.secondary }
            Stat { title: I18n.t("露出の合計"); value: Live.exposureText }
            Stat {
                visible: Live.startedAt > 0
                title: I18n.t("始めてから")
                value: root.elapsed(Live.startedAt)
                tint: Theme.secondary
            }
        }
        Segmented {
            Layout.fillWidth: true
            stretch: true
            model: [{ value: "frames", text: I18n.t("フレーム") }, { value: "display", text: I18n.t("表示の調整") }]
            current: root.tab
            onActivated: function(v) { root.tab = v }
        }

        // ---------------------------------------------------------------- the frames
        ColumnLayout {
            visible: root.tab === "frames"
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 8
            Histogram {
                Layout.fillWidth: true
                plotHeight: 96
                bins: Live.histogram
                title: I18n.t("重ねた像")
                options: false
            }
            // FWHM (orange) and the number of stars (blue) of every frame; frames left out marked below
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 2
                RowLayout {
                    spacing: 8
                    Label { text: I18n.t("フレームごと"); font.bold: true; font.pixelSize: 11 }
                    Label { text: "— FWHM"; color: "#ff9500"; font.pixelSize: 10 }
                    Label { text: I18n.t("— 星の数"); color: "#6699ff"; font.pixelSize: 10 }
                    Label { text: I18n.t("▲ 外した"); color: "#ff3b30"; font.pixelSize: 10 }
                }
                Canvas {
                    id: graph
                    Layout.fillWidth: true
                    Layout.preferredHeight: 96
                    readonly property var rows: Live.entries.filter(e => e.done).reverse()
                    onRowsChanged: requestPaint()
                    onWidthChanged: requestPaint()
                    onPaint: {
                        const ctx = getContext("2d")
                        ctx.reset()
                        ctx.fillStyle = Qt.rgba(0, 0, 0, 0.8)
                        ctx.beginPath()
                        ctx.roundedRect(0, 0, width, height, 5, 5)
                        ctx.fill()
                        const rs = rows
                        const n = rs.length
                        if (n < 1) return
                        const x = i => n === 1 ? width / 2 : 6 + (width - 12) * i / (n - 1)
                        const h = height - 12
                        const series = (values, color) => {
                            let top = 1
                            for (const v of values) top = Math.max(top, v * 1.1)
                            ctx.strokeStyle = color
                            ctx.fillStyle = color
                            ctx.lineWidth = 1
                            ctx.beginPath()
                            let started = false
                            for (let i = 0; i < n; ++i) {
                                const v = values[i]
                                if (!(v > 0)) continue
                                const px = x(i), py = 4 + h * (1 - v / top)
                                if (started) ctx.lineTo(px, py); else { ctx.moveTo(px, py); started = true }
                            }
                            ctx.stroke()
                            for (let i = 0; i < n; ++i) {
                                const v = values[i]
                                if (!(v > 0)) continue
                                ctx.fillRect(x(i) - 1.5, 4 + h * (1 - v / top) - 1.5, 3, 3)
                            }
                        }
                        series(rs.map(r => r.stars || 0), "#6699ff")
                        series(rs.map(r => r.fwhm || 0), "#ff9500")
                        ctx.fillStyle = "#ff3b30"
                        for (let i = 0; i < n; ++i) {
                            if (rs[i].accepted) continue
                            const cx = x(i), y = height - 2
                            ctx.beginPath()
                            ctx.moveTo(cx, y - 6)
                            ctx.lineTo(cx - 3.5, y)
                            ctx.lineTo(cx + 3.5, y)
                            ctx.closePath()
                            ctx.fill()
                        }
                    }
                }
            }
            Label { text: I18n.t("フレーム（ダブルクリックで表示）"); font.bold: true; font.pixelSize: 11 }
            ListView {
                id: list
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                model: Live.entries
                ScrollBar.vertical: ScrollBar {}
                delegate: Rectangle {
                    width: list.width - 10
                    implicitHeight: row.implicitHeight + 8
                    color: Live.selection === modelData.id ? Qt.rgba(Theme.accent.r, Theme.accent.g, Theme.accent.b, 0.25)
                                                          : index % 2 ? Qt.rgba(Theme.text.r, Theme.text.g, Theme.text.b, 0.04) : "transparent"
                    RowLayout {
                        id: row
                        x: 4
                        y: 4
                        width: parent.width - 8
                        spacing: 6
                        Item {
                            Layout.preferredWidth: 16
                            Layout.preferredHeight: 16
                            Layout.alignment: Qt.AlignTop
                            Icon {
                                anchors.fill: parent
                                visible: modelData.state !== 1
                                name: modelData.state === 0 ? "clock" : modelData.accepted ? "check" : "closeFill"
                                color: modelData.state === 0 ? Theme.secondary : modelData.accepted ? "#34c759" : "#ff9500"
                            }
                            BusyIndicator { anchors.fill: parent; visible: modelData.state === 1; running: visible }
                        }
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 1
                            Label { text: modelData.name; font.pixelSize: 11; elide: Text.ElideMiddle; Layout.fillWidth: true }
                            Label {
                                text: modelData.done ? modelData.detail : modelData.state === 1 ? I18n.t("重ねています…") : I18n.t("待っています")
                                color: modelData.done && !modelData.accepted ? "#ff9500" : Theme.secondary
                                font.pixelSize: 10
                                font.family: modelData.done && modelData.accepted ? "monospace" : ""
                                elide: Text.ElideRight
                                wrapMode: modelData.done && !modelData.accepted ? Text.WordWrap : Text.NoWrap
                                maximumLineCount: 2
                                Layout.fillWidth: true
                            }
                        }
                    }
                    MouseArea {
                        anchors.fill: parent
                        onClicked: Live.selection = modelData.id
                        onDoubleClicked: Live.showFrame(modelData.id)
                    }
                }
            }
        }

        LiveDisplayPanel {
            visible: root.tab === "display"
            Layout.fillWidth: true
            Layout.fillHeight: true
        }
    }
}
