import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
ColumnLayout {
    id: root
    property var hardware: studio.hardwareCapsMap()
    property int activePairs: Math.floor(hardware.outputChannels/2)
    property var busNames: ["Off","Master","Headphones","Booth","Stage"]
    property int pendingPair: -1
    property int pendingBus: 0
    property real pendingLevel: 0
    property var routes: [1,0,0,0]
    property var levels: [1,0,0,0]
    function commit(pair,bus,level,confirmed) {
        if (!studio.mapOutput(pair,bus,level,confirmed)) return
        let next = routes.slice()
        let gains = levels.slice()
        next[pair] = bus
        gains[pair] = level
        routes = next
        levels = gains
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
        modal: true
        parent: Overlay.overlay
        anchors.centerIn: parent
        title: "Live microphone route"
        standardButtons: Dialog.Yes | Dialog.Cancel
        Label { text: "This output may carry microphone audio. Reduce speaker gain first. Continue?"; wrapMode: Text.Wrap; width: 245 }
        onAccepted: root.commit(root.pendingPair,root.pendingBus,root.pendingLevel,true)
        onRejected: { root.routes=root.routes.slice(); root.levels=root.levels.slice() }
    }
    Connections {
        target: studio
        function onChanged() {
            root.hardware = studio.hardwareCapsMap()
            let names = studio.devices()
            if (names.join("|") !== output.model.join("|")) output.model = names
        }
    }
    Label { text: "Output routing"; color: "#7dd3fc"; font.bold: true }
    ComboBox { id: output; Layout.fillWidth: true; model: studio.devices() }
    RowLayout {
        ComboBox { id: channels; model: studio.channelOptions(output.currentIndex); Layout.fillWidth: true; displayText: count ? currentText + " ch" : "Unavailable" }
        ComboBox { id: block; model: [128,256,512,1024,2048]; currentIndex: 1; displayText: currentText + " frames" }
        Button {
            text: "Apply"
            enabled: channels.count > 0 && !studio.micConnected()
            onClicked: {
                if (studio.configureOutputs(output.currentIndex,Number(block.currentText),Number(channels.currentText))) {
                    root.routes=[1,0,0,0]
                    root.levels=[1,0,0,0]
                }
            }
        }
    }
    Label {
        Layout.fillWidth: true; wrapMode: Text.Wrap; color: "#9ba8bc"
        text: root.activePairs ? "Active output · " + root.hardware.outputDevice + " · " + root.hardware.outputChannels + " channels" :
            "No active output. Connect a 48 kHz float device."
    }
    Repeater {
        model: root.activePairs
        RowLayout {
            id: mapping
            required property int index
            Layout.fillWidth: true
            Label { text: (2*mapping.index+1)+" / "+(2*mapping.index+2); color: "white" }
            ComboBox {
                Layout.fillWidth: true
                model: root.busNames.slice(0,root.activePairs+1)
                currentIndex: root.routes[mapping.index]
                onActivated: root.request(mapping.index,currentIndex,root.levels[mapping.index])
            }
            Slider {
                Layout.fillWidth: true
                enabled: root.routes[mapping.index] !== 0
                value: root.levels[mapping.index]
                onPressedChanged: if (!pressed) root.request(mapping.index,root.routes[mapping.index],value)
                onMoved: if (!pressed) root.request(mapping.index,root.routes[mapping.index],value)
            }
            Label { text: Math.round(100*root.levels[mapping.index])+"%"; color: "#99acc4" }
        }
    }
}
