// The pole star for a polar scope reticle (ReticlePanel of the macOS app): where on the reticle's clock face the
// pole star goes now, its hour angle, the sidereal time
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AstroCore

ColumnLayout {
    id: root
    spacing: 10
    readonly property var s: Polar.poleStar
    readonly property string starName: Polar.south ? I18n.t("はちぶんぎ座σ") : I18n.t("北極星")

    component Note: Label {
        color: Theme.secondary
        font.pixelSize: 11
        wrapMode: Text.WordWrap
        Layout.fillWidth: true
    }

    // a polar scope reticle: the pole in the centre, the pole star on its circle at the hour angle
    Canvas {
        id: reticle
        Layout.fillWidth: true
        Layout.preferredHeight: 280
        readonly property var pos: root.s.position
        onPosChanged: requestPaint()
        onWidthChanged: requestPaint()
        onPaint: {
            const ctx = getContext("2d")
            ctx.reset()
            if (!pos) return
            const cx = width / 2, cy = height / 2
            const R = Math.min(width, height) / 2 - 22
            ctx.fillStyle = Qt.rgba(0.06, 0.06, 0.06, 1)
            ctx.beginPath()
            ctx.arc(cx, cy, R + 14, 0, 2 * Math.PI)
            ctx.fill()
            ctx.strokeStyle = Qt.rgba(1, 0.23, 0.19, 0.8)
            ctx.lineWidth = 1.5
            ctx.beginPath()
            ctx.arc(cx, cy, R, 0, 2 * Math.PI)
            ctx.stroke()
            ctx.font = "11px sans-serif"
            ctx.textAlign = "center"
            ctx.textBaseline = "middle"
            for (let k = 0; k < 60; ++k) {
                const a = k / 60 * 2 * Math.PI
                const major = k % 5 === 0
                const r0 = R + (major ? -10 : -5)
                ctx.strokeStyle = Qt.rgba(1, 0.23, 0.19, major ? 0.85 : 0.45)
                ctx.lineWidth = major ? 1.5 : 1
                ctx.beginPath()
                ctx.moveTo(cx + r0 * Math.sin(a), cy - r0 * Math.cos(a))
                ctx.lineTo(cx + R * Math.sin(a), cy - R * Math.cos(a))
                ctx.stroke()
                if (major) {
                    ctx.fillStyle = Qt.rgba(1, 0.23, 0.19, 0.8)
                    ctx.fillText(String(k / 5 === 0 ? 12 : k / 5), cx + (R + 11) * Math.sin(a), cy - (R + 11) * Math.cos(a))
                }
            }
            ctx.strokeStyle = Qt.rgba(1, 0.23, 0.19, 0.7)
            ctx.lineWidth = 1
            ctx.beginPath()
            ctx.moveTo(cx - R * 0.35, cy)
            ctx.lineTo(cx + R * 0.35, cy)
            ctx.moveTo(cx, cy - R * 0.35)
            ctx.lineTo(cx, cy + R * 0.35)
            ctx.stroke()
            const px = cx + pos.x * R, py = cy + pos.y * R
            ctx.strokeStyle = Qt.rgba(1, 0.84, 0.04, 0.35)
            ctx.setLineDash([3, 3])
            ctx.beginPath()
            ctx.moveTo(cx, cy)
            ctx.lineTo(px, py)
            ctx.stroke()
            ctx.setLineDash([])
            ctx.fillStyle = "#ffd60a"
            ctx.beginPath()
            ctx.arc(px, py, 6, 0, 2 * Math.PI)
            ctx.fill()
            ctx.font = "600 12px sans-serif"
            ctx.fillText(Polar.south ? "σ Oct" : I18n.t("北極星"), px, py + (pos.y > 0.6 ? -16 : 16))
            ctx.font = "10px sans-serif"
            ctx.fillStyle = Theme.secondary
            ctx.textAlign = "left"
            ctx.fillText(I18n.t("天頂側 ↑"), 8, 12)
        }
    }
    Segmented {
        Layout.fillWidth: true
        stretch: true
        model: [{ value: true, text: I18n.t("極軸望遠鏡（倒立像）") }, { value: false, text: I18n.t("肉眼・正立像") }]
        current: Polar.reticleInverted
        onActivated: function(v) { Polar.reticleInverted = v }
    }
    GridLayout {
        columns: 2
        columnSpacing: 12
        rowSpacing: 4
        Label { text: I18n.t("時計の位置"); color: Theme.secondary }
        Label { text: root.s.clock || ""; font.pixelSize: 17; font.bold: true }
        Label { text: root.starName + I18n.t("の時角"); color: Theme.secondary }
        Label { text: Polar.hours(root.s.hourAngle || 0); font.family: "monospace" }
        Label { text: I18n.t("極からの距離"); color: Theme.secondary }
        Label { text: Polar.arcmin(root.s.distance || 0, false); font.family: "monospace" }
        Label { text: I18n.t("地方恒星時"); color: Theme.secondary }
        Label { text: Polar.hours(root.s.lst || 0); font.family: "monospace" }
        Label { text: I18n.t("時刻"); color: Theme.secondary }
        Label { text: { root.s; return Polar.timeText } font.family: "monospace" }
    }
    Note {
        text: I18n.t("極軸望遠鏡の円の上で、") + root.starName +
              I18n.t("を図の位置（文字盤の %@）に入れます。極軸望遠鏡の 0 時（12 時）を真上にしてから合わせてください。像の向きは極軸望遠鏡によって違うので、天頂側が上になる「見え方」を選びます", [root.s.clock || ""])
    }
    Note {
        text: I18n.t("大気差 %@′：北極星は本当の位置より少し高く見えます（目で合わせる精度ではほぼ影響しません）", [Number(root.s.refraction || 0).toFixed(1)])
        font.pixelSize: 10
    }
    Note {
        visible: Polar.solved
        text: I18n.t("カメラの像でも天の極（＋）の位置を示しています")
        font.pixelSize: 10
    }
}
