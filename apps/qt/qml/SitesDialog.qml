// The saved observing sites (ObservingSitesView of the macOS app): a list, and the chosen one on a map (click to
// move it, search by place name or address) with its name, latitude, longitude, elevation and note
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore

Dialog {
    id: root
    modal: true
    title: I18n.t("撮影場所")
    readonly property bool narrow: parent !== null && parent.width < 700  // (phones upright)
    width: Math.min(900, parent ? parent.width - 40 : 900)
    height: Math.min(narrow ? 820 : 700, parent ? parent.height - (narrow ? 16 : 40) : 700)
    standardButtons: Dialog.NoButton
    property int selected: 0
    property var draft: ({})

    function select(i, keepMap) {
        selected = Math.max(0, Math.min(Sites.sites.length - 1, i))
        draft = Object.assign({}, Sites.sites[selected])
        nameField.text = draft.name
        latField.text = Number(draft.latitude).toFixed(6)
        lonField.text = Number(draft.longitude).toFixed(6)
        elevField.text = Number(draft.elevation).toFixed(0)
        noteField.text = draft.note || ""
        if (!keepMap) siteMap.show(draft.latitude, draft.longitude)  // (a click on the map leaves it where it is)
    }
    // the map / a search result moved the site: its latitude and longitude, saved
    function moveTo(lat, lon, name) {
        latField.text = Number(Math.max(-90, Math.min(90, lat))).toFixed(6)
        lonField.text = Number(siteMap.wrapLon(lon)).toFixed(6)
        if (name) nameField.text = name
        commit()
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
        select(selected, true)
        return !isNaN(lat) && !isNaN(lon)
    }
    onAboutToShow: { Maps.clearResults(); select(Sites.currentIndex) }

    ColumnLayout {
        anchors.fill: parent
        spacing: 10
        GridLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            columns: root.narrow ? 1 : 3
            columnSpacing: 12
            rowSpacing: 8
            // the list
            ColumnLayout {
                Layout.preferredWidth: 230
                Layout.fillWidth: root.narrow
                Layout.fillHeight: !root.narrow
                Layout.preferredHeight: root.narrow ? 120 : -1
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
                        tip: I18n.t("今の地図の位置で新しい場所を追加")
                        onClicked: {
                            Sites.add({ name: I18n.t("新しい場所"), latitude: siteMap.centerLat, longitude: siteMap.centerLon,
                                        elevation: 0, note: "" })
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
            Rectangle { visible: !root.narrow; Layout.fillHeight: true; implicitWidth: 1; color: Theme.separator }
            // the chosen one: search, map, fields
            ColumnLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                spacing: 6
                RowLayout {
                    Layout.fillWidth: true
                    TextField {
                        id: searchField
                        Layout.fillWidth: true
                        placeholderText: I18n.t("地名・住所で探す（例：富士山 五合目）")
                        onAccepted: Maps.search(text, root.draft.latitude, root.draft.longitude)
                    }
                    Button {
                        text: I18n.t("探す")
                        enabled: searchField.text.trim() !== "" && !Maps.searching
                        onClicked: Maps.search(searchField.text, root.draft.latitude, root.draft.longitude)
                    }
                    BusyIndicator { visible: Maps.searching; running: visible; implicitWidth: 22; implicitHeight: 22 }
                }
                // the results: a click moves the site there (and names it)
                ListView {
                    id: resultList
                    visible: Maps.results.length > 0
                    Layout.fillWidth: true
                    Layout.preferredHeight: Math.min(contentHeight, 132)
                    clip: true
                    model: Maps.results
                    ScrollBar.vertical: ScrollBar {}
                    delegate: ItemDelegate {
                        width: ListView.view.width - 8
                        topPadding: 3
                        bottomPadding: 3
                        onClicked: {
                            root.moveTo(modelData.latitude, modelData.longitude, modelData.name)
                            siteMap.show(modelData.latitude, modelData.longitude)
                            Maps.clearResults()
                        }
                        contentItem: ColumnLayout {
                            spacing: 0
                            Label { text: modelData.name; elide: Text.ElideRight; Layout.fillWidth: true }
                            Label { text: modelData.detail; color: Theme.secondary; font.pixelSize: 10; elide: Text.ElideRight; Layout.fillWidth: true }
                        }
                    }
                }
                Label {
                    visible: Maps.searchMessage !== "" || Maps.results.length > 0
                    text: Maps.searchMessage !== "" ? Maps.searchMessage : Maps.searchSource
                    color: Maps.searchMessage !== "" ? Theme.warning : Theme.secondary
                    font.pixelSize: 10
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
                SiteMap {
                    id: siteMap
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.minimumHeight: root.narrow ? 110 : 220
                    radius: 6
                    latitude: root.draft.latitude !== undefined ? root.draft.latitude : 35.6812
                    longitude: root.draft.longitude !== undefined ? root.draft.longitude : 139.7671
                    others: Sites.sites.filter((s, i) => i !== root.selected)
                    onPicked: function(lat, lon) { root.moveTo(lat, lon, "") }
                }
                Label {
                    wrapMode: Text.Wrap
                    Layout.fillWidth: true
                    text: I18n.t("地図をクリックした所に場所を移します（ドラッグで移動、ホイールで拡大）")
                    color: Theme.secondary
                    font.pixelSize: 10
                }
                GridLayout {
                    Layout.fillWidth: true
                    columns: root.narrow ? 2 : 4
                    columnSpacing: 8
                    rowSpacing: 6
                    Label { text: I18n.t("名前") }
                    TextField { id: nameField; Layout.fillWidth: true; Layout.columnSpan: root.narrow ? 1 : 3; onAccepted: root.commit() }
                    Label { text: I18n.t("緯度") }
                    ColumnLayout {
                        spacing: 0
                        TextField { id: latField; implicitWidth: 160; placeholderText: I18n.t("35.6812（南緯は −）"); onAccepted: root.commit() }
                        Label { text: root.draft.latitudeText || ""; color: Theme.secondary; font.pixelSize: 10 }
                    }
                    Label { text: I18n.t("経度") }
                    ColumnLayout {
                        spacing: 0
                        TextField { id: lonField; implicitWidth: 160; placeholderText: I18n.t("139.7671（西経は −）"); onAccepted: root.commit() }
                        Label { text: root.draft.longitudeText || ""; color: Theme.secondary; font.pixelSize: 10 }
                    }
                    Label { text: I18n.t("標高") }
                    RowLayout {
                        TextField { id: elevField; implicitWidth: 90; horizontalAlignment: Text.AlignRight; onAccepted: root.commit() }
                        Label { text: "m"; font.pixelSize: 11 }
                    }
                    Label { text: I18n.t("メモ") }
                    TextField { id: noteField; Layout.fillWidth: true; placeholderText: I18n.t("駐車場・電源・方角の見え方など"); onAccepted: root.commit() }
                }
                RowLayout {
                    Layout.fillWidth: true
                    Button {
                        text: I18n.t("この場所を使う")
                        highlighted: true
                        enabled: root.selected !== Sites.currentIndex
                        onClicked: { root.commit(); Sites.currentIndex = root.selected }
                    }
                    Button { text: I18n.t("変更を保存"); onClicked: root.commit() }
                    Item { Layout.fillWidth: true }
                    Label {
                        visible: !root.narrow
                        text: I18n.t("緯度・経度は 35°40′52″ の形でも入力できます")
                        color: Theme.secondary
                        font.pixelSize: 10
                    }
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
