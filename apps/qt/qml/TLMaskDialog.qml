// マスクを描く…: the range of the light trails, drawn on the selected photo like a mask of the Image Adjustment
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore

Dialog {
    id: root
    modal: true
    title: I18n.t("光跡のマスク")
    readonly property bool upright: parent !== null && parent.width < 700 && parent.height > parent.width  // (phones)
    width: parent ? parent.width - (parent.width < 1000 ? 16 : 60) : 1000
    height: parent ? parent.height - (parent.width < 1000 ? 16 : 60) : 700
    standardButtons: Dialog.NoButton
    padding: 10

    ParamStore { id: store; componentId: "mask.shape" }
    property string tool: "shape"
    readonly property var comp: Catalog.component("mask.shape")
    readonly property string shape: { store.revision; return store.value(-1, "shape") }
    function spec(key) {
        for (const s of comp.params) if (s.key === key) return s
        return null
    }
    function json() { return JSON.stringify(store.params()) }

    onAboutToShow: {
        store.componentId = ""
        store.componentId = "mask.shape"
        const saved = Timelapse.setting("trails.mask")
        if (saved) {
            try {
                const o = JSON.parse(saved)
                for (const k in o) store.setValue(-1, k, String(o[k]))
            } catch (e) {}
        }
        Timelapse.framing = false
        tool = shape === "brush" ? "paint" : "shape"
    }

    GridLayout {
        anchors.fill: parent
        columns: root.upright ? 1 : 2
        columnSpacing: 10
        rowSpacing: 10
        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            AstroImageView {
                id: viewer
                anchors.fill: parent
                image: Timelapse.afterImage
                overlay: { store.revision; return Timelapse.trailsMaskPreview(root.json()) }
            }
            ImageOverlays {
                anchors.fill: parent
                viewer: viewer
                target: store
                crop: false
                maskShape: true
                maskTool: root.tool
            }
        }
        ScrollView {
            id: side
            Layout.preferredWidth: 300
            Layout.fillWidth: root.upright
            Layout.fillHeight: !root.upright
            Layout.preferredHeight: root.upright ? root.height * 0.45 : -1
            contentWidth: availableWidth
            clip: true
            ColumnLayout {
                width: side.availableWidth - 8
                spacing: 10
                Label {
                    text: I18n.t("赤い部分に軌跡が付きます（空）。地上の景色を外すと、建物や木が軌跡でにじみません")
                    color: Theme.secondary
                    font.pixelSize: 11
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
                Segmented {
                    Layout.fillWidth: true
                    stretch: true
                    model: [{ value: "ellipse", text: I18n.t("楕円") }, { value: "rect", text: I18n.t("矩形") },
                            { value: "linear", text: I18n.t("線形") }, { value: "brush", text: I18n.t("ブラシ") }]
                    current: root.shape
                    onActivated: function(v) { store.setValue(-1, "shape", v); if (v === "brush" && root.tool === "shape") root.tool = "paint" }
                }
                Segmented {
                    Layout.fillWidth: true
                    stretch: true
                    model: root.shape === "brush"
                           ? [{ value: "paint", text: I18n.t("塗る") }, { value: "erase", text: I18n.t("消す") }]
                           : [{ value: "shape", text: I18n.t("形を編集") }, { value: "paint", text: I18n.t("ブラシで塗る") },
                              { value: "erase", text: I18n.t("ブラシで消す") }]
                    current: root.tool
                    onActivated: function(v) { root.tool = v }
                }
                Section {
                    title: I18n.t("形")
                    visible: root.shape === "ellipse" || root.shape === "rect"
                    Layout.fillWidth: true
                    ParamEditor { spec: root.spec("feather"); target: store; Layout.fillWidth: true }
                    ParamEditor { spec: root.spec("angle"); target: store; Layout.fillWidth: true }
                }
                Section {
                    title: I18n.t("ブラシ")
                    visible: root.shape === "brush" || root.tool !== "shape"
                    Layout.fillWidth: true
                    ParamEditor { spec: root.spec("brushSize"); target: store; Layout.fillWidth: true }
                    ParamEditor { spec: root.spec("brushFeather"); target: store; Layout.fillWidth: true }
                    ParamEditor { spec: root.spec("brushFlow"); target: store; Layout.fillWidth: true }
                    RowLayout {
                        readonly property string strokes: { store.revision; return store.value(-1, "strokes") }
                        Button {
                            text: I18n.t("最後の描画を取り消す")
                            enabled: parent.strokes !== ""
                            onClicked: {
                                const list = parent.strokes.split("|")
                                list.pop()
                                store.setValue(-1, "strokes", list.join("|"))
                            }
                        }
                        Button { text: I18n.t("描画をすべて消す"); enabled: parent.strokes !== ""; onClicked: store.setValue(-1, "strokes", "") }
                    }
                }
                Section {
                    title: I18n.t("効き方")
                    Layout.fillWidth: true
                    ParamEditor { spec: root.spec("invert"); target: store; Layout.fillWidth: true }
                    ParamEditor { spec: root.spec("amount"); target: store; Layout.fillWidth: true }
                }
                RowLayout {
                    Layout.fillWidth: true
                    Item { Layout.fillWidth: true }
                    Button { text: I18n.t("キャンセル"); onClicked: root.close() }
                    Button {
                        text: I18n.t("OK")
                        highlighted: true
                        onClicked: {
                            Timelapse.setSetting("trails.mask", root.json())
                            Timelapse.setSetting("trails.useMask", true)
                            root.close()
                        }
                    }
                }
            }
        }
    }
}
