// Choose a process to add (grouped by category, with a search field)
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore

Popup {
    id: root
    property int position: 0
    property bool transformsOnly: false   // image adjustment: only processes of one image
    readonly property var groups: Catalog.groups()
    signal picked(string componentId, int position)

    function openAt(p) {
        position = p
        search.text = ""
        rebuild()
        open()
        search.forceActiveFocus()
    }

    function rebuild() {
        const q = search.text.trim().toLowerCase()
        items.clear()
        for (const g of groups) {
            for (const c of g.items) {
                if (transformsOnly && !c.transform) continue
                if (q !== "" && c.name.toLowerCase().indexOf(q) < 0 && c.description.toLowerCase().indexOf(q) < 0
                        && g.title.toLowerCase().indexOf(q) < 0)
                    continue
                items.append({ componentId: c.id, name: c.name, description: c.description, categoryTitle: g.title })
            }
        }
        list.currentIndex = items.count > 0 ? 0 : -1
    }

    function pick(i) {
        if (i < 0 || i >= items.count) return
        const id = items.get(i).componentId
        close()
        picked(id, position)
    }

    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.min(parent.width - 80, 600)
    height: Math.min(parent.height - 80, 680)
    modal: true
    focus: true
    padding: 12

    ListModel { id: items }
    SystemPalette { id: pal }

    ColumnLayout {
        anchors.fill: parent
        spacing: 8
        Label {
            text: I18n.t("処理を追加")
            font.bold: true
            font.pixelSize: 16
        }
        TextField {
            id: search
            Layout.fillWidth: true
            placeholderText: I18n.t("検索")
            onTextChanged: root.rebuild()
            Keys.onDownPressed: list.incrementCurrentIndex()
            Keys.onUpPressed: list.decrementCurrentIndex()
            onAccepted: root.pick(list.currentIndex)
        }
        ListView {
            id: list
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            model: items
            boundsBehavior: Flickable.StopAtBounds
            highlightMoveDuration: 0
            ScrollBar.vertical: ScrollBar {}
            section.property: "categoryTitle"
            section.delegate: Label {
                required property string section
                width: ListView.view.width
                text: section
                font.bold: true
                opacity: 0.6
                topPadding: 10
                bottomPadding: 4
            }
            delegate: ItemDelegate {
                width: ListView.view.width
                highlighted: ListView.isCurrentItem
                onClicked: root.pick(index)
                contentItem: ColumnLayout {
                    spacing: 2
                    Label {
                        text: name
                        font.bold: true
                        Layout.fillWidth: true
                    }
                    Label {
                        text: description
                        visible: text !== ""
                        wrapMode: Text.WordWrap
                        maximumLineCount: 2
                        elide: Text.ElideRight
                        font.pixelSize: 11
                        opacity: 0.65
                        Layout.fillWidth: true
                    }
                }
            }
        }
        Label {
            visible: items.count === 0
            text: I18n.t("見つかりません")
            opacity: 0.6
        }
    }
}
