import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs

Drawer {
    id: midiDrawer
    edge: Qt.RightEdge
    width: Math.min(460, parent ? parent.width : 460)
    height: parent ? parent.height : 720
    modal: false
    interactive: false

    property var theme: null
    function tok(name, fallback) { return (midiDrawer.theme && midiDrawer.theme[name] !== undefined) ? midiDrawer.theme[name] : fallback }
    property var statusData: ({learning:false, inputConnected:false, outputConnected:false, inputOpening:false, outputOpening:false, inputs:[], outputs:[]})
    property var mappingsData: []
    property var monitorData: []
    property string profileFeedback: ""

    readonly property var learnPresets: [
        { label: "Crossfader", target: "mixer.crossfader", type: "fader" },
        { label: "Master Volume", target: "mixer.master", type: "knob" },
        { label: "Deck A Play", target: "deckA.play", type: "button" },
        { label: "Deck A Hot Cue 1 (legacy)", target: "deckA.cue", type: "button" },
        { label: "Deck A Sync", target: "deckA.sync", type: "button" },
        { label: "Deck A Jog Wheel", target: "deckA.jog", type: "jog" },
        { label: "Deck A Volume", target: "deckA.volume", type: "fader" },
        { label: "Deck A EQ Low", target: "deckA.eqLow", type: "knob" },
        { label: "Deck A EQ Mid", target: "deckA.eqMid", type: "knob" },
        { label: "Deck A EQ High", target: "deckA.eqHigh", type: "knob" },
        { label: "Deck A Filter", target: "deckA.filter", type: "knob" },
        { label: "Deck A Tempo", target: "deckA.tempo", type: "fader" },
        { label: "Deck A Pad 1", target: "deckA.pad1", type: "pad" },
        { label: "Deck B Play", target: "deckB.play", type: "button" },
        { label: "Deck B Hot Cue 1 (legacy)", target: "deckB.cue", type: "button" },
        { label: "Deck B Sync", target: "deckB.sync", type: "button" },
        { label: "Deck B Jog Wheel", target: "deckB.jog", type: "jog" },
        { label: "Deck B Volume", target: "deckB.volume", type: "fader" },
        { label: "Deck B EQ Low", target: "deckB.eqLow", type: "knob" },
        { label: "Deck B EQ Mid", target: "deckB.eqMid", type: "knob" },
        { label: "Deck B EQ High", target: "deckB.eqHigh", type: "knob" },
        { label: "Deck B Filter", target: "deckB.filter", type: "knob" },
        { label: "Deck B Tempo", target: "deckB.tempo", type: "fader" },
        { label: "Deck B Pad 1", target: "deckB.pad1", type: "pad" },
        { label: "Talkover Toggle", target: "talkover.toggle", type: "button" },
        { label: "Emergency Mic Mute", target: "mic.emergencyMute", type: "button" },
        { label: "Safe Mode Toggle", target: "safeMode.toggle", type: "button" }
    ]

    FileDialog {
        id: saveMidiDialog
        title: "Save MIDI profile"
        fileMode: FileDialog.SaveFile
        nameFilters: ["MIDI profile JSON (*.json)"]
        defaultSuffix: "json"
        onAccepted: {
            studio.setPlatformPickerActive(false)
            midiDrawer.profileFeedback = studio.saveMidiProfileFile(selectedFile)
                ? "MIDI profile saved."
                : "Could not save MIDI profile."
        }
        onRejected: studio.setPlatformPickerActive(false)
    }
    FileDialog {
        id: loadMidiDialog
        title: "Load MIDI profile"
        nameFilters: ["MIDI profile JSON (*.json)"]
        onAccepted: {
            studio.setPlatformPickerActive(false)
            const loaded = studio.loadMidiProfileFile(selectedFile)
            midiDrawer.profileFeedback = loaded > 0
                ? ("Loaded " + loaded + " MIDI mapping" + (loaded === 1 ? "" : "s") + ".")
                : "Could not load MIDI profile, or no valid mappings found."
        }
        onRejected: studio.setPlatformPickerActive(false)
    }

    function reload() {
        statusData = studio.midiStatus()
        mappingsData = studio.midiMappings()
        monitorData = studio.midiMonitorLog()
    }

    onOpened: {
        studio.refreshMidiDevices()
        reload()
    }

    Connections {
        target: studio
        function onMidiUpdated() { if (midiDrawer.visible) midiDrawer.reload() }
    }

    background: Rectangle {
        color: midiDrawer.tok("surface", "#12141E")
        border.color: midiDrawer.tok("border", "#272C40")
        border.width: 1
    }

    ScrollView {
        id: midiScroll
        anchors.fill: parent
        contentWidth: availableWidth
        contentHeight: panelColumn.height + 24
        clip: true
        ColumnLayout {
        id: panelColumn
        x: 12
        y: 12
        width: Math.max(0,midiScroll.availableWidth - 24)
        height: implicitHeight
        spacing: 10

        RowLayout {
            Layout.fillWidth: true
            Label {
                text: "MIDI CONTROLLER & LEARN"
                color: midiDrawer.tok("textPrimary", "#F1F3F7")
                font.bold: true
                font.letterSpacing: 1.1
                Layout.fillWidth: true
            }
            Button {
                text: "Refresh"
                onClicked: studio.refreshMidiDevices()
            }
            Button {
                text: "Close"
                onClicked: midiDrawer.close()
            }
        }

        Label {
            Layout.fillWidth: true
            text: "Backend: " + (midiDrawer.statusData.backend || "Unavailable")
            color: midiDrawer.tok("accent", "#9B6DFF")
            font.pixelSize: 12
            elide: Text.ElideRight
        }

        Label {
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            color: midiDrawer.tok("textSecondary", "#B5BDD0")
            text: (midiDrawer.statusData.sx3Native ? "Native profile: Pioneer DDJ-SX3\nSaved mappings: " : "Profile: ") + (midiDrawer.statusData.profileName || "Default Controller")
                + " · " + (midiDrawer.statusData.mappingCount || 0) + " mapped controls"
                + (midiDrawer.statusData.sx3Native ? "\nDDJ-SX3 native input active: four decks, jog/touch, high-resolution tempo and mixer, transport and hot cues. Custom mappings take priority; saved Vestax mapping stays separate. LED feedback, hardware FX and audio routing require separate validation." : "")
                + (midiDrawer.statusData.profileName === "Vestax VCI-300 - Basic" ? "\nNative paired jog, touch and pitch decode; factory mixer and transport controls. Pitch Shift buttons use momentary bend. LED feedback not supported. Custom mappings take priority; remove only a conflicting jog/pitch mapping if needed." : "")
        }
        // Device selection
        GridLayout {
            Layout.fillWidth: true
            columns: 3
            columnSpacing: 8
            rowSpacing: 6

            Label { text: "MIDI In"; color: midiDrawer.tok("textSecondary", "#B5BDD0"); font.pixelSize: 12 }
            ComboBox {
                id: inBox
                Layout.fillWidth: true
                model: midiDrawer.statusData.inputs || []
                textRole: "name"
                enabled: count > 0
            }
            Button {
                text: midiDrawer.statusData.inputOpening ? "Opening…" : "Connect"
                enabled: inBox.count > 0 && !midiDrawer.statusData.inputOpening
                onClicked: if (inBox.currentIndex >= 0 && inBox.model[inBox.currentIndex]) studio.connectMidiInput(inBox.model[inBox.currentIndex].id)
            }

            Label { text: "MIDI Out (LED)"; color: midiDrawer.tok("textSecondary", "#B5BDD0"); font.pixelSize: 12 }
            ComboBox {
                id: outBox
                Layout.fillWidth: true
                model: midiDrawer.statusData.outputs || []
                textRole: "name"
                enabled: count > 0
                displayText: count > 0 ? currentText : "No LED port"
            }
            Button {
                text: midiDrawer.statusData.outputOpening ? "Opening…" : "Connect"
                enabled: outBox.count > 0 && !midiDrawer.statusData.outputOpening
                onClicked: if (outBox.currentIndex >= 0 && outBox.model[outBox.currentIndex]) studio.connectMidiOutput(outBox.model[outBox.currentIndex].id)
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Label {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                color: midiDrawer.tok("textSecondary", "#B5BDD0")
                text: "Input: " + (midiDrawer.statusData.inputOpening ? "opening" : midiDrawer.statusData.inputConnected ? (midiDrawer.statusData.inputName || "connected") : "disconnected")
                    + "\nLED out: " + (midiDrawer.statusData.outputOpening ? "opening" : midiDrawer.statusData.outputConnected ? (midiDrawer.statusData.outputName || "connected") : "disconnected")
                    + (midiDrawer.statusData.receivedPackets !== undefined ? "\nHardware packets: " + midiDrawer.statusData.receivedPackets : "")
                    + (midiDrawer.statusData.inputConnected && midiDrawer.statusData.receivedPackets === 0 ? " · Move a control to test input" : "")
            }
            Button {
                text: "Disconnect"
                enabled: !!(midiDrawer.statusData.inputOpening || midiDrawer.statusData.outputOpening || midiDrawer.statusData.inputConnected || midiDrawer.statusData.outputConnected)
                onClicked: studio.disconnectMidi()
            }
        }
        Label {
            Layout.fillWidth: true
            visible: !!(midiDrawer.statusData.inputError || midiDrawer.statusData.outputError || midiDrawer.statusData.droppedPackets)
            wrapMode: Text.Wrap
            color: midiDrawer.tok("warning", "#F59E0B")
            text: [midiDrawer.statusData.inputError || "",midiDrawer.statusData.outputError || "",
                midiDrawer.statusData.droppedPackets ? ("Dropped MIDI packets: " + midiDrawer.statusData.droppedPackets) : ""].filter(s => s.length > 0).join("\n")
        }

        Label {
            visible: !(midiDrawer.statusData.inputs && midiDrawer.statusData.inputs.length > 0)
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            text: "No USB MIDI controllers detected. Connect a standard class-compliant controller and tap Refresh."
            color: midiDrawer.tok("textMuted", "#8793A8")
            font.pixelSize: 11
        }

        // MIDI Learn controls
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: learnCol.implicitHeight + 16
            radius: 8
            color: midiDrawer.statusData.learning ? Qt.darker(midiDrawer.tok("accent", "#9B6DFF"), 2.8) : midiDrawer.tok("surfaceRaised", "#191C2A")
            border.color: midiDrawer.statusData.learning ? midiDrawer.tok("accent", "#9B6DFF") : midiDrawer.tok("border", "#272C40")

            ColumnLayout {
                id: learnCol
                anchors.fill: parent
                anchors.margins: 8
                spacing: 6

                Label {
                    text: midiDrawer.statusData.learning
                          ? ("Move a fader, knob, jog, or button for: " + midiDrawer.statusData.learnTarget)
                          : "MIDI Learn"
                    color: midiDrawer.tok("textPrimary", "#F1F3F7")
                    font.bold: true
                    font.pixelSize: 12
                    wrapMode: Text.Wrap
                    Layout.fillWidth: true
                }

                RowLayout {
                    Layout.fillWidth: true
                    ComboBox {
                        id: targetBox
                        Layout.fillWidth: true
                        model: midiDrawer.learnPresets
                        textRole: "label"
                    }
                    Button {
                        text: midiDrawer.statusData.learning ? "Cancel" : "Learn"
                        highlighted: true
                        enabled: !!(midiDrawer.statusData.learning || midiDrawer.statusData.inputConnected)
                        onClicked: {
                            if (midiDrawer.statusData.learning) {
                                studio.cancelMidiLearn()
                            } else {
                                var p = midiDrawer.learnPresets[targetBox.currentIndex]
                                if (p) studio.startMidiLearn(p.target, p.type)
                            }
                        }
                    }
                }
            }
        }

        // Active mappings list + Profile Save/Load
        RowLayout {
            Layout.fillWidth: true
            spacing: 6
            Label {
                text: "Mappings (" + (midiDrawer.mappingsData ? midiDrawer.mappingsData.length : 0) + ")"
                color: midiDrawer.tok("textPrimary", "#F1F3F7")
                font.bold: true
                font.pixelSize: 12
                Layout.fillWidth: true
            }
            Button {
                objectName: "phantomMidiLoadProfileBtn"
                text: "Load"
                onClicked: { studio.setPlatformPickerActive(true); loadMidiDialog.open() }
            }
            Button {
                objectName: "phantomMidiSaveProfileBtn"
                text: "Save"
                enabled: !!(midiDrawer.mappingsData && midiDrawer.mappingsData.length > 0)
                onClicked: { studio.setPlatformPickerActive(true); saveMidiDialog.open() }
            }
            Button {
                text: "Clear"
                enabled: !!(midiDrawer.mappingsData && midiDrawer.mappingsData.length > 0)
                onClicked: studio.clearMidiMappings()
            }
        }
        Label {
            visible: midiDrawer.profileFeedback.length > 0
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            color: midiDrawer.tok("textSecondary", "#B5BDD0")
            font.pixelSize: 11
            text: midiDrawer.profileFeedback
        }

        ListView {
            Layout.fillWidth: true
            Layout.preferredHeight: 160
            Layout.minimumHeight: 120
            clip: true
            spacing: 4
            model: midiDrawer.mappingsData
            delegate: Rectangle {
                width: ListView.view ? ListView.view.width : 0
                height: 34
                radius: 6
                color: midiDrawer.tok("surfaceRaised", "#191C2A")
                border.color: midiDrawer.tok("border", "#272C40")
                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 8
                    anchors.rightMargin: 6
                    spacing: 8
                    Label {
                        text: modelData.target
                        color: midiDrawer.tok("textPrimary", "#F1F3F7")
                        font.pixelSize: 12
                        Layout.fillWidth: true
                        elide: Text.ElideRight
                    }
                    Label {
                        text: modelData.midiKey + " (" + modelData.type + ")"
                        color: midiDrawer.tok("accent", "#9B6DFF")
                        font.pixelSize: 11
                    }
                    Button {
                        text: "×"
                        implicitWidth: 26
                        implicitHeight: 24
                        onClicked: studio.removeMidiMapping(modelData.midiKey)
                    }
                }
            }
        }

        // Live MIDI monitor
        RowLayout {
            Layout.fillWidth: true
            Label {
                text: "MIDI Monitor"
                color: midiDrawer.tok("textSecondary", "#B5BDD0")
                font.bold: true
                font.pixelSize: 12
                Layout.fillWidth: true
            }
            Button {
                text: "Clear Log"
                onClicked: studio.clearMidiMonitor()
            }
        }

        ListView {
            Layout.fillWidth: true
            Layout.preferredHeight: 96
            clip: true
            spacing: 2
            model: midiDrawer.monitorData
            delegate: Label {
                width: ListView.view ? ListView.view.width : 0
                text: (modelData.outgoing ? "OUT " : "IN  ") + modelData.hex + " (" + modelData.key + " val=" + modelData.data2 + ") t=" + modelData.timestampMs + "ms [" + modelData.device + "]"
                color: modelData.outgoing ? midiDrawer.tok("ok", "#22C55E") : midiDrawer.tok("textMuted", "#8793A8")
                font.family: "monospace"
                font.pixelSize: 11
                elide: Text.ElideRight
            }
        }
        }
    }
}
