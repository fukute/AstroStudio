// The rotation method (RotatePanel of the macOS app): record a direction, turn the RA axis, then the error live
// while the bolts are turned (the numbers, what to do, a target plot and the history)
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore

ColumnLayout {
    id: root
    spacing: 14
    readonly property var e: Polar.error

    component Note: Label {
        color: Theme.secondary
        font.pixelSize: 11
        wrapMode: Text.WordWrap
        Layout.fillWidth: true
    }

    Note { text: I18n.t("極軸カメラの像から、赤経軸の向き（回転の中心）と天の極を求め、ずれを高度・方位に分けて示します。SharpCap の極軸合わせと同じ考え方です") }

    PolarStepRow {
        number: 1
        title: I18n.t("星を写して、この向きを記録")
        active: Polar.step === 0
        done: Polar.step > 0
        Label {
            text: Polar.solution.ok === undefined ? (Polar.solving ? I18n.t("解析しています…") : I18n.t("写すと解析を始めます"))
                  : Polar.solved ? "✓ " + I18n.t("解析できました：星 %@ 個・画角 %@°", [Polar.solution.matched || 0, Number(Polar.solution.fov || 0).toFixed(2)])
                  : "⚠ " + (Polar.solution.message || "")
            color: Polar.solution.ok === undefined ? Theme.secondary : Polar.solved ? "#34c759" : "#ff9500"
            font.pixelSize: 11
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        }
        RowLayout {
            Button { text: I18n.t("この向きを記録"); highlighted: true; enabled: Polar.solved; onClicked: Polar.recordFirst() }
            Button {
                visible: Polar.savedAxis.x !== undefined
                text: I18n.t("保存した軸を使う")
                onClicked: Polar.useSavedAxis()
                ToolTip.visible: hovered
                ToolTip.delay: 600
                ToolTip.text: I18n.t("前回求めた軸の位置（%@）。カメラを付け直していなければ回さずに合わせられます", [Polar.savedAxis.date || ""])
            }
        }
        Note { text: I18n.t("鏡筒は好きな向きのままで大丈夫です（ウェイトを下にした位置が楽です）"); font.pixelSize: 10 }
    }

    PolarStepRow {
        number: 2
        title: I18n.t("赤経軸を 60〜90° 回す")
        active: Polar.step === 1
        done: Polar.step > 1
        ProgressBar { Layout.fillWidth: true; value: Math.min(1, Math.abs(Polar.turned || 0) / 60) }
        Label {
            text: Polar.turned !== undefined && Polar.turned !== null ? I18n.t("%@° 回しました", [Math.abs(Polar.turned).toFixed(0)])
                                                                     : I18n.t("回すと、ここに角度が出ます")
            font.family: "monospace"
        }
        Note { text: I18n.t("クランプをゆるめて手で回すか、ハンドコントローラーで赤経だけ動かします。回し終えたら、像が止まってから"); font.pixelSize: 10 }
        RowLayout {
            Button { text: I18n.t("軸を求める"); highlighted: true; enabled: Polar.turnEnough && Polar.solved; onClicked: Polar.computeAxis() }
            Button { text: I18n.t("1 からやり直す"); onClicked: Polar.restart() }
        }
        Button { visible: Polar.isSimulator; text: I18n.t("（試験）赤経軸を 70° 回す"); font.pixelSize: 11; onClicked: Polar.simulatorTurn(70) }
    }

    PolarStepRow {
        number: 3
        title: I18n.t("高度・方位のねじで合わせる")
        active: Polar.step === 2
        done: false
        Label {
            visible: root.e.total === undefined
            text: Polar.solving ? I18n.t("解析しています…") : I18n.t("次のフレームを待っています…")
            color: Theme.secondary
            font.pixelSize: 11
        }
        ColumnLayout {
            visible: root.e.total !== undefined
            Layout.fillWidth: true
            spacing: 8
            RowLayout {
                spacing: 10
                Label { text: Polar.arcmin(root.e.total || 0, false); font.pixelSize: 32; font.bold: true }
                Label {
                    text: Polar.errorQuality.text || ""
                    color: Polar.errorQuality.color || Theme.text
                    font.bold: true
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
            }
            GridLayout {
                columns: 3
                columnSpacing: 10
                rowSpacing: 4
                Label { text: I18n.t("高度"); color: Theme.secondary }
                Label { text: Polar.arcmin(root.e.alt || 0); font.pixelSize: 17; font.bold: true }
                Label { text: (root.e.alt || 0) > 0 ? I18n.t("極軸が高い → 下げる") : I18n.t("極軸が低い → 上げる") }
                Label { text: I18n.t("方位"); color: Theme.secondary }
                Label { text: Polar.arcmin(root.e.az || 0); font.pixelSize: 17; font.bold: true }
                Label { text: (root.e.az || 0) > 0 ? I18n.t("東にずれている → 西へ") : I18n.t("西にずれている → 東へ") }
            }
            // altitude up, azimuth as seen facing the pole (east to the right in the north, to the left in the south)
            Canvas {
                id: target
                Layout.fillWidth: true
                Layout.preferredHeight: 190
                readonly property var err: root.e
                onErrChanged: requestPaint()
                onWidthChanged: requestPaint()
                ToolTip.visible: targetHover.hovered
                ToolTip.delay: 600
                ToolTip.text: I18n.t("●：今の極軸、◯：目標（真ん中）。極の方を向いて見た向きです")
                HoverHandler { id: targetHover }
                onPaint: {
                    const ctx = getContext("2d")
                    ctx.reset()
                    ctx.fillStyle = Qt.rgba(0, 0, 0, 0.25)
                    ctx.beginPath()
                    ctx.roundedRect(0, 0, width, height, 6, 6)
                    ctx.fill()
                    if (err.total === undefined) return
                    const cx = width / 2, cy = height / 2
                    const R = Math.min(width, height) / 2 - 14
                    const total = Math.hypot(err.alt, err.az)
                    let range = Math.max(300, total * 1.2)
                    for (const r of [2, 5, 10, 20, 30, 60, 120, 300]) if (r >= total * 1.15) { range = r; break }
                    const grid = Qt.rgba(Theme.secondary.r, Theme.secondary.g, Theme.secondary.b, 0.35)
                    ctx.strokeStyle = grid
                    ctx.lineWidth = 1
                    for (let k = 1; k <= 4; ++k) {
                        ctx.beginPath()
                        ctx.arc(cx, cy, R * k / 4, 0, 2 * Math.PI)
                        ctx.stroke()
                    }
                    ctx.beginPath()
                    ctx.moveTo(cx - R, cy)
                    ctx.lineTo(cx + R, cy)
                    ctx.moveTo(cx, cy - R)
                    ctx.lineTo(cx, cy + R)
                    ctx.stroke()
                    const east = Polar.south ? -1 : 1
                    ctx.fillStyle = Theme.text
                    ctx.font = "10px sans-serif"
                    ctx.textAlign = "center"
                    ctx.textBaseline = "middle"
                    ctx.fillText(I18n.t("上"), cx, cy - R - 7)
                    ctx.fillText(I18n.t("下"), cx, cy + R + 7)
                    ctx.fillText(I18n.t("東"), cx + east * (R + 8), cy)
                    ctx.fillText(I18n.t("西"), cx - east * (R + 8), cy)
                    ctx.fillStyle = Theme.secondary
                    ctx.fillText(Polar.arcmin(range, false), cx + R * 0.72, cy + R * 0.72 + 8)
                    const px = cx + east * err.az / range * R, py = cy - err.alt / range * R
                    ctx.strokeStyle = Qt.rgba(1, 0.58, 0, 0.6)
                    ctx.lineWidth = 1.5
                    ctx.setLineDash([4, 3])
                    ctx.beginPath()
                    ctx.moveTo(px, py)
                    ctx.lineTo(cx, cy)
                    ctx.stroke()
                    ctx.setLineDash([])
                    ctx.fillStyle = "#ff9500"
                    ctx.beginPath()
                    ctx.arc(px, py, 6, 0, 2 * Math.PI)
                    ctx.fill()
                    ctx.strokeStyle = "#34c759"
                    ctx.lineWidth = 2
                    ctx.beginPath()
                    ctx.arc(cx, cy, 5, 0, 2 * Math.PI)
                    ctx.stroke()
                }
            }
            // the history of the error
            Canvas {
                Layout.fillWidth: true
                Layout.preferredHeight: 70
                readonly property var samples: Polar.history
                onSamplesChanged: requestPaint()
                onWidthChanged: requestPaint()
                onPaint: {
                    const ctx = getContext("2d")
                    ctx.reset()
                    ctx.fillStyle = Qt.rgba(0, 0, 0, 0.25)
                    ctx.beginPath()
                    ctx.roundedRect(0, 0, width, height, 5, 5)
                    ctx.fill()
                    ctx.font = "10px sans-serif"
                    ctx.fillStyle = Theme.secondary
                    ctx.textBaseline = "middle"
                    if (samples.length < 2) {
                        ctx.textAlign = "center"
                        ctx.fillText(I18n.t("ずれの移り変わり"), width / 2, height / 2)
                        return
                    }
                    let top = 1
                    for (const v of samples) top = Math.max(top, v)
                    top *= 1.1
                    ctx.strokeStyle = "#ff9500"
                    ctx.lineWidth = 1.5
                    ctx.beginPath()
                    for (let i = 0; i < samples.length; ++i) {
                        const x = 4 + (width - 8) * i / (samples.length - 1), y = height - 4 - (height - 8) * samples[i] / top
                        if (i === 0) ctx.moveTo(x, y); else ctx.lineTo(x, y)
                    }
                    ctx.stroke()
                    ctx.textAlign = "left"
                    ctx.fillStyle = Theme.secondary
                    ctx.fillText(I18n.t("ずれ（最大 %@）", [Polar.arcmin(top / 1.1, false)]), 6, 8)
                }
            }
            Note {
                text: Polar.refraction ? I18n.t("大気差 %@′ を補正した、本当の極へのずれです", [Number(root.e.refraction || 0).toFixed(1)])
                                       : I18n.t("見かけの極（大気差で浮き上がった位置）へのずれです")
                font.pixelSize: 10
            }
            Label {
                visible: root.e.targetVisible === 0
                text: I18n.t("目標が画面の外です。数字の向きにねじを回してください")
                color: "#ff9500"
                font.pixelSize: 11
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Button { text: I18n.t("1 からやり直す"); onClicked: Polar.restart() }
            Item { Layout.fillWidth: true }
            Label { visible: Polar.axisFromSaved; text: I18n.t("保存した軸"); color: Theme.secondary; font.pixelSize: 11 }
        }
        Note { text: I18n.t("ねじを少し回すたびに数秒待つと、次のフレームで数字が変わります。合わせ終えたら、ねじを締めて最後にもう一度確認します"); font.pixelSize: 10 }
        Label {
            visible: Polar.isSimulator
            text: I18n.t("シミュレーター：左の「極軸の高度・方位のずれ」をねじの代わりに動かします")
            color: "#ff9500"
            font.pixelSize: 10
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        }
    }
}
