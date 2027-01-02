import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ScrollView {
    id: root
    objectName: "phantomConcertMode"
    contentWidth: availableWidth
    property var theme: null
    function tok(name, fallback) { return (root.theme && root.theme[name] !== undefined) ? root.theme[name] : fallback }
    property int activeMic: 0
    property bool liveInput: false
    Dialog {
        id: confirmInput
        objectName: "phantomConcertMicConfirmDialog"
        modal: true
        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(360, Math.max(240, parent ? parent.width - 28 : 320))
        title: "Connect live microphone?"
        standardButtons: Dialog.Yes | Dialog.Cancel
        background: Rectangle { radius: 10; color: root.tok("surface", "#12141E"); border.color: root.tok("warning", "#F59E0B") }
        contentItem: ColumnLayout {
            Label { Layout.fillWidth: true; wrapMode: Text.Wrap; color: root.tok("textPrimary", "#F1F3F7"); text: "All active output pairs may carry this microphone. Lower speaker levels and point the microphone away from speakers first." }
        }
        onAccepted: root.liveInput = studio.enableMicrophone(true, input.currentIndex,true)
    }
    PluginEditor { id: editor; theme: root.theme }
    property var meters: ({})
    property string sceneFeedback: ""
    property var presetList: []
    property var builtInPluginList: []
    readonly property bool appForeground: Qt.application.state !== Qt.ApplicationSuspended && Qt.application.state !== Qt.ApplicationHidden
    Timer {
        id: hwRefreshThrottle
        interval: 400
        repeat: false
        onTriggered: if (root.visible && root.appForeground) root.refreshHardware()
    }
    function refreshView() {
        root.liveInput = studio.micConnected()
        root.rackModel = studio.micRackSlots(root.activeMic)
        root.sceneList = studio.concertScenes()
        if (!root.presetList || root.presetList.length === 0) root.presetList = studio.micPresets()
        if (!root.builtInPluginList || root.builtInPluginList.length === 0) root.builtInPluginList = studio.builtInPlugins()
        const m = studio.micMeters()
        if (m.input !== undefined) root.meters = m
        root.refreshHardware()
    }
    Component.onCompleted: Qt.callLater(function() { if (root && root.visible && root.appForeground) root.refreshView() })
    onVisibleChanged: {
        if (visible && appForeground) refreshView()
        else if (!visible) {
            hwRefreshThrottle.stop()
            if (confirmInput && confirmInput.visible) confirmInput.close()
            if (editor && editor.visible) editor.close()
        }
    }
    onAppForegroundChanged: {
        if (appForeground && visible) refreshView()
        else hwRefreshThrottle.stop()
    }
    onLiveInputChanged: {
        if (visible && appForeground) {
            const m = studio.micMeters()
            if (m.input !== undefined) root.meters = m
        }
    }
    Timer {
        interval: 80; running: root.visible && root.appForeground && root.liveInput; repeat: true
        onTriggered: {
            let m = studio.micMeters()
            if (m.input !== undefined) root.meters = m
        }
    }
    property var rackModel: []
    property var sceneList: []
    property var hwCaps: ({outputDevice:"", outputChannels:0, inputDevice:"", hasBoothBus:false, hasStageBus:false})
    function refreshHardware() {
        root.hwCaps = studio.hardwareCapsMap()
        if (!root.liveInput && input) {
            const names = studio.inputDevices()
            // Deck gestures and re-entry must not rebuild an unchanged model.
            if (!input.model || names.join("\u001f") !== input.model.join("\u001f"))
                input.model = names
        }
    }

    Connections {
        target: studio
        function onConcertUpdated() { if (root.visible && root.appForeground) { root.liveInput=studio.micConnected(); root.rackModel = studio.micRackSlots(root.activeMic); root.sceneList = studio.concertScenes() } }
        function onChanged() { if (root.visible && root.appForeground && !hwRefreshThrottle.running) hwRefreshThrottle.start() }
    }

    GridLayout {
        width: root.availableWidth - 20
        x: 10; y: 10
        columns: root.width < 860 ? 1 : 3
        columnSpacing: 10
        rowSpacing: 10

        // Column 1: Dedicated Native Microphone Mixer & Talkover
        Rectangle {
            Layout.fillWidth: true
            color: root.tok("surface", "#12141E"); radius: 10; border.color: root.tok("border", "#272C40")
            implicitHeight: micCol.implicitHeight + 24

            ColumnLayout {
                id: micCol
                anchors.fill: parent; anchors.margins: 12; spacing: 8
                Label { text: "NATIVE MICROPHONE MIXER"; color: root.tok("accent", "#9B6DFF"); font.bold: true }
                RowLayout {
                    ComboBox { id: input; objectName: "phantomConcertInputSelector"; Layout.fillWidth: true; enabled: !root.liveInput; model: [] }
                    Button {
                        enabled: root.liveInput || input.count > 0
                        text: root.liveInput ? "Disconnect" : "Mic → Master"
                        onClicked: {
                            if (!root.liveInput) confirmInput.open()
                            else { studio.enableMicrophone(false,0); root.liveInput=false }
                        }
                    }
                }
                RowLayout {
                    Label { text: root.meters.clipped ? "CLIP" : "IN"; color: root.meters.clipped ? root.tok("danger", "#EF4444") : root.tok("textMuted", "#8793A8") }
                    ProgressBar { Layout.fillWidth: true; value: root.meters.input || 0 }
                    Label { text: "OUT"; color: root.tok("textMuted", "#8793A8") }
                    ProgressBar { Layout.fillWidth: true; value: root.meters.output || 0 }
                    Button { text: root.meters.muted ? "Unmute" : "Mute"; onClicked: studio.setMicMute(0,!root.meters.muted) }
                }
                Label {
                    visible: root.liveInput
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    color: root.meters.clipped || root.meters.feedbackHz ? root.tok("danger", "#EF4444") : root.tok("textSecondary", "#B5BDD0")
                    text: root.meters.clipped ? "Clipping · lower the interface gain" :
                          root.meters.feedbackHz ? "Feedback risk near " + Math.round(root.meters.feedbackHz) + " Hz · reduce monitor level" :
                          (root.meters.voice ? "Possible voice · " + Math.round(root.meters.pitch) + " Hz" :
                           root.meters.sibilance ? "High-frequency activity · check de-esser" : "No clear pitch") +
                          "\nEstimated noise " + Math.round(root.meters.noise || -60) + " dBFS · try gate " + Math.round(root.meters.gate || -52) + " dB"
                }
                ComboBox {
                    id: presetBox
                    enabled: !root.liveInput
                    Layout.fillWidth: true
                    model: root.presetList
                    onActivated: {
                        if (editor.visible) editor.close()
                        if (currentText) studio.applyMicPreset(root.activeMic, currentText)
                    }
                }
                RowLayout {
                    Label { text: "Gain"; color: root.tok("textMuted", "#8793A8") }
                    Slider { Layout.fillWidth: true; from: 0; to: 0.9; value: 0.5; onMoved: studio.setMicGain(root.activeMic, value) }
                }
                RowLayout {
                    Label { text: "HPF"; color: root.tok("textMuted", "#8793A8") }
                    Slider { id: hpfS; Layout.fillWidth: true; from: 20; to: 240; value: 85; onMoved: studio.setMicEq(root.activeMic, value, lowS.value, midS.value, hiS.value) }
                }
                RowLayout {
                    Label { text: "EQ Lo/Mid/Hi"; color: root.tok("textMuted", "#8793A8") }
                    Slider { id: lowS; Layout.fillWidth: true; from: -12; to: 12; value: 0; onMoved: studio.setMicEq(root.activeMic, hpfS.value, value, midS.value, hiS.value) }
                    Slider { id: midS; Layout.fillWidth: true; from: -12; to: 12; value: 1.5; onMoved: studio.setMicEq(root.activeMic, hpfS.value, lowS.value, value, hiS.value) }
                    Slider { id: hiS; Layout.fillWidth: true; from: -12; to: 12; value: 1.5; onMoved: studio.setMicEq(root.activeMic, hpfS.value, lowS.value, midS.value, value) }
                }
                Label { text: "INTELLIGENT TALKOVER"; color: root.tok("accent", "#9B6DFF"); font.bold: true }
                RowLayout {
                    CheckBox { id: talkEn; text: "Enable"; onClicked: studio.setTalkover(checked, -28, talkDepth.value, 15, 450, talkMid.checked, false) }
                    CheckBox { id: talkMid; text: "Mid-Duck"; onClicked: studio.setTalkover(talkEn.checked, -28, talkDepth.value, 15, 450, checked, false) }
                }
                RowLayout {
                    Label { text: "Depth"; color: root.tok("textMuted", "#8793A8") }
                    Slider { id: talkDepth; Layout.fillWidth: true; from: -24; to: -2; value: -12; onMoved: studio.setTalkover(talkEn.checked, -28, value, 15, 450, talkMid.checked, false) }
                }
            }
        }

        // Column 2: Reorderable Native 26-Plugin DSP Rack
        Rectangle {
            Layout.fillWidth: true
            color: root.tok("surface", "#12141E"); radius: 10; border.color: root.tok("border", "#272C40")
            implicitHeight: rackCol.implicitHeight + 24

            ColumnLayout {
                id: rackCol
                anchors.fill: parent; anchors.margins: 12; spacing: 8
                Label { text: "NATIVE DSP PLUGIN RACK (" + root.rackModel.length + ")"; color: root.tok("accent", "#9B6DFF"); font.bold: true }
                RowLayout {
                    ComboBox {
                        id: pluginPicker
                        Layout.fillWidth: true
                        model: root.builtInPluginList
                        textRole: "name"
                        valueRole: "id"
                    }
                    Button {
                        text: "+ Add"
                        onClicked: if (pluginPicker.currentValue) studio.micAddPlugin(root.activeMic, pluginPicker.currentValue)
                    }
                }
                Repeater {
                    model: root.rackModel
                    RowLayout {
                        required property int index
                        required property var modelData
                        Layout.fillWidth: true
                        Button {
                            Layout.fillWidth: true
                            Layout.minimumWidth: 72
                            text: modelData.name + " · " + modelData.latency + " smp"
                            onClicked: editor.show(root.activeMic,index,modelData.name)
                        }
                        Button { text: "▲"; enabled: !root.liveInput && index > 0; onClicked: { if (editor.visible) editor.close(); studio.micMovePlugin(root.activeMic, index, index - 1) } }
                        Button { text: "▼"; enabled: !root.liveInput && index + 1 < root.rackModel.length; onClicked: { if (editor.visible) editor.close(); studio.micMovePlugin(root.activeMic, index, index + 1) } }
                        Button { text: modelData.bypass ? "Off" : "On"; highlighted: !modelData.bypass; onClicked: studio.micSetPluginBypass(root.activeMic, index, !modelData.bypass) }
                        Button { enabled: !root.liveInput; text: "✕"; onClicked: { if (editor.visible) editor.close(); studio.micRemovePlugin(root.activeMic, index) } }
                    }
                }
            }
        }

        // Column 3: Hardware Outputs (Honest) & Emergency Controls
        Rectangle {
            Layout.fillWidth: true
            color: root.tok("surface", "#12141E"); radius: 10; border.color: root.tok("border", "#272C40")
            implicitHeight: busCol.implicitHeight + 24

            ColumnLayout {
                id: busCol
                anchors.fill: parent; anchors.margins: 12; spacing: 8
                Label { text: "LIVE SAFETY & HARDWARE BUSES"; color: root.tok("accent", "#9B6DFF"); font.bold: true }
                Label {
                    Layout.fillWidth: true; wrapMode: Text.Wrap; color: root.tok("textSecondary", "#B5BDD0")
                    text: "Output: " + root.hwCaps.outputDevice + " (" + root.hwCaps.outputChannels + " ch)\nInput: " + root.hwCaps.inputDevice
                }
                Label {
                    visible: !root.hwCaps.hasBoothBus && !root.hwCaps.hasStageBus
                    text: "Stereo output only. Independent monitor and booth sends unavailable. Configure multi-channel outputs in Diagnostics."
                    color: root.tok("textMuted", "#8793A8"); wrapMode: Text.Wrap; Layout.fillWidth: true
                }
                RowLayout {
                    visible: !!root.hwCaps.hasBoothBus || !!root.hwCaps.hasStageBus
                    Layout.fillWidth: true
                    spacing: 6
                    Rectangle {
                        objectName: "phantomBoothBusBadge"
                        visible: !!root.hwCaps.hasBoothBus
                        radius: 6; implicitHeight: 26; implicitWidth: boothLbl.implicitWidth + 16
                        color: Qt.darker(root.tok("ok", "#22C55E"), 2.8); border.color: root.tok("ok", "#22C55E")
                        Label { id: boothLbl; anchors.centerIn: parent; text: "Booth Bus Routed"; color: root.tok("textPrimary", "#F1F3F7"); font.pixelSize: 11; font.bold: true }
                    }
                    Rectangle {
                        objectName: "phantomStageBusBadge"
                        visible: !!root.hwCaps.hasStageBus
                        radius: 6; implicitHeight: 26; implicitWidth: stageLbl.implicitWidth + 16
                        color: Qt.darker(root.tok("ok", "#22C55E"), 2.8); border.color: root.tok("ok", "#22C55E")
                        Label { id: stageLbl; anchors.centerIn: parent; text: "Stage Monitor Routed"; color: root.tok("textPrimary", "#F1F3F7"); font.pixelSize: 11; font.bold: true }
                    }
                }
                Button { text: "STOP ALL SAMPLES"; Layout.fillWidth: true; onClicked: studio.stopAllSamples() }
                Button { text: studio.emergencyMicMute ? "RELEASE MIC MUTE" : "EMERGENCY MIC MUTE"; Layout.fillWidth: true; highlighted: studio.emergencyMicMute; onClicked: studio.emergencyMicMute = !studio.emergencyMicMute }
                Button { text: studio.safeMode ? "DISABLE SAFE MODE" : "ENABLE SAFE MODE"; Layout.fillWidth: true; highlighted: studio.safeMode; onClicked: studio.safeMode = !studio.safeMode }

                Label { text: "LIVE SOUNDBOARD"; color: root.tok("accent", "#9B6DFF"); font.bold: true }
                RowLayout {
                    Label { text: "Vol"; color: root.tok("textMuted", "#8793A8") }
                    Slider { Layout.fillWidth: true; from: 0; to: 1; value: studio.soundboardVolume(); onMoved: studio.setSoundboardVolume(value) }
                }
                GridLayout {
                    Layout.fillWidth: true
                    columns: root.width < 480 ? 2 : 4
                    columnSpacing: 4; rowSpacing: 4
                    Repeater {
                        model: ["Air Horn", "Sub Drop", "Siren", "Riser", "Scratch", "Clap", "Kick", "Hi-Hat"]
                        Button {
                            required property int index
                            required property string modelData
                            Layout.fillWidth: true
                            text: modelData
                            onClicked: studio.triggerSampler(index)
                        }
                    }
                }

                Label { text: "CONCERT SCENES"; color: root.tok("accent", "#9B6DFF"); font.bold: true }
                RowLayout {
                    TextField { id: sceneName; Layout.fillWidth: true; placeholderText: "Scene name" }
                    Button {
                        text: "Save"
                        onClicked: {
                            const nm = sceneName.text.trim()
                            if (nm.length > 0 && studio.saveConcertScene(nm)) {
                                root.sceneFeedback = "Saved scene \"" + nm + "\""
                                sceneName.text = ""
                            } else {
                                root.sceneFeedback = "Enter a scene name to save."
                            }
                        }
                    }
                }
                RowLayout {
                    visible: root.sceneList.length > 0
                    ComboBox { id: sceneBox; Layout.fillWidth: true; model: root.sceneList }
                    Button {
                        text: "Recall"
                        onClicked: if (sceneBox.currentText) {
                            root.sceneFeedback = studio.recallConcertScene(sceneBox.currentText)
                                ? ("Recalled \"" + sceneBox.currentText + "\"")
                                : "Could not recall scene."
                        }
                    }
                    Button {
                        text: "✕"
                        onClicked: if (sceneBox.currentText) {
                            const delName = sceneBox.currentText
                            root.sceneFeedback = studio.deleteConcertScene(delName)
                                ? ("Deleted \"" + delName + "\"")
                                : "Could not delete scene."
                        }
                    }
                }
                Label {
                    visible: root.sceneFeedback.length > 0
                    text: root.sceneFeedback
                    color: root.tok("textSecondary", "#B5BDD0")
                    font.pixelSize: 11
                    wrapMode: Text.Wrap
                    Layout.fillWidth: true
                }
            }
        }
    }
}
