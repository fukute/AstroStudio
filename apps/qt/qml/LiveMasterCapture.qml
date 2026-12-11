// Dark / flat / bias frames taken with the connected camera and averaged into a master (LiveMasterCapture)
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore

Rectangle {
    id: root
    implicitHeight: body.implicitHeight + 16
    radius: 6
    color: Qt.rgba(Theme.secondary.r, Theme.secondary.g, Theme.secondary.b, 0.08)
    readonly property var st: Live.settings
    readonly property var kinds: [{ kind: "dark", label: I18n.t("ダーク") }, { kind: "flat", label: I18n.t("フラット") },
                                  { kind: "bias", label: I18n.t("バイアス") }]

    function help(k) {
        if (k === "dark") return I18n.t("今の露出時間（%@ 秒）でふたをして撮り、マスターダークにします", [Live.secondsText(st.exposureSeconds)])
        if (k === "flat") return I18n.t("フラットを撮り、マスターフラットにします（バイアスがあれば引きます）")
        return I18n.t("最短の露出で撮り、マスターバイアスにします（フラットから引きます）")
    }

    ColumnLayout {
        id: body
        x: 8
        y: 8
        width: parent.width - 16
        spacing: 6
        Label { text: I18n.t("カメラでマスターを撮る"); font.bold: true }
        RowLayout {
            Layout.fillWidth: true
            Label { text: I18n.t("枚数") }
            TextField {
                implicitWidth: 50
                horizontalAlignment: Text.AlignRight
                text: String(root.st.masterCount)
                validator: IntValidator { bottom: 1; top: 500 }
                onEditingFinished: Live.setSetting("masterCount", parseInt(text) || 1)
            }
            Label {
                text: I18n.t("枚を平均（飛び出した値は除く）")
                color: Theme.secondary
                font.pixelSize: 11
                elide: Text.ElideRight
                Layout.fillWidth: true
            }
        }
        RowLayout {
            Layout.fillWidth: true
            CheckBox {
                text: I18n.t("フラットの露出を自動で")
                checked: root.st.flatAuto === true
                onToggled: Live.setSetting("flatAuto", checked)
                ToolTip.visible: hovered
                ToolTip.delay: 600
                ToolTip.text: I18n.t("試し撮りして、明るさが 45% くらいになる露出を探します")
            }
            TextField {
                visible: root.st.flatAuto !== true
                implicitWidth: 60
                horizontalAlignment: Text.AlignRight
                text: Live.secondsText(root.st.flatExposure)
                onEditingFinished: { const v = parseFloat(text); if (v > 0) Live.setSetting("flatExposure", v) }
            }
            Label { visible: root.st.flatAuto !== true; text: I18n.t("秒"); font.pixelSize: 11 }
        }
        Flow {
            Layout.fillWidth: true
            spacing: 6
            Repeater {
                model: root.kinds
                delegate: Button {
                    text: modelData.label
                    enabled: Live.connected && !Live.cameraBusy
                    onClicked: Live.captureMaster(modelData.kind)
                    ToolTip.visible: hovered
                    ToolTip.delay: 600
                    ToolTip.text: root.help(modelData.kind)
                }
            }
            BusyIndicator { visible: Live.makingMaster !== ""; running: visible; implicitWidth: 22; implicitHeight: 22 }
            Button { visible: Live.makingMaster !== ""; text: I18n.t("中止"); onClicked: Live.cancelMaster() }
        }
        Label {
            text: I18n.t("ダーク：鏡筒にふたをして、ライトと同じ露出・ゲイン・温度で。フラット：白い光（フラットパネル・薄明の空）を一様に当てて。バイアス：ふたをして最短の露出で")
            color: Theme.secondary
            font.pixelSize: 10
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        }
    }
}
