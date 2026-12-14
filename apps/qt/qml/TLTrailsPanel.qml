// 光跡: light trails of stars and cars (lighten composite over the frames), optionally only inside a mask
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore

ScrollView {
    id: root
    contentWidth: availableWidth
    clip: true
    ScrollBar.vertical.policy: ScrollBar.AlwaysOn  // longer than the window: the bar always shown
    signal maskRequested()
    function s(name) { Timelapse.revision; return Timelapse.setting(name) }

    ColumnLayout {
        x: 10
        width: root.availableWidth - 20
        spacing: 12
        Item { implicitHeight: 2 }
        Section {
            title: I18n.t("光の軌跡")
            Layout.fillWidth: true
            RowLayout {
                Label { text: I18n.t("軌跡") }
                ComboBox {
                    readonly property var values: ["none", "accumulate", "window", "decay"]
                    model: [I18n.t("なし（普通のタイムラプス）"), I18n.t("最初から伸び続ける"), I18n.t("最近のフレームだけ（一定の長さ）"),
                            I18n.t("尾を引いて消えていく")]
                    currentIndex: Math.max(0, values.indexOf(root.s("trails.mode")))
                    onActivated: function(i) { Timelapse.setSetting("trails.mode", values[i]) }
                    Layout.fillWidth: true
                    Layout.preferredWidth: 150
                }
            }
            RowLayout {
                visible: root.s("trails.mode") === "window"
                Label { text: I18n.t("軌跡の長さ（フレーム）"); Layout.fillWidth: true }
                SpinBox {
                    from: 2
                    to: 500
                    value: root.s("trails.length")
                    onValueModified: Timelapse.setSetting("trails.length", value)
                }
            }
            Label {
                visible: root.s("trails.mode") === "window"
                text: I18n.t("長さ × 動画の画素数 × 6 バイトのメモリを使います（4K・30 フレームで約 1.5 GB）")
                color: Theme.secondary
                font.pixelSize: 11
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
            LabeledSlider {
                visible: root.s("trails.mode") === "decay"
                label: I18n.t("1 フレームごとに残す明るさ")
                from: 50
                to: 99.5
                decimals: 1
                value: root.s("trails.decay")
                onMoved: function(v) { Timelapse.setSetting("trails.decay", Math.round(v * 10) / 10) }
            }
            Label {
                text: I18n.t("星や車の光が線になって伸びていく動画を作ります（比較明合成）。軌跡は書き出しの時に計算され、プレビューは 1 枚分です")
                color: Theme.secondary
                font.pixelSize: 11
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
        }
        Section {
            visible: root.s("trails.mode") !== "none"
            title: I18n.t("軌跡を付ける範囲")
            Layout.fillWidth: true
            WrapCheckBox {
                text: I18n.t("マスクで範囲を指定する")
                checked: root.s("trails.useMask") === true
                onToggled: Timelapse.setSetting("trails.useMask", checked)
            }
            Label {
                text: I18n.t("地上の景色に軌跡を付けない時に使います")
                color: Theme.secondary
                font.pixelSize: 11
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
            Button {
                visible: root.s("trails.useMask") === true
                text: I18n.t("マスクを描く…")
                onClicked: root.maskRequested()
            }
            Label {
                visible: root.s("trails.useMask") === true
                text: I18n.t("動画の画面（切り抜いた範囲）に対するマスクです")
                color: Theme.secondary
                font.pixelSize: 11
            }
        }
        Item { implicitHeight: 8 }
    }
}
