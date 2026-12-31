import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ScrollView {
    id: root
    contentWidth: availableWidth
    property var theme: null
    function tok(name, fallback) { return (root.theme && root.theme[name] !== undefined) ? root.theme[name] : fallback }

    property var st: studio.linkState()
    property var pairing: studio.linkPairingInfo()
    property var discovered: studio.linkDiscoveredHosts()
    property var controllers: studio.linkConnectedControllers()
    property var trusted: studio.linkTrustedDevices()
    property var pending: studio.linkPendingApprovals()
    property var lat: studio.linkLatencyMetrics()
    property var remoteLib: studio.linkRemoteLibrary()
    property string transferStatus: ""

    readonly property bool appForeground: Qt.application.state !== Qt.ApplicationSuspended && Qt.application.state !== Qt.ApplicationHidden

    function remoteBpmText(t) {
        if (t && Number(t.bpm) > 0) return Number(t.bpm).toFixed(1) + " BPM"
        return t && t.bpm !== undefined ? "BPM unknown" : "Not analyzed"
    }

    function refreshAll() {
        root.st = studio.linkState()
        root.pairing = studio.linkPairingInfo()
        root.discovered = studio.linkDiscoveredHosts()
        root.controllers = studio.linkConnectedControllers()
        root.trusted = studio.linkTrustedDevices()
        root.pending = studio.linkPendingApprovals()
        root.lat = studio.linkLatencyMetrics()
        root.remoteLib = studio.linkRemoteLibrary()
        qrCanvas.safeRequestPaint()
    }

    onVisibleChanged: if (visible && appForeground) refreshAll()
    onAppForegroundChanged: if (visible && appForeground) refreshAll()

    Connections {
        target: studio
        function onLinkUpdated() { if (root.visible && root.appForeground) root.refreshAll() }
        function onLinkRemoteLibraryUpdated() { if (root.visible && root.appForeground) root.remoteLib = studio.linkRemoteLibrary() }
        function onLinkTransferDone(path, sha256, ok, error) {
            if (ok) root.transferStatus = "Verified transfer complete: " + String(path || "").split(/[\\/]/).pop() + " (SHA-256 " + String(sha256 || "").slice(0, 12) + "…)"
            else root.transferStatus = "Transfer failed: " + (error || "unknown error")
        }
    }

    Timer {
        interval: 1000
        running: root.visible && root.appForeground && (root.st.role === "host" || root.st.role === "client")
        repeat: true
        onTriggered: root.refreshAll()
    }

    ColumnLayout {
        width: root.availableWidth - 24
        x: 12
        y: 12
        spacing: 12

        // Header & Live Connection Telemetry
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: hdrCol.implicitHeight + 20
            color: root.tok("surface", "#12141E")
            radius: 10
            border.color: root.tok("accent", "#9B6DFF")

            ColumnLayout {
                id: hdrCol
                anchors.fill: parent
                anchors.margins: 10
                spacing: 6

                RowLayout {
                    Layout.fillWidth: true
                    Label {
                        text: "PHANTOM LINK"
                        color: root.tok("accent", "#9B6DFF")
                        font.bold: true
                        font.pixelSize: 18
                    }
                    Label {
                        text: "Command the Sound · Offline LAN / Hotspot / USB Tether"
                        color: root.tok("textMuted", "#8793A8")
                        Layout.fillWidth: true
                        elide: Text.ElideRight
                    }
                    Rectangle {
                        radius: 6
                        color: root.st.state === 4 ? Qt.darker(root.tok("ok", "#22C55E"), 2.8)
                             : (root.st.state === 5 || root.st.state === 2 ? Qt.darker(root.tok("accent", "#9B6DFF"), 2.6) : root.tok("surfaceRaised", "#191C2A"))
                        border.color: root.st.state === 4 ? root.tok("ok", "#22C55E") : root.tok("border", "#272C40")
                        implicitWidth: stLbl.implicitWidth + 16
                        implicitHeight: 26
                        Label {
                            id: stLbl
                            anchors.centerIn: parent
                            text: root.st.stateLabel || "Disconnected"
                            color: root.st.state === 4 ? root.tok("ok", "#22C55E") : root.tok("textPrimary", "#F1F3F7")
                            font.bold: true
                            font.pixelSize: 12
                        }
                    }
                }

                Label {
                    text: "Device ID: " + (root.st.fingerprint || "...") +
                          "  ·  Mode: " + (root.st.modeLabel || "Standalone") +
                          "  ·  LAN IP: " + (root.st.localIp || "127.0.0.1") +
                          (root.st.tcpPort > 0 ? ("  ·  TCP " + root.st.tcpPort + " / UDP " + root.st.udpPort) : "")
                    color: root.tok("textSecondary", "#B5BDD0")
                    wrapMode: Text.Wrap
                    Layout.fillWidth: true
                }

                Label {
                    visible: root.st.role === "client"
                    text: "Connection Quality: " + (root.lat.quality || "Measuring") +
                          "  ·  Live Latency: " + Number(root.lat.lastMs || 0).toFixed(2) + " ms" +
                          "  (Median " + Number(root.lat.medianMs || 0).toFixed(2) +
                          " / P95 " + Number(root.lat.p95Ms || 0).toFixed(2) +
                          " / P99 " + Number(root.lat.p99Ms || 0).toFixed(2) + " ms)" +
                          "  ·  Jitter: " + Number(root.lat.jitterMs || 0).toFixed(2) + " ms" +
                          "  ·  Loss: " + Number(root.lat.lossPercent || 0).toFixed(1) + "%"
                    color: root.tok("accentSecondary", "#DFC08E")
                    wrapMode: Text.Wrap
                    Layout.fillWidth: true
                }
            }
        }

        // Host Session Panel
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: hostCol.implicitHeight + 20
            color: root.tok("surface", "#12141E")
            radius: 10
            border.color: root.tok("border", "#272C40")

            ColumnLayout {
                id: hostCol
                anchors.fill: parent
                anchors.margins: 10
                spacing: 8

                Label { Layout.fillWidth: true; wrapMode: Text.Wrap; text: "HOST SESSION (AUTHORITATIVE PC MIXER)"; color: root.tok("accent", "#9B6DFF"); font.bold: true }

                Flow {
                    Layout.fillWidth: true
                    Layout.preferredHeight: implicitHeight
                    spacing: 8
                    ComboBox {
                        id: hostModeBox
                        model: ["Remote Controller (Decks A-D)", "Extended Deck (Host A/B · Mobile C/D)", "Collaborative (Multi-Controller)"]
                        width: Math.min(parent.width, 260)
                    }
                    TextField {
                        id: sessionNameField
                        placeholderText: "Host Name (e.g. PHANTOM Booth)"
                        implicitWidth: 200
                    }
                    CheckBox {
                        id: approvalCheck
                        text: "Require Approval"
                        checked: !!root.st.requireApproval
                        onToggled: studio.linkSetRequireApproval(checked)
                    }
                    Button {
                        text: root.st.role === "host" ? "Restart Host" : "Host Session"
                        highlighted: root.st.role === "host"
                        onClicked: studio.linkStartHost(hostModeBox.currentIndex + 1, sessionNameField.text, 0, approvalCheck.checked)
                    }
                    Button {
                        visible: root.st.role === "host"
                        text: "Refresh PIN & QR"
                        onClicked: studio.linkRefreshPin()
                    }
                    Button {
                        visible: root.st.role !== "standalone"
                        text: "Disconnect / Stop"
                        onClicked: studio.linkStopSession()
                    }
                }

                // Scannable QR Pairing & Expiring PIN (invariant white/black for camera readability)
                RowLayout {
                    visible: root.st.role === "host" && (root.pairing.qrSize || 0) > 0
                    Layout.fillWidth: true
                    spacing: 14

                    Rectangle {
                        width: 148
                        height: 148
                        radius: 8
                        color: "#ffffff"
                        Canvas {
                            id: qrCanvas
                            anchors.fill: parent
                            anchors.margins: 6
                            function safeRequestPaint() {
                                if (root.visible && visible && available && width >= 1 && height >= 1 && root.appForeground) requestPaint()
                            }
                            onWidthChanged: safeRequestPaint()
                            onHeightChanged: safeRequestPaint()
                            onVisibleChanged: if (visible) safeRequestPaint()
                            onAvailableChanged: if (available) safeRequestPaint()
                            onPaint: {
                                if (!root.appForeground || !visible || width < 1 || height < 1) return
                                var ctx = getContext("2d")
                                if (!ctx) return
                                ctx.fillStyle = "#ffffff"
                                ctx.fillRect(0, 0, width, height)
                                var sz = root.pairing.qrSize || 0
                                var mods = root.pairing.qrModules || []
                                if (sz <= 0 || mods.length < sz * sz) return
                                var quiet = 2
                                var total = sz + quiet * 2
                                var cell = Math.floor(Math.min(width, height) / total)
                                var ox = Math.floor((width - cell * total) / 2)
                                var oy = Math.floor((height - cell * total) / 2)
                                ctx.fillStyle = "#09080f"
                                for (var y = 0; y < sz; ++y) {
                                    for (var x = 0; x < sz; ++x) {
                                        if (mods[y * sz + x]) {
                                            ctx.fillRect(ox + (x + quiet) * cell, oy + (y + quiet) * cell, cell, cell)
                                        }
                                    }
                                }
                            }
                        }
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 6
                        Label {
                            text: "Temporary Pairing PIN: " + (root.pairing.pin || "------")
                            color: root.tok("textPrimary", "#F1F3F7")
                            font.bold: true
                            font.pixelSize: 20
                        }
                        Label {
                            text: "Expires in " + (root.pairing.ttlSec || 0) + "s  ·  Encrypted X25519 + Ed25519 + AES-256-GCM"
                            color: root.tok("textMuted", "#8793A8")
                        }
                        TextField {
                            Layout.fillWidth: true
                            readOnly: true
                            selectByMouse: true
                            text: root.pairing.uri || ""
                        }
                    }
                }
            }
        }

        // Pending Approvals (when Require Approval is enabled)
        Rectangle {
            visible: root.pending.length > 0
            Layout.fillWidth: true
            implicitHeight: pendCol.implicitHeight + 20
            color: root.tok("surfaceRaised", "#191C2A")
            radius: 10
            border.color: root.tok("accent", "#9B6DFF")

            ColumnLayout {
                id: pendCol
                anchors.fill: parent
                anchors.margins: 10
                spacing: 6
                Label { text: "PENDING PAIRING APPROVALS"; color: root.tok("accent", "#9B6DFF"); font.bold: true }
                Repeater {
                    model: root.pending
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8
                        Label {
                            text: modelData.name + " (" + modelData.shortFp + ") · " + modelData.ip
                            color: root.tok("textPrimary", "#F1F3F7")
                            Layout.fillWidth: true
                        }
                        Button {
                            text: "Approve (C/D)"
                            highlighted: true
                            onClicked: studio.linkApprovePending(modelData.deviceId, 12, true, true, false)
                        }
                        Button {
                            text: "Approve (All)"
                            onClicked: studio.linkApprovePending(modelData.deviceId, 15, true, true, true)
                        }
                        Button {
                            text: "Reject"
                            onClicked: studio.linkRejectPending(modelData.deviceId)
                        }
                    }
                }
            }
        }

        // Connected Controllers & Deck Assignment
        Rectangle {
            visible: root.st.role === "host"
            Layout.fillWidth: true
            implicitHeight: ctrlCol.implicitHeight + 20
            color: root.tok("surface", "#12141E")
            radius: 10
            border.color: root.tok("border", "#272C40")

            ColumnLayout {
                id: ctrlCol
                anchors.fill: parent
                anchors.margins: 10
                spacing: 6

                Label { text: "CONNECTED CONTROLLERS (" + root.controllers.length + ")"; color: root.tok("accent", "#9B6DFF"); font.bold: true }
                Label {
                    visible: root.controllers.length === 0
                    text: "No remote controllers connected yet. Scan the QR code or connect by IP + PIN."
                    color: root.tok("textMuted", "#8793A8")
                }
                Repeater {
                    model: root.controllers
                    Flow {
                        Layout.fillWidth: true
                        spacing: 6
                        Label {
                            text: modelData.name + " [" + modelData.shortFp + "]"
                            color: root.tok("textPrimary", "#F1F3F7")
                            font.bold: true
                        }
                        Button {
                            text: "A"; highlighted: (modelData.deckMask & 1) !== 0
                            onClicked: studio.linkAssignController(modelData.deviceId, modelData.deckMask ^ 1, modelData.allowMixer, modelData.allowLibrary, modelData.allowTransfer)
                        }
                        Button {
                            text: "B"; highlighted: (modelData.deckMask & 2) !== 0
                            onClicked: studio.linkAssignController(modelData.deviceId, modelData.deckMask ^ 2, modelData.allowMixer, modelData.allowLibrary, modelData.allowTransfer)
                        }
                        Button {
                            text: "C"; highlighted: (modelData.deckMask & 4) !== 0
                            onClicked: studio.linkAssignController(modelData.deviceId, modelData.deckMask ^ 4, modelData.allowMixer, modelData.allowLibrary, modelData.allowTransfer)
                        }
                        Button {
                            text: "D"; highlighted: (modelData.deckMask & 8) !== 0
                            onClicked: studio.linkAssignController(modelData.deviceId, modelData.deckMask ^ 8, modelData.allowMixer, modelData.allowLibrary, modelData.allowTransfer)
                        }
                        Button {
                            text: modelData.allowMixer ? "Mixer: ON" : "Mixer: OFF"
                            highlighted: modelData.allowMixer
                            onClicked: studio.linkAssignController(modelData.deviceId, modelData.deckMask, !modelData.allowMixer, modelData.allowLibrary, modelData.allowTransfer)
                        }
                        Button {
                            text: modelData.allowLibrary ? "Lib: ON" : "Lib: OFF"
                            highlighted: !!modelData.allowLibrary
                            onClicked: studio.linkAssignController(modelData.deviceId, modelData.deckMask, modelData.allowMixer, !modelData.allowLibrary, modelData.allowTransfer)
                        }
                        Button {
                            text: modelData.allowTransfer ? "Xfer: ON" : "Xfer: OFF"
                            highlighted: !!modelData.allowTransfer
                            onClicked: studio.linkAssignController(modelData.deviceId, modelData.deckMask, modelData.allowMixer, modelData.allowLibrary, !modelData.allowTransfer)
                        }
                        Button {
                            text: "Disconnect"
                            onClicked: studio.linkDisconnectController(modelData.deviceId)
                        }
                        Button {
                            text: "Revoke Access"
                            onClicked: studio.linkRevokeDevice(modelData.deviceId)
                        }
                    }
                }
            }
        }

        // Mobile Controller / Discovery / QR / Manual Connection Panel
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: cliCol.implicitHeight + 20
            color: root.tok("surface", "#12141E")
            radius: 10
            border.color: root.tok("border", "#272C40")

            ColumnLayout {
                id: cliCol
                anchors.fill: parent
                anchors.margins: 10
                spacing: 8

                Label { Layout.fillWidth: true; wrapMode: Text.Wrap; text: "FIND DEVICES · PASTE QR URI · MANUAL CONNECTION"; color: root.tok("accent", "#9B6DFF"); font.bold: true }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    Button {
                        text: root.st.state === 1 ? "Stop Discovery" : "Find Devices"
                        highlighted: root.st.state === 1
                        onClicked: root.st.state === 1 ? studio.linkStopDiscovery() : studio.linkStartDiscovery()
                    }
                    Label {
                        text: "mDNS (_phantomlink._tcp.local) + LAN broadcast fallback"
                        color: root.tok("textMuted", "#8793A8")
                        Layout.fillWidth: true
                        wrapMode: Text.Wrap
                    }
                }

                Repeater {
                    model: root.discovered
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8
                        Label {
                            text: modelData.name + " · " + modelData.ip + ":" + modelData.port + " · " + modelData.fingerprint
                            color: root.tok("textSecondary", "#B5BDD0")
                            Layout.fillWidth: true
                            elide: Text.ElideRight
                        }
                        Button {
                            text: "Use Host"
                            onClicked: {
                                manualIp.text = modelData.ip
                                manualPort.text = String(modelData.port)
                                manualFp.text = modelData.fingerprint
                            }
                        }
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    TextField {
                        id: qrUriField
                        Layout.fillWidth: true
                        placeholderText: "Paste pairing QR URI (camera scan not built-in) — phantomlink://v1?..."
                    }
                    Button {
                        text: "Connect URI"
                        highlighted: true
                        onClicked: studio.linkConnectQr(qrUriField.text, 1)
                    }
                }

                Flow {
                    Layout.fillWidth: true
                    spacing: 8
                    TextField { id: manualIp; placeholderText: "Host IP (e.g. 192.168.1.10)"; implicitWidth: 180 }
                    TextField { id: manualPort; placeholderText: "Port"; implicitWidth: 85; inputMethodHints: Qt.ImhDigitsOnly; validator: IntValidator { bottom:1; top:65535 } }
                    TextField { id: manualPin; placeholderText: "6-digit PIN"; implicitWidth: 110; inputMethodHints: Qt.ImhDigitsOnly; maximumLength:6 }
                    TextField { id: manualFp; placeholderText: "Host Fingerprint (optional)"; implicitWidth: 190 }
                    Button {
                        text: "Manual Connect"
                        highlighted: true
                        enabled: manualIp.text.trim().length > 0 && manualPort.acceptableInput && manualPin.text.length === 6
                        onClicked: studio.linkConnectManual(manualIp.text, parseInt(manualPort.text || "0"), manualPin.text, manualFp.text, 1)
                    }
                }

                // Remote Library Browser when connected as a controller
                ColumnLayout {
                    visible: root.st.role === "client" && root.st.state === 4 && !!root.st.allowLibrary
                    Layout.fillWidth: true
                    spacing: 6

                    Label { Layout.fillWidth: true; wrapMode: Text.Wrap; text: "HOST MUSIC LIBRARY (AUTHORIZED REMOTE BROWSE)"; color: root.tok("accent", "#9B6DFF"); font.bold: true }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8
                        TextField { id: remoteQuery; Layout.fillWidth: true; placeholderText: "Search host library..." }
                        Button {
                            text: "Browse Host Library"
                            onClicked: studio.linkBrowseRemoteLibrary(remoteQuery.text, 0, 50)
                        }
                    }
                    Label {
                        visible: root.transferStatus.length > 0
                        Layout.fillWidth: true
                        wrapMode: Text.Wrap
                        color: root.tok("accentSecondary", "#DFC08E")
                        font.pixelSize: 11
                        text: root.transferStatus
                    }
                    Repeater {
                        model: root.remoteLib
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 6
                            Label {
                                text: (modelData.name || "") + (modelData.artist ? (" — " + modelData.artist) : "") + " (" + root.remoteBpmText(modelData) + (modelData.key ? (" · " + modelData.key) : "") + ")"
                                color: root.tok("textPrimary", "#F1F3F7")
                                Layout.fillWidth: true
                                elide: Text.ElideRight
                            }
                            Button { text: "A"; enabled: !!(root.st.deckMask & 1); onClicked: studio.linkLoadRemoteTrack(0, modelData.path) }
                            Button { text: "B"; enabled: !!(root.st.deckMask & 2); onClicked: studio.linkLoadRemoteTrack(1, modelData.path) }
                            Button { text: "C"; enabled: !!(root.st.deckMask & 4); visible: root.width >= 650 || !!(root.st.deckMask & 4); onClicked: studio.linkLoadRemoteTrack(2, modelData.path) }
                            Button { text: "D"; enabled: !!(root.st.deckMask & 8); visible: root.width >= 650 || !!(root.st.deckMask & 8); onClicked: studio.linkLoadRemoteTrack(3, modelData.path) }
                            Button {
                                visible: !!root.st.allowTransfer
                                text: "Save"
                                onClicked: {
                                    root.transferStatus = "Requesting verified transfer…"
                                    studio.linkRequestTrackTransfer(modelData.path)
                                }
                            }
                        }
                    }
                }
            }
        }

        // Trusted Devices Management
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: trustCol.implicitHeight + 20
            color: root.tok("surface", "#12141E")
            radius: 10
            border.color: root.tok("border", "#272C40")

            ColumnLayout {
                id: trustCol
                anchors.fill: parent
                anchors.margins: 10
                spacing: 6

                Label { text: "TRUSTED DEVICES (" + root.trusted.length + ")"; color: root.tok("accent", "#9B6DFF"); font.bold: true }
                Label {
                    visible: root.trusted.length === 0
                    text: "No paired devices saved yet."
                    color: root.tok("textMuted", "#8793A8")
                }
                Repeater {
                    model: root.trusted
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8
                        Label {
                            text: modelData.name + " [" + modelData.shortFp + "]" + (modelData.revoked ? " · REVOKED" : " · Trusted")
                            color: modelData.revoked ? root.tok("danger", "#EF4444") : root.tok("textSecondary", "#B5BDD0")
                            Layout.fillWidth: true
                        }
                        Button {
                            visible: !modelData.revoked
                            text: "Revoke Access"
                            onClicked: studio.linkRevokeDevice(modelData.deviceId)
                        }
                    }
                }
            }
        }
    }
}
