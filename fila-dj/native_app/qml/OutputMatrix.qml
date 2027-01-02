import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
ColumnLayout {
    id: root
    objectName: "phantomOutputMatrix"
    property var theme: null
    function tok(name, fallback) { return (root.theme && root.theme[name] !== undefined) ? root.theme[name] : fallback }
    readonly property bool appForeground: Qt.application.state !== Qt.ApplicationSuspended && Qt.application.state !== Qt.ApplicationHidden
    property bool active: visible && appForeground
    property var hardware: ({outputChannels:0, outputActive:false, outputDevice:"", outputSampleRate:0, outputError:"", outputIndex:0, routeBuses:[0,0,0,0], routeLevels:[0,0,0,0]})
    property var channelChoices: []
    property int channelProbeCount: 0
    property int probedDeviceIndex: -1
    property string probedDevicesKey: ""
    property int activePairs: Math.ceil((hardware.outputChannels || 0)/2)
    property var busNames: ["Off","Master","Headphones","Booth","Stage"]
    property int pendingPair: -1
    property int pendingBus: 0
    property real pendingLevel: 0
    property var routes: hardware.routeBuses || [0,0,0,0]
    property var levels: hardware.routeLevels || [0,0,0,0]
    Timer {
        id: hwRefreshThrottle
        interval: 400
        repeat: false
        onTriggered: if (root.active) root.refreshDevices()
    }
    function commit(pair,bus,level,confirmed) {
        if (!studio.mapOutput(pair,bus,level,confirmed)) return
        root.hardware = studio.hardwareCapsMap()
    }
    function request(pair,bus,level) {
        if (studio.micConnected() && bus && level > 0 && (bus !== routes[pair] || level > levels[pair])) {
            pendingPair = pair
            pendingBus = bus
            pendingLevel = level
            confirm.open()
        } else commit(pair,bus,level,true)
    }
    Dialog {
        id: confirm
        objectName: "phantomOutputMicConfirmDialog"
        modal: true
        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(360, Math.max(240, parent ? parent.width - 28 : 320))
        title: "Live microphone route"
        standardButtons: Dialog.Yes | Dialog.Cancel
        background: Rectangle { radius: 10; color: root.tok("surface", "#12141E"); border.color: root.tok("warning", "#F59E0B") }
        contentItem: ColumnLayout {
            Label { Layout.fillWidth: true; text: "This output may carry microphone audio. Reduce speaker gain first. Continue?"; wrapMode: Text.Wrap; color: root.tok("textPrimary", "#F1F3F7") }
        }
        onAccepted: root.commit(root.pendingPair,root.pendingBus,root.pendingLevel,true)
        onRejected: { root.hardware=studio.hardwareCapsMap() }
    }
    function probeChannels(deviceIdx) {
        root.channelProbeCount++
        root.channelChoices = deviceIdx >= 0 ? studio.channelOptions(deviceIdx) : []
    }
    function refreshDevices() {
        root.hardware = studio.hardwareCapsMap()
        if (output) {
            const names = studio.devices()
            const namesKey = names.join("\u001f")
            const listChanged = !output.model || namesKey !== output.model.join("\u001f")
            if (listChanged) {
                output.model = names
                if (names.length > 0) output.currentIndex = Math.max(0, Math.min(names.length - 1, root.hardware.outputIndex || 0))
            }
            if (listChanged || namesKey !== root.probedDevicesKey || output.currentIndex !== root.probedDeviceIndex) {
                root.probedDevicesKey = namesKey
                root.probedDeviceIndex = output.currentIndex
                probeChannels(output.currentIndex)
            }
        }
    }
    function suspend() {
        hwRefreshThrottle.stop()
        if (confirm && confirm.visible) confirm.close()
    }
    Connections {
        target: studio
        function onChanged() {
            if (!root.active) return
            if (!hwRefreshThrottle.running) hwRefreshThrottle.start()
        }
    }
    Label { text: "Output routing"; color: root.tok("accent", "#9B6DFF"); font.bold: true }
    ComboBox {
        id: output
        objectName: "phantomOutputSelector"
        Layout.fillWidth: true
        model: studio.devices()
        Component.onCompleted: currentIndex = count > 0 ? Math.max(0, Math.min(count - 1, root.hardware.outputIndex || 0)) : -1
        onActivated: if (root.active && currentIndex >= 0) { root.probedDeviceIndex = currentIndex; root.probeChannels(currentIndex) }
    }
    RowLayout {
        ComboBox { id: channels; model: root.channelChoices; Layout.fillWidth: true; displayText: count ? currentText + " ch" : "Unavailable" }
        ComboBox { id: block; model: [128,256,512,1024,2048]; currentIndex: 1; displayText: currentText + " frames" }
        Button {
            text: "Apply"
            enabled: channels.count > 0 && !studio.micConnected()
            onClicked: {
                studio.configureOutputs(output.currentIndex,Number(block.currentText),Number(channels.currentText))
            }
        }
    }
    Label {
        Layout.fillWidth: true; wrapMode: Text.Wrap; color: root.tok("textMuted", "#8793A8")
        text: root.hardware.outputActive ? "Active output · " + root.hardware.outputDevice + " · " + root.hardware.outputChannels + " ch · " + root.hardware.outputSampleRate + " Hz" :
            (root.hardware.outputError || "No active output. Select a compatible device and Apply.")
    }
    Repeater {
        model: Math.min(4, Math.max(0, root.activePairs))
        RowLayout {
            id: mapping
            required property int index
            Layout.fillWidth: true
            readonly property int routeVal: Number((root.routes && root.routes[mapping.index]) || 0)
            readonly property real levelVal: Number((root.levels && root.levels[mapping.index]) || 0)
            Label { text: root.hardware.outputChannels === 1 ? "1 (mono)" : (2*mapping.index+1)+" / "+(2*mapping.index+2); color: root.tok("textPrimary", "#F1F3F7") }
            ComboBox {
                Layout.fillWidth: true
                model: root.busNames.slice(0,root.activePairs+1)
                currentIndex: Math.max(0, Math.min(count - 1, mapping.routeVal))
                onActivated: root.request(mapping.index,currentIndex,mapping.levelVal)
            }
            Slider {
                id: routeSlider
                Layout.fillWidth: true
                enabled: mapping.routeVal !== 0
                readonly property real engineVal: mapping.levelVal
                Component.onCompleted: value = engineVal
                onEngineValChanged: if (!pressed) value = engineVal
                onPressedChanged: if (!pressed) root.request(mapping.index,mapping.routeVal,value)
                onMoved: if (!pressed) root.request(mapping.index,mapping.routeVal,value)
            }
            Label { text: Math.round(100*mapping.levelVal)+"%"; color: root.tok("textSecondary", "#B5BDD0") }
        }
    }
}
