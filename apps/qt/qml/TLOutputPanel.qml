// 出力: the video file, its size, the playback and the speed of the processing (TLOutputPanel of the macOS app)
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore

ScrollView {
    id: root
    contentWidth: availableWidth
    clip: true
    ScrollBar.vertical.policy: ScrollBar.AlwaysOn  // longer than the window: the bar always shown
    signal exportRequested()
    readonly property var v: Timelapse.video
    function s(name) { Timelapse.revision; return Timelapse.setting(name) }

    component Choice: RowLayout {
        property string label
        property string key
        property var items: []   // [{id, label}]
        Layout.fillWidth: true
        Label { text: parent.label; Layout.minimumWidth: Math.min(implicitWidth, 140); Layout.preferredWidth: Layout.minimumWidth; elide: Text.ElideRight }
        ComboBox {
            Layout.fillWidth: true
            Layout.preferredWidth: 120
            model: parent.items
            textRole: "label"
            valueRole: "id"
            currentIndex: { const cur = root.s(parent.key); return Math.max(0, parent.items.findIndex(x => x.id === cur)) }
            onActivated: Timelapse.setSetting(parent.key, currentValue)
        }
    }
    component NumberField: RowLayout {
        property string label
        property string key
        Layout.fillWidth: true
        Label { text: parent.label; Layout.fillWidth: true; elide: Text.ElideRight }
        TextField {
            implicitWidth: 90
            horizontalAlignment: Text.AlignRight
            text: String(root.s(parent.key))
            onEditingFinished: { const x = parseFloat(text); if (!isNaN(x)) Timelapse.setSetting(parent.key, x) }
        }
    }
    component Value: RowLayout {
        property string label
        property string value
        Layout.fillWidth: true
        Label { text: parent.label; Layout.fillWidth: true }
        Label { text: parent.value; color: Theme.secondary }
    }
    component Note: Label {
        color: Theme.secondary
        font.pixelSize: 11
        wrapMode: Text.WordWrap
        Layout.fillWidth: true
    }

    ColumnLayout {
        x: 10
        width: root.availableWidth - 20
        spacing: 12
        Item { implicitHeight: 2 }

        Section {
            title: I18n.t("形式")
            Layout.fillWidth: true
            Choice { label: I18n.t("ファイル"); key: "output.format"; items: Timelapse.formats }
            Note {
                visible: root.v.unavailable !== ""
                text: "⚠ " + root.v.unavailable
                color: Theme.warning
            }
            Note {
                readonly property string f: root.s("output.format")
                visible: f.indexOf("hevc10") === 0 || f.indexOf("prores") === 0
                text: f.indexOf("hevc10") === 0
                      ? I18n.t("10 bit：薄明・夕焼けのなだらかな空に段（バンディング）が出にくくなります。HEVC 10 bit は対応する機器（PC はグラフィックカード）で作れます")
                      : I18n.t("10 bit 以上：薄明・夕焼けのなだらかな空に段（バンディング）が出にくく、編集ソフトでの色調整にも向きます")
            }
            LabeledSlider {
                readonly property string f: root.s("output.format")
                visible: f === "h264" || f.indexOf("hevc") === 0 || f === "jpeg"
                label: I18n.t("画質")
                from: 10
                to: 100
                value: root.s("output.quality")
                onMoved: function(x) { Timelapse.setSetting("output.quality", Math.round(x)) }
            }
            NumberField {
                readonly property string f: root.s("output.format")
                visible: f === "h264" || f.indexOf("hevc") === 0
                label: I18n.t("ビットレート（Mbps）")
                key: "output.bitrate"
            }
            Note {
                readonly property string f: root.s("output.format")
                visible: f === "h264" || f.indexOf("hevc") === 0
                text: I18n.t("0 にすると画質から決めます（約 %@ Mbps）", [Math.round(root.v.bitrate || 0)])
            }
        }

        Section {
            title: I18n.t("画面")
            Layout.fillWidth: true
            Choice { label: I18n.t("解像度"); key: "output.resolution"; items: Timelapse.resolutions }
            NumberField { visible: root.s("output.resolution") === "custom"; label: I18n.t("幅"); key: "output.customWidth" }
            NumberField { visible: root.s("output.resolution") === "custom"; label: I18n.t("高さ"); key: "output.customHeight" }
            Choice { visible: root.s("output.resolution") !== "custom"; label: I18n.t("縦横比"); key: "output.aspect"; items: Timelapse.aspects }
            Value { label: I18n.t("動画の画素数"); value: (root.v.width || 0) + " × " + (root.v.height || 0) }
            Note { visible: (root.v.warning || "") !== ""; text: "⚠ " + root.v.warning; color: Theme.warning }
            Button { text: I18n.t("動画にする範囲（切り抜き）を編集"); onClicked: Timelapse.framing = true }
            Note { text: I18n.t("写真の上の枠で、動画にする範囲と傾きを指定します。枠は縦横比に合わせて動きます") }
        }

        Section {
            title: I18n.t("再生")
            Layout.fillWidth: true
            Choice { label: I18n.t("フレームレート"); key: "output.fps"; items: Timelapse.frameRates }
            Choice {
                label: I18n.t("長さの決め方")
                key: "output.timing"
                items: [{ id: "hold", label: I18n.t("1 枚を何フレーム表示するか") }, { id: "duration", label: I18n.t("動画の長さ（秒）") },
                        { id: "speed", label: I18n.t("実際の時間の何倍速か") }]
            }
            NumberField { visible: root.s("output.timing") === "duration"; label: I18n.t("動画の長さ（秒）"); key: "output.duration" }
            NumberField { visible: root.s("output.timing") === "speed"; label: I18n.t("倍速"); key: "output.speed" }
            NumberField { visible: root.s("output.timing") === "speed"; label: I18n.t("撮影間隔（秒、0 = 撮影時刻から）"); key: "output.interval" }
            Note { visible: root.s("output.timing") === "speed"; text: I18n.t("撮影間隔 %@ 秒", [Number(root.v.interval || 0).toFixed(1)]) }
            RowLayout {
                visible: root.s("output.timing") === "hold"
                Label { text: I18n.t("1 枚を表示するフレーム数"); Layout.fillWidth: true }
                SpinBox { from: 1; to: 60; value: root.s("output.hold"); onValueModified: Timelapse.setSetting("output.hold", value) }
            }
            Choice {
                label: I18n.t("写真の間")
                key: "output.sampling"
                items: [{ id: "blend", label: I18n.t("なめらかにつなぐ（クロスフェード）") }, { id: "nearest", label: I18n.t("そのまま（コマ送り）") }]
            }
            RowLayout {
                Label { text: I18n.t("最初の写真"); Layout.fillWidth: true }
                SpinBox {
                    from: 1
                    to: Math.max(1, Timelapse.frameCount)
                    value: root.s("output.startFrame")
                    editable: true
                    onValueModified: Timelapse.setSetting("output.startFrame", value)
                }
            }
            RowLayout {
                Label { text: I18n.t("最後の写真（0 = 最後まで）"); Layout.fillWidth: true }
                SpinBox {
                    from: 0
                    to: Math.max(0, Timelapse.frameCount)
                    value: root.s("output.endFrame")
                    editable: true
                    onValueModified: Timelapse.setSetting("output.endFrame", value)
                }
            }
        }

        Section {
            title: I18n.t("処理の速さ")
            Layout.fillWidth: true
            WrapCheckBox {
                text: I18n.t("GPU で処理する（OpenCL）")
                checked: Catalog.gpuEnabled
                enabled: !Timelapse.busy
                onToggled: Catalog.gpuEnabled = checked
            }
            Note { visible: Catalog.gpuStatus !== ""; text: Catalog.gpuStatus; color: Catalog.gpuInUse ? Theme.success : Theme.secondary }
            Note {
                text: I18n.join([I18n.t("動画に必要な画素数が写真の半分以下（例：24 M の写真からフル HD）の時は、自動で高速現像（2×2 画素をまとめる）にします。"),
                                 I18n.t("仕上がりの細かさは同じで、数倍速くなります。"),
                                 root.v.quick ? I18n.t("（今の設定では高速現像になります）") : ""])
            }
            TextEdit {  // (it can be selected and copied)
                visible: Timelapse.lastExportReport !== ""
                text: Timelapse.lastExportReport
                readOnly: true
                selectByMouse: true
                textFormat: TextEdit.PlainText
                color: Theme.text
                selectionColor: Theme.accent
                font.pixelSize: 11
                font.family: "monospace"
                wrapMode: TextEdit.WordWrap
                Layout.fillWidth: true
            }
            RowLayout {
                visible: Timelapse.lastExportReport !== ""
                Button {
                    text: I18n.t("報告をコピー")
                    onClicked: Timelapse.copyReport()
                }
                Button {
                    text: I18n.t("ログのフォルダを開く")
                    onClicked: Timelapse.openLogFolder()
                }
            }
            Note {
                visible: Timelapse.lastExportReport !== ""
                text: I18n.t("報告はパソコンの情報と一緒にコピーされます。書き出しのたびにログにも残します：%@", [Timelapse.logPath])
            }
        }

        Section {
            title: I18n.t("結果")
            Layout.fillWidth: true
            Value { label: I18n.t("写真"); value: I18n.t("%@ 枚", [root.v.photos || 0]) }
            Value { label: I18n.t("動画"); value: I18n.t("%@ フレーム", [root.v.frames || 0]) + " · " + Number(root.v.seconds || 0).toFixed(2) + " s" }
            Value { label: I18n.t("写真 1 枚の表示"); value: (root.v.photos || 0) > 0 ? Number(root.v.perPhoto).toFixed(3) + " s" : "—" }
            Value {
                label: I18n.t("実際の時間")
                value: Number(root.v.realMinutes || 0).toFixed(0) + " min (" + Number(root.v.speed || 0).toFixed(0) + "×)"
            }
            Button {
                text: I18n.t("書き出し…")
                highlighted: true
                enabled: !Timelapse.busy && (root.v.warning || "") === "" && root.v.unavailable === ""
                onClicked: root.exportRequested()
            }
            Note { visible: root.v.isVideo === false; text: I18n.t("連番画像は動画編集ソフトで読み込めます（TIFF は 16 bit・sRGB）") }
        }
        Item { implicitHeight: 8 }
    }
}
