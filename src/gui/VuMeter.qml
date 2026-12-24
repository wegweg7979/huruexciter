import QtQuick

// Hardware-style stereo VU meter (one per channel), rendered in the app theme.
// Scale is -20..+3 VU with 0 VU = -18 dBFS (18 dB headroom); red zone +1..+3.
Item {
    id: root
    property real levelDb: -120
    property bool clipped: false
    property string channel: "L"

    readonly property real vuValue: Math.max(-22, Math.min(3.5, levelDb + 18.0))
    readonly property real needleAngle: -66 + (Math.max(-20, Math.min(3, vuValue)) + 20) / 23 * 132

    implicitWidth: 310
    implicitHeight: 150

    Rectangle {
        anchors.fill: parent
        radius: 4
        color: theme.darkerBackground
        border.color: theme.muted
        border.width: 1
    }

    Rectangle {
        id: face
        anchors.fill: parent
        anchors.margins: 6
        radius: 3
        color: theme.lighterBackground
        border.color: theme.background
        border.width: 1
    }

    Canvas {
        id: canvas
        anchors.fill: face
        onPaint: {
            const ctx = getContext("2d")
            ctx.reset()
            if (width < 20 || height < 20) return
            const cx = width / 2
            const cy = height * 0.88
            const R = Math.min(width * 0.42, height * 0.80)
            const aStart = (-90 - 66) * Math.PI / 180
            const aEnd = (-90 + 66) * Math.PI / 180
            const aOf = function(v) {
                const t = Math.max(-20, Math.min(3, v))
                const deg = -90 + (-66 + (t + 20) / 23 * 132)
                return deg * Math.PI / 180
            }

            // scale arc
            ctx.lineCap = "round"
            ctx.lineWidth = 2
            ctx.strokeStyle = theme.brightForeground
            ctx.beginPath(); ctx.arc(cx, cy, R, aStart, aEnd); ctx.stroke()
            // red zone (+1 .. +3 VU)
            ctx.lineWidth = 4
            ctx.strokeStyle = theme.red
            ctx.beginPath(); ctx.arc(cx, cy, R, aOf(1), aOf(3)); ctx.stroke()

            // minor ticks every 1 VU around the scale
            for (let v = -20; v <= 3; ++v) {
                const a = aOf(v)
                const major = (v === -20 || v === -10 || v === -7 || v === -5 ||
                               v === -3 || v === -1 || v === 0 || v === 1 || v === 2 || v === 3)
                const r0 = R - (major ? 10 : 5)
                const r1 = R - 1
                ctx.strokeStyle = v >= 1 ? theme.red : theme.foreground
                ctx.lineWidth = major ? 1.6 : 1
                ctx.beginPath()
                ctx.moveTo(cx + Math.cos(a) * r0, cy + Math.sin(a) * r0)
                ctx.lineTo(cx + Math.cos(a) * r1, cy + Math.sin(a) * r1)
                ctx.stroke()
            }

            // numbers
            const marks = [-20, -10, -7, -5, -3, -1, 0, 1, 2, 3]
            ctx.textAlign = "center"
            ctx.textBaseline = "middle"
            ctx.font = "9px " + theme.fontFamily
            for (let i = 0; i < marks.length; ++i) {
                const v = marks[i]
                const a = aOf(v)
                const rr = R - 21
                ctx.fillStyle = v >= 1 ? theme.red : theme.brightForeground
                let label = (v > 0 ? "+" : "") + v
                ctx.fillText(label, cx + Math.cos(a) * rr, cy + Math.sin(a) * rr)
            }

            // lower arc scale (0..100 VU percentage marks), purely decorative
            ctx.strokeStyle = theme.muted
            ctx.lineWidth = 1
            ctx.beginPath(); ctx.arc(cx, cy, R - 34, aStart + 0.25, aEnd - 0.25); ctx.stroke()

            // needle (drawn before the wordmark so it passes behind it)
            const na = (root.needleAngle - 90) * Math.PI / 180
            ctx.save()
            ctx.strokeStyle = theme.accent
            ctx.lineWidth = 2.5
            ctx.lineCap = "round"
            ctx.beginPath()
            ctx.moveTo(cx + Math.cos(na) * (R * 0.10), cy + Math.sin(na) * (R * 0.10))
            ctx.lineTo(cx + Math.cos(na) * (R - 12), cy + Math.sin(na) * (R - 12))
            ctx.stroke()
            ctx.restore()

            // VU wordmark, with a face-coloured knockout so the needle
            // passes behind the text instead of striking through it
            ctx.font = "bold 11px " + theme.fontFamily
            const wordmarkY = cy - R * 0.34
            const wordmarkW = ctx.measureText("VU").width
            ctx.fillStyle = theme.lighterBackground
            ctx.fillRect(cx - wordmarkW / 2 - 4, wordmarkY - 8, wordmarkW + 8, 16)
            ctx.fillStyle = theme.muted
            ctx.fillText("VU", cx, wordmarkY)
            // pivot hub
            ctx.fillStyle = theme.darkBackground
            ctx.beginPath(); ctx.arc(cx, cy, 7, 0, Math.PI * 2); ctx.fill()
            ctx.strokeStyle = theme.muted
            ctx.lineWidth = 1
            ctx.stroke()
        }

        Connections {
            target: root
            function onVuValueChanged() { canvas.requestPaint() }
        }
        Connections {
            target: theme
            function onChanged() { canvas.requestPaint() }
        }
    }

    Text {
        x: 12; y: 8
        text: root.channel
        font.family: theme.fontFamily
        font.pixelSize: 11
        font.bold: true
        color: theme.muted
    }

    Rectangle {
        objectName: "clipLed"
        width: 9; height: 9; radius: 4.5
        anchors.right: parent.right; anchors.rightMargin: 11
        anchors.bottom: parent.bottom; anchors.bottomMargin: 10
        color: root.clipped ? theme.red : theme.muted
        border.color: root.clipped ? theme.brightForeground : theme.darkBackground
        border.width: 1
    }
}
