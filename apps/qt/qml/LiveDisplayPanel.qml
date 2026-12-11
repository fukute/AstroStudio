// How the live stack is shown (LiveDisplayPanel of the macOS app): black / mid / white for all colours and each,
// and a tone curve. Only the view changes (and PNG / JPEG saved): the stacked data stays as it is.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore

ScrollView {
    id: root
    contentWidth: availableWidth
    clip: true
    property bool showRGB: false
    readonly property var d: Live.display

    // a slider on a linear or logarithmic scale
    component LevelSlider: Slider {
        id: lvl
        property real realValue
        property real lo
        property real hi
        property bool log: false
        signal changed(real v)
        from: 0
        to: 1
        function posOf(v) {
            const x = Math.min(Math.max(v, lo), hi)
            if (log && lo > 0) return Math.log(x / lo) / Math.log(hi / lo)
            return (x - lo) / Math.max(1e-12, hi - lo)
        }
        function valOf(t) {
            if (log && lo > 0) return lo * Math.pow(hi / lo, t)
            return lo + t * (hi - lo)
        }
        // (a Binding: moving the slider would end a plain binding, and the automatic levels move it too)
        Binding on value { value: lvl.posOf(lvl.realValue); when: !lvl.pressed; restoreMode: Binding.RestoreNone }
        onMoved: changed(valOf(value))
        Layout.fillWidth: true
    }
    component Level: RowLayout {
        property string title
        property real value
        property real lo
        property real hi
        property bool log: false
        property string text: Number(value).toFixed(4)
        property int titleWidth: 56
        property bool small: false
        signal changed(real v)
        Layout.fillWidth: true
        spacing: 6
        Label { text: parent.title; Layout.preferredWidth: parent.titleWidth; font.pixelSize: parent.small ? 11 : 13 }
        LevelSlider {
            realValue: parent.value
            lo: parent.lo
            hi: parent.hi
            log: parent.log
            onChanged: function(v) { parent.changed(v) }
        }
        Label {
            text: parent.text
            font.pixelSize: parent.small ? 10 : 11
            font.family: "monospace"
            horizontalAlignment: Text.AlignRight
            Layout.preferredWidth: 56
        }
    }

    ColumnLayout {
        width: root.availableWidth - 4
        spacing: 10
        RowLayout {
            Layout.fillWidth: true
            CheckBox {
                text: I18n.t("自動のレベル")
                checked: root.d.auto === true
                onToggled: Live.setDisplayAuto(checked)
                ToolTip.visible: hovered
                ToolTip.delay: 600
                ToolTip.text: I18n.t("オン：重ねた像からブラック・ミッド・ホワイトを決めます（枚数が増えると追いかけます）。スライダーを動かすと手動になります")
            }
            Item { Layout.fillWidth: true }
            Button { text: I18n.t("初期値に戻す"); onClicked: Live.resetDisplay() }
        }
        Level {
            title: I18n.t("ブラック")
            value: root.d.black
            lo: 0
            hi: Math.max(0.02, Math.min(0.6, root.d.white * 0.95))
            onChanged: function(v) { Live.setLevel("black", Math.min(v, root.d.white - 1e-4)) }
        }
        Level {
            title: I18n.t("ミッド")
            value: root.d.mid
            lo: 0.0005
            hi: 0.6
            log: true
            onChanged: function(v) { Live.setLevel("mid", v) }
            ToolTip.visible: hover.hovered
            ToolTip.delay: 600
            ToolTip.text: I18n.t("中間の明るさ（小さいほど明るく持ち上げます）")
            HoverHandler { id: hover }
        }
        Level {
            title: I18n.t("ホワイト")
            value: root.d.white
            lo: Math.max(0.002, root.d.black + 0.001)
            hi: 1
            log: true
            onChanged: function(v) { Live.setLevel("white", Math.max(v, root.d.black + 1e-4)) }
        }

        // RGB 個別
        RowLayout {
            Layout.fillWidth: true
            IconButton {
                iconName: "chevronRight"
                rotation: root.showRGB ? 90 : 0
                tint: Theme.secondary
                iconSize: 11
                onClicked: root.showRGB = !root.showRGB
            }
            Label {
                text: I18n.t("RGB 個別（色のバランス）")
                Layout.fillWidth: true
                MouseArea { anchors.fill: parent; onClicked: root.showRGB = !root.showRGB }
            }
        }
        ColumnLayout {
            visible: root.showRGB
            Layout.fillWidth: true
            Layout.leftMargin: 18
            spacing: 8
            Repeater {
                model: [{ key: "r", name: "R", color: "#ff453a" }, { key: "g", name: "G", color: "#32d74b" },
                        { key: "b", name: "B", color: "#5a8cff" }]
                delegate: ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 2
                    readonly property var ch: root.d[modelData.key] || ({ black: 0, mid: 1, white: 1 })
                    readonly property int channel: index
                    Label { text: modelData.name; color: modelData.color; font.bold: true; font.pixelSize: 11 }
                    Level {
                        title: I18n.t("黒")
                        small: true
                        titleWidth: 30
                        value: parent.ch.black
                        lo: -0.05
                        hi: 0.05
                        text: (parent.ch.black >= 0 ? "+" : "") + Number(parent.ch.black).toFixed(4)
                        onChanged: function(v) { Live.setChannel(parent.channel, "black", v) }
                    }
                    Level {
                        title: I18n.t("中間")
                        small: true
                        titleWidth: 30
                        value: parent.ch.mid
                        lo: 0.25
                        hi: 4
                        log: true
                        text: "×" + Number(parent.ch.mid).toFixed(2)
                        onChanged: function(v) { Live.setChannel(parent.channel, "mid", v) }
                    }
                    Level {
                        title: I18n.t("白")
                        small: true
                        titleWidth: 30
                        value: parent.ch.white
                        lo: 0.5
                        hi: 2
                        log: true
                        text: "×" + Number(parent.ch.white).toFixed(2)
                        onChanged: function(v) { Live.setChannel(parent.channel, "white", v) }
                    }
                }
            }
            Button { text: I18n.t("RGB をそろえる"); onClicked: Live.resetChannels() }
        }
        Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.separator }
        Label { text: I18n.t("トーンカーブ"); font.bold: true }
        CurvesEditor {
            Layout.fillWidth: true
            target: Live
            step: -1
            histogram: Live.displayHistogram
        }
        Label {
            text: I18n.t("見え方だけを変えます（重ねたデータ・FITS / TIFF の保存はそのまま）。PNG・JPEG はこの見え方で保存します")
            color: Theme.secondary
            font.pixelSize: 10
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        }
    }
}
