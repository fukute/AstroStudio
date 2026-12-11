// The drift method (DriftPanel of the macOS app): a star near the equator tracked with the main telescope's camera;
// its drift in declination tells the error of the axis
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore

ColumnLayout {
    id: root
    spacing: 14

    component Note: Label {
        color: Theme.secondary
        font.pixelSize: 11
        wrapMode: Text.WordWrap
        Layout.fillWidth: true
    }
    component Advice: RowLayout {
        property string title
        property real value
        property string text
        Layout.fillWidth: true
        Label { text: parent.title; color: Theme.secondary }
        Label { text: Polar.arcmin(parent.value); font.pixelSize: 17; font.bold: true }
        Label { text: parent.text; wrapMode: Text.WordWrap; Layout.fillWidth: true }
    }

    Note { text: I18n.t("極が見えない場所でも使える、昔ながらの方法です。主鏡筒のカメラで赤道付近の星を追尾し、赤緯方向にずれていく速さから極軸のずれを求めます。子午線の星で方位、東か西の低めの星で高度がわかります") }

    // the star
    ColumnLayout {
        Layout.fillWidth: true
        spacing: 6
        enabled: !(Polar.measuring && Polar.track.length > 2)
        RowLayout {
            Layout.fillWidth: true
            Label { text: I18n.t("星の位置"); Layout.preferredWidth: 70 }
            ComboBox {
                Layout.fillWidth: true
                readonly property var values: [-60, 0, 60]
                model: [I18n.t("東（時角 −60°）"), I18n.t("子午線（0°）"), I18n.t("西（+60°）")]
                    .concat(values.indexOf(Polar.driftHA) < 0 ? [I18n.t("時角 %@°", [Number(Polar.driftHA).toFixed(0)])] : [])
                currentIndex: values.indexOf(Polar.driftHA) >= 0 ? values.indexOf(Polar.driftHA) : 3
                onActivated: function(i) { if (i < 3) Polar.driftHA = values[i] }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Label { text: I18n.t("時角"); Layout.preferredWidth: 70 }
            TextField {
                implicitWidth: 60
                horizontalAlignment: Text.AlignRight
                text: Number(Polar.driftHA).toFixed(0)
                onEditingFinished: { const v = parseFloat(text); if (!isNaN(v)) Polar.driftHA = v }
            }
            Label { text: I18n.t("°（＋西）"); font.pixelSize: 11 }
            Label { text: I18n.t("赤緯"); Layout.leftMargin: 6 }
            TextField {
                implicitWidth: 50
                horizontalAlignment: Text.AlignRight
                text: Number(Polar.driftDec).toFixed(0)
                onEditingFinished: { const v = parseFloat(text); if (!isNaN(v)) Polar.driftDec = v }
            }
            Label { text: "°"; font.pixelSize: 11 }
        }
        WrapCheckBox {
            text: I18n.t("像が裏返し（天頂ミラー・プリズム）")
            checked: Polar.mirrored
            onToggled: Polar.mirrored = checked
            ToolTip.visible: hovered
            ToolTip.delay: 600
            ToolTip.text: I18n.t("北がどちらかを決めるのに使います。裏返しかわからないときは、赤緯を北へ少し動かして「北」の矢印の向きと比べてください")
        }
        RowLayout {
            Layout.fillWidth: true
            Label { text: I18n.t("画素の角度"); Layout.preferredWidth: 70 }
            TextField {
                implicitWidth: 64
                horizontalAlignment: Text.AlignRight
                placeholderText: I18n.t("測る")
                text: Polar.manualScale > 0 ? Number(Polar.manualScale).toFixed(2) : ""
                onEditingFinished: { const v = parseFloat(text); Polar.manualScale = isNaN(v) ? 0 : v }
                ToolTip.visible: hovered
                ToolTip.delay: 600
                ToolTip.text: I18n.t("206.265 × 画素の大きさ(µm) ÷ 焦点距離(mm)")
            }
            Label { text: I18n.t("″/px（0：向きと一緒に測る）"); font.pixelSize: 11; elide: Text.ElideRight; Layout.fillWidth: true }
        }
    }

    PolarStepRow {
        number: 1
        title: I18n.t("星を選ぶ")
        active: Polar.driftStep === 0
        done: Polar.driftStep > 0
        Note {
            text: Polar.driftStar ? I18n.t("黄色の丸の星を使います（クリックで選び直し）")
                                  : I18n.t("写すと明るい星を自動で選びます。画面をクリックして選び直せます")
        }
        Button {
            text: I18n.t("向きを測る（追尾を止める）")
            highlighted: true
            enabled: Polar.driftStar !== undefined && Polar.driftStar !== null
            onClicked: Polar.startCalibration()
            ToolTip.visible: hovered
            ToolTip.delay: 600
            ToolTip.text: I18n.t("追尾を止めると星は西へ流れます。その向きで、画面の東西南北を決めます")
        }
    }
    PolarStepRow {
        number: 2
        title: I18n.t("向きを測る")
        active: Polar.driftStep === 1
        done: Polar.driftStep > 1
        Label { text: I18n.t("赤道儀の追尾を止めてください（星が 40 ピクセル流れたら自動で終わります）"); wrapMode: Text.WordWrap; Layout.fillWidth: true; font.pixelSize: 11 }
        RowLayout {
            Button { text: I18n.t("今の位置で終える"); onClicked: Polar.finishCalibration() }
            Button { text: I18n.t("やめる"); onClicked: Polar.resetDrift() }
        }
    }
    PolarStepRow {
        number: 3
        title: I18n.t("追尾して、赤緯のずれを測る")
        active: Polar.driftStep === 2
        done: false
        // measuring
        ColumnLayout {
            visible: Polar.measuring
            Layout.fillWidth: true
            spacing: 6
            // the declination (orange) and right ascension (grey) of the tracked star over time
            Canvas {
                Layout.fillWidth: true
                Layout.preferredHeight: 130
                readonly property var samples: Polar.track
                onSamplesChanged: requestPaint()
                onWidthChanged: requestPaint()
                onPaint: {
                    const ctx = getContext("2d")
                    ctx.reset()
                    ctx.fillStyle = Qt.rgba(0, 0, 0, 0.3)
                    ctx.beginPath()
                    ctx.roundedRect(0, 0, width, height, 5, 5)
                    ctx.fill()
                    ctx.font = "10px sans-serif"
                    ctx.textBaseline = "middle"
                    if (samples.length < 2) {
                        ctx.fillStyle = Theme.secondary
                        ctx.textAlign = "center"
                        ctx.fillText(I18n.t("ずれのグラフ"), width / 2, height / 2)
                        return
                    }
                    const span = Math.max(0.5, samples[samples.length - 1].minutes)
                    let top = 2
                    for (const s of samples) top = Math.max(top, Math.abs(s.dec), Math.abs(s.ra))
                    top *= 1.15
                    const px = t => 6 + (width - 12) * t / span
                    const py = v => height / 2 - (height / 2 - 8) * v / top
                    ctx.strokeStyle = Qt.rgba(Theme.secondary.r, Theme.secondary.g, Theme.secondary.b, 0.4)
                    ctx.lineWidth = 1
                    ctx.beginPath()
                    ctx.moveTo(6, height / 2)
                    ctx.lineTo(width - 6, height / 2)
                    ctx.stroke()
                    for (const key of ["ra", "dec"]) {
                        ctx.strokeStyle = key === "dec" ? "#ff9500" : "#8e8e93"
                        ctx.lineWidth = key === "dec" ? 2 : 1
                        ctx.beginPath()
                        for (let i = 0; i < samples.length; ++i) {
                            const x = px(samples[i].minutes), y = py(samples[i][key])
                            if (i === 0) ctx.moveTo(x, y); else ctx.lineTo(x, y)
                        }
                        ctx.stroke()
                    }
                    ctx.textAlign = "left"
                    ctx.fillStyle = "#ff9500"
                    ctx.fillText(I18n.t("赤緯（北＋）±%@″", [top.toFixed(0)]), 8, 9)
                    ctx.fillStyle = "#8e8e93"
                    ctx.fillText(I18n.t("赤経"), 8, 22)
                    ctx.textAlign = "right"
                    ctx.fillStyle = Theme.secondary
                    ctx.fillText(I18n.t("%@ 分", [span.toFixed(1)]), width - 8, height - 8)
                }
            }
            ColumnLayout {
                visible: Polar.rate !== undefined && Polar.rate !== null
                Layout.fillWidth: true
                spacing: 4
                Label {
                    text: I18n.t("赤緯のずれ %@″/分（%@）", [((Polar.rate || 0) >= 0 ? "+" : "") + Number(Polar.rate || 0).toFixed(2),
                                                          (Polar.rate || 0) >= 0 ? I18n.t("北へ") : I18n.t("南へ")])
                    font.bold: true
                    font.family: "monospace"
                }
                Advice {
                    visible: Polar.driftEstimate.az !== undefined
                    title: I18n.t("方位")
                    value: Polar.driftEstimate.az || 0
                    text: (Polar.driftEstimate.az || 0) > 0 ? I18n.t("東にずれている → 西へ") : I18n.t("西にずれている → 東へ")
                }
                Advice {
                    visible: Polar.driftEstimate.alt !== undefined
                    title: I18n.t("高度")
                    value: Polar.driftEstimate.alt || 0
                    text: (Polar.driftEstimate.alt || 0) > 0 ? I18n.t("極軸が高い → 下げる") : I18n.t("極軸が低い → 上げる")
                }
                Note {
                    visible: Math.abs(Polar.driftRefraction) > 0.05
                    text: I18n.t("大気差による見かけのずれ %@″/分 を差し引いています（低い星ほど大きい）",
                                 [(Polar.driftRefraction >= 0 ? "+" : "") + Number(Polar.driftRefraction).toFixed(2)])
                    font.pixelSize: 10
                }
                Note {
                    text: I18n.t("%@ 分測りました。長く測るほど正確です（ねじを回したら「測り直す」）",
                                 [Number(Polar.track.length > 0 ? Polar.track[Polar.track.length - 1].minutes : 0).toFixed(1)])
                    font.pixelSize: 10
                }
            }
            Note {
                visible: Polar.rate === undefined || Polar.rate === null
                text: I18n.t("測っています…（30 秒ほどで速さが出ます）")
            }
            Flow {
                Layout.fillWidth: true
                spacing: 6
                Button { text: I18n.t("測り直す"); onClicked: Polar.startMeasuring() }
                Button {
                    text: I18n.t("この結果を残す")
                    enabled: Polar.rate !== undefined && Polar.rate !== null
                    onClicked: Polar.recordMeasurement()
                    ToolTip.visible: hovered
                    ToolTip.delay: 600
                    ToolTip.text: I18n.t("別の時角の星でも測ると、高度と方位をまとめて計算します")
                }
                Button { text: I18n.t("最初から"); onClicked: Polar.resetDrift() }
            }
        }
        // before measuring
        ColumnLayout {
            visible: !Polar.measuring
            Layout.fillWidth: true
            spacing: 6
            Label { text: I18n.t("追尾を始めて、星を画面の真ん中あたりに戻してから押してください"); wrapMode: Text.WordWrap; Layout.fillWidth: true; font.pixelSize: 11 }
            RowLayout {
                Button {
                    text: I18n.t("測り始める")
                    highlighted: true
                    enabled: Polar.driftStar !== undefined && Polar.driftStar !== null && Polar.west !== undefined && Polar.west !== null
                    onClicked: Polar.startMeasuring()
                }
                Button { text: I18n.t("最初から"); onClicked: Polar.resetDrift() }
            }
            Note {
                visible: Polar.measuredScale !== undefined && Polar.measuredScale !== null
                text: I18n.t("測った画素の角度 %@″/px", [Number(Polar.measuredScale || 0).toFixed(2)])
                font.pixelSize: 10
            }
        }
    }

    // the results kept
    ColumnLayout {
        visible: Polar.measurements.length > 0
        Layout.fillWidth: true
        spacing: 4
        RowLayout {
            Layout.fillWidth: true
            Label { text: I18n.t("残した結果"); font.bold: true; Layout.fillWidth: true }
            Button { text: I18n.t("消す"); flat: true; onClicked: Polar.clearMeasurements() }
        }
        Repeater {
            model: Polar.measurements
            delegate: Label {
                text: I18n.t("時角 %@°・赤緯 %@°：%@″/分（%@ 分）", [(modelData.hourAngle >= 0 ? "+" : "") + Number(modelData.hourAngle).toFixed(0),
                                                                (modelData.dec >= 0 ? "+" : "") + Number(modelData.dec).toFixed(0),
                                                                (modelData.rate >= 0 ? "+" : "") + Number(modelData.rate).toFixed(2),
                                                                Number(modelData.minutes).toFixed(1)])
                font.pixelSize: 11
                font.family: "monospace"
            }
        }
        Label {
            visible: Polar.recordedEstimate.alt !== undefined
            text: I18n.t("まとめると：高度 %@・方位 %@", [Polar.arcmin(Polar.recordedEstimate.alt || 0), Polar.arcmin(Polar.recordedEstimate.az || 0)])
            font.family: "monospace"
        }
    }

    // practice with the simulator
    Rectangle {
        visible: Polar.isSimulator
        Layout.fillWidth: true
        implicitHeight: simBody.implicitHeight + 16
        radius: 6
        color: Qt.rgba(Theme.secondary.r, Theme.secondary.g, Theme.secondary.b, 0.08)
        ColumnLayout {
            id: simBody
            x: 8
            y: 8
            width: parent.width - 16
            spacing: 4
            Label { text: I18n.t("シミュレーターで練習"); font.bold: true; font.pixelSize: 11 }
            Flow {
                Layout.fillWidth: true
                spacing: 4
                Button { text: I18n.t("子午線の星"); font.pixelSize: 11; onClicked: Polar.simulatorField(0) }
                Button { text: I18n.t("東の星"); font.pixelSize: 11; onClicked: Polar.simulatorField(-60) }
                Button { text: I18n.t("西の星"); font.pixelSize: 11; onClicked: Polar.simulatorField(60) }
                Button { text: I18n.t("極に戻す"); font.pixelSize: 11; onClicked: Polar.simulatorPole() }
            }
            Note { text: I18n.t("シミュレーターの時間は実際の時間です（1 分で数″ずれるので、数分かかります）"); font.pixelSize: 10 }
        }
    }
}
