// 極軸合わせ, laid out like the macOS app (PolarAlignView): the site, the camera and the plate solving on the left,
// the camera's picture with the solution drawn on it in the middle, the methods (rotation, the polar scope reticle,
// drift) on the right, the state across the bottom
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore

Item {
    id: page
    property bool showSimulator: true
    function editSites() { sitePicker.edit() }  // (also the checks of the screens)

    component Header: RowLayout {
        property string title
        property string icon
        spacing: 7
        Icon { name: parent.icon; color: Theme.text; implicitWidth: 17; implicitHeight: 17 }
        Label { text: parent.title; font.bold: true; font.pixelSize: 14 }
    }
    component Divider: Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.separator }
    component Note: Label {
        color: Theme.secondary
        font.pixelSize: 11
        wrapMode: Text.WordWrap
        Layout.fillWidth: true
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        SplitView {
            Layout.fillWidth: true
            Layout.fillHeight: true
            orientation: Qt.Horizontal

            // ---------------------------------------------------------------- the camera and the settings
            Rectangle {
                SplitView.preferredWidth: 310
                SplitView.minimumWidth: 280
                SplitView.maximumWidth: 400
                color: Theme.window
                ScrollView {
                    id: side
                    anchors.fill: parent
                    contentWidth: availableWidth
                    clip: true
                    ColumnLayout {
                        x: 14
                        width: side.availableWidth - 28
                        spacing: 14
                        Item { implicitHeight: 0 }
                        SitePicker { id: sitePicker }
                        Divider {}
                        // the camera
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 6
                            onVisibleChanged: if (visible && Polar.cameras.length === 0 && !Polar.listing && !Polar.connected) Polar.refreshCameras()
                            RowLayout {
                                Layout.fillWidth: true
                                Header { title: I18n.t("カメラ"); icon: "camera" }
                                Item { Layout.fillWidth: true }
                                BusyIndicator { implicitWidth: 18; implicitHeight: 18; running: Polar.listing || Polar.connecting; visible: running }
                                IconButton {
                                    iconName: "refresh"
                                    tint: Theme.text
                                    enabled: !Polar.listing && !Polar.connected
                                    onClicked: Polar.refreshCameras()
                                    tip: I18n.t("つながっているカメラを探し直す（INDI・ZWO の設定はライブスタックの画面で）")
                                }
                            }
                            ComboBox {
                                Layout.fillWidth: true
                                enabled: !Polar.connected
                                model: Polar.cameras.length > 0 ? Polar.cameras.map(c => c.label)
                                                                : [Polar.listing ? I18n.t("探しています…") : I18n.t("見つかりません")]
                                currentIndex: Math.max(0, Polar.cameras.findIndex(c => c.id === Polar.cameraId))
                                onActivated: function(i) { if (Polar.cameras.length > 0) Polar.cameraId = Polar.cameras[i].id }
                            }
                            Note {
                                visible: text !== ""
                                text: Polar.connected ? Polar.camera.description : (Polar.selectedCamera.description || "")
                            }
                            RowLayout {
                                Layout.fillWidth: true
                                Button {
                                    visible: !Polar.connected
                                    Layout.fillWidth: true
                                    text: "▶  " + I18n.t("接続して写す")
                                    highlighted: true
                                    enabled: Polar.selectedCamera.id !== undefined && !Polar.connecting
                                    onClicked: Polar.connectAndStart()
                                }
                                Button {
                                    visible: Polar.connected && Polar.looping
                                    Layout.fillWidth: true
                                    text: "❚❚  " + I18n.t("止める")
                                    onClicked: Polar.stop()
                                }
                                Button {
                                    visible: Polar.connected && !Polar.looping
                                    Layout.fillWidth: true
                                    text: "▶  " + I18n.t("写す")
                                    highlighted: true
                                    onClicked: Polar.start()
                                }
                                Button { visible: Polar.connected; text: I18n.t("切断"); onClicked: Polar.disconnectCamera() }
                            }
                            Repeater {
                                model: Polar.cameraNotes
                                delegate: Note { text: modelData; font.pixelSize: 10 }
                            }
                            Note {
                                text: I18n.t("極軸望遠鏡の代わりのカメラ（ZWO・QHY の極軸カメラ、ガイドカメラ＋短い焦点のレンズ）。画角 3〜20° くらいが合わせやすいです")
                                font.pixelSize: 10
                            }
                        }
                        // the camera's settings
                        Divider { visible: Polar.connected }
                        ColumnLayout {
                            visible: Polar.connected
                            Layout.fillWidth: true
                            spacing: 8
                            RowLayout {
                                Layout.fillWidth: true
                                Label { text: I18n.t("露出時間"); Layout.preferredWidth: 80 }
                                TextField {
                                    implicitWidth: 70
                                    horizontalAlignment: Text.AlignRight
                                    text: Polar.secondsText(Polar.exposure)
                                    onEditingFinished: {
                                        const v = parseFloat(text)
                                        if (!isNaN(v) && v > 0) Polar.exposure = Math.min(60, v)
                                        text = Polar.secondsText(Polar.exposure)
                                    }
                                }
                                Label { text: I18n.t("秒"); font.pixelSize: 11 }
                                IconButton {
                                    iconName: "clock"
                                    tint: Theme.text
                                    onClicked: exposureMenu.popup()
                                    tip: I18n.t("星が 30 個以上写る長さに（ふつう 0.5〜3 秒）。ねじを回している間も次々に撮ります")
                                    Menu {
                                        id: exposureMenu
                                        Repeater {
                                            model: [0.2, 0.5, 1, 2, 3, 5]
                                            delegate: MenuItem {
                                                text: Polar.secondsText(modelData) + I18n.t(" 秒")
                                                onTriggered: Polar.exposure = modelData
                                            }
                                        }
                                    }
                                }
                                Item { Layout.fillWidth: true }
                            }
                            Repeater {
                                model: Polar.cameraControls
                                delegate: CameraControlRow {
                                    control: modelData
                                    onChanged: function(v) { Polar.setControl(modelData.id, v) }
                                }
                            }
                            // the simulator
                            ColumnLayout {
                                visible: Polar.simulatorControls.length > 0
                                Layout.fillWidth: true
                                spacing: 4
                                RowLayout {
                                    Layout.fillWidth: true
                                    IconButton {
                                        iconName: "chevronRight"
                                        rotation: page.showSimulator ? 90 : 0
                                        tint: Theme.secondary
                                        iconSize: 11
                                        onClicked: page.showSimulator = !page.showSimulator
                                    }
                                    Label {
                                        text: I18n.t("シミュレーター（練習用の空と赤道儀）")
                                        Layout.fillWidth: true
                                        elide: Text.ElideRight
                                        MouseArea { anchors.fill: parent; onClicked: page.showSimulator = !page.showSimulator }
                                    }
                                }
                                ColumnLayout {
                                    visible: page.showSimulator
                                    Layout.fillWidth: true
                                    Layout.leftMargin: 18
                                    spacing: 6
                                    Repeater {
                                        model: Polar.simulatorControls
                                        delegate: CameraControlRow {
                                            control: modelData
                                            onChanged: function(v) { Polar.setControl(modelData.id, v) }
                                        }
                                    }
                                    Note { text: I18n.t("「極軸の高度・方位のずれ」が赤道儀のねじの代わりです"); font.pixelSize: 10 }
                                }
                            }
                        }
                        Divider {}
                        // plate solving
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 6
                            Header { title: I18n.t("星の位置の解析"); icon: "scope" }
                            RowLayout {
                                Label { text: I18n.t("写る範囲（横）"); Layout.preferredWidth: 100 }
                                TextField {
                                    implicitWidth: 70
                                    horizontalAlignment: Text.AlignRight
                                    placeholderText: I18n.t("自動")
                                    text: Polar.fov > 0 ? Number(Polar.fov).toFixed(2) : ""
                                    onEditingFinished: {
                                        const v = parseFloat(text)
                                        Polar.fov = isNaN(v) ? 0 : v
                                        text = Polar.fov > 0 ? Number(Polar.fov).toFixed(2) : ""
                                    }
                                    ToolTip.visible: hovered
                                    ToolTip.delay: 600
                                    ToolTip.text: I18n.t("空欄：自動で探します。焦点距離 f mm・センサーの横 w mm なら 2·atan(w / 2f)")
                                }
                                Label { text: "°"; font.pixelSize: 11 }
                            }
                            WrapCheckBox {
                                text: I18n.t("大気差を補正する")
                                checked: Polar.refraction
                                onToggled: Polar.refraction = checked
                                ToolTip.visible: hovered
                                ToolTip.delay: 600
                                ToolTip.text: I18n.t("オン：赤道儀の軸を本当の天の極へ（大気で星が浮き上がって見える分を差し引く）。オフ：見かけの極へ（北極星が見える位置に合わせる極軸望遠鏡と同じ）")
                            }
                            Note {
                                visible: Polar.poleStar.refraction !== undefined
                                text: I18n.t("極の高さで大気差 %@′（場所の緯度から）", [Number(Polar.poleStar.refraction || 0).toFixed(1)])
                                font.pixelSize: 10
                            }
                            Note {
                                text: I18n.t("天の極のまわり（赤緯 ±70° より極側、10.5 等までの星 6,693 個）の星の並びから、写っている場所を計算します")
                                font.pixelSize: 10
                            }
                        }
                        Item { implicitHeight: 8 }
                    }
                }
            }

            // ---------------------------------------------------------------- the picture
            ColumnLayout {
                SplitView.fillWidth: true
                SplitView.minimumWidth: 460
                spacing: 0
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 36
                    color: Theme.window
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 10
                        anchors.rightMargin: 10
                        spacing: 10
                        Segmented {
                            model: [{ value: 1, text: I18n.t("全体") }, { value: 2, text: "×2" }, { value: 4, text: "×4" }, { value: 8, text: "×8" }]
                            current: Polar.zoom
                            onActivated: function(v) { Polar.zoom = v }
                            HoverHandler { id: zoomHover }
                            ToolTip.visible: zoomHover.hovered
                            ToolTip.delay: 600
                            ToolTip.text: I18n.t("拡大：軸（＋）・追いかけている星の付近")
                        }
                        CheckBox { text: I18n.t("星の名前"); checked: Polar.showStars; onToggled: Polar.showStars = checked }
                        Item { Layout.fillWidth: true }
                        Label {
                            visible: Polar.solved
                            text: I18n.t("星 %@ 個  %@°  %@″/px  %@ ms", [Polar.solution.matched || 0, Number(Polar.solution.fov || 0).toFixed(2),
                                                                         Number(Polar.solution.scale || 0).toFixed(1),
                                                                         Math.round((Polar.solution.seconds || 0) * 1000)])
                            color: Theme.secondary
                            font.pixelSize: 11
                        }
                    }
                    Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: Theme.separator }
                }
                PolarImageArea {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                }
            }

            // ---------------------------------------------------------------- the methods
            Rectangle {
                SplitView.preferredWidth: 380
                SplitView.minimumWidth: 340
                SplitView.maximumWidth: 500
                color: Theme.window
                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: 12
                    spacing: 10
                    Segmented {
                        Layout.fillWidth: true
                        stretch: true
                        model: [{ value: "rotate", text: I18n.t("回転法") }, { value: "reticle", text: I18n.t("極軸望遠鏡") },
                                { value: "drift", text: I18n.t("ドリフト法") }]
                        current: Polar.method
                        onActivated: function(v) { Polar.method = v }
                    }
                    Label {
                        text: Polar.method === "rotate" ? I18n.t("回転法（極軸カメラ・星の位置の解析）")
                              : Polar.method === "reticle" ? I18n.t("北極星の時角（極軸望遠鏡のスケール）")
                              : I18n.t("ドリフト法（主鏡筒のカメラ）")
                        font.bold: true
                        font.pixelSize: 14
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }
                    ScrollView {
                        id: methodScroll
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        contentWidth: availableWidth
                        clip: true
                        ColumnLayout {
                            width: methodScroll.availableWidth - 4
                            spacing: 0
                            PolarRotatePanel { visible: Polar.method === "rotate"; Layout.fillWidth: true }
                            PolarReticlePanel { visible: Polar.method === "reticle"; Layout.fillWidth: true }
                            PolarDriftPanel { visible: Polar.method === "drift"; Layout.fillWidth: true }
                        }
                    }
                }
            }
        }

        // ---------------------------------------------------------------- the state
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: 30
            color: Theme.window
            Rectangle { width: parent.width; height: 1; color: Theme.separator }
            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 12
                anchors.rightMargin: 12
                spacing: 10
                Rectangle { implicitWidth: 8; implicitHeight: 8; radius: 4; color: Polar.looping ? "#34c759" : "#8e8e93" }
                Label {
                    text: Polar.looping ? I18n.t("撮影中") : !Polar.connected ? I18n.t("カメラなし") : I18n.t("止まっています")
                    font.pixelSize: 11
                    font.bold: true
                }
                // always in place (only shown or not): the picture above must not move
                ProgressBar { value: Polar.progress; Layout.preferredWidth: 80; opacity: Polar.looping && Polar.progress > 0 ? 1 : 0 }
                BusyIndicator { implicitWidth: 18; implicitHeight: 18; running: Polar.solving; opacity: running ? 1 : 0 }
                Label { text: Polar.status; color: Theme.secondary; font.pixelSize: 11; elide: Text.ElideRight; Layout.fillWidth: true }
                Label { text: I18n.t("%@ フレーム", [Polar.frames]); color: Theme.secondary; font.pixelSize: 11 }
            }
        }
    }
}
