import QtQuick

// One rotary control: drag up/down to turn, wheel for small steps. Supports a
// log-scaled range. The value is never assigned from inside: the control only
// emits edited(v), so the caller's binding stays alive. Drags are grouped into
// one undo step through editStarted/editEnded.
Item {
    id: knob

    property real value: 0
    property real from: 0
    property real to: 1
    property bool logScale: false
    property int decimals: 1
    property string label: ""
    property string unit: ""
    property bool enabledFlag: true
    property bool editable: true
    property int dialSize: 62
    property real step: 0
    property string caption: ""
    /* optional readout override (e.g. "inherit" for a per-band override that
     * follows the shared value); empty shows the numeric value */
    property string valueText: ""

    signal edited(real value)
    signal editStarted()
    signal editEnded()
    signal resetRequested()

    implicitWidth: Math.max(108, dialSize + 40)
    implicitHeight: (label !== "" ? 16 : 0) + dialSize + 22 + (caption !== "" ? 16 : 0)
    opacity: enabledFlag ? 1 : 0.35

    readonly property real sweep: 270
    readonly property real fraction: {
        if (logScale) {
            const lo = Math.log(from), hi = Math.log(to)
            return Math.max(0, Math.min(1, (Math.log(Math.max(value, from)) - lo) / (hi - lo)))
        }
        return Math.max(0, Math.min(1, (value - from) / (to - from)))
    }
    readonly property real angle: -135 + fraction * sweep

    function snap(v) {
        let out = v
        if (step > 0) {
            out = from + Math.round((v - from) / step) * step
        } else if (!logScale) {
            const s = Math.pow(10, -decimals)
            out = Math.round(v / s) * s
        }
        if (out < from) out = from
        if (out > to) out = to
        return Number(out.toFixed(Math.max(decimals, 0)))
    }
    function fromFraction(f) {
        f = Math.max(0, Math.min(1, f))
        if (logScale) return from * Math.pow(to / from, f)
        return from + f * (to - from)
    }

    Text {
        visible: knob.label !== ""
        anchors.horizontalCenter: parent.horizontalCenter
        y: 0
        width: parent.width
        text: knob.label
        horizontalAlignment: Text.AlignHCenter
        elide: Text.ElideRight
        font.family: theme.fontFamily
        font.pixelSize: 11
        color: theme.foreground
    }

    Canvas {
        id: dial
        anchors.horizontalCenter: parent.horizontalCenter
        y: knob.label !== "" ? 16 : 0
        width: knob.dialSize
        height: knob.dialSize

        onPaint: {
            const ctx = getContext("2d")
            ctx.reset()
            const cx = width / 2, cy = height / 2, r = width / 2 - 7
            const start = (-135 - 90) * Math.PI / 180
            const end = (135 - 90) * Math.PI / 180
            const cur = (knob.angle - 90) * Math.PI / 180
            // tick ring (hardware-panel feel in the app's theme colours)
            for (let i = 0; i <= 10; ++i) {
                const a = start + (end - start) * i / 10
                const r0 = r + 1, r1 = r + (i % 5 === 0 ? 6 : 3)
                ctx.strokeStyle = i <= Math.round(knob.fraction * 10) && knob.enabledFlag
                    ? theme.accent : theme.muted
                ctx.lineWidth = i % 5 === 0 ? 1.6 : 1
                ctx.beginPath()
                ctx.moveTo(cx + Math.cos(a) * r0, cy + Math.sin(a) * r0)
                ctx.lineTo(cx + Math.cos(a) * r1, cy + Math.sin(a) * r1)
                ctx.stroke()
            }
            ctx.lineWidth = 4
            ctx.lineCap = "round"
            ctx.strokeStyle = theme.lighterBackground
            ctx.beginPath(); ctx.arc(cx, cy, r - 4, start, end); ctx.stroke()
            ctx.strokeStyle = knob.enabledFlag ? theme.accent : theme.muted
            ctx.beginPath(); ctx.arc(cx, cy, r - 4, start, cur); ctx.stroke()
            ctx.strokeStyle = theme.brightForeground
            ctx.lineWidth = 2
            ctx.beginPath()
            ctx.moveTo(cx + Math.cos(cur) * (r * 0.22), cy + Math.sin(cur) * (r * 0.22))
            ctx.lineTo(cx + Math.cos(cur) * (r - 9), cy + Math.sin(cur) * (r - 9))
            ctx.stroke()
            ctx.fillStyle = theme.darkBackground
            ctx.beginPath(); ctx.arc(cx, cy, Math.max(5, r * 0.18), 0, Math.PI * 2); ctx.fill()
            ctx.strokeStyle = theme.lighterBackground
            ctx.lineWidth = 1
            ctx.stroke()
        }

        Connections {
            target: knob
            function onFractionChanged() { dial.requestPaint() }
            function onEnabledFlagChanged() { dial.requestPaint() }
        }
        Connections {
            target: theme
            function onChanged() { dial.requestPaint() }
        }
    }

    Text {
        anchors.horizontalCenter: parent.horizontalCenter
        y: (knob.label !== "" ? 16 : 0) + knob.dialSize + 2
        width: parent.width
        text: knob.valueText !== ""
              ? knob.valueText
              : (((knob.logScale && knob.to >= 1000 && knob.value >= 1000)
               ? (knob.value / 1000).toFixed(2) + " k"
               : knob.value.toFixed(knob.decimals)) + (knob.unit !== "" ? " " + knob.unit : ""))
        horizontalAlignment: Text.AlignHCenter
        font.family: "monospace"
        font.pixelSize: knob.dialSize > 80 ? 13 : 11
        color: theme.brightForeground
    }

    Text {
        visible: knob.caption !== ""
        anchors.horizontalCenter: parent.horizontalCenter
        y: (knob.label !== "" ? 16 : 0) + knob.dialSize + 20
        width: parent.width
        text: knob.caption
        horizontalAlignment: Text.AlignHCenter
        font.family: theme.fontFamily
        font.pixelSize: 11
        font.letterSpacing: 1.2
        color: theme.muted
    }

    MouseArea {
        id: area
        objectName: knob.objectName !== "" ? knob.objectName + "Area" : ""
        anchors.fill: parent
        hoverEnabled: true
        enabled: knob.enabledFlag && knob.editable
        cursorShape: (knob.enabledFlag && knob.editable) ? Qt.PointingHandCursor : Qt.ArrowCursor

        property real pressY: 0
        property real pressF: 0
        property bool editingNow: false

        function finishEdit() {
            if (editingNow) { editingNow = false; knob.editEnded() }
        }
        onPressed: function(mouse) {
            pressY = mouse.y
            pressF = knob.fraction
            editingNow = false
            mouse.accepted = true
        }
        onPositionChanged: function(mouse) {
            if (!pressed) return
            const f = Math.max(0, Math.min(1, pressF + (pressY - mouse.y) / 150))
            const v = knob.snap(knob.fromFraction(f))
            /* Compare snapped values: C++ stores floats, so the raw binding
             * double (e.g. 7.87 as 7.869999…) never equals the snapped JS
             * number and would emit edited() on every pixel of movement. */
            if (v !== knob.snap(knob.value)) {
                if (!editingNow) { editingNow = true; knob.editStarted() }
                knob.edited(v)
            }
        }
        onReleased: finishEdit()
        onCanceled: finishEdit()
        onDoubleClicked: {
            if (knob.enabledFlag && knob.editable) knob.resetRequested()
        }
        onWheel: function(wheel) {
            if (wheel.angleDelta.y === 0) return
            wheel.accepted = true
            const dir = wheel.angleDelta.y > 0 ? 1 : -1
            const v = knob.snap(knob.fromFraction(knob.fraction + dir * 0.01))
            if (v !== knob.snap(knob.value)) {
                knob.editStarted()
                knob.edited(v)
                knob.editEnded()
            }
        }
    }
}
