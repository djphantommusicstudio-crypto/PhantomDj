import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs

Drawer {
    id: midiDrawer
    edge: Qt.RightEdge
    width: Math.min(480, parent ? parent.width : 480)
    height: parent ? parent.height : 720
    modal: false
    interactive: false

    property var theme: null
    function tok(name, fallback) { return (midiDrawer.theme && midiDrawer.theme[name] !== undefined) ? midiDrawer.theme[name] : fallback }
    property var statusData: studio.midiStatus()
    property var presetsData: studio.midiPresets()
    property var mappingsData: studio.midiMappings()
    property var monitorData: studio.midiMonitorLog()
    property string profileFeedback: ""
    property int learnScopeIndex: 1 // 0=Mixer/Global, 1=Deck A, 2=Deck B, 3=Deck C, 4=Deck D

    readonly property var scopeOptions: ["Mixer / Global", "Deck A", "Deck B", "Deck C", "Deck D"]
    readonly property var mixerControls: [
        { label: "Crossfader", target: "mixer.crossfader", type: "fader" },
        { label: "Master Volume", target: "mixer.master", type: "knob" },
        { label: "Talkover Toggle", target: "talkover.toggle", type: "button" },
        { label: "Emergency Mic Mute", target: "mic.emergencyMute", type: "button" },
        { label: "Safe Mode Toggle", target: "safeMode.toggle", type: "button" }
    ]
    readonly property var deckControls: [
        { label: "Play / Pause", suffix: "play", type: "button" },
        { label: "Cue (Hot Cue 1)", suffix: "cue", type: "button" },
        { label: "Sync", suffix: "sync", type: "button" },
        { label: "Key Lock", suffix: "keyLock", type: "button" },
        { label: "Headphone Cue (PFL)", suffix: "pfl", type: "button" },
        { label: "Loop Toggle (4 Beat)", suffix: "loopToggle", type: "button" },
        { label: "Loop Halve (1/2x)", suffix: "loopHalve", type: "button" },
        { label: "Loop Double (2x)", suffix: "loopDouble", type: "button" },
        { label: "Platter Touch Sensor", suffix: "jogTouch", type: "button" },
        { label: "Platter Scratch (Top)", suffix: "jogScratch", type: "jog" },
        { label: "Jog Rim Bend (Outer)", suffix: "jogBend", type: "jog" },
        { label: "Jog Wheel (General)", suffix: "jog", type: "jog" },
        { label: "Volume Fader", suffix: "volume", type: "fader" },
        { label: "Tempo / Pitch Fader", suffix: "tempo", type: "fader" },
        { label: "Trim / Gain Knob", suffix: "trim", type: "knob" },
        { label: "EQ High", suffix: "eqHigh", type: "knob" },
        { label: "EQ Mid", suffix: "eqMid", type: "knob" },
        { label: "EQ Low", suffix: "eqLow", type: "knob" },
        { label: "Filter Knob", suffix: "filter", type: "knob" },
        { label: "Pad 1", suffix: "pad1", type: "pad" },
        { label: "Pad 2", suffix: "pad2", type: "pad" },
        { label: "Pad 3", suffix: "pad3", type: "pad" },
        { label: "Pad 4", suffix: "pad4", type: "pad" },
        { label: "Pad 5", suffix: "pad5", type: "pad" },
        { label: "Pad 6", suffix: "pad6", type: "pad" },
        { label: "Pad 7", suffix: "pad7", type: "pad" },
        { label: "Pad 8", suffix: "pad8", type: "pad" }
    ]

    function currentLearnList() {
        if (learnScopeIndex <= 0) return mixerControls
        var prefixes = ["", "deckA.", "deckB.", "deckC.", "deckD."]
        var prefix = prefixes[learnScopeIndex] || "deckA."
        var out = []
        for (var i = 0; i < deckControls.length; ++i) {
            var c = deckControls[i]
            out.push({ label: c.label, target: prefix + c.suffix, type: c.type })
        }
        return out
    }

    FileDialog {
        id: saveMidiDialog
        title: "Save MIDI profile (Windows & Android compatible)"
        fileMode: FileDialog.SaveFile
        nameFilters: ["MIDI profile JSON (*.json)"]
        defaultSuffix: "json"
        onAccepted: {
            studio.setPlatformPickerActive(false)
            midiDrawer.profileFeedback = studio.saveMidiProfileFile(selectedFile)
                ? "MIDI profile saved (portable between Windows & Android)."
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
        presetsData = studio.midiPresets()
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
            width: Math.max(0, midiScroll.availableWidth - 24)
            height: implicitHeight
            spacing: 10

            RowLayout {
                Layout.fillWidth: true
                Label {
                    text: "UNIVERSAL MIDI & CONTROLLERS"
                    color: midiDrawer.tok("textPrimary", "#F1F3F7")
                    font.bold: true
                    font.letterSpacing: 1.0
                    Layout.fillWidth: true
                    elide: Text.ElideRight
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
                objectName: "phantomMidiProfileSummary"
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                color: midiDrawer.tok("textSecondary", "#B5BDD0")
                font.pixelSize: 12
                text: "Active Profile: " + (midiDrawer.statusData.profileName || "Default Controller")
                    + " · " + (midiDrawer.statusData.mappingCount || 0) + " mapped controls"
            }

            // Built-in Controller Preset Selector
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: presetCol.implicitHeight + 16
                radius: 8
                color: midiDrawer.tok("surfaceRaised", "#191C2A")
                border.color: midiDrawer.tok("border", "#272C40")

                ColumnLayout {
                    id: presetCol
                    anchors.fill: parent
                    anchors.margins: 8
                    spacing: 6

                    Label {
                        text: "Built-In Controller Presets (Windows & Android)"
                        color: midiDrawer.tok("textPrimary", "#F1F3F7")
                        font.bold: true
                        font.pixelSize: 12
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 6
                        ComboBox {
                            id: presetBox
                            objectName: "phantomMidiPresetBox"
                            Layout.fillWidth: true
                            model: midiDrawer.presetsData || []
                            textRole: "name"
                        }
                        Button {
                            id: applyPresetBtn
                            objectName: "phantomMidiApplyPresetBtn"
                            text: "Apply"
                            highlighted: true
                            enabled: presetBox.count > 0
                            onClicked: {
                                const p = presetBox.model[presetBox.currentIndex]
                                if (p && studio.applyMidiPreset(p.id)) {
                                    midiDrawer.profileFeedback = "Applied preset: " + p.name
                                }
                            }
                        }
                    }

                    Label {
                        Layout.fillWidth: true
                        wrapMode: Text.Wrap
                        color: midiDrawer.tok("textMuted", "#8793A8")
                        font.pixelSize: 11
                        text: (presetBox.currentIndex >= 0 && presetBox.model && presetBox.model[presetBox.currentIndex])
                              ? presetBox.model[presetBox.currentIndex].summary
                              : "Recognized Pioneer DDJ & Vestax controllers auto-load when connected; any other MIDI controller can be mapped below."
                    }
                }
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
                    displayText: count > 0 ? currentText : "No MIDI input"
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
                    font.pixelSize: 12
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
                font.pixelSize: 11
                text: [midiDrawer.statusData.inputError || "", midiDrawer.statusData.outputError || "",
                    midiDrawer.statusData.droppedPackets ? ("Dropped MIDI packets: " + midiDrawer.statusData.droppedPackets) : ""].filter(s => s.length > 0).join("\n")
            }

            Label {
                visible: !(midiDrawer.statusData.inputs && midiDrawer.statusData.inputs.length > 0)
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                text: (Qt.platform.os === "android")
                      ? "No USB-MIDI controller detected. Plug a class-compliant USB-MIDI controller via USB-OTG and tap Refresh. Controllers requiring Windows drivers (e.g. DDJ-SX3) work on Windows PC and pair to Android over Phantom Link."
                      : "No MIDI controllers detected. Connect your USB DJ controller (install vendor driver if required, e.g. Pioneer DDJ-SX3) and click Refresh."
                color: midiDrawer.tok("textMuted", "#8793A8")
                font.pixelSize: 11
            }

            // Universal 4-Deck MIDI Learn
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
                              ? ("Move any fader, knob, jog, or button for: " + midiDrawer.statusData.learnTarget)
                              : "Universal MIDI Learn (Any Controller · Auto 14-bit & Auto Jog)"
                        color: midiDrawer.tok("textPrimary", "#F1F3F7")
                        font.bold: true
                        font.pixelSize: 12
                        wrapMode: Text.Wrap
                        Layout.fillWidth: true
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 6
                        ComboBox {
                            id: scopeBox
                            objectName: "phantomMidiScopeBox"
                            implicitWidth: 122
                            model: midiDrawer.scopeOptions
                            currentIndex: midiDrawer.learnScopeIndex
                            onActivated: midiDrawer.learnScopeIndex = currentIndex
                        }
                        ComboBox {
                            id: targetBox
                            objectName: "phantomMidiTargetBox"
                            Layout.fillWidth: true
                            model: midiDrawer.currentLearnList()
                            textRole: "label"
                        }
                        Button {
                            text: midiDrawer.statusData.learning ? "Cancel" : "Learn"
                            highlighted: true
                            enabled: midiDrawer.statusData.learning || midiDrawer.statusData.inputConnected
                            onClicked: {
                                if (midiDrawer.statusData.learning) {
                                    studio.cancelMidiLearn()
                                } else {
                                    var list = midiDrawer.currentLearnList()
                                    var p = list[targetBox.currentIndex]
                                    if (p) studio.startMidiLearn(p.target, p.type)
                                }
                            }
                        }
                    }
                }
            }

            // Active mappings list + Cross-Platform JSON Save/Load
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
                color: midiDrawer.tok("accentSecondary", "#DFC08E")
                font.pixelSize: 11
                text: midiDrawer.profileFeedback
            }

            ListView {
                Layout.fillWidth: true
                Layout.preferredHeight: 168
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
                        spacing: 6
                        Label {
                            text: modelData.target
                            color: midiDrawer.tok("textPrimary", "#F1F3F7")
                            font.pixelSize: 12
                            Layout.fillWidth: true
                            elide: Text.ElideRight
                        }
                        Label {
                            text: modelData.midiKey + " · " + modelData.type + (modelData.highRes14Bit ? " 14b" : "")
                            color: midiDrawer.tok("accent", "#9B6DFF")
                            font.pixelSize: 10
                        }
                        Button {
                            text: "Inv"
                            highlighted: !!modelData.invert
                            implicitWidth: 34
                            implicitHeight: 24
                            onClicked: studio.setMidiMappingInvert(modelData.midiKey, !modelData.invert)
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
                    text: (modelData.outgoing ? "OUT " : "IN  ") + modelData.key + " val=" + modelData.data2 + " [" + modelData.device + "]"
                    color: modelData.outgoing ? midiDrawer.tok("ok", "#22C55E") : midiDrawer.tok("textMuted", "#8793A8")
                    font.family: "monospace"
                    font.pixelSize: 11
                    elide: Text.ElideRight
                }
            }
        }
    }
}
