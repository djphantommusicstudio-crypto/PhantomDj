import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Drawer {
    id: midiDrawer
    edge: Qt.RightEdge
    width: Math.min(460, parent ? parent.width : 460)
    height: parent ? parent.height : 720
    modal: false
    interactive: false

    property var statusData: studio.midiStatus()
    property var mappingsData: studio.midiMappings()
    property var monitorData: studio.midiMonitorLog()

    readonly property var learnPresets: [
        { label: "Crossfader", target: "mixer.crossfader", type: "fader" },
        { label: "Master Volume", target: "mixer.master", type: "knob" },
        { label: "Deck A Play", target: "deckA.play", type: "button" },
        { label: "Deck A Cue", target: "deckA.cue", type: "button" },
        { label: "Deck A Sync", target: "deckA.sync", type: "button" },
        { label: "Deck A Jog Wheel", target: "deckA.jog", type: "jog" },
        { label: "Deck A Volume", target: "deckA.volume", type: "fader" },
        { label: "Deck A Filter", target: "deckA.filter", type: "knob" },
        { label: "Deck A Tempo", target: "deckA.tempo", type: "fader" },
        { label: "Deck A Pad 1", target: "deckA.pad1", type: "pad" },
        { label: "Deck B Play", target: "deckB.play", type: "button" },
        { label: "Deck B Cue", target: "deckB.cue", type: "button" },
        { label: "Deck B Sync", target: "deckB.sync", type: "button" },
        { label: "Deck B Jog Wheel", target: "deckB.jog", type: "jog" },
        { label: "Deck B Volume", target: "deckB.volume", type: "fader" },
        { label: "Deck B Filter", target: "deckB.filter", type: "knob" },
        { label: "Deck B Tempo", target: "deckB.tempo", type: "fader" },
        { label: "Deck B Pad 1", target: "deckB.pad1", type: "pad" },
        { label: "Talkover Toggle", target: "talkover.toggle", type: "button" },
        { label: "Emergency Mic Mute", target: "mic.emergencyMute", type: "button" }
    ]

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
        function onMidiUpdated() { midiDrawer.reload() }
    }

    background: Rectangle {
        color: "#0D101B"
        border.color: "#2A304A"
        border.width: 1
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 12
        spacing: 10

        RowLayout {
            Layout.fillWidth: true
            Label {
                text: "MIDI CONTROLLER & LEARN"
                color: "#F1F3F7"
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
            color: "#9B6DFF"
            font.pixelSize: 12
            elide: Text.ElideRight
        }

        // Device selection
        GridLayout {
            Layout.fillWidth: true
            columns: 2
            columnSpacing: 8
            rowSpacing: 6

            Label { text: "MIDI In"; color: "#B8C0D6"; font.pixelSize: 12 }
            ComboBox {
                id: inBox
                Layout.fillWidth: true
                model: midiDrawer.statusData.inputs || []
                textRole: "name"
                enabled: count > 0
                onActivated: {
                    if (currentIndex >= 0 && model[currentIndex]) {
                        studio.connectMidiInput(model[currentIndex].id)
                    }
                }
            }

            Label { text: "MIDI Out (LED)"; color: "#B8C0D6"; font.pixelSize: 12 }
            ComboBox {
                id: outBox
                Layout.fillWidth: true
                model: midiDrawer.statusData.outputs || []
                textRole: "name"
                enabled: count > 0
                onActivated: {
                    if (currentIndex >= 0 && model[currentIndex]) {
                        studio.connectMidiOutput(model[currentIndex].id)
                    }
                }
            }
        }

        Label {
            visible: !(midiDrawer.statusData.inputs && midiDrawer.statusData.inputs.length > 0)
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            text: "No USB MIDI controllers detected. Connect a standard class-compliant controller and tap Refresh."
            color: "#8D96B2"
            font.pixelSize: 11
        }

        // MIDI Learn controls
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: learnCol.implicitHeight + 16
            radius: 8
            color: midiDrawer.statusData.learning ? "#231942" : "#141828"
            border.color: midiDrawer.statusData.learning ? "#9B6DFF" : "#252B42"

            ColumnLayout {
                id: learnCol
                anchors.fill: parent
                anchors.margins: 8
                spacing: 6

                Label {
                    text: midiDrawer.statusData.learning
                          ? ("Move a fader, knob, jog, or button for: " + midiDrawer.statusData.learnTarget)
                          : "MIDI Learn"
                    color: midiDrawer.statusData.learning ? "#D5C2FF" : "#F1F3F7"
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
                        onClicked: {
                            if (midiDrawer.statusData.learning) {
                                studio.cancelMidiLearn()
                            } else {
                                var p = midiDrawer.learnPresets[targetBox.currentIndex]
                                studio.startMidiLearn(p.target, p.type)
                            }
                        }
                    }
                }
            }
        }

        // Active mappings list
        RowLayout {
            Layout.fillWidth: true
            Label {
                text: "Mappings (" + (midiDrawer.mappingsData ? midiDrawer.mappingsData.length : 0) + ")"
                color: "#F1F3F7"
                font.bold: true
                font.pixelSize: 12
                Layout.fillWidth: true
            }
            Button {
                text: "Clear"
                enabled: midiDrawer.mappingsData && midiDrawer.mappingsData.length > 0
                onClicked: studio.clearMidiMappings()
            }
        }

        ListView {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 120
            clip: true
            spacing: 4
            model: midiDrawer.mappingsData
            delegate: Rectangle {
                width: ListView.view.width
                height: 34
                radius: 6
                color: "#141828"
                border.color: "#232940"
                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 8
                    anchors.rightMargin: 6
                    spacing: 8
                    Label {
                        text: modelData.target
                        color: "#F1F3F7"
                        font.pixelSize: 12
                        Layout.fillWidth: true
                        elide: Text.ElideRight
                    }
                    Label {
                        text: modelData.midiKey + " (" + modelData.type + ")"
                        color: "#9B6DFF"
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
                color: "#B8C0D6"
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
                width: ListView.view.width
                text: (modelData.outgoing ? "OUT " : "IN  ") + modelData.key + " val=" + modelData.data2 + " [" + modelData.device + "]"
                color: modelData.outgoing ? "#32E2A0" : "#9099B0"
                font.family: "monospace"
                font.pixelSize: 11
                elide: Text.ElideRight
            }
        }
    }
}
