import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ScrollView {
    id: root
    objectName: "phantomLinkPage"
    contentWidth: availableWidth
    clip: true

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

    Dialog {
        id: restoreAccessDialog
        objectName: "phantomRestoreAccessDialog"
        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(360, Math.max(1, parent ? parent.width - 32 : 320))
        property string deviceId: ""
        property string deviceName: ""
        modal: true
        title: "Restore access?"
        standardButtons: Dialog.Ok | Dialog.Cancel
        background: Rectangle {
            radius: 10
            color: root.tok("surface", "#12141E")
            border.color: root.tok("borderStrong", "#3D4561")
        }
        // Reserve independent content geometry: a wrapped Label used directly
        // as the dialog's content item makes implicitHeight depend on the
        // layout that the same implicitHeight is trying to determine.
        contentItem: Item {
            implicitWidth: 300
            implicitHeight: 112
            Flickable {
                id: restoreMessageScroll
                anchors.fill: parent
                clip: true
                contentWidth: width
                contentHeight: restoreMessage.implicitHeight
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
                Label {
                    id: restoreMessage
                    width: Math.max(1, restoreMessageScroll.width - 12)
                    text: "Allow " + restoreAccessDialog.deviceName + " to pair again? A fresh PIN and your approval will be required. Previous permissions will not be restored."
                    wrapMode: Text.Wrap
                    color: root.tok("textPrimary", "#F1F3F7")
                }
            }
        }
        onAccepted: {
            if (root.isHost && deviceId.length > 0) studio.linkRestoreDevice(deviceId)
            deviceId = ""; deviceName = ""
        }
        onRejected: { deviceId = ""; deviceName = "" }
    }

    // UI state preserved across portrait/landscape rotation and theme switches
    property bool showAdvanced: false
    property string selectedHostIp: ""
    property int selectedHostPort: 0
    property string selectedHostFp: ""
    property string selectedHostName: ""
    property bool selectedHostPaired: false
    property bool autoDiscoveryOwned: false

    readonly property bool isMobilePlatform: Qt.platform.os === "android" || Qt.platform.os === "ios"
    readonly property real layoutWidth: availableWidth > 0 ? availableWidth : width
    readonly property bool wideLayout: layoutWidth >= 760
    readonly property bool compactPortrait: layoutWidth < 520
    readonly property bool appForeground: Qt.application.state !== Qt.ApplicationSuspended && Qt.application.state !== Qt.ApplicationHidden
    contentHeight: mainColumn.implicitHeight + 24

    readonly property int stateCode: Number(root.st.state || 0)
    readonly property bool isHost: root.st.role === "host"
    readonly property bool isClient: root.st.role === "client"
    readonly property bool isStandalone: !isHost && !isClient
    readonly property bool isConnected: stateCode === 4
    readonly property bool isDiscovering: stateCode === 1
    readonly property bool isBusyState: stateCode === 1 || stateCode === 2 || stateCode === 3 || stateCode === 5
    readonly property bool isErrorState: stateCode === 6 || (root.st.lastError || "").length > 0
    readonly property bool needsPinForSelected: selectedHostIp.length > 0 &&
        (!selectedHostPaired || root.st.lastErrorCode === "BAD_PIN" || root.st.lastErrorCode === "PIN_EXPIRED" || root.st.lastErrorCode === "REVOKED")

    function formatPin(pin) {
        var s = String(pin || "").trim()
        if (s.length === 6) return s.slice(0, 3) + " " + s.slice(3)
        return s.length > 0 ? s : "— — —"
    }

    function remoteBpmText(t) {
        if (t && Number(t.bpm) > 0) return Number(t.bpm).toFixed(1) + " BPM"
        return t && t.bpm !== undefined ? "BPM unknown" : "Not analyzed"
    }

    function statusToneColor() {
        if (isConnected) return root.tok("ok", "#22C55E")
        if (stateCode === 6 || (root.st.lastError || "").length > 0) return root.tok("danger", "#EF4444")
        if (stateCode === 5) return root.tok("warning", "#F59E0B")
        if (isBusyState) return root.tok("accent", "#9B6DFF")
        return root.tok("borderStrong", "#3D4561")
    }

    function statusHeadline() {
        if (isHost) {
            var count = root.controllers.length
            return "Hosting on local Wi-Fi (" + (root.st.localIp || "127.0.0.1") + ") · " +
                   (count === 1 ? "1 controller connected" : (count + " controllers connected"))
        }
        if (isClient) {
            var hostName = root.st.connectedHostName || root.selectedHostName || root.st.targetIp || "Windows Host"
            if (isConnected) {
                return "Connected to " + hostName + " · " + (root.lat.quality || "Measuring") +
                       " (" + Number(root.lat.medianMs || 0).toFixed(1) + " ms)"
            }
            if (root.st.pendingApproval) {
                return "Waiting for approval on " + hostName + "…"
            }
            if (stateCode === 5) {
                return "Reconnecting to " + hostName + " (attempt " + (root.st.reconnectAttempt || 1) +
                       "/" + (root.st.reconnectMax || 10) + ")… Windows audio continues uninterrupted."
            }
            if (stateCode === 2 || stateCode === 3) {
                return "Connecting securely to " + hostName + "…"
            }
            return "Controller offline. Windows host playback continues uninterrupted."
        }
        if (isDiscovering) {
            return "Scanning local Wi-Fi for a PHANTOM Windows host…"
        }
        return isMobilePlatform
            ? "Connect to a PHANTOM Windows host on the same Wi-Fi network."
            : "Start a host session so your Android phone can control PHANTOM over local Wi-Fi."
    }

    function selectDiscoveredHost(host) {
        if (!host) return
        root.selectedHostIp = String(host.ip || "")
        root.selectedHostPort = Number(host.port || 0)
        root.selectedHostFp = String(host.fingerprint || "")
        root.selectedHostName = String(host.name || host.ip || "Windows Host")
        root.selectedHostPaired = !!host.previouslyPaired
        manualIp.text = root.selectedHostIp
        manualPort.text = root.selectedHostPort > 0 ? String(root.selectedHostPort) : ""
        manualFp.text = root.selectedHostFp
        if (root.selectedHostPaired) {
            studio.linkConnectManual(root.selectedHostIp, root.selectedHostPort, "", root.selectedHostFp, 1)
        }
    }

    function clearSelectedHost() {
        root.selectedHostIp = ""
        root.selectedHostPort = 0
        root.selectedHostFp = ""
        root.selectedHostName = ""
        root.selectedHostPaired = false
        pinInput.text = ""
    }

    function syncAutoDiscovery() {
        if (!root.isMobilePlatform) return
        if (root.visible && root.appForeground && root.isStandalone && root.stateCode === 0) {
            root.autoDiscoveryOwned = true
            studio.linkStartDiscovery()
        } else if ((!root.visible || !root.appForeground) && root.autoDiscoveryOwned && root.isStandalone && root.stateCode === 1) {
            root.autoDiscoveryOwned = false
            studio.linkStopDiscovery()
        }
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
        if (root.st.role !== "standalone") root.autoDiscoveryOwned = false
        if (root.st.role === "client" && Number(root.st.state || 0) === 4) {
            pinInput.text = ""
        }
        qrCanvas.safeRequestPaint()
    }

    onVisibleChanged: {
        if (visible && appForeground) refreshAll()
        else if (!visible && restoreAccessDialog && restoreAccessDialog.visible) restoreAccessDialog.close()
        syncAutoDiscovery()
    }
    onAppForegroundChanged: {
        if (visible && appForeground) refreshAll()
        syncAutoDiscovery()
    }
    Component.onCompleted: syncAutoDiscovery()
    Component.onDestruction: {
        if (root.autoDiscoveryOwned && root.st.role === "standalone" && Number(root.st.state || 0) === 1) {
            studio.linkStopDiscovery()
        }
    }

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
        running: root.visible && root.appForeground && (root.isHost || root.isClient || root.isDiscovering)
        repeat: true
        onTriggered: root.refreshAll()
    }

    ColumnLayout {
        id: mainColumn
        width: Math.max(240, root.layoutWidth - 24)
        x: 12
        y: 12
        spacing: 12

        // =====================================================================
        // 1. Connection Status, Audio-Continuity Assurance & Error Banner
        // =====================================================================
        Rectangle {
            id: statusCard
            objectName: "phantomLinkStatusCard"
            Layout.fillWidth: true
            implicitHeight: statusCol.implicitHeight + 24
            color: root.tok("surface", "#12141E")
            radius: 10
            border.color: root.isConnected ? root.tok("ok", "#22C55E")
                        : (root.isErrorState ? root.tok("danger", "#EF4444") : root.tok("accent", "#9B6DFF"))

            ColumnLayout {
                id: statusCol
                anchors.fill: parent
                anchors.margins: 12
                spacing: 8

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 2
                        Label {
                            text: "PHANTOM LINK"
                            color: root.tok("accent", "#9B6DFF")
                            font.bold: true
                            font.pixelSize: root.compactPortrait ? 16 : 18
                        }
                        Label {
                            text: "Local Wi-Fi Controller · Offline Only (No Cloud)"
                            color: root.tok("textMuted", "#8793A8")
                            font.pixelSize: 12
                            Layout.fillWidth: true
                            elide: Text.ElideRight
                        }
                    }

                    Rectangle {
                        objectName: "phantomLinkStatePill"
                        radius: 14
                        color: Qt.darker(root.statusToneColor(), 3.2)
                        border.color: root.statusToneColor()
                        implicitWidth: statePillLabel.implicitWidth + 20
                        implicitHeight: 28
                        Label {
                            id: statePillLabel
                            anchors.centerIn: parent
                            text: root.st.stateLabel || "Disconnected"
                            color: root.isConnected ? root.tok("ok", "#22C55E")
                                 : (root.isErrorState ? root.tok("danger", "#EF4444") : root.tok("textPrimary", "#F1F3F7"))
                            font.bold: true
                            font.pixelSize: 12
                        }
                    }
                }

                Label {
                    objectName: "phantomLinkHeadline"
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    text: root.statusHeadline()
                    color: root.tok("textPrimary", "#F1F3F7")
                    font.pixelSize: 13
                }

                // Reassuring host continuity note for controller sessions
                Label {
                    visible: root.isClient && root.isConnected
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    text: "Locking or backgrounding your phone releases held jog touches automatically and never stops Windows playback."
                    color: root.tok("textSecondary", "#B5BDD0")
                    font.pixelSize: 12
                }

                // Clear inline error banner
                Rectangle {
                    id: errorBanner
                    objectName: "phantomLinkErrorBanner"
                    visible: (root.st.lastError || "").length > 0
                    Layout.fillWidth: true
                    implicitHeight: errLbl.implicitHeight + 16
                    radius: 8
                    color: Qt.darker(root.tok("danger", "#EF4444"), 4.2)
                    border.color: root.tok("danger", "#EF4444")

                    Label {
                        id: errLbl
                        objectName: "phantomLinkErrorText"
                        anchors.fill: parent
                        anchors.margins: 8
                        wrapMode: Text.Wrap
                        text: root.st.lastError || ""
                        color: root.tok("textPrimary", "#F1F3F7")
                        font.pixelSize: 12
                        font.bold: true
                    }
                }

                // Storage failures must never look like a completed durable revoke.
                Label {
                    objectName: "phantomLinkRevocationSaveNotice"
                    visible: !!root.st.revocationSavePending
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    color: root.tok("danger", "#EF4444")
                    font.pixelSize: 12
                    text: root.st.revocationNotDurable
                        ? "A revoked device is blocked in this session, but its revocation could not be saved. Keep PHANTOM open while storage is restored."
                        : "Revocation is saved locally. The trusted-device database update will retry."
                }

                // Quick session recovery / exit controls
                Flow {
                    visible: root.isHost || root.isClient
                    Layout.fillWidth: true
                    spacing: 8

                    Button {
                        id: reconnectBtn
                        objectName: "phantomLinkReconnectButton"
                        visible: !!root.st.canReconnect
                        text: root.stateCode === 5 ? "Reconnect Now" : "Reconnect"
                        highlighted: true
                        implicitHeight: 42
                        onClicked: studio.linkReconnect()
                    }
                    Button {
                        id: stopSessionBtn
                        objectName: "phantomLinkStopButton"
                        visible: root.isHost || root.isClient
                        text: root.isHost ? "Stop Hosting" : "Return to Standalone"
                        implicitHeight: 42
                        onClicked: {
                            root.clearSelectedHost()
                            studio.linkStopSession()
                        }
                    }
                }
            }
        }

        // =====================================================================
        // 2. Primary Pairing Area (Responsive 1-col Portrait / 2-col Wide)
        // =====================================================================
        GridLayout {
            id: primaryGrid
            Layout.fillWidth: true
            columns: (root.wideLayout && !root.isMobilePlatform && root.isStandalone) ? 2 : 1
            columnSpacing: 12
            rowSpacing: 12

            // ---- HOST SESSION CARD (Primary on Windows; shown on Android when hosting or Advanced) ----
            Rectangle {
                id: hostCard
                objectName: "phantomLinkHostCard"
                visible: (!root.isMobilePlatform && !root.isClient) || root.isHost || root.showAdvanced
                Layout.fillWidth: true
                Layout.alignment: Qt.AlignTop
                implicitHeight: hostCol.implicitHeight + 24
                color: root.tok("surface", "#12141E")
                radius: 10
                border.color: root.isHost ? root.tok("accent", "#9B6DFF") : root.tok("border", "#272C40")

                ColumnLayout {
                    id: hostCol
                    anchors.fill: parent
                    anchors.margins: 12
                    spacing: 10

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8
                        Label {
                            Layout.fillWidth: true
                            wrapMode: Text.Wrap
                            text: root.isMobilePlatform ? "HOST SESSION (OPTIONAL)" : "HOST SESSION (WINDOWS PC)"
                            color: root.tok("accent", "#9B6DFF")
                            font.bold: true
                            font.pixelSize: 14
                        }
                        Button {
                            id: hostToggleBtn
                            objectName: "phantomLinkHostButton"
                            text: root.isHost ? "Stop Hosting" : "Start Host Session"
                            highlighted: !root.isHost
                            implicitHeight: 42
                            onClicked: {
                                if (root.isHost) studio.linkStopSession()
                                else studio.linkStartHost(hostModeBox.currentIndex + 1, sessionNameField.text, 0, approvalCheck.checked)
                            }
                        }
                    }

                    // Active Host PIN Card — large, high-contrast 6-digit PIN for quick Android entry
                    Rectangle {
                        objectName: "phantomLinkHostPinCard"
                        visible: root.isHost
                        Layout.fillWidth: true
                        implicitHeight: pinDisplayCol.implicitHeight + 20
                        radius: 8
                        color: root.tok("surfaceRaised", "#191C2A")
                        border.color: root.tok("accentSecondary", "#DFC08E")

                        ColumnLayout {
                            id: pinDisplayCol
                            anchors.fill: parent
                            anchors.margins: 10
                            spacing: 6

                            Label {
                                text: "PAIRING PIN"
                                color: root.tok("accentSecondary", "#DFC08E")
                                font.bold: true
                                font.pixelSize: 11
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 10
                                Label {
                                    objectName: "phantomLinkHostPinLabel"
                                    text: root.formatPin(root.pairing.pin)
                                    color: root.tok("textPrimary", "#F1F3F7")
                                    font.bold: true
                                    font.pixelSize: root.compactPortrait ? 26 : 30
                                    font.letterSpacing: 4
                                }
                                Item { Layout.fillWidth: true }
                                Button {
                                    objectName: "phantomLinkRefreshPinButton"
                                    text: "New PIN"
                                    implicitHeight: 40
                                    onClicked: studio.linkRefreshPin()
                                }
                            }

                            Label {
                                Layout.fillWidth: true
                                wrapMode: Text.Wrap
                                text: "Expires in " + (root.pairing.ttlSec || 0) + "s · On your Android phone, open Phantom Link, select this host, and enter this PIN."
                                color: root.tok("textSecondary", "#B5BDD0")
                                font.pixelSize: 12
                            }
                        }
                    }

                    // Concise Host Options
                    Flow {
                        Layout.fillWidth: true
                        Layout.preferredHeight: implicitHeight
                        spacing: 8

                        ComboBox {
                            id: hostModeBox
                            model: ["Remote Controller (Decks A–D)", "Extended Deck (Host A/B · Phone C/D)", "Collaborative (Multi-Controller)"]
                            width: Math.min(parent.width > 0 ? parent.width : 280, 280)
                            implicitHeight: 40
                        }
                        TextField {
                            id: sessionNameField
                            placeholderText: "Session Name (optional)"
                            implicitWidth: Math.min(parent.width > 0 ? parent.width : 200, 200)
                            implicitHeight: 40
                        }
                        CheckBox {
                            id: approvalCheck
                            text: "Require Approval"
                            checked: !!root.st.requireApproval
                            onToggled: studio.linkSetRequireApproval(checked)
                        }
                        Button {
                            visible: root.isHost
                            text: "Apply & Restart Host"
                            implicitHeight: 40
                            onClicked: studio.linkStartHost(hostModeBox.currentIndex + 1, sessionNameField.text, 0, approvalCheck.checked)
                        }
                    }
                }
            }

            // ---- CONNECT TO WINDOWS HOST CARD (Primary on Android; side-by-side on Desktop when standalone) ----
            Rectangle {
                id: discoverCard
                objectName: "phantomLinkDiscoverCard"
                visible: !root.isHost
                Layout.fillWidth: true
                Layout.alignment: Qt.AlignTop
                implicitHeight: discoverCol.implicitHeight + 24
                color: root.tok("surface", "#12141E")
                radius: 10
                border.color: root.isMobilePlatform ? root.tok("accent", "#9B6DFF") : root.tok("border", "#272C40")

                ColumnLayout {
                    id: discoverCol
                    anchors.fill: parent
                    anchors.margins: 12
                    spacing: 10

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8
                        Label {
                            Layout.fillWidth: true
                            wrapMode: Text.Wrap
                            text: "CONNECT TO WINDOWS HOST"
                            color: root.tok("accent", "#9B6DFF")
                            font.bold: true
                            font.pixelSize: 14
                        }
                        Button {
                            objectName: "phantomLinkScanButton"
                            text: root.isDiscovering ? "Stop Scan" : "Scan Wi-Fi"
                            highlighted: root.isDiscovering || (root.isStandalone && root.discovered.length === 0)
                            implicitHeight: 42
                            onClicked: {
                                root.autoDiscoveryOwned = false
                                if (root.isDiscovering) studio.linkStopDiscovery()
                                else studio.linkStartDiscovery()
                            }
                        }
                    }

                    // Empty discovery helper
                    Label {
                        visible: root.discovered.length === 0
                        Layout.fillWidth: true
                        wrapMode: Text.Wrap
                        text: root.isDiscovering
                            ? "Searching local Wi-Fi… Make sure Host Session is running on your Windows PC on the same network."
                            : "Tap Scan Wi-Fi to discover your Windows PHANTOM host automatically, or use Advanced Network below for manual IP entry."
                        color: root.tok("textSecondary", "#B5BDD0")
                        font.pixelSize: 12
                    }

                    // Discovered Wi-Fi Hosts List
                    Repeater {
                        model: root.discovered
                        Rectangle {
                            Layout.fillWidth: true
                            implicitHeight: hostItemRow.implicitHeight + 16
                            radius: 8
                            color: (root.selectedHostIp === modelData.ip && root.selectedHostPort === Number(modelData.port))
                                   ? root.tok("controlPressed", "#282E42")
                                   : root.tok("surfaceRaised", "#191C2A")
                            border.color: (root.selectedHostIp === modelData.ip && root.selectedHostPort === Number(modelData.port))
                                          ? root.tok("accent", "#9B6DFF")
                                          : root.tok("border", "#272C40")

                            RowLayout {
                                id: hostItemRow
                                anchors.fill: parent
                                anchors.margins: 8
                                spacing: 8

                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 2
                                    Label {
                                        text: modelData.name || "PHANTOM Host"
                                        color: root.tok("textPrimary", "#F1F3F7")
                                        font.bold: true
                                        font.pixelSize: 14
                                        Layout.fillWidth: true
                                        elide: Text.ElideRight
                                    }
                                    Label {
                                        text: (modelData.ip || "") + " · " + (modelData.previouslyPaired ? "Paired · No PIN needed" : "6-digit PIN required")
                                        color: modelData.previouslyPaired ? root.tok("ok", "#22C55E") : root.tok("textMuted", "#8793A8")
                                        font.pixelSize: 12
                                        Layout.fillWidth: true
                                        elide: Text.ElideRight
                                    }
                                }

                                Button {
                                    text: modelData.previouslyPaired ? "Connect" : "Select"
                                    highlighted: true
                                    implicitHeight: 42
                                    onClicked: root.selectDiscoveredHost(modelData)
                                }
                            }
                        }
                    }

                    // Inline 6-digit PIN entry (persisted across orientation changes!)
                    Rectangle {
                        id: pinCard
                        objectName: "phantomLinkPinCard"
                        visible: root.needsPinForSelected && !root.isConnected
                        Layout.fillWidth: true
                        implicitHeight: pinCol.implicitHeight + 20
                        radius: 8
                        color: root.tok("surfaceRaised", "#191C2A")
                        border.color: root.tok("accentSecondary", "#DFC08E")

                        ColumnLayout {
                            id: pinCol
                            anchors.fill: parent
                            anchors.margins: 10
                            spacing: 8

                            Label {
                                Layout.fillWidth: true
                                wrapMode: Text.Wrap
                                text: "Enter the 6-digit PIN shown on " + (root.selectedHostName || root.selectedHostIp)
                                color: root.tok("textPrimary", "#F1F3F7")
                                font.bold: true
                                font.pixelSize: 13
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 8

                                TextField {
                                    id: pinInput
                                    objectName: "phantomLinkPinInput"
                                    Layout.fillWidth: true
                                    implicitHeight: 46
                                    placeholderText: "6-digit PIN"
                                    inputMethodHints: Qt.ImhDigitsOnly
                                    maximumLength: 6
                                    font.pixelSize: 20
                                    font.bold: true
                                    font.letterSpacing: 4
                                    horizontalAlignment: Text.AlignHCenter
                                    onAccepted: {
                                        if (text.trim().length === 6 && root.selectedHostIp.length > 0 && root.selectedHostPort > 0) {
                                            studio.linkConnectManual(root.selectedHostIp, root.selectedHostPort, text.trim(), root.selectedHostFp, 1)
                                        }
                                    }
                                }

                                Button {
                                    id: connectPinBtn
                                    objectName: "phantomLinkConnectButton"
                                    text: "Connect"
                                    highlighted: true
                                    implicitHeight: 46
                                    enabled: pinInput.text.trim().length === 6 && root.selectedHostIp.length > 0 && root.selectedHostPort > 0
                                    onClicked: studio.linkConnectManual(root.selectedHostIp, root.selectedHostPort, pinInput.text.trim(), root.selectedHostFp, 1)
                                }

                                Button {
                                    text: "Cancel"
                                    implicitHeight: 46
                                    onClicked: root.clearSelectedHost()
                                }
                            }
                        }
                    }
                }
            }
        }

        // =====================================================================
        // 3. Pending Pairing Approvals (Host Only, when Require Approval is ON)
        // =====================================================================
        Rectangle {
            visible: root.pending.length > 0
            Layout.fillWidth: true
            implicitHeight: pendCol.implicitHeight + 24
            color: root.tok("surfaceRaised", "#191C2A")
            radius: 10
            border.color: root.tok("warning", "#F59E0B")

            ColumnLayout {
                id: pendCol
                anchors.fill: parent
                anchors.margins: 12
                spacing: 8

                Label {
                    text: "PENDING PAIRING APPROVALS (" + root.pending.length + ")"
                    color: root.tok("warning", "#F59E0B")
                    font.bold: true
                }

                Repeater {
                    model: root.pending
                    Flow {
                        Layout.fillWidth: true
                        spacing: 8
                        Label {
                            text: modelData.name + " [" + modelData.shortFp + "] · " + (modelData.ip || "")
                            color: root.tok("textPrimary", "#F1F3F7")
                            font.bold: true
                            height: 40
                            verticalAlignment: Text.AlignVCenter
                        }
                        Button {
                            text: "Approve (C/D)"
                            highlighted: true
                            implicitHeight: 40
                            onClicked: studio.linkApprovePending(modelData.deviceId, 12, true, true, false)
                        }
                        Button {
                            text: "Approve (All)"
                            implicitHeight: 40
                            onClicked: studio.linkApprovePending(modelData.deviceId, 15, true, true, false)
                        }
                        Button {
                            text: "Reject"
                            implicitHeight: 40
                            onClicked: studio.linkRejectPending(modelData.deviceId)
                        }
                    }
                }
            }
        }

        // =====================================================================
        // 4. Connected Controllers & Deck Assignment (Host Only)
        // =====================================================================
        Rectangle {
            visible: root.isHost
            Layout.fillWidth: true
            implicitHeight: ctrlCol.implicitHeight + 24
            color: root.tok("surface", "#12141E")
            radius: 10
            border.color: root.tok("border", "#272C40")

            ColumnLayout {
                id: ctrlCol
                anchors.fill: parent
                anchors.margins: 12
                spacing: 8

                Label {
                    text: "CONNECTED CONTROLLERS (" + root.controllers.length + ")"
                    color: root.tok("accent", "#9B6DFF")
                    font.bold: true
                }

                Label {
                    visible: root.controllers.length === 0
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    text: "No controllers connected yet. Open Phantom Link on your Android phone on the same Wi-Fi network."
                    color: root.tok("textMuted", "#8793A8")
                    font.pixelSize: 12
                }

                Repeater {
                    model: root.controllers
                    Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: ctrlFlow.implicitHeight + 16
                        radius: 8
                        color: root.tok("surfaceRaised", "#191C2A")
                        border.color: root.tok("border", "#272C40")

                        Flow {
                            id: ctrlFlow
                            anchors.fill: parent
                            anchors.margins: 8
                            spacing: 6

                            Label {
                                text: modelData.name + " [" + modelData.shortFp + "]"
                                color: root.tok("textPrimary", "#F1F3F7")
                                font.bold: true
                                height: 38
                                verticalAlignment: Text.AlignVCenter
                            }
                            Button {
                                text: "A"; implicitHeight: 38; highlighted: (modelData.deckMask & 1) !== 0
                                onClicked: studio.linkAssignController(modelData.deviceId, modelData.deckMask ^ 1, modelData.allowMixer, modelData.allowLibrary, false)
                            }
                            Button {
                                text: "B"; implicitHeight: 38; highlighted: (modelData.deckMask & 2) !== 0
                                onClicked: studio.linkAssignController(modelData.deviceId, modelData.deckMask ^ 2, modelData.allowMixer, modelData.allowLibrary, false)
                            }
                            Button {
                                text: "C"; implicitHeight: 38; highlighted: (modelData.deckMask & 4) !== 0
                                onClicked: studio.linkAssignController(modelData.deviceId, modelData.deckMask ^ 4, modelData.allowMixer, modelData.allowLibrary, false)
                            }
                            Button {
                                text: "D"; implicitHeight: 38; highlighted: (modelData.deckMask & 8) !== 0
                                onClicked: studio.linkAssignController(modelData.deviceId, modelData.deckMask ^ 8, modelData.allowMixer, modelData.allowLibrary, false)
                            }
                            Button {
                                text: modelData.allowMixer ? "Mixer: ON" : "Mixer: OFF"
                                implicitHeight: 38
                                highlighted: !!modelData.allowMixer
                                onClicked: studio.linkAssignController(modelData.deviceId, modelData.deckMask, !modelData.allowMixer, modelData.allowLibrary, false)
                            }
                            Button {
                                text: modelData.allowLibrary ? "Library: ON" : "Library: OFF"
                                implicitHeight: 38
                                highlighted: !!modelData.allowLibrary
                                onClicked: studio.linkAssignController(modelData.deviceId, modelData.deckMask, modelData.allowMixer, !modelData.allowLibrary, false)
                            }
                            Button {
                                text: "Disconnect"
                                implicitHeight: 38
                                onClicked: studio.linkDisconnectController(modelData.deviceId)
                            }
                            Button {
                                text: "Revoke"
                                implicitHeight: 38
                                onClicked: studio.linkRevokeDevice(modelData.deviceId)
                            }
                            Label {
                                text: "Track transfer unavailable"
                                color: root.tok("textMuted", "#8793A8")
                                font.pixelSize: 11
                                height: 38
                                verticalAlignment: Text.AlignVCenter
                            }
                        }
                    }
                }
            }
        }

        // =====================================================================
        // 5. Remote Host Music Library (Connected Controller Only)
        // =====================================================================
        Rectangle {
            visible: root.isClient && root.isConnected && !!root.st.allowLibrary
            Layout.fillWidth: true
            implicitHeight: libCol.implicitHeight + 24
            color: root.tok("surface", "#12141E")
            radius: 10
            border.color: root.tok("border", "#272C40")

            ColumnLayout {
                id: libCol
                anchors.fill: parent
                anchors.margins: 12
                spacing: 8

                Label {
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    text: "HOST MUSIC LIBRARY"
                    color: root.tok("accent", "#9B6DFF")
                    font.bold: true
                }
                Label {
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    text: "Browse and load tracks directly onto Windows host decks. File transfer to phone is not available yet."
                    color: root.tok("textSecondary", "#B5BDD0")
                    font.pixelSize: 12
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    TextField {
                        id: remoteQuery
                        Layout.fillWidth: true
                        implicitHeight: 42
                        placeholderText: "Search Windows host library…"
                        onAccepted: studio.linkBrowseRemoteLibrary(text, 0, 50)
                    }
                    Button {
                        text: "Browse"
                        highlighted: true
                        implicitHeight: 42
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
                            text: (modelData.name || "") + (modelData.artist ? (" — " + modelData.artist) : "") +
                                  " (" + root.remoteBpmText(modelData) + (modelData.key ? (" · " + modelData.key) : "") + ")"
                            color: root.tok("textPrimary", "#F1F3F7")
                            Layout.fillWidth: true
                            elide: Text.ElideRight
                        }
                        Button { text: "A"; implicitHeight: 38; enabled: !!(root.st.deckMask & 1); onClicked: studio.linkLoadRemoteTrack(0, modelData.path) }
                        Button { text: "B"; implicitHeight: 38; enabled: !!(root.st.deckMask & 2); onClicked: studio.linkLoadRemoteTrack(1, modelData.path) }
                        Button { text: "C"; implicitHeight: 38; enabled: !!(root.st.deckMask & 4); visible: root.wideLayout || !!(root.st.deckMask & 4); onClicked: studio.linkLoadRemoteTrack(2, modelData.path) }
                        Button { text: "D"; implicitHeight: 38; enabled: !!(root.st.deckMask & 8); visible: root.wideLayout || !!(root.st.deckMask & 8); onClicked: studio.linkLoadRemoteTrack(3, modelData.path) }
                    }
                }
            }
        }

        // =====================================================================
        // 6. Tucked-Away Advanced Network, Manual Pairing, QR URI & Trusted List
        // =====================================================================
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: advCol.implicitHeight + 20
            color: root.tok("surface", "#12141E")
            radius: 10
            border.color: root.tok("border", "#272C40")

            ColumnLayout {
                id: advCol
                anchors.fill: parent
                anchors.margins: 10
                spacing: 10

                Button {
                    id: advancedToggle
                    objectName: "phantomLinkAdvancedToggle"
                    Layout.fillWidth: true
                    implicitHeight: 42
                    text: root.showAdvanced
                          ? "▾ Hide Advanced Network & Manual Pairing"
                          : "▸ Advanced Network, Manual IP & Trusted Devices"
                    onClicked: {
                        root.showAdvanced = !root.showAdvanced
                        if (root.showAdvanced) qrCanvas.safeRequestPaint()
                    }
                }

                ColumnLayout {
                    id: advancedBody
                    objectName: "phantomLinkAdvancedBody"
                    visible: root.showAdvanced
                    Layout.fillWidth: true
                    spacing: 12

                    // Network identity & live telemetry
                    Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: netInfoCol.implicitHeight + 16
                        radius: 8
                        color: root.tok("surfaceRaised", "#191C2A")
                        border.color: root.tok("border", "#272C40")

                        ColumnLayout {
                            id: netInfoCol
                            anchors.fill: parent
                            anchors.margins: 8
                            spacing: 4

                            Label {
                                text: "NETWORK DETAILS & SECURITY"
                                color: root.tok("accentSecondary", "#DFC08E")
                                font.bold: true
                                font.pixelSize: 12
                            }
                            Label {
                                Layout.fillWidth: true
                                wrapMode: Text.Wrap
                                text: "Device ID: " + (root.st.fingerprint || "...") +
                                      "  ·  Mode: " + (root.st.modeLabel || "Standalone") +
                                      "  ·  LAN IP: " + (root.st.localIp || "127.0.0.1") +
                                      (root.st.tcpPort > 0 ? ("  ·  TCP " + root.st.tcpPort + " / UDP " + root.st.udpPort) : "")
                                color: root.tok("textSecondary", "#B5BDD0")
                                font.pixelSize: 12
                            }
                            Label {
                                Layout.fillWidth: true
                                wrapMode: Text.Wrap
                                text: "End-to-end encrypted (Ed25519 + X25519 + AES-256-GCM) · Offline LAN / Hotspot / USB Tether only."
                                color: root.tok("textMuted", "#8793A8")
                                font.pixelSize: 11
                            }
                            Label {
                                visible: root.isClient
                                Layout.fillWidth: true
                                wrapMode: Text.Wrap
                                text: "Quality: " + (root.lat.quality || "Measuring") +
                                      "  ·  Live: " + Number(root.lat.lastMs || 0).toFixed(2) + " ms" +
                                      "  (Median " + Number(root.lat.medianMs || 0).toFixed(2) +
                                      " / P95 " + Number(root.lat.p95Ms || 0).toFixed(2) +
                                      " / P99 " + Number(root.lat.p99Ms || 0).toFixed(2) + " ms)" +
                                      "  ·  Jitter: " + Number(root.lat.jitterMs || 0).toFixed(2) + " ms" +
                                      "  ·  Loss: " + Number(root.lat.lossPercent || 0).toFixed(1) + "%"
                                color: root.tok("accentSecondary", "#DFC08E")
                                font.pixelSize: 12
                            }
                        }
                    }

                    // Manual IP / Port / PIN fallback
                    ColumnLayout {
                        visible: !root.isHost
                        Layout.fillWidth: true
                        spacing: 6

                        Label {
                            text: "MANUAL IP CONNECTION (FALLBACK)"
                            color: root.tok("accent", "#9B6DFF")
                            font.bold: true
                            font.pixelSize: 12
                        }
                        Label {
                            Layout.fillWidth: true
                            wrapMode: Text.Wrap
                            text: "Use this if your Wi-Fi router blocks automatic LAN discovery, or over USB tethering."
                            color: root.tok("textMuted", "#8793A8")
                            font.pixelSize: 11
                        }
                        Flow {
                            Layout.fillWidth: true
                            spacing: 8
                            TextField { id: manualIp; placeholderText: "Host IP (e.g. 192.168.1.10)"; implicitWidth: 185; implicitHeight: 40 }
                            TextField { id: manualPort; placeholderText: "Port"; implicitWidth: 85; implicitHeight: 40; inputMethodHints: Qt.ImhDigitsOnly; validator: IntValidator { bottom: 1; top: 65535 } }
                            TextField { id: manualPin; placeholderText: "6-digit PIN"; implicitWidth: 115; implicitHeight: 40; inputMethodHints: Qt.ImhDigitsOnly; maximumLength: 6 }
                            TextField { id: manualFp; placeholderText: "Fingerprint (optional)"; implicitWidth: 180; implicitHeight: 40 }
                            Button {
                                text: "Connect"
                                highlighted: true
                                implicitHeight: 40
                                enabled: manualIp.text.trim().length > 0 && manualPort.acceptableInput
                                onClicked: studio.linkConnectManual(manualIp.text.trim(), parseInt(manualPort.text || "0"), manualPin.text.trim(), manualFp.text.trim(), 1)
                            }
                        }
                    }

                    // Pairing URI paste (honest camera QR scan state)
                    ColumnLayout {
                        visible: !root.isHost
                        Layout.fillWidth: true
                        spacing: 6

                        Label {
                            text: "PAIRING URI (CAMERA QR SCAN NOT BUILT IN)"
                            color: root.tok("accent", "#9B6DFF")
                            font.bold: true
                            font.pixelSize: 12
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 8
                            TextField {
                                id: qrUriField
                                Layout.fillWidth: true
                                implicitHeight: 40
                                placeholderText: "Paste phantomlink://v1?ip=... pairing URI"
                            }
                            Button {
                                text: "Connect URI"
                                implicitHeight: 40
                                enabled: qrUriField.text.trim().length > 0
                                onClicked: studio.linkConnectQr(qrUriField.text.trim(), 1)
                            }
                        }
                    }

                    // Host QR Code & Pairing URI (shown inside Advanced when hosting)
                    RowLayout {
                        visible: root.isHost && (root.pairing.qrSize || 0) > 0
                        Layout.fillWidth: true
                        spacing: 12

                        Rectangle {
                            width: 132
                            height: 132
                            radius: 8
                            color: "#ffffff"
                            Canvas {
                                id: qrCanvas
                                anchors.fill: parent
                                anchors.margins: 6
                                function safeRequestPaint() {
                                    if (root.visible && root.showAdvanced && visible && available && width >= 1 && height >= 1 && root.appForeground) {
                                        requestPaint()
                                    }
                                }
                                onWidthChanged: safeRequestPaint()
                                onHeightChanged: safeRequestPaint()
                                onVisibleChanged: if (visible) safeRequestPaint()
                                onAvailableChanged: if (available) safeRequestPaint()
                                onPaint: {
                                    if (!root.appForeground || !root.showAdvanced || !visible || width < 1 || height < 1) return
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
                                text: "HOST PAIRING URI & QR"
                                color: root.tok("accent", "#9B6DFF")
                                font.bold: true
                                font.pixelSize: 12
                            }
                            Label {
                                Layout.fillWidth: true
                                wrapMode: Text.Wrap
                                text: "Copy this URI to connect manually, or use the 6-digit PIN above."
                                color: root.tok("textMuted", "#8793A8")
                                font.pixelSize: 11
                            }
                            TextField {
                                Layout.fillWidth: true
                                readOnly: true
                                selectByMouse: true
                                text: root.pairing.uri || ""
                            }
                        }
                    }

                    // Trusted Devices Management
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 6

                        Label {
                            text: "TRUSTED DEVICES (" + root.trusted.length + ")"
                            color: root.tok("accent", "#9B6DFF")
                            font.bold: true
                            font.pixelSize: 12
                        }
                        Label {
                            visible: root.trusted.length === 0
                            text: "No paired devices saved yet."
                            color: root.tok("textMuted", "#8793A8")
                            font.pixelSize: 12
                        }
                        Repeater {
                            model: root.trusted
                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 8
                                Label {
                                    text: modelData.name + " [" + modelData.shortFp + "]" + (modelData.revocationPending ? " · REVOKED / SAVING" : (modelData.restorePending ? " · PAIR AGAIN" : (modelData.revoked ? " · REVOKED" : " · Trusted")))
                                    color: modelData.revoked ? root.tok("danger", "#EF4444") : root.tok("textSecondary", "#B5BDD0")
                                    Layout.fillWidth: true
                                    elide: Text.ElideRight
                                }
                                Button {
                                    visible: root.isHost
                                    text: modelData.revocationPending ? "Retry save" : (modelData.revoked && !modelData.restorePending ? "Restore Access" : "Revoke Access")
                                    implicitHeight: 44
                                    onClicked: {
                                        if (modelData.revoked && !modelData.restorePending && !modelData.revocationPending) {
                                            restoreAccessDialog.deviceId = modelData.deviceId
                                            restoreAccessDialog.deviceName = modelData.name
                                            restoreAccessDialog.open()
                                        } else studio.linkRevokeDevice(modelData.deviceId)
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}
