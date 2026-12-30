import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Popup {
    id: root
    property var prefs
    property var st: studio.linkState()
    property var pairing: studio.linkPairingInfo()
    property var lat: studio.linkLatencyMetrics()

    modal: true
    padding: 16
    width: Math.min(460, parent ? parent.width - 24 : 440)
    background: Rectangle { color: "#111422"; radius: 10; border.color: "#9B6DFF" }

    Connections {
        target: studio
        function onLinkUpdated() {
            root.st = studio.linkState()
            root.pairing = studio.linkPairingInfo()
            root.lat = studio.linkLatencyMetrics()
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 10

        RowLayout {
            spacing: 8
            Image { source: "../assets/Phantom_Emblem.png"; Layout.preferredWidth: 22; Layout.preferredHeight: 22; fillMode: Image.PreserveAspectFit; smooth: true }
            Label { text: "PHANTOM LINK · Command the Sound."; color: "#9B6DFF"; font.bold: true; font.pixelSize: 16 }
        }
        Label {
            text: "State: " + (root.st.stateLabel || "Disconnected") +
                  "  ·  Mode: " + (root.st.modeLabel || "Standalone") +
                  "\nID: " + (root.st.fingerprint || "...") +
                  (root.st.tcpPort > 0 ? ("\nLocal Host: " + root.st.localIp + ":" + root.st.tcpPort + "  ·  PIN: " + (root.pairing.pin || "------")) : "\nOffline local networking · Zero cloud servers")
            color: "#ddd6fe"
            wrapMode: Text.Wrap
            Layout.fillWidth: true
        }
        Label {
            visible: root.st.role === "client"
            text: "Latency: " + Number(root.lat.medianMs || 0).toFixed(2) + " ms median (" + (root.lat.quality || "Measuring") + ")"
            color: "#c4b5fd"
        }
        RowLayout {
            spacing: 8
            Button {
                text: root.st.role === "host" ? "Stop Host" : "Host Session"
                highlighted: root.st.role === "host"
                onClicked: root.st.role === "host" ? studio.linkStopSession() : studio.linkStartHost(1, "", 0, false)
            }
            Button {
                text: "Find Devices"
                onClicked: studio.linkStartDiscovery()
            }
            Item { Layout.fillWidth: true }
            Button { text: "Close"; onClicked: root.close() }
        }
    }
}
