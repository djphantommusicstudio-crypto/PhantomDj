import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Item {
    id: root
    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 18
        spacing: 14

        RowLayout {
            Layout.fillWidth: true
            Label { text: "PHANTOM STAGE VIEW — LIVE TOUCH CONTROLS"; color: "#9B6DFF"; font.bold: true; font.pixelSize: 18; Layout.fillWidth: true }
            Button {
                text: studio.controlsLocked ? "UNLOCK CONTROLS" : "LOCK NONESSENTIAL"
                highlighted: studio.controlsLocked
                onClicked: studio.controlsLocked = !studio.controlsLocked
            }
        }

        GridLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            columns: 2
            columnSpacing: 14
            rowSpacing: 14

            Button {
                Layout.fillWidth: true; Layout.fillHeight: true
                text: "DECK A PLAY / PAUSE"
                font.pixelSize: 20; font.bold: true
                onClicked: studio.action(0, 1)
            }
            Button {
                Layout.fillWidth: true; Layout.fillHeight: true
                text: "DECK B PLAY / PAUSE"
                font.pixelSize: 20; font.bold: true
                onClicked: studio.action(1, 1)
            }
            Button {
                Layout.fillWidth: true; Layout.fillHeight: true
                text: studio.emergencyMicMute ? "MIC MUTED (TAP TO UNMUTE)" : "EMERGENCY MIC MUTE"
                highlighted: studio.emergencyMicMute
                font.pixelSize: 20; font.bold: true
                onClicked: studio.emergencyMicMute = !studio.emergencyMicMute
            }
            Button {
                Layout.fillWidth: true; Layout.fillHeight: true
                text: studio.safeMode ? "SAFE MODE ACTIVE" : "ACTIVATE SAFE MODE"
                highlighted: studio.safeMode
                font.pixelSize: 20; font.bold: true
                onClicked: studio.safeMode = !studio.safeMode
            }
        }
    }
}
