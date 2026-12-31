// The three parts of a screen (settings | picture | results). Computers and tablets across: side by side, the
// widths dragged. Phones: the picture stays in sight — above (upright; its height is dragged, "∧" folds it) or on
// the right (across) — and the other two parts share the rest, one at a time.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore

Item {
    id: root
    property Item settingsPane
    property Item picturePane
    property Item resultsPane: null
    property string leftTitle
    property string rightTitle
    property real leftWidth: 320
    property real leftMinimum: 290
    property real leftMaximum: 440
    property real centerMinimum: 420
    property real rightWidth: 360
    property real rightMinimum: 300
    property real rightMaximum: 520

    readonly property bool compact: ApplicationWindow.window !== null && ApplicationWindow.window.compact === true
    readonly property bool upright: compact && height > width
    property int section: 0           // phones: 0 the left part, 1 the right part
    property real share: 0.52         // phones upright: the picture's part of the height
    property bool folded: false

    function place(item, slot) {
        if (!item) return
        item.parent = slot
        item.anchors.fill = slot
    }
    function arrange() {
        place(settingsPane, compact ? phoneLeft : wideLeft)
        place(picturePane, compact ? phoneCenter : wideCenter)
        place(resultsPane, compact ? phoneRight : wideRight)
    }
    Component.onCompleted: arrange()
    onCompactChanged: arrange()

    SplitView {
        anchors.fill: parent
        visible: !root.compact
        orientation: Qt.Horizontal
        Item {
            id: wideLeft
            // (a narrow window: the side panes give way first, down to their minimum)
            SplitView.preferredWidth: Math.max(root.leftMinimum, Math.min(root.leftWidth, root.width - root.centerMinimum - (root.resultsPane ? root.rightWidth : 0) - 4))
            SplitView.minimumWidth: root.leftMinimum
            SplitView.maximumWidth: root.leftMaximum
        }
        Item { id: wideCenter; clip: true; SplitView.fillWidth: true; SplitView.minimumWidth: root.centerMinimum }
        Item {
            id: wideRight
            visible: root.resultsPane !== null
            SplitView.preferredWidth: root.rightWidth
            SplitView.minimumWidth: root.rightMinimum
            SplitView.maximumWidth: root.rightMaximum
        }
    }

    Item {
        id: phone
        anchors.fill: parent
        visible: root.compact
        readonly property real pictureHeight: root.folded ? 0 : Math.round(Math.max(150, Math.min(phone.height - 170, phone.height * root.share)))

        Item {
            id: phoneCenter
            clip: true
            visible: root.compact && (!root.upright || !root.folded)
            x: root.upright ? 0 : panel.width + 1
            width: root.upright ? parent.width : parent.width - x
            height: root.upright ? phone.pictureHeight : parent.height
        }
        Rectangle {  // across: the line between the two
            visible: !root.upright
            x: panel.width
            width: 1
            height: parent.height
            color: Theme.separator
        }
        ColumnLayout {
            id: panel
            y: root.upright ? phone.pictureHeight : 0
            width: root.upright ? parent.width : Math.min(380, Math.round(parent.width * 0.44))
            height: parent.height - y
            spacing: 0
            Rectangle {
                Layout.fillWidth: true
                visible: root.upright || root.resultsPane !== null
                implicitHeight: 46
                color: Theme.window
                MouseArea {  // the bar moves the edge of the picture
                    anchors.fill: parent
                    enabled: root.upright
                    preventStealing: true
                    property real startY
                    property real startHeight
                    onPressed: function(m) { startY = mapToItem(phone, m.x, m.y).y; startHeight = phone.pictureHeight }
                    onPositionChanged: function(m) {
                        const h = startHeight + mapToItem(phone, m.x, m.y).y - startY
                        root.folded = h < 90
                        if (!root.folded) root.share = Math.max(0.2, Math.min(0.75, h / phone.height))
                    }
                }
                Rectangle {
                    visible: root.upright
                    anchors.horizontalCenter: parent.horizontalCenter
                    y: 3
                    width: 36
                    height: 4
                    radius: 2
                    color: Theme.fill(0.3)
                }
                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 10
                    anchors.rightMargin: 4
                    anchors.topMargin: root.upright ? 9 : 5
                    anchors.bottomMargin: 4
                    Segmented {
                        visible: root.resultsPane !== null
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        stretch: true
                        model: [{ value: 0, text: root.leftTitle }, { value: 1, text: root.rightTitle }]
                        current: root.section
                        onActivated: function(v) { root.section = v }
                    }
                    Label { visible: root.resultsPane === null; text: root.leftTitle; font.weight: Font.DemiBold; Layout.fillWidth: true }
                    IconButton {
                        visible: root.upright
                        iconName: "chevronLeft"
                        rotation: root.folded ? -90 : 90
                        iconSize: 14
                        tint: Theme.secondary
                        onClicked: root.folded = !root.folded
                        tip: root.folded ? I18n.t("画像を表示") : I18n.t("画像をたたむ")
                    }
                }
            }
            Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.separator }
            Item { id: phoneLeft; clip: true; visible: root.section === 0 || root.resultsPane === null; Layout.fillWidth: true; Layout.fillHeight: true }
            Item { id: phoneRight; clip: true; visible: root.section === 1 && root.resultsPane !== null; Layout.fillWidth: true; Layout.fillHeight: true }
        }
    }
}
