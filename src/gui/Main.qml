import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs

ApplicationWindow {
    id: win
    width: 1080
    height: 760
    minimumWidth: 960
    minimumHeight: 660
    visible: true
    title: "huruexciter — " + (exc.loadedPreset !== "" ? exc.loadedPreset : "custom") + "   [" + exc.modeName.toUpperCase() + "]"
    color: theme.background
    property var excRef: exc

    function fmtDb(v) { return (v > -95 ? v.toFixed(1) : "-inf") + " dB" }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // ---------------- header ----------------
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 52
            color: theme.darkerBackground
            border.color: theme.lighterBackground
            border.width: 1

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 14
                anchors.rightMargin: 10
                spacing: 8

                Text {
                    text: "huruexciter"
                    font.family: theme.pixelFontFamily
                    font.pixelSize: 20
                    color: theme.accent
                }

                Rectangle {
                    id: presetButton
                    objectName: "presetButton"
                    width: 160; height: 30; radius: 4
                    color: presetPopup.visible ? theme.accent : theme.lighterBackground
                    Text {
                        anchors.fill: parent
                        anchors.leftMargin: 10
                        verticalAlignment: Text.AlignVCenter
                        elide: Text.ElideRight
                        text: (exc.loadedPreset !== "" ? exc.loadedPreset : "custom") + "  ▾"
                        font.family: theme.fontFamily
                        font.pixelSize: 12
                        color: presetPopup.visible ? theme.darkBackground : theme.brightForeground
                    }
                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: presetPopup.visible = !presetPopup.visible
                    }
                }

                Rectangle {
                    width: 54; height: 30; radius: 4
                    color: theme.lighterBackground
                    opacity: exc.canUndo ? 1 : 0.4
                    Text { anchors.centerIn: parent; text: "undo"; font.family: theme.fontFamily; font.pixelSize: 11; color: theme.foreground }
                    MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: exc.undo() }
                }
                Rectangle {
                    width: 54; height: 30; radius: 4
                    color: theme.lighterBackground
                    opacity: exc.canRedo ? 1 : 0.4
                    Text { anchors.centerIn: parent; text: "redo"; font.family: theme.fontFamily; font.pixelSize: 11; color: theme.foreground }
                    MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: exc.redo() }
                }

                Item { Layout.fillWidth: true }

                Text {
                    text: "MODE  " + exc.modeName.toUpperCase()
                    font.family: theme.fontFamily
                    font.pixelSize: 11
                    color: theme.muted
                }
                Text {
                    text: "METER  " + exc.meterName.toUpperCase()
                    font.family: theme.fontFamily
                    font.pixelSize: 11
                    color: theme.muted
                }
            }
        }

        // ---------------- hardware face ----------------
        HardwarePanel {
            id: face
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.margins: 10
            exc: win.excRef
        }

        // ---------------- footer ----------------
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 66
            color: theme.darkerBackground
            ColumnLayout {
                anchors.fill: parent
                spacing: 0
                RowLayout {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 32
                    Layout.leftMargin: 12
                    Layout.rightMargin: 12
                    spacing: 8
                    Text { text: "in"; font.family: theme.fontFamily; font.pixelSize: 11; color: theme.muted }
                    ComboBox {
                        id: inputPicker
                        objectName: "inputPicker"
                        enabled: !exc.racked
                        opacity: exc.racked ? 0.45 : 1.0
                        Layout.preferredWidth: 250
                        model: exc.inputLabels
                        Binding {
                            target: inputPicker
                            property: "currentIndex"
                            value: exc.inputIndex
                            restoreMode: Binding.RestoreNone
                        }
                        onActivated: exc.setInputIndex(currentIndex)
                        font.family: theme.fontFamily; font.pixelSize: 12
                        background: Rectangle { color: theme.lighterBackground; radius: 3; border.color: theme.muted }
                        contentItem: Text { leftPadding: 8; verticalAlignment: Text.AlignVCenter; text: inputPicker.displayText; font.family: theme.fontFamily; font.pixelSize: 12; color: theme.brightForeground; elide: Text.ElideRight }
                        popup: Popup { y: inputPicker.height; width: inputPicker.width; padding: 1
                            background: Rectangle { color: theme.darkBackground; border.color: theme.muted }
                            contentItem: ListView { implicitHeight: Math.min(360, contentHeight); clip: true; model: inputPicker.delegateModel; currentIndex: inputPicker.highlightedIndex; ScrollIndicator.vertical: ScrollIndicator {} } }
                    }
                    Text { text: "out"; font.family: theme.fontFamily; font.pixelSize: 11; color: theme.muted }
                    ComboBox {
                        id: outputPicker
                        objectName: "outputPicker"
                        enabled: !exc.racked
                        opacity: exc.racked ? 0.45 : 1.0
                        Layout.preferredWidth: 250
                        model: exc.outputLabels
                        Binding {
                            target: outputPicker
                            property: "currentIndex"
                            value: exc.outputIndex
                            restoreMode: Binding.RestoreNone
                        }
                        onActivated: exc.setOutputIndex(currentIndex)
                        font.family: theme.fontFamily; font.pixelSize: 12
                        background: Rectangle { color: theme.lighterBackground; radius: 3; border.color: theme.muted }
                        contentItem: Text { leftPadding: 8; verticalAlignment: Text.AlignVCenter; text: outputPicker.displayText; font.family: theme.fontFamily; font.pixelSize: 12; color: theme.brightForeground; elide: Text.ElideRight }
                        popup: Popup { y: outputPicker.height; width: outputPicker.width; padding: 1
                            background: Rectangle { color: theme.darkBackground; border.color: theme.muted }
                            contentItem: ListView { implicitHeight: Math.min(360, contentHeight); clip: true; model: outputPicker.delegateModel; currentIndex: outputPicker.highlightedIndex; ScrollIndicator.vertical: ScrollIndicator {} } }
                    }
                    Rectangle {
                        objectName: "devicesRefresh"
                        enabled: !exc.racked
                        opacity: exc.racked ? 0.45 : 1.0
                        width: 74; height: 24; radius: 3
                        color: theme.lighterBackground
                        Text { anchors.centerIn: parent; text: "refresh"; font.family: theme.fontFamily; font.pixelSize: 11; color: theme.foreground }
                        MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: exc.refreshDevices() }
                    }
                    Item { Layout.fillWidth: true }
                }
                RowLayout {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 34
                    Layout.leftMargin: 12
                    Layout.rightMargin: 12
                    spacing: 12

                    Rectangle {
                        id: chainButton
                        objectName: "chainButton"
                        width: 96; height: 24; radius: 3
                        color: exc.chainOn ? theme.accent : theme.lighterBackground
                        opacity: exc.chainBusy ? 0.6 : 1
                        Text { anchors.centerIn: parent
                               text: "chain: " + (exc.chainBusy ? "…" : (exc.chainOn ? "on" : "off"))
                               font.family: theme.fontFamily; font.pixelSize: 11
                               color: exc.chainOn ? theme.darkBackground : theme.foreground }
                        MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor
                            onClicked: exc.toggleChain() }
                    }
                    Text {
                        visible: exc.racked
                        objectName: "rackHint"
                        text: "slot " + (exc.rackSlot + 1) + " — routing set in hururack"
                        elide: Text.ElideRight
                        Layout.maximumWidth: 180
                        font.family: theme.fontFamily; font.pixelSize: 11
                        color: theme.yellow
                    }
                    Rectangle {
                        id: bypassButton
                        objectName: "bypassButton"
                        visible: exc.chainOn
                        width: 104; height: 24; radius: 3
                        color: exc.chainBypassed ? theme.yellow : theme.lighterBackground
                        opacity: exc.chainBusy ? 0.6 : 1
                        Text { anchors.centerIn: parent
                               text: "bypass: " + (exc.chainBypassed ? "on" : "off")
                               font.family: theme.fontFamily; font.pixelSize: 11
                               color: exc.chainBypassed ? theme.darkBackground : theme.foreground }
                        MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor
                            onClicked: exc.toggleChainBypass() }
                    }

                    Rectangle {
                        id: playButton
                        objectName: "playButton"
                        width: 64; height: 24; radius: 3
                        color: exc.playing ? theme.green : theme.lighterBackground
                        opacity: exc.chainOn ? 0.4 : 1
                        Text { anchors.centerIn: parent
                               text: exc.playing ? "■ stop" : "▶ play"
                               font.family: theme.fontFamily; font.pixelSize: 11
                               color: exc.playing ? theme.darkBackground : theme.foreground }
                        MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: exc.togglePlay() }
                    }
                    Rectangle {
                        width: 92; height: 24; radius: 3
                        color: theme.lighterBackground
                        Text { anchors.centerIn: parent; text: "open file…"
                               font.family: theme.fontFamily; font.pixelSize: 11; color: theme.foreground }
                        MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: fileDialog.open() }
                    }
                    Text {
                        text: "source: " + exc.sourceLabel
                        font.family: theme.fontFamily; font.pixelSize: 11; color: theme.muted
                        elide: Text.ElideRight
                        Layout.maximumWidth: 140
                    }
                    Text {
                        visible: win.width >= 1280
                        text: (exc.engineRunning ? "● live" : "○ idle") + "   in " + win.fmtDb(Math.max(exc.levelInL, exc.levelInR))
                              + "   out " + win.fmtDb(Math.max(exc.levelOutL, exc.levelOutR))
                        font.family: "monospace"; font.pixelSize: 11
                        color: exc.engineRunning ? theme.foreground : theme.muted
                    }
                    Text {
                        id: statusText
                        objectName: "statusText"
                        text: exc.status !== "" ? exc.status
                            : (exc.chainOn ? "chain on · audio runs through huruexciter.sink"
                                           : "drag knobs/selectors · play to hear it")
                        elide: Text.ElideRight
                        horizontalAlignment: Text.AlignRight
                        font.family: theme.fontFamily; font.pixelSize: 11; color: theme.muted
                        Layout.fillWidth: true
                        Layout.minimumWidth: 100
                        Layout.maximumWidth: 420
                    }
                }
            }
        }
    }

    // ---------------- preset popup ----------------
    Popup {
        id: presetPopup
        x: 150
        y: 56
        width: 300
        padding: 10
        background: Rectangle {
            color: theme.darkBackground
            border.color: theme.muted
            radius: 4
        }
        contentItem: ColumnLayout {
            spacing: 8
            Text { text: "PRESETS"; font.family: theme.fontFamily; font.pixelSize: 11; color: theme.muted }
            Flickable {
                Layout.fillWidth: true
                Layout.preferredHeight: Math.min(280, Math.max(40, presetList.contentHeight))
                contentHeight: presetList.height
                clip: true
                ListView {
                    id: presetList
                    width: parent.width
                    height: contentHeight
                    model: exc.presets
                    delegate: Rectangle {
                        width: presetList.width; height: 28; radius: 3
                        color: modelData === exc.loadedPreset ? theme.lighterBackground : "transparent"
                        Text {
                            anchors.left: parent.left; anchors.leftMargin: 8
                            anchors.verticalCenter: parent.verticalCenter
                            text: modelData
                            font.family: theme.fontFamily; font.pixelSize: 12
                            color: modelData === exc.loadedPreset ? theme.brightForeground : theme.foreground
                        }
                        MouseArea {
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            onClicked: { exc.loadPreset(modelData); presetPopup.visible = false }
                        }
                    }
                }
            }
            RowLayout {
                spacing: 6
                TextField {
                    id: saveName
                    Layout.fillWidth: true
                    height: 28
                    placeholderText: "save as…"
                    font.family: theme.fontFamily
                    font.pixelSize: 12
                    color: theme.brightForeground
                    background: Rectangle { color: theme.lighterBackground; radius: 3; border.color: theme.muted }
                }
                Rectangle {
                    width: 70; height: 28; radius: 3
                    color: theme.accent
                    Text { anchors.centerIn: parent; text: "save"; font.family: theme.fontFamily; font.pixelSize: 12; color: theme.darkBackground }
                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            if (saveName.text.trim() !== "") {
                                exc.savePreset(saveName.text)
                                saveName.text = ""
                                exc.reloadPresets()
                                presetPopup.visible = false
                            }
                        }
                    }
                }
            }
        }
    }

    FileDialog {
        id: fileDialog
        title: "Open audio file"
        nameFilters: ["Audio files (*.wav *.flac *.mp3 *.ogg *.opus *.m4a *.aiff)", "All files (*)"]
        onAccepted: exc.setSourceFile(selectedFile)
    }
}
