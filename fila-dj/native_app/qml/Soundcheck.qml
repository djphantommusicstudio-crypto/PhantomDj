import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ScrollView {
    id: root
    contentWidth: availableWidth
    property var theme: null
    function tok(name, fallback) { return (root.theme && root.theme[name] !== undefined) ? root.theme[name] : fallback }
    property var scStatus: studio.soundcheckStatus()
    property var hwCaps: studio.hardwareCapsMap()

    onVisibleChanged: if (visible) { root.scStatus = studio.soundcheckStatus(); root.hwCaps = studio.hardwareCapsMap() }
    Connections {
        target: studio
        function onConcertUpdated() { if (root.visible) root.scStatus = studio.soundcheckStatus() }
    }

    ColumnLayout {
        width: root.availableWidth - 24
        x: 12; y: 12; spacing: 12

        Label { text: "PHANTOM PRE-EVENT SOUNDCHECK"; color: root.tok("accent", "#9B6DFF"); font.bold: true; font.pixelSize: 18; Layout.fillWidth: true; wrapMode: Text.Wrap }
        Label {
            text: "Safety Notice: All test tones require explicit activation and are capped <= -12 dBFS (default -24 dBFS). Never auto-played."
            color: root.tok("warning", "#F59E0B"); wrapMode: Text.Wrap; Layout.fillWidth: true
        }

        Flow {
            Layout.fillWidth: true
            spacing: 8
            Button { text: "Test Left (-24 dB)"; onClicked: studio.soundcheckActivateTone(1, 1000, -24) }
            Button { text: "Test Right (-24 dB)"; onClicked: studio.soundcheckActivateTone(2, 1000, -24) }
            Button { text: "Test Headphones"; onClicked: studio.soundcheckActivateTone(4, 1000, -24) }
            Button { visible: root.hwCaps.hasBoothBus; text: "Test Booth"; onClicked: studio.soundcheckActivateTone(5, 1000, -24) }
            Button { visible: root.hwCaps.hasStageBus; text: "Test Stage"; onClicked: studio.soundcheckActivateTone(6, 1000, -24) }
            Button { text: "STOP TEST TONE"; highlighted: root.scStatus.testToneActive; onClicked: studio.soundcheckStopTone() }
        }

        Rectangle {
            Layout.fillWidth: true
            color: root.tok("surface", "#12141E"); radius: 10; border.color: root.tok("border", "#272C40")
            implicitHeight: scInfo.implicitHeight + 20
            Label {
                id: scInfo
                anchors.fill: parent; anchors.margins: 10
                color: root.tok("textPrimary", "#F1F3F7"); wrapMode: Text.Wrap
                text: "Test Tone: " + (root.scStatus.testToneActive ? ("ACTIVE @ " + root.scStatus.testToneDb + " dBFS") : "OFF") +
                      "\nBackground Noise Floor: " + Number(root.scStatus.backgroundNoiseFloorDb).toFixed(1) + " dBFS" +
                      "\nFeedback Risk: " + (root.scStatus.feedbackRiskWarning ? "ELEVATED" : "LOW") +
                      "\nMaster Headroom: " + Number(root.scStatus.masterHeadroomDb).toFixed(1) + " dB" +
                      "\nPlugin Rack Latency: " + Number(root.scStatus.totalPluginLatencyMs).toFixed(2) + " ms" +
                      "\nRecording Storage Available: " + Number(root.scStatus.availableStorageMb).toFixed(0) + " MB (" + (root.scStatus.storageAdequate ? "OK" : "LOW") + ")"
            }
        }

        RowLayout {
            TextField { id: venueField; Layout.fillWidth: true; placeholderText: "Venue profile name (e.g. Club Main Room)" }
            Button { text: "Save Venue Profile"; onClicked: studio.soundcheckSaveVenue(venueField.text) }
        }
    }
}
