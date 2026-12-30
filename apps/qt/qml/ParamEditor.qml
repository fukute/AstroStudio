// The editor of one setting of a process (values are kept as text by the core)
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import AstroCore

Item {
    id: root
    property var spec
    property int step: -1
    property var target: Studio   // the model of the settings: Studio (processing) or Adjust (image adjustment)
    property var histogram: []     // the input of the process (behind the tone curve)
    readonly property string value: { root.target.revision; return root.target.value(step, spec.key) }
    readonly property bool bounded: spec.max > spec.min

    implicitHeight: spec.type === 8 && spec.key !== "curve" ? 0 : loader.implicitHeight
    visible: !(spec.type === 8 && spec.key !== "curve")
    implicitWidth: 240  // (not from the content: the width comes from the panel)

    function set(v) { root.target.setValue(step, spec.key, v) }

    // 4 decimals at most, no trailing zeros (the same as the macOS app)
    function fmt(d) {
        let t = d.toFixed(4)
        if (t.indexOf(".") >= 0) t = t.replace(/0+$/, "").replace(/\.$/, "")
        return t === "-0" ? "0" : t
    }

    HoverHandler { id: hover }
    ToolTip.visible: hover.hovered && spec.description !== "" && spec.type !== 7
    ToolTip.delay: 800
    ToolTip.text: spec.description

    Loader {
        id: loader
        width: parent.width
        sourceComponent: {
            switch (root.spec.type) {
            case 0: return boolEditor
            case 1:
            case 2: return numberEditor
            case 3: return enumEditor
            case 5:
            case 6: return pathEditor
            case 7: return fileListEditor
            case 8: return curveEditor
            default: return stringEditor
            }
        }
    }

    Component {
        id: boolEditor
        CheckBox {
            text: root.spec.label
            checked: root.value === "true"
            onToggled: root.set(checked ? "true" : "false")
        }
    }

    Component {
        id: numberEditor
        ColumnLayout {
            spacing: 2
            readonly property bool integer: root.spec.type === 1
            RowLayout {
                Layout.fillWidth: true
                Label {
                    text: root.spec.label
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                    Layout.minimumWidth: 60
                }
                TextField {
                    id: field
                    Layout.preferredWidth: 92
                    horizontalAlignment: Text.AlignRight
                    text: root.value
                    selectByMouse: true
                    function commit() {
                        let d = parseFloat(text.replace(",", "."))
                        if (isNaN(d)) { text = root.value; return }
                        if (root.bounded) d = Math.min(root.spec.max, Math.max(root.spec.min, d))
                        const v = integer ? String(Math.round(d)) : root.fmt(d)
                        root.set(v)
                        text = Qt.binding(function() { return root.value })
                    }
                    onEditingFinished: commit()
                }
                Column {
                    visible: integer
                    spacing: 0
                    ToolButton {
                        text: "▲"; font.pixelSize: 8; implicitHeight: 15; implicitWidth: 20; padding: 0
                        onClicked: root.set(String(Math.min(root.bounded ? root.spec.max : 1e9, (parseInt(root.value) || 0) + 1)))
                    }
                    ToolButton {
                        text: "▼"; font.pixelSize: 8; implicitHeight: 15; implicitWidth: 20; padding: 0
                        onClicked: root.set(String(Math.max(root.bounded ? root.spec.min : -1e9, (parseInt(root.value) || 0) - 1)))
                    }
                }
            }
            Slider {
                visible: root.bounded && (!integer || root.spec.max - root.spec.min <= 400) && root.spec.max - root.spec.min <= 100000
                Layout.fillWidth: true
                from: root.spec.min
                to: root.spec.max
                stepSize: integer ? 1 : 0
                value: parseFloat(root.value) || 0
                // the value is set when the knob is let go (wheel, keys: at once)
                function commit() { root.set(integer ? String(Math.round(value)) : root.fmt(value)) }
                onMoved: if (!pressed) commit()
                onPressedChanged: if (!pressed) commit()
                // double-click: the default value
                onDoubleTapped: root.set(root.spec.defaultValue)  // (a finger)
                TapHandler {
                    enabled: !Files.mobile
                    acceptedButtons: Qt.LeftButton
                    onDoubleTapped: root.set(root.spec.defaultValue)
                }
            }
        }
    }

    Component {
        id: enumEditor
        RowLayout {
            Label {
                text: root.spec.label
                elide: Text.ElideRight
                Layout.fillWidth: true
                Layout.minimumWidth: 60
            }
            ComboBox {
                id: combo
                implicitContentWidthPolicy: ComboBox.WidestTextWhenCompleted
                Layout.preferredWidth: Math.min(implicitWidth, root.width * 0.66)
                model: root.spec.options
                textRole: "label"
                valueRole: "value"
                currentIndex: {
                    const v = root.value
                    for (let i = 0; i < root.spec.options.length; ++i)
                        if (root.spec.options[i].value === v) return i
                    return -1
                }
                onActivated: root.set(currentValue)
            }
        }
    }

    Component {
        id: stringEditor
        RowLayout {
            Label {
                text: root.spec.label
                wrapMode: Text.WordWrap
                Layout.preferredWidth: Math.min(implicitWidth, root.width * 0.4)
            }
            TextField {
                Layout.fillWidth: true
                text: root.value
                selectByMouse: true
                onEditingFinished: root.set(text)
            }
        }
    }

    Component {
        id: pathEditor
        RowLayout {
            readonly property bool directory: root.spec.type === 5
            Label {
                text: root.spec.label
                Layout.preferredWidth: Math.min(implicitWidth, root.width * 0.4)
                wrapMode: Text.WordWrap
            }
            Label {
                text: root.value === "" ? I18n.t("未選択") : Studio.fileName(root.value)
                opacity: root.value === "" ? 0.6 : 1
                elide: Text.ElideMiddle
                Layout.fillWidth: true
                ToolTip.visible: pathHover.hovered && root.value !== ""
                ToolTip.text: root.value
                HoverHandler { id: pathHover }
            }
            Button {
                text: I18n.t("選択…")
                onClicked: directory ? folderDialog.open() : fileDialog.open()
            }
            Button {
                text: "×"
                visible: root.value !== ""
                implicitWidth: 30
                onClicked: root.set("")
            }
            FileDialog {
                id: fileDialog
                title: root.spec.label
                fileMode: FileDialog.OpenFile
                onAccepted: {
                    // (phones: a document of another app is copied into the app's storage first)
                    Files.importFile(selectedFile, function(path) {
                        root.set(path)
                        Studio.show("file:" + root.value)
                    })
                }
            }
            FolderDialog {
                id: folderDialog
                title: root.spec.label
                onAccepted: root.set(Studio.urlToPath(selectedFolder))
            }
        }
    }

    Component {
        id: fileListEditor
        FileListEditor {
            title: root.spec.label
            target: root.target
            step: root.step
            key: root.spec.key
        }
    }

    Component {
        id: curveEditor
        // the tone curve: one editor with RGB / R / G / B for "curve" (the macOS app); curveR/G/B are its channels
        CurvesEditor {
            visible: root.spec.key === "curve"
            height: visible ? implicitHeight : 0
            target: root.target
            step: root.step
            histogram: root.histogram
        }
    }
}
