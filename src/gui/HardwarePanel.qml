import QtQuick
import QtQuick.Layouts

// The hardware face: two VU meters and a brand block on top, the MODE / METER
// selectors, INPUT, AX MIX, OUTPUT knobs and the ANALOG (mains + noise) box
// underneath — laid out like the reference unit, coloured by the Omarchy theme.
Rectangle {
    id: panel
    objectName: "hardwarePanel"
    color: theme.darkBackground
    border.color: theme.muted
    border.width: 1
    radius: 6
    property var exc

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 14
        spacing: 12

        // ---------------- top row: VU meters + brand ----------------
        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: 198
            spacing: 10

            VuMeter {
                id: vuL
                objectName: "vuMeterL"
                Layout.fillWidth: true
                Layout.preferredHeight: 194
                Layout.minimumWidth: 160
                channel: "L"
                levelDb: panel.exc ? panel.exc.meterL : -120
                clipped: panel.exc ? panel.exc.meterPeakL > 0.0 : false
            }
            VuMeter {
                id: vuR
                objectName: "vuMeterR"
                Layout.fillWidth: true
                Layout.preferredHeight: 194
                Layout.minimumWidth: 160
                channel: "R"
                levelDb: panel.exc ? panel.exc.meterR : -120
                clipped: panel.exc ? panel.exc.meterPeakR > 0.0 : false
            }

            Rectangle {
                Layout.preferredWidth: 176
                Layout.fillHeight: true
                color: "transparent"
                border.color: theme.muted
                border.width: 1
                radius: 4

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: 8
                    spacing: 0

                    Text {
                        Layout.alignment: Qt.AlignHCenter
                        text: "huru"
                        font.family: theme.pixelFontFamily
                        font.pixelSize: 40
                        color: theme.accent
                    }
                    Text {
                        Layout.alignment: Qt.AlignHCenter
                        text: "AURAL EXCITER"
                        font.family: theme.fontFamily
                        font.pixelSize: 12
                        font.letterSpacing: 1.6
                        color: theme.brightForeground
                    }
                    Item { Layout.fillHeight: true }
                    Rectangle {
                        Layout.alignment: Qt.AlignHCenter
                        width: 92; height: 24; radius: 3
                        color: "transparent"
                        border.color: theme.muted
                        Text {
                            anchors.centerIn: parent
                            text: "STEREO"
                            font.family: theme.fontFamily
                            font.pixelSize: 11
                            font.letterSpacing: 2
                            color: theme.foreground
                        }
                    }
                    Item { Layout.fillHeight: true }
                    Text {
                        Layout.alignment: Qt.AlignHCenter
                        text: "MODEL HX-1"
                        font.family: theme.fontFamily
                        font.pixelSize: 9
                        font.letterSpacing: 1.2
                        color: theme.muted
                    }
                }
            }
        }

        // thin divider, like the faceplate seam on the hardware
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 1
            color: theme.muted
            opacity: 0.6
        }

        // ---------------- controls ----------------
        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 14

            SelectorKnob {
                objectName: "modeSelector"
                Layout.alignment: Qt.AlignVCenter
                options: ["BP", "MIX1", "MIX2", "AX"]
                currentIndex: panel.exc ? panel.exc.mode : 1
                label: "MODE"
                onSelected: function(i) { if (panel.exc) panel.exc.setMode(i) }
            }

            Rectangle { width: 1; Layout.preferredHeight: 104; Layout.alignment: Qt.AlignVCenter; color: theme.muted; opacity: 0.5 }

            SelectorKnob {
                objectName: "meterSelector"
                Layout.alignment: Qt.AlignVCenter
                options: ["IN", "OUT", "AX"]
                currentIndex: panel.exc ? panel.exc.meterMode : 1
                label: "METER"
                onSelected: function(i) { if (panel.exc) panel.exc.setMeterMode(i) }
            }

            Rectangle { width: 1; Layout.preferredHeight: 104; Layout.alignment: Qt.AlignVCenter; color: theme.muted; opacity: 0.5 }

            Knob {
                objectName: "inputKnob"
                Layout.alignment: Qt.AlignVCenter
                label: "INPUT"
                dialSize: 66
                from: -18
                to: 18
                decimals: 1
                unit: "dB"
                value: panel.exc ? panel.exc.inputDb : 0
                onEditStarted: if (panel.exc) panel.exc.beginEdit()
                onEdited: function(v) { if (panel.exc) panel.exc.setInputDb(v) }
                onEditEnded: if (panel.exc) panel.exc.endEdit()
            }

            Knob {
                objectName: "axMixKnob"
                Layout.alignment: Qt.AlignVCenter
                label: "AX MIX"
                dialSize: 104
                from: 0
                to: 10
                decimals: 2
                value: panel.exc ? panel.exc.axMix : 7.87
                enabledFlag: panel.exc ? (panel.exc.mode === 1 || panel.exc.mode === 2) : true
                onEditStarted: if (panel.exc) panel.exc.beginEdit()
                onEdited: function(v) { if (panel.exc) panel.exc.setAxMix(v) }
                onEditEnded: if (panel.exc) panel.exc.endEdit()
            }

            Knob {
                objectName: "outputKnob"
                Layout.alignment: Qt.AlignVCenter
                label: "OUTPUT"
                dialSize: 66
                from: -18
                to: 18
                decimals: 1
                unit: "dB"
                value: panel.exc ? panel.exc.outputDb : -2.5
                onEditStarted: if (panel.exc) panel.exc.beginEdit()
                onEdited: function(v) { if (panel.exc) panel.exc.setOutputDb(v) }
                onEditEnded: if (panel.exc) panel.exc.endEdit()
            }

            Item { Layout.fillWidth: true }

            // ---------------- analog box ----------------
            Rectangle {
                objectName: "analogBox"
                Layout.preferredWidth: 168
                Layout.fillHeight: true
                Layout.minimumHeight: 220
                color: "transparent"
                border.color: theme.muted
                border.width: 1
                radius: 4

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: 6
                    spacing: 2

                    SelectorKnob {
                        objectName: "mainsSelector"
                        Layout.alignment: Qt.AlignHCenter
                        options: ["OFF", "50Hz", "60Hz"]
                        currentIndex: panel.exc ? (panel.exc.mainsHz === 50 ? 1 : (panel.exc.mainsHz === 60 ? 2 : 0)) : 0
                        label: "MAINS"
                        onSelected: function(i) {
                            if (panel.exc) panel.exc.setMainsHz(i === 1 ? 50 : (i === 2 ? 60 : 0))
                        }
                    }

                    Item { Layout.fillHeight: true }

                    Knob {
                        objectName: "noiseKnob"
                        Layout.alignment: Qt.AlignHCenter
                        label: "NOISE"
                        dialSize: 48
                        from: 0
                        to: 10
                        decimals: 1
                        value: panel.exc ? panel.exc.noise : 0
                        onEditStarted: if (panel.exc) panel.exc.beginEdit()
                        onEdited: function(v) { if (panel.exc) panel.exc.setNoise(v) }
                        onEditEnded: if (panel.exc) panel.exc.endEdit()
                    }

                    Text {
                        Layout.alignment: Qt.AlignHCenter
                        text: "ANALOG"
                        font.family: theme.fontFamily
                        font.pixelSize: 11
                        font.letterSpacing: 1.6
                        color: theme.muted
                    }
                }
            }
        }

        // ---------------- faceplate caption strip ----------------
        RowLayout {
            Layout.fillWidth: true
            spacing: 0
            Text {
                Layout.preferredWidth: panel.width * 0.16
                horizontalAlignment: Text.AlignHCenter
                text: "BP · MIX1 · MIX2 · AX"
                font.family: theme.fontFamily; font.pixelSize: 10; color: theme.muted
            }
            Text {
                Layout.preferredWidth: panel.width * 0.28
                horizontalAlignment: Text.AlignHCenter
                text: "IN · OUT · AX"
                font.family: theme.fontFamily; font.pixelSize: 10; color: theme.muted
            }
            Item { Layout.fillWidth: true }
            Text {
                text: "ANALOG"
                font.family: theme.fontFamily; font.pixelSize: 10; color: theme.muted
            }
        }
    }
}
