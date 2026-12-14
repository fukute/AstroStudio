// 明るさ: measuring the brightness, Holy Grail, Auto Transition, deflicker and the smoothing of the adjustments
// that measure every photo (TLDeflickerPanel of the macOS app)
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore

ScrollView {
    id: root
    contentWidth: availableWidth
    clip: true
    ScrollBar.vertical.policy: ScrollBar.AlwaysOn  // longer than the window: the bar always shown
    readonly property var counts: Timelapse.counts
    readonly property bool measuredEnough: counts.measured >= 2
    function s(name) { Timelapse.revision; return Timelapse.setting(name) }

    component Note: Label {
        color: Theme.secondary
        font.pixelSize: 11
        wrapMode: Text.WordWrap
        Layout.fillWidth: true
    }
    component ApplyRow: ColumnLayout {
        property string title
        property color c
        property bool dirty
        property string applied
        signal apply()
        signal clear()
        Layout.fillWidth: true
        spacing: 4
        RowLayout {
            Layout.fillWidth: true
            Rectangle { implicitWidth: 10; implicitHeight: 10; radius: 2; color: parent.parent.c }
            Label { text: parent.parent.title; font.bold: true; Layout.fillWidth: true }
            Label {
                text: parent.parent.dirty ? "● " + (parent.parent.applied === "" ? I18n.t("未適用") : I18n.t("変更あり（未適用）"))
                      : parent.parent.applied !== "" ? "✓ " + I18n.t("適用済み ") + parent.parent.applied : I18n.t("なし")
                color: parent.parent.dirty ? "#ff9500" : parent.parent.applied !== "" ? Theme.success : Theme.secondary
                font.pixelSize: 11
            }
        }
        RowLayout {
            Button {
                text: "⟳ " + I18n.t("適用（再計算）")
                highlighted: true
                enabled: root.measuredEnough && !Timelapse.busy
                onClicked: parent.parent.apply()
            }
            Button { text: I18n.t("解除"); enabled: parent.parent.applied !== ""; onClicked: parent.parent.clear() }
        }
    }

    ColumnLayout {
        x: 10
        width: root.availableWidth - 20
        spacing: 12
        Item { implicitHeight: 2 }

        Section {
            title: I18n.t("適用")
            Layout.fillWidth: true
            ApplyRow {
                title: "Auto Transition"
                c: "#af52de"
                dirty: Timelapse.transitionDirty
                applied: root.counts.transitionApplied
                onApply: Timelapse.applyTransition()
                onClear: Timelapse.clearTransition()
            }
            ApplyRow {
                title: I18n.t("デフリッカー")
                c: "#0a84ff"
                dirty: Timelapse.deflickerDirty
                applied: root.counts.deflickerApplied
                onApply: Timelapse.applyDeflicker()
                onClear: Timelapse.clearDeflicker()
            }
            Label { text: I18n.t("反映される所"); font.bold: true; font.pixelSize: 11 }
            Note { text: "▣ " + I18n.t("写真のプレビュー：適用するとすぐ反映（左上に補正量を表示）") }
            Note { text: "▶ " + I18n.t("書き出し：適用済みの補正を使います（未適用の変更は使われません）") }
            Note {
                text: "▷ " + (Timelapse.playerCount === 0 ? I18n.t("動画プレビュー：作ると反映")
                              : Timelapse.playerStale ? I18n.t("動画プレビュー：作り直すと反映（今のプレビューは古い補正）") : I18n.t("動画プレビュー：反映済み"))
                color: Timelapse.playerStale ? Theme.warning : Theme.secondary
            }
            Note { text: I18n.t("下の設定を変えると、グラフの点線（計算結果）だけが変わります。適用ボタンで写真に反映されます。Holy Grail のオン・オフはすぐに反映されます") }
        }

        Section {
            title: I18n.t("明るさの測定")
            Layout.fillWidth: true
            Label { text: I18n.t("測定済み %@ / %@ 枚（分割用 %@ 枚）", [root.counts.measured, Timelapse.frameCount, root.counts.grids]); font.pixelSize: 11 }
            RowLayout {
                enabled: !Timelapse.busy
                Button { text: I18n.t("未測定のフレームを測定"); onClicked: Timelapse.analyze(false) }
                Button { text: I18n.t("すべて測り直す"); onClicked: Timelapse.analyze(true) }
            }
            LabeledSlider {
                label: I18n.t("測定から除く明るい部分")
                value: root.s("deflicker.trim")
                from: 0
                to: 20
                onMoved: function(v) { Timelapse.setSetting("deflicker.trim", Math.round(v)) }
            }
            Note { text: I18n.t("現像した写真の明るさを、複数のフレームを同時に測ります。星・街の明かり・月などの明るい点は除きます。値を変えたら測り直してください") }
        }

        Section {
            title: I18n.t("露出設定の変化（Holy Grail）")
            swatch: "#ff9500"
            Layout.fillWidth: true
            WrapCheckBox {
                text: I18n.t("シャッター速度・絞り・ISO の変化を打ち消す")
                checked: root.s("deflicker.holyGrail") === true
                onToggled: Timelapse.setSetting("deflicker.holyGrail", checked)
            }
            Note {
                text: I18n.join([I18n.t("夕方から夜・夜明けなど、撮影中にカメラの露出（シャッター速度・絞り・ISO）を変えた時に使います。"),
                                 I18n.t("設定を変えた所で明るさが段になって飛ぶのを、撮影データ（EXIF）から計算して打ち消します"),
                                 I18n.t("（例：15 秒→30 秒で以降のフレームを −1 EV）。打ち消した後の明るさの変化は Auto Transition・キーフレームの露出で整えます")])
            }
            Note {
                text: root.counts.cameraChanges > 0 ? I18n.t("撮影中に露出の設定が %@ 回変わっています（一覧の HG 列・グラフの橙）", [root.counts.cameraChanges])
                                                    : I18n.t("この撮影では露出の設定が変わっていないので、補正はありません")
                color: root.counts.cameraChanges > 0 ? "#ff9500" : Theme.secondary
            }
        }

        Section {
            title: I18n.t("Auto Transition（移り変わり）")
            swatch: "#af52de"
            Layout.fillWidth: true
            enabled: root.measuredEnough
            WrapCheckBox {
                text: I18n.t("キーフレームの明るさに合わせて移り変わる")
                checked: root.s("deflicker.autoTransition") === true
                onToggled: Timelapse.setSetting("deflicker.autoTransition", checked)
            }
            LabeledSlider {
                label: I18n.t("強さ")
                enabled: root.s("deflicker.autoTransition") === true
                value: root.s("deflicker.transitionStrength")
                onMoved: function(v) { Timelapse.setSetting("deflicker.transitionStrength", Math.round(v)) }
            }
            Note {
                text: I18n.join([I18n.t("キーフレームで仕上げた明るさ（グラフの点）を結ぶように、間のフレームの露出を自動で補正します。"),
                                 I18n.t("夕暮れ・夜明けなどで、明るさの変化をキーフレームどおりのなめらかな変化にします。キーフレームの「露出」を変えると、それに合わせて変わります")])
            }
            LabeledSlider {
                label: I18n.t("明るさの変化を抑える")
                value: root.s("deflicker.leveling")
                onMoved: function(v) { Timelapse.setSetting("deflicker.leveling", Math.round(v)) }
            }
            Note { text: I18n.t("100% ですべてのフレームが同じ明るさになります") }
        }

        Section {
            title: I18n.t("デフリッカー（ちらつきの除去）")
            swatch: "#0a84ff"
            Layout.fillWidth: true
            enabled: root.measuredEnough
            WrapCheckBox {
                text: I18n.t("ちらつきを除く")
                checked: root.s("deflicker.enabled") === true
                onToggled: Timelapse.setSetting("deflicker.enabled", checked)
            }
            RowLayout {
                Label { text: I18n.t("なめらかにする幅（フレーム）"); Layout.fillWidth: true }
                SpinBox {
                    from: 3
                    to: 301
                    stepSize: 2
                    value: root.s("deflicker.window")
                    onValueModified: Timelapse.setSetting("deflicker.window", value)
                }
            }
            RowLayout {
                Label { text: I18n.t("繰り返し（回）"); Layout.fillWidth: true }
                SpinBox {
                    from: 1
                    to: 5
                    value: root.s("deflicker.passes")
                    onValueModified: Timelapse.setSetting("deflicker.passes", value)
                }
            }
            LabeledSlider {
                label: I18n.t("ちらつきを除く強さ")
                value: root.s("deflicker.strength")
                onMoved: function(v) { Timelapse.setSetting("deflicker.strength", Math.round(v)) }
            }
            RowLayout {
                Label { text: I18n.t("画面の分割") }
                ComboBox {
                    readonly property var values: [1, 2, 3, 4, 6, 12]
                    model: values.map(d => d === 1 ? I18n.t("分割しない（画面全体）") : I18n.t("%@ × %@（%@ 区画）", [d, d, d * d]))
                    currentIndex: Math.max(0, values.indexOf(root.s("deflicker.division")))
                    onActivated: function(i) { Timelapse.setSetting("deflicker.division", values[i]) }
                    Layout.fillWidth: true
                    Layout.preferredWidth: 150
                }
            }
            LabeledSlider {
                visible: root.s("deflicker.division") > 1
                label: I18n.t("区画ごとの補正の強さ")
                value: root.s("deflicker.areaStrength")
                onMoved: function(v) { Timelapse.setSetting("deflicker.areaStrength", Math.round(v)) }
            }
            Note {
                visible: root.s("deflicker.division") > 1
                text: I18n.join([I18n.t("画面を区画に分けて、区画ごとのちらつき（雲の影・街灯・一部だけの明るさの揺れ）も除きます。補正はなめらかにつながります。"),
                                 root.counts.grids < 2 ? I18n.t("\n分割用の明るさがありません。「すべて測り直す」を実行してください") : ""])
                color: root.counts.grids < 2 ? Theme.warning : Theme.secondary
            }
        }

        Section {
            id: adaptiveSection
            title: I18n.t("調整のちらつき防止")
            swatch: Qt.rgba(0.04, 0.52, 1, 0.35)
            Layout.fillWidth: true
            readonly property var a: Timelapse.adaptiveSummary
            WrapCheckBox {
                text: I18n.t("写真ごとに測る調整を、前後の写真でなめらかにする")
                checked: root.s("deflicker.smoothAdjust") === true
                onToggled: Timelapse.setSetting("deflicker.smoothAdjust", checked)
            }
            RowLayout {
                enabled: root.s("deflicker.smoothAdjust") === true
                Label { text: I18n.t("なめらかにする幅（枚）"); Layout.fillWidth: true }
                SpinBox {
                    from: 3
                    to: 121
                    stepSize: 2
                    value: root.s("deflicker.smoothWindow")
                    onValueModified: Timelapse.setSetting("deflicker.smoothWindow", value)
                }
            }
            RowLayout {
                enabled: root.s("deflicker.smoothAdjust") === true
                Label { text: I18n.t("測定の間隔"); Layout.fillWidth: true }
                ComboBox {
                    readonly property var values: [0, 1, 2, 3, 4, 6, 8]
                    model: values.map(n => n === 0 ? I18n.t("自動（%@ 枚ごと）", [root.s("deflicker.autoMeasureEvery")])
                                                    : n === 1 ? I18n.t("すべての写真") : I18n.t("%@ 枚ごと", [n]))
                    currentIndex: Math.max(0, values.indexOf(root.s("deflicker.measureEvery")))
                    onActivated: function(i) { Timelapse.setSetting("deflicker.measureEvery", values[i]) }
                    Layout.preferredWidth: 150
                }
            }
            Note {
                text: I18n.t("書き出しの前に、何枚ごとに測るかです。間の写真は前後の測定値をつないで使うので、なめらかにする幅が広いほど間隔を空けても仕上がりは変わらず、測定の時間が短くなります")
            }
            Note {
                visible: !adaptiveSection.a.steps || adaptiveSection.a.steps.length === 0
                text: "✓ " + I18n.t("今のレシピには、写真ごとに画像全体を測る調整はありません")
            }
            ColumnLayout {
                visible: adaptiveSection.a.steps !== undefined && adaptiveSection.a.steps.length > 0
                Layout.fillWidth: true
                spacing: 6
                readonly property var a: adaptiveSection.a
                Note { text: I18n.t("対象：") + (parent.a.steps || []).join(I18n.t("・")); color: Theme.text }
                Note {
                    text: I18n.t("測定済み %@ / %@ 枚", [parent.a.valid, parent.a.total])
                          + (parent.a.valid < parent.a.total && root.s("deflicker.smoothAdjust") === true
                             ? I18n.t("（足りない写真は、動画プレビュー・書き出しの前に測ります）") : "")
                    color: parent.a.valid < parent.a.total ? Theme.warning : Theme.secondary
                }
                RowLayout {
                    enabled: !Timelapse.busy && root.s("deflicker.smoothAdjust") === true
                    Button { text: I18n.t("未測定の写真を測る"); onClicked: Timelapse.measureAdaptive(false) }
                    Button { text: I18n.t("すべて測り直す"); onClicked: Timelapse.measureAdaptive(true) }
                }
                Note {
                    visible: (parent.a.unsmoothable || []).length > 0
                    text: "⚠ " + I18n.t("なめらかにできない調整：") + (parent.a.unsmoothable || []).join(I18n.t("・")) + I18n.t("（ちらつく場合は外してください）")
                    color: Theme.warning
                }
                Note {
                    visible: root.s("deflicker.smoothAdjust") !== true
                    text: "⚠ " + I18n.t("オフ：これらの調整は写真ごとに測り直すため、動画がちらつく原因になります")
                    color: Theme.warning
                }
            }
            Note {
                text: I18n.join([I18n.t("カブリ補正（自動）・霞の除去・オートストレッチなどは、写真ごとに画像全体を測り直します（背景の曲面・霞の色・統計）。"),
                                 I18n.t("星・天の川・雲が動き、ノイズもあるので測定値が写真ごとに少しずつ違い、写真そのものはちらついていなくても動画がちらつきます。"),
                                 I18n.t("その測定値を前後の写真で平均して使います（写真のプレビュー・動画プレビュー・書き出し）。"),
                                 I18n.t("明るさの測定のときに一緒に測り、足りない写真は動画プレビュー・書き出しの前に小さく現像して測ります。"),
                                 I18n.t("調整・切り抜きを変えた写真、露出の補正が 0.15 EV 以上変わった写真は測り直します")])
            }
        }

        Section {
            title: I18n.t("見た目のデフリッカー")
            swatch: Qt.rgba(0.04, 0.52, 1, 0.6)
            Layout.fillWidth: true
            WrapCheckBox {
                text: I18n.t("仕上がった映像の明るさでもう一度均す")
                checked: root.s("deflicker.visual") === true
                onToggled: Timelapse.setSetting("deflicker.visual", checked)
            }
            LabeledSlider {
                label: I18n.t("強さ")
                enabled: root.s("deflicker.visual") === true
                value: root.s("deflicker.visualStrength")
                onMoved: function(v) { Timelapse.setSetting("deflicker.visualStrength", Math.round(v)) }
            }
            Note {
                text: I18n.join([I18n.t("動画プレビューを作ると、トーンカーブなどの調整を含めた仕上がりの明るさを測ります（測定済み %@ 枚）。", [root.counts.visual]),
                                 I18n.t("その明るさのちらつきも除きます（グラフの青の点線）。効果を見るにはプレビューを作り直してください")])
            }
        }

        Section {
            visible: Timelapse.notes.length > 0
            Layout.fillWidth: true
            Repeater {
                model: Timelapse.notes
                delegate: Note { text: "ⓘ " + modelData }
            }
        }

        Section {
            title: I18n.t("一覧とグラフの色")
            Layout.fillWidth: true
            RowLayout { Rectangle { implicitWidth: 10; implicitHeight: 10; radius: 2; color: "#8e8e93" } Label { text: I18n.t("測定：現像した写真の明るさ"); font.pixelSize: 11 } }
            RowLayout { Rectangle { implicitWidth: 10; implicitHeight: 10; radius: 2; color: "#34c759" } Label { text: I18n.t("結果：すべての補正の後の明るさ"); font.pixelSize: 11 } }
        }
        Item { implicitHeight: 8 }
    }
}
