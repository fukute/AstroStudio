// キーフレーム…: places keyframes over the sequence (evenly, or where the brightness changes most), or removes them
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore

Dialog {
    id: root
    modal: true
    title: I18n.t("キーフレームを作る")
    width: Math.min(480, parent ? parent.width - 40 : 480)
    standardButtons: Dialog.NoButton
    property bool byBrightness: true
    onAboutToShow: {
        countBox.value = Math.max(2, Math.min(Timelapse.frameCount, Timelapse.keyframes.length > 1 ? Timelapse.keyframes.length : 3))
        byBrightness = Timelapse.counts.measured >= 2
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 12
        Label {
            text: I18n.t("キーフレームで仕上げた調整は、間のフレームで補間されます。夕暮れ・夜明けなど明るさや色が変わる撮影では、変化の大きい所にキーフレームを置きます")
            color: Theme.secondary
            font.pixelSize: 11
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        }
        RowLayout {
            Label { text: I18n.t("キーフレームの数"); Layout.fillWidth: true }
            SpinBox {
                id: countBox
                from: 2
                to: Math.max(2, Math.min(50, Timelapse.frameCount))
                value: 3
                editable: true
            }
        }
        ColumnLayout {
            spacing: 4
            RadioButton {
                text: I18n.t("明るさの変化に合わせて置く")
                checked: root.byBrightness
                enabled: Timelapse.counts.measured >= 2
                onToggled: if (checked) root.byBrightness = true
            }
            RadioButton {
                text: I18n.t("等間隔に置く")
                checked: !root.byBrightness
                onToggled: if (checked) root.byBrightness = false
            }
            Label {
                visible: Timelapse.counts.measured < 2
                text: I18n.t("明るさに合わせるには、先に「明るさを測定」を実行してください")
                color: Theme.warning
                font.pixelSize: 11
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
        }
        Label {
            visible: Timelapse.keyframes.length > 0
            text: I18n.t("今のキーフレーム（%@ 個）は置き換えられます。各フレームの調整は、その位置の補間された値になります", [Timelapse.keyframes.length])
            color: Theme.warning
            font.pixelSize: 11
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        }
        RowLayout {
            Layout.fillWidth: true
            Button {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                Layout.maximumWidth: implicitWidth
                text: I18n.t("すべてのキーフレームを削除")
                enabled: Timelapse.keyframes.length > 0
                onClicked: { Timelapse.removeAllKeyframes(); root.close() }
            }
            Item { Layout.fillWidth: true }
            Button { text: I18n.t("キャンセル"); onClicked: root.close() }
            Button {
                text: I18n.t("作る")
                highlighted: true
                onClicked: { Timelapse.makeKeyframes(countBox.value, root.byBrightness); root.close() }
            }
        }
    }
}
