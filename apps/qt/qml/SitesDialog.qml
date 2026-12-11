// The saved observing sites (ObservingSitesView of the macOS app, without the map): a list, and the chosen one's
// name, latitude, longitude, elevation and note
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore

Dialog {
    id: root
    modal: true
    title: I18n.t("撮影場所")
    width: Math.min(760, parent ? parent.width - 40 : 760)
    height: Math.min(520, parent ? parent.height - 40 : 520)
    standardButtons: Dialog.NoButton
    property int selected: 0
    property var draft: ({})

    function select(i) {
        selected = Math.max(0, Math.min(Sites.sites.length - 1, i))
        draft = Object.assign({}, Sites.sites[selected])
        nameField.text = draft.name
        latField.text = Number(draft.latitude).toFixed(6)
        lonField.text = Number(draft.longitude).toFixed(6)
        elevField.text = Number(draft.elevation).toFixed(0)
        noteField.text = draft.note || ""
    }
    // the fields read into the draft and saved (false when an angle cannot be read)
    function commit() {
        const lat = Sites.parseAngle(latField.text, true)
        const lon = Sites.parseAngle(lonField.text, false)
        const d = Object.assign({}, draft)
        d.name = nameField.text
        if (!isNaN(lat)) d.latitude = lat
        if (!isNaN(lon)) d.longitude = lon
        const e = parseFloat(elevField.text)
        if (!isNaN(e)) d.elevation = e
        d.note = noteField.text
        Sites.update(selected, d)
        select(selected)
        return !isNaN(lat) && !isNaN(lon)
    }
    onAboutToShow: select(Sites.currentIndex)

    ColumnLayout {
        anchors.fill: parent
        spacing: 10
        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 12
            // the list
            ColumnLayout {
                Layout.preferredWidth: 230
                Layout.fillHeight: true
                spacing: 6
                ListView {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    model: Sites.sites
                    ScrollBar.vertical: ScrollBar {}
                    delegate: ItemDelegate {
                        width: ListView.view.width - 8
                        highlighted: index === root.selected
                        onClicked: root.select(index)
                        contentItem: ColumnLayout {
                            spacing: 1
                            RowLayout {
                                Label { text: modelData.name; elide: Text.ElideRight; Layout.fillWidth: true }
                                Label { visible: index === Sites.currentIndex; text: "✓"; color: Theme.accent }
                            }
                            Label {
                                text: Number(modelData.latitude).toFixed(4) + ", " + Number(modelData.longitude).toFixed(4)
                                color: Theme.secondary
                                font.pixelSize: 10
                                font.family: "monospace"
                            }
                        }
                    }
                }
                RowLayout {
                    IconButton {
                        iconName: "plus"
                        tint: Theme.text
                        tip: I18n.t("今の場所の位置で新しい場所を追加")
                        onClicked: {
                            Sites.add({ name: I18n.t("新しい場所"), latitude: root.draft.latitude, longitude: root.draft.longitude,
                                        elevation: root.draft.elevation, note: "" })
                            root.select(Sites.sites.length - 1)
                        }
                    }
                    IconButton {
                        iconName: "minus"
                        tint: Theme.text
                        enabled: Sites.sites.length > 1
                        tip: I18n.t("選んだ場所を削除")
                        onClicked: { Sites.remove(root.selected); root.select(Sites.currentIndex) }
                    }
                }
            }
            Rectangle { Layout.fillHeight: true; implicitWidth: 1; color: Theme.separator }
            // the chosen one
            GridLayout {
                Layout.fillWidth: true
                Layout.alignment: Qt.AlignTop
                columns: 2
                columnSpacing: 10
                rowSpacing: 8
                Label { text: I18n.t("名前") }
                TextField { id: nameField; Layout.fillWidth: true; onAccepted: root.commit() }
                Label { text: I18n.t("緯度") }
                RowLayout {
                    TextField { id: latField; implicitWidth: 160; placeholderText: I18n.t("35.6812（南緯は −）"); onAccepted: root.commit() }
                    Label { text: root.draft.latitudeText || ""; color: Theme.secondary; font.pixelSize: 11 }
                }
                Label { text: I18n.t("経度") }
                RowLayout {
                    TextField { id: lonField; implicitWidth: 160; placeholderText: I18n.t("139.7671（西経は −）"); onAccepted: root.commit() }
                    Label { text: root.draft.longitudeText || ""; color: Theme.secondary; font.pixelSize: 11 }
                }
                Label { text: I18n.t("標高") }
                RowLayout {
                    TextField { id: elevField; implicitWidth: 90; horizontalAlignment: Text.AlignRight; onAccepted: root.commit() }
                    Label { text: "m"; font.pixelSize: 11 }
                }
                Label { text: I18n.t("メモ") }
                TextField { id: noteField; Layout.fillWidth: true; placeholderText: I18n.t("駐車場・電源・方角の見え方など"); onAccepted: root.commit() }
                Item { implicitWidth: 1 }
                RowLayout {
                    Button {
                        text: I18n.t("この場所を使う")
                        highlighted: true
                        enabled: root.selected !== Sites.currentIndex
                        onClicked: { root.commit(); Sites.currentIndex = root.selected }
                    }
                    Button { text: I18n.t("変更を保存"); onClicked: root.commit() }
                }
                Item { implicitWidth: 1 }
                Label {
                    text: I18n.t("緯度・経度は 35°40′52″ の形でも入力できます")
                    color: Theme.secondary
                    font.pixelSize: 10
                }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Label {
                text: I18n.t("極軸合わせ・FITS（SITELAT / SITELONG）・シミュレーターがこの場所を使います")
                color: Theme.secondary
                font.pixelSize: 11
                elide: Text.ElideRight
                Layout.fillWidth: true
            }
            Button { text: I18n.t("閉じる"); onClicked: { root.commit(); root.close() } }
        }
    }
}
