// The camera of the live stack (LiveCameraPanel of the macOS app): the camera list and connecting, the
// drivers' settings (INDI, ZWO), the exposure and the camera's settings, the simulator, taking frames
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore

ColumnLayout {
    id: root
    spacing: 10
    signal chooseCaptureFolder()
    property bool showConnection: false
    property bool showSimulator: true
    readonly property var st: Live.settings
    // may be changed while frames are taken (the next frame uses them)
    readonly property var liveControls: ["gain", "offset", "target", "cooler", "dew"]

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
    component Disclosure: ColumnLayout {
        property string title
        property bool open: false
        default property alias content: inner.data
        Layout.fillWidth: true
        spacing: 4
        RowLayout {
            Layout.fillWidth: true
            IconButton {
                iconName: "chevronRight"
                rotation: parent.parent.open ? 90 : 0
                tint: Theme.secondary
                iconSize: 11
                onClicked: parent.parent.open = !parent.parent.open
            }
            Label {
                text: parent.parent.title
                Layout.fillWidth: true
                elide: Text.ElideRight
                MouseArea { anchors.fill: parent; onClicked: parent.parent.parent.open = !parent.parent.parent.open }
            }
        }
        ColumnLayout {
            id: inner
            visible: parent.open
            Layout.fillWidth: true
            Layout.leftMargin: 18
            spacing: 6
        }
    }

    // the cameras are looked for when the panel is first shown (USB, the INDI server)
    onVisibleChanged: if (visible && Live.cameras.length === 0 && !Live.listing && !Live.connected) Live.refreshCameras()

    // ---------------------------------------------------------------- the camera
    ColumnLayout {
        Layout.fillWidth: true
        spacing: 6
        RowLayout {
            Layout.fillWidth: true
            Header { title: I18n.t("カメラ"); icon: "camera" }
            Item { Layout.fillWidth: true }
            BusyIndicator { implicitWidth: 18; implicitHeight: 18; running: Live.listing || Live.connecting; visible: running }
            IconButton {
                iconName: "refresh"
                tint: Theme.text
                enabled: !Live.listing && !Live.connected
                onClicked: Live.refreshCameras()
                tip: I18n.t("つながっているカメラを探し直す")
            }
        }
        ComboBox {
            Layout.fillWidth: true
            enabled: !Live.connected
            model: Live.cameras.length > 0 ? Live.cameras.map(c => c.label)
                                           : [Live.listing ? I18n.t("探しています…") : I18n.t("見つかりません")]
            currentIndex: Math.max(0, Live.cameras.findIndex(c => c.id === Live.cameraId))
            onActivated: function(i) { if (Live.cameras.length > 0) Live.cameraId = Live.cameras[i].id }
        }
        Note {
            visible: Live.selectedCamera.description !== undefined
            text: Live.connected ? Live.camera.description : (Live.selectedCamera.description || "")
        }
        Button {
            Layout.fillWidth: true
            visible: !Live.connected
            text: I18n.t("接続")
            icon.width: 0
            highlighted: true
            enabled: Live.selectedCamera.id !== undefined && !Live.connecting
            onClicked: Live.connectCamera()
        }
        Button {
            Layout.fillWidth: true
            visible: !Live.connected && Live.cameraId.startsWith("ascom:")
            text: I18n.t("ドライバーの設定…")
            enabled: !Live.listing && !Live.connecting
            onClicked: Live.setupCamera()
            ToolTip.visible: hovered
            ToolTip.delay: 600
            ToolTip.text: I18n.t("ASCOM ドライバーの設定の窓を開きます（カメラの選択など、ドライバーによります）")
        }
        Button {
            Layout.fillWidth: true
            visible: Live.connected
            text: I18n.t("切断")
            enabled: !Live.cameraBusy
            onClicked: Live.disconnectCamera()
        }
        Repeater {
            model: Live.cameraNotes
            delegate: Note { text: modelData; font.pixelSize: 10 }
        }
        Disclosure {
            title: I18n.t("接続の設定（INDI・Alpaca・SDK）")
            open: root.showConnection
            onOpenChanged: root.showConnection = open
            enabled: !Live.connected
            WrapCheckBox {
                text: I18n.t("INDI サーバーのカメラも探す")
                checked: root.st.indiEnabled === true
                onToggled: Live.setSetting("indiEnabled", checked)
                ToolTip.visible: hovered
                ToolTip.delay: 600
                ToolTip.text: I18n.t("INDI（indiserver・KStars/Ekos・StellarMate・Astroberry）につながっているカメラ。キヤノン・ニコン・ソニーのデジカメも INDI の gPhoto ドライバーで使えます")
            }
            RowLayout {
                Layout.fillWidth: true
                enabled: root.st.indiEnabled === true
                TextField {
                    Layout.fillWidth: true
                    placeholderText: I18n.t("ホスト")
                    text: root.st.indiHost
                    onEditingFinished: Live.setSetting("indiHost", text)
                }
                TextField {
                    implicitWidth: 64
                    placeholderText: I18n.t("ポート")
                    text: String(root.st.indiPort)
                    validator: IntValidator { bottom: 1; top: 65535 }
                    onEditingFinished: Live.setSetting("indiPort", parseInt(text))
                }
            }
            WrapCheckBox {
                text: I18n.t("ASCOM Alpaca のカメラも探す")
                checked: root.st.alpacaEnabled === true
                onToggled: Live.setSetting("alpacaEnabled", checked)
                ToolTip.visible: hovered
                ToolTip.delay: 600
                ToolTip.text: I18n.t("ネットワークの ASCOM Alpaca のカメラ。Windows の PC で ASCOM Remote を動かすと、その PC の ASCOM ドライバーのカメラをほかの PC・Mac・スマホから使えます")
            }
            RowLayout {
                Layout.fillWidth: true
                enabled: root.st.alpacaEnabled === true
                TextField {
                    Layout.fillWidth: true
                    placeholderText: I18n.t("ホスト（空：自動で探す）")
                    text: root.st.alpacaHost
                    onEditingFinished: Live.setSetting("alpacaHost", text.trim())
                }
                TextField {
                    implicitWidth: 64
                    placeholderText: I18n.t("ポート")
                    text: String(root.st.alpacaPort)
                    validator: IntValidator { bottom: 1; top: 65535 }
                    onEditingFinished: Live.setSetting("alpacaPort", parseInt(text))
                }
            }
            Note {
                visible: Qt.platform.os === "windows"
                text: I18n.t("ASCOM のドライバー（ASCOM Platform とカメラの ASCOM ドライバー）は、入れるだけで一覧に出ます")
                font.pixelSize: 11
            }
            // phones: the makers' SDKs are for computers (the USB camera of a phone is reached through an INDI server)
            Note {
                visible: Files.mobile
                text: I18n.t("Android では USB のカメラ（ZWO・Player One など）を直接は使えません。Raspberry Pi などの INDI サーバーか、Windows の ASCOM Remote（Alpaca）に Wi-Fi でつなぐか、監視フォルダを使ってください")
                font.pixelSize: 11
            }
            SdkField {
                title: Qt.platform.os === "windows" ? I18n.t("ZWO ASI SDK（ASICamera2.dll）") : I18n.t("ZWO ASI SDK（libASICamera2）")
                key: "zwoLibrary"
                library: Qt.platform.os === "windows" ? "ASICamera2.dll" : "libASICamera2"
                help: Qt.platform.os === "windows"
                      ? I18n.t("ZWO の SDK の lib\\x64\\ASICamera2.dll を AstroStudio.exe の隣に置くと自動で使います（ThirdParty/ZWO に SDK を展開するとビルドのたびにコピー）。カメラには ZWO の ASI カメラドライバーも必要です。設定を変えたら ↻ で探し直します")
                      : I18n.t("ZWO の SDK の lib/x64（Raspberry Pi などは armv8）の libASICamera2.so を /usr/local/lib に入れると自動で使います（libusb も必要です）。設定を変えたら ↻ で探し直します")
            }
            SdkField {
                title: Qt.platform.os === "windows" ? I18n.t("Player One SDK（PlayerOneCamera.dll）") : I18n.t("Player One SDK（libPlayerOneCamera）")
                key: "playerOneLibrary"
                library: Qt.platform.os === "windows" ? "PlayerOneCamera.dll" : "libPlayerOneCamera"
                help: Qt.platform.os === "windows"
                      ? I18n.t("Player One の SDK の lib\\x64\\PlayerOneCamera.dll を AstroStudio.exe の隣に置くと自動で使います（ThirdParty/PlayerOne に SDK を展開するとビルドのたびにコピー）。カメラには Player One のカメラドライバーも必要です")
                      : I18n.t("Player One の SDK の libPlayerOneCamera.so を /usr/local/lib に入れると自動で使います")
            }
            SdkField {
                title: I18n.t("ほかのカメラの SDK のフォルダ（QHY・PoleMaster・SVBONY・ToupTek 系）")
                key: "sdkFolder"
                folder: true
                help: Qt.platform.os === "windows"
                      ? I18n.t("qhyccd.dll（QHY・PoleMaster）、SVBCameraSDK.dll（SVBONY）、toupcam.dll・altaircam.dll・ogmacam.dll など（64 bit 用）のあるフォルダ。AstroStudio.exe の隣に置いても使えます。カメラのドライバーも必要です")
                      : I18n.t("libqhyccd（QHY・PoleMaster）、libSVBCameraSDK（SVBONY）、libtoupcam・libaltaircam・libogmacam など（toupcam の系列）のあるフォルダ。/usr/local/lib に入れると自動で使います")
            }
        }
    }

    // ---------------------------------------------------------------- the exposure and the camera's settings
    Divider { visible: Live.connected }
    RowLayout {
        visible: Live.connected
        Layout.fillWidth: true
        enabled: !Live.cameraBusy
        Label { text: I18n.t("露出時間"); Layout.preferredWidth: 80 }
        TextField {
            id: exposureField
            implicitWidth: 72
            horizontalAlignment: Text.AlignRight
            text: Live.secondsText(root.st.exposureSeconds)
            onEditingFinished: {
                const v = parseFloat(text.replace("s", "").trim())
                if (!isNaN(v) && v > 0) Live.setSetting("exposureSeconds", Math.min(Live.exposureMax, Math.max(Live.exposureMin, v)))
                text = Live.secondsText(root.st.exposureSeconds)
            }
        }
        Label { text: I18n.t("秒"); font.pixelSize: 11 }
        IconButton {
            iconName: "clock"
            tint: Theme.text
            onClicked: exposureMenu.popup()
            tip: I18n.t("1 枚の露出。星が流れない長さに（赤道儀の追尾・焦点距離による）")
            Menu {
                id: exposureMenu
                Repeater {
                    model: [0.001, 0.01, 0.1, 0.5, 1, 2, 5, 10, 15, 30, 60, 120, 180, 300]
                    delegate: MenuItem {
                        text: Live.secondsText(modelData) + I18n.t(" 秒")
                        onTriggered: Live.setSetting("exposureSeconds", modelData)
                    }
                }
            }
        }
        Item { Layout.fillWidth: true }
    }
    Repeater {
        model: Live.connected ? Live.cameraControls : []
        delegate: CameraControlRow {
            control: modelData
            enabled: !Live.cameraBusy || root.liveControls.indexOf(modelData.id) >= 0
            onChanged: function(v) { Live.setControl(modelData.id, v) }
        }
    }
    Disclosure {
        visible: Live.connected && Live.simulatorControls.length > 0
        title: I18n.t("シミュレーター（練習用の空）")
        open: root.showSimulator
        onOpenChanged: root.showSimulator = open
        Repeater {
            model: Live.simulatorControls
            delegate: CameraControlRow {
                control: modelData
                onChanged: function(v) { Live.setControl(modelData.id, v) }
            }
        }
    }

    // ---------------------------------------------------------------- taking frames
    Divider { visible: Live.connected }
    ColumnLayout {
        visible: Live.connected
        Layout.fillWidth: true
        spacing: 6
        RowLayout {
            Layout.fillWidth: true
            enabled: !Live.cameraBusy
            Label { text: I18n.t("対象"); Layout.preferredWidth: 80 }
            TextField {
                Layout.fillWidth: true
                placeholderText: I18n.t("M42 など（ファイル名・FITS の OBJECT）")
                text: root.st.objectName
                onEditingFinished: Live.setSetting("objectName", text)
            }
        }
        RowLayout {
            Layout.fillWidth: true
            enabled: !Live.cameraBusy
            Label { text: I18n.t("枚数"); Layout.preferredWidth: 80 }
            TextField {
                implicitWidth: 60
                horizontalAlignment: Text.AlignRight
                text: String(root.st.frameLimit)
                validator: IntValidator { bottom: 0; top: 100000 }
                onEditingFinished: Live.setSetting("frameLimit", parseInt(text) || 0)
            }
            Label {
                text: root.st.frameLimit === 0 ? I18n.t("（0：止めるまで）") : I18n.t("枚で止める")
                color: Theme.secondary
                font.pixelSize: 11
            }
        }
        WrapCheckBox {
            enabled: !Live.cameraBusy
            text: I18n.t("撮ったフレームを保存する（FITS 16 bit）")
            checked: root.st.saveFrames === true
            onToggled: Live.setSetting("saveFrames", checked)
            ToolTip.visible: hovered
            ToolTip.delay: 600
            ToolTip.text: I18n.t("後で本格的に重ね直すときのために、1 枚ずつ保存します（対象名_日時 フォルダ / Light_0001.fits …）")
        }
        RowLayout {
            Layout.fillWidth: true
            Label {
                text: Files.mobile ? Files.appFolderTitle : root.st.captureFolder !== "" ? root.st.captureFolder : I18n.t("保存先：未設定")
                color: root.st.captureFolder !== "" ? Theme.text : Theme.secondary
                font.pixelSize: 11
                elide: Files.mobile ? Text.ElideNone : Text.ElideMiddle
                wrapMode: Files.mobile ? Text.Wrap : Text.NoWrap
                Layout.fillWidth: true
            }
            Button { visible: !Files.mobile; text: I18n.t("選ぶ…"); enabled: !Live.cameraBusy; onClicked: root.chooseCaptureFolder() }
        }
        Label {
            visible: Live.sessionFolder !== ""
            text: "📁 " + Live.sessionFolder.split(/[\\/]/).pop()
            color: Theme.accent
            font.pixelSize: 11
            elide: Text.ElideMiddle
            Layout.fillWidth: true
            MouseArea {
                anchors.fill: parent
                cursorShape: Qt.PointingHandCursor
                enabled: !Files.mobile  // (phones have no app that shows this folder)
                onClicked: Qt.openUrlExternally("file:///" + Live.sessionFolder.replace(/\\/g, "/").replace(/^\//, ""))
            }
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: 6
            Button {
                visible: Live.capturing
                Layout.fillWidth: true
                implicitHeight: 34
                text: "■  " + I18n.t("撮影を止める")
                onClicked: Live.stopCapture()
            }
            Button {
                visible: !Live.capturing
                Layout.fillWidth: true
                implicitHeight: 34
                text: "●  " + I18n.t("撮影開始")
                highlighted: true
                enabled: Live.makingMaster === ""
                onClicked: Live.startCapture()
            }
            Button {
                implicitWidth: 38
                implicitHeight: 34
                checkable: true
                checked: Live.paused
                enabled: Live.capturing
                onToggled: Live.paused = checked
                contentItem: Item {
                    Icon { anchors.centerIn: parent; name: "pause"; color: parent.parent.checked ? Theme.accent : Theme.text; implicitWidth: 15; implicitHeight: 15 }
                }
                ToolTip.visible: hovered
                ToolTip.delay: 600
                ToolTip.text: I18n.t("一時停止：今のフレームを撮り終えたら次を撮らずに待ちます（雲が通る間など）")
            }
            Button {
                implicitWidth: 38
                implicitHeight: 34
                onClicked: Live.reset()
                contentItem: Item {
                    Icon { anchors.centerIn: parent; name: "reset"; color: Theme.text; implicitWidth: 15; implicitHeight: 15 }
                }
                ToolTip.visible: hovered
                ToolTip.delay: 600
                ToolTip.text: I18n.t("リセット：重ねた像を捨てて、次のフレームから新しく重ねます（構図を変えたとき・設定を変えたとき）")
            }
        }
    }

    // the library of a camera maker's SDK
    component SdkField: ColumnLayout {
        id: sdk
        property string title
        property string key
        property string library
        property string help
        property bool folder: false  // a folder instead of the library
        visible: !Files.mobile
        Layout.fillWidth: true
        spacing: 4
        Label { text: sdk.title; font.pixelSize: 11; wrapMode: Text.Wrap; Layout.fillWidth: true }
        RowLayout {
            Layout.fillWidth: true
            TextField {
                Layout.fillWidth: true
                placeholderText: Qt.platform.os === "windows" ? I18n.t("自動（AstroStudio.exe の隣・PATH）") : I18n.t("自動（/usr/local/lib など）")
                text: root.st[sdk.key]
                onEditingFinished: Live.setSetting(sdk.key, text)
            }
            Button {
                text: I18n.t("選ぶ…")
                onClicked: {
                    libraryDialog.key = sdk.key
                    libraryDialog.library = sdk.folder ? sdk.title : sdk.library
                    libraryDialog.folder = sdk.folder
                    libraryDialog.open()
                }
            }
        }
        Note { text: sdk.help; font.pixelSize: 10 }
    }

    OpenDialog {
        id: libraryDialog
        property string key
        property string library
        title: library
        nameFilters: Qt.platform.os === "windows" ? [library + " (*.dll)"] : [library + " (*.so* *.dylib)"]
        onAccepted: {
            const u = (folder ? selectedFolder : selectedFile).toString()
            Live.setSetting(key, decodeURIComponent(u.replace(/^file:\/\/\//, Qt.platform.os === "windows" ? "" : "/")))
        }
    }
}
