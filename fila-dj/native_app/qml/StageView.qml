import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Item {
    id: root
    property var theme: null
    function tok(name, fallback) { return (root.theme && root.theme[name] !== undefined) ? root.theme[name] : fallback }
    ColumnLayout {
        anchors.fill: parent
        anchors.margins: root.width < 520 ? 10 : 18
        spacing: root.width < 520 ? 10 : 14

        RowLayout {
            Layout.fillWidth: true
            Label {
                text: "PHANTOM STAGE VIEW — LIVE TOUCH CONTROLS"
                color: root.tok("accent", "#9B6DFF"); font.bold: true
                font.pixelSize: root.width < 520 ? 14 : 18
                elide: Text.ElideRight
                Layout.fillWidth: true
            }
            Button {
                text: studio.controlsLocked ? "UNLOCK CONTROLS" : "LOCK NONESSENTIAL"
                highlighted: studio.controlsLocked
                onClicked: studio.controlsLocked = !studio.controlsLocked
            }
        }

        GridLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            columns: root.width < 460 ? 1 : 2
            columnSpacing: root.width < 520 ? 10 : 14
            rowSpacing: root.width < 520 ? 10 : 14

            Button {
                Layout.fillWidth: true; Layout.fillHeight: true
                text: "DECK A PLAY / PAUSE"
                font.pixelSize: Math.max(14, Math.min(20, root.width * 0.032)); font.bold: true
                onClicked: studio.action(0, 1)
            }
            Button {
                Layout.fillWidth: true; Layout.fillHeight: true
                text: "DECK B PLAY / PAUSE"
                font.pixelSize: Math.max(14, Math.min(20, root.width * 0.032)); font.bold: true
                onClicked: studio.action(1, 1)
            }
            Button {
                Layout.fillWidth: true; Layout.fillHeight: true
                text: studio.emergencyMicMute ? "MIC MUTED (TAP TO UNMUTE)" : "EMERGENCY MIC MUTE"
                highlighted: studio.emergencyMicMute
                font.pixelSize: Math.max(14, Math.min(20, root.width * 0.032)); font.bold: true
                onClicked: studio.emergencyMicMute = !studio.emergencyMicMute
            }
            Button {
                Layout.fillWidth: true; Layout.fillHeight: true
                text: studio.safeMode ? "SAFE MODE ACTIVE" : "ACTIVATE SAFE MODE"
                highlighted: studio.safeMode
                font.pixelSize: Math.max(14, Math.min(20, root.width * 0.032)); font.bold: true
                onClicked: studio.safeMode = !studio.safeMode
            }
        }
    }
}
