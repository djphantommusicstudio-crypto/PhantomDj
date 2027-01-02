import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ScrollView {
    id: root
    objectName: "phantomSoundcheck"
    contentWidth: availableWidth
    property var theme: null
    function tok(name, fallback) { return (root.theme && root.theme[name] !== undefined) ? root.theme[name] : fallback }
    readonly property bool appForeground: Qt.application.state !== Qt.ApplicationSuspended && Qt.application.state !== Qt.ApplicationHidden
    property var scStatus: ({testToneActive:false, testToneDb:-24, backgroundNoiseFloorDb:-96, feedbackRiskWarning:false, masterHeadroomDb:0, totalPluginLatencyMs:0, availableStorageMb:0, storageAdequate:true})
    property var hwCaps: ({hasHeadphoneBus:false, splitCueRouted:false, hasBoothBus:false, hasStageBus:false})
    property bool cueRouteAvailable: false
    property string venueFeedback: ""

    function refreshStatus() {
        root.scStatus = studio.soundcheckStatus()
        root.hwCaps = studio.hardwareCapsMap()
        root.cueRouteAvailable = !!(root.hwCaps && (root.hwCaps.hasHeadphoneBus || root.hwCaps.splitCueRouted))
    }
    Component.onCompleted: Qt.callLater(function() { if (root && root.visible && root.appForeground) root.refreshStatus() })
    onVisibleChanged: if (visible && appForeground) refreshStatus()
    onAppForegroundChanged: if (visible && appForeground) refreshStatus()
    Timer {
        interval: 250
        running: root.visible && root.appForeground
        repeat: true
        onTriggered: root.refreshStatus()
    }
    Connections {
        target: studio
        function onConcertUpdated() { if (root.visible && root.appForeground) root.refreshStatus() }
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
            Button {
                objectName: "phantomSoundcheckHeadphoneBtn"
                text: "Test Headphones"
                enabled: root.cueRouteAvailable
                ToolTip.visible: hovered && !enabled
                ToolTip.text: "Requires an independent headphone output pair or Split Cue."
                onClicked: studio.soundcheckActivateTone(4, 1000, -24)
            }
            Button { visible: !!root.hwCaps.hasBoothBus; text: "Test Booth"; onClicked: studio.soundcheckActivateTone(5, 1000, -24) }
            Button { visible: !!root.hwCaps.hasStageBus; text: "Test Stage"; onClicked: studio.soundcheckActivateTone(6, 1000, -24) }
            Button { text: "STOP TEST TONE"; highlighted: !!root.scStatus.testToneActive; onClicked: studio.soundcheckStopTone() }
        }
        Label {
            visible: !root.cueRouteAvailable
            text: "Headphone test unavailable without an active cue route. Enable routed Split Cue or configure a headphone pair in Diagnostics."
            color: root.tok("textMuted", "#8793A8"); font.pixelSize: 11; wrapMode: Text.Wrap; Layout.fillWidth: true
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
                      "\nBackground Noise Floor: " + Number(root.scStatus.backgroundNoiseFloorDb ?? -96).toFixed(1) + " dBFS" +
                      "\nFeedback Risk: " + (root.scStatus.feedbackRiskWarning ? "ELEVATED" : "LOW") +
                      "\nMaster Headroom: " + Number(root.scStatus.masterHeadroomDb || 0).toFixed(1) + " dB" +
                      "\nPlugin Rack Latency: " + Number(root.scStatus.totalPluginLatencyMs || 0).toFixed(2) + " ms" +
                      "\nRecording Storage Available: " + Number(root.scStatus.availableStorageMb || 0).toFixed(0) + " MB (" + (root.scStatus.storageAdequate ? "OK" : "LOW") + ")"
            }
        }

        RowLayout {
            Layout.fillWidth: true
            TextField { id: venueField; Layout.fillWidth: true; placeholderText: "Venue profile name (e.g. Club Main Room)" }
            Button {
                objectName: "phantomSaveVenueBtn"
                text: "Save venue snapshot"
                onClicked: {
                    const nm = venueField.text.trim()
                    if (studio.soundcheckSaveVenue(nm)) {
                        root.venueFeedback = "Saved venue profile \"" + (nm || "Default Venue") + "\" as a temporary local snapshot. It is not restored automatically."
                        venueField.text = ""
                    } else {
                        root.venueFeedback = "Could not save venue profile."
                    }
                }
            }
        }
        Label {
            objectName: "phantomVenueFeedback"
            visible: root.venueFeedback.length > 0
            text: root.venueFeedback
            color: root.tok("textSecondary", "#B5BDD0")
            font.pixelSize: 11
            wrapMode: Text.Wrap
            Layout.fillWidth: true
        }
    }
}
