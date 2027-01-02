import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Popup {
    id: root
    property var prefs
    property var theme: null
    function tok(name, fallback) { return (root.theme && root.theme[name] !== undefined) ? root.theme[name] : fallback }

    property var st: studio.linkState()
    property var pairing: studio.linkPairingInfo()
    property var lat: studio.linkLatencyMetrics()

    modal: true
    padding: 16
    width: Math.min(460, parent ? parent.width - 24 : 440)
    background: Rectangle {
        color: root.tok("surface", "#12141E")
        radius: 10
        border.color: root.tok("accent", "#9B6DFF")
    }

    Connections {
        target: studio
        function onLinkUpdated() {
            if (!root.visible) return
            root.st = studio.linkState()
            root.pairing = studio.linkPairingInfo()
            root.lat = studio.linkLatencyMetrics()
        }
    }

    onVisibleChanged: {
        if (visible) {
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
            Label {
                text: "PHANTOM LINK · Local Wi-Fi"
                color: root.tok("accent", "#9B6DFF")
                font.bold: true
                font.pixelSize: 16
            }
        }
        Label {
            text: "Status: " + (root.st.stateLabel || "Disconnected") +
                  "  ·  Mode: " + (root.st.modeLabel || "Standalone") +
                  (root.st.tcpPort > 0
                      ? ("\nHost: " + (root.st.localIp || "127.0.0.1") + "  ·  PIN: " + (root.pairing.pin || "------"))
                      : "\nOffline local networking · Zero cloud servers")
            color: root.tok("textPrimary", "#F1F3F7")
            wrapMode: Text.Wrap
            Layout.fillWidth: true
        }
        Label {
            visible: (root.st.lastError || "").length > 0
            text: root.st.lastError || ""
            color: root.tok("danger", "#EF4444")
            wrapMode: Text.Wrap
            Layout.fillWidth: true
            font.bold: true
        }
        Label {
            visible: root.st.role === "client" && root.st.state === 4
            text: "Latency: " + Number(root.lat.medianMs || 0).toFixed(1) + " ms median (" + (root.lat.quality || "Measuring") + ")"
            color: root.tok("accentSecondary", "#DFC08E")
        }
        RowLayout {
            spacing: 8
            Button {
                visible: !!root.st.canReconnect
                text: "Reconnect"
                highlighted: true
                onClicked: studio.linkReconnect()
            }
            Button {
                text: root.st.role === "host" ? "Stop Host" : "Host Session"
                highlighted: root.st.role === "host"
                onClicked: root.st.role === "host" ? studio.linkStopSession() : studio.linkStartHost(1, "", 0, false)
            }
            Button {
                visible: root.st.role !== "host"
                text: "Scan Wi-Fi"
                onClicked: studio.linkStartDiscovery()
            }
            Item { Layout.fillWidth: true }
            Button { text: "Close"; onClicked: root.close() }
        }
    }
}
