import QtQuick

Item {
    id: root
    property var info: ({})
    property var prefs: ({})
    property var theme: null
    property int deckIndex: 0
    property color accent: tok("deckA", "#9B6DFF")
    property bool synced: false
    signal gesture(real frame, real bend, bool drag)

    function tok(name, fallback) {
        return (root.theme && root.theme[name] !== undefined) ? root.theme[name] : fallback
    }

    readonly property string themeKey: tok("activeId", "spectre")
    readonly property color vinylBase: tok("vinylBase", "#0C0D12")
    readonly property color vinylOuter: tok("vinylOuter", "#161822")
    readonly property color vinylRim: tok("vinylRim", "#32374B")
    readonly property color vinylSheen: tok("vinylSheen", "#312B42")
    readonly property color vinylGroove: tok("vinylGroove", "#1D202C")
    readonly property color labelBg: tok("labelBg", "#141620")
    readonly property color labelText: tok("labelText", "#F1F3F7")
    readonly property color labelMuted: tok("labelMuted", "#949DB2")
    readonly property color labelBorder: tok("labelBorder", "#2E3347")
    readonly property color syncColor: tok("syncActive", "#34D399")
    readonly property color dangerColor: tok("danger", "#EF4444")
    readonly property color warnColor: tok("warning", "#F59E0B")
    readonly property color ringAccent: root.synced ? root.syncColor : root.accent

    readonly property bool appForeground: Qt.application.state !== Qt.ApplicationSuspended && Qt.application.state !== Qt.ApplicationHidden
    function releaseInputGestures() {
        if (touchWheel) touchWheel.releaseGesture()
        if (mouseWheel) mouseWheel.releaseGesture()
    }
    onAppForegroundChanged: if (!appForeground) releaseInputGestures()
    onVisibleChanged: if (!visible) releaseInputGestures()

    readonly property real angleDeg: (info && info.rate > 0)
        ? ((info.frame / info.rate) * ((prefs && prefs.rpm) ? prefs.rpm : 33.33) * 6.0) % 360.0
        : 0.0

    readonly property string timeText: {
        if (!info || !info.rate || !info.count) return "0:00"
        const remSec = Math.max(0, (Number(info.count || 0) - Number(info.frame || 0)) / Number(info.rate))
        const mins = Math.floor(remSec / 60)
        const secs = Math.floor(remSec % 60)
        const tenths = Math.floor((remSec - Math.floor(remSec)) * 10)
        return "-" + String(mins).padStart(2, "0") + ":" + String(secs).padStart(2, "0") + "." + tenths
    }

    readonly property string alertStatus: {
        if (info && info.decodeFailed) return "ERROR"
        if (info && info.buffering && info.playing) return "BUFFER"
        if (info && info.scratching) return "SCRATCH"
        if (info && info.slipMode && info.playing) return "SLIP"
        return ""
    }

    readonly property string bpmText: (info && info.bpm > 0)
        ? Number(info.bpm * (info.speed || 1.0)).toFixed(1)
        : (info && (info.bpmState === "pending" || info.bpmPending) ? "…" : "—.—")

    // Outer smooth black touch-vinyl housing
    Item {
        anchors.fill: parent

        // Static brushed black touch-vinyl disc + micro-grooves + top identity arc.
        // Repaints only on size/theme/sync/accent changes (never on playhead ticks).
        Canvas {
            id: vinylCanvas
            anchors.fill: parent
            readonly property string paintKey: [
                Math.round(width), Math.round(height),
                root.themeKey, String(root.ringAccent),
                (!root.prefs || root.prefs.grooves !== false)
            ].join("|")
            function safeRequestPaint() {
                if (visible && available && width >= 4 && height >= 4 && root.appForeground) requestPaint()
            }
            onPaintKeyChanged: safeRequestPaint()
            onVisibleChanged: if (visible) safeRequestPaint()
            onAvailableChanged: if (available) safeRequestPaint()

            onPaint: {
                if (!root.appForeground || !visible || width < 4 || height < 4) return
                const c = getContext("2d")
                if (!c) return
                c.clearRect(0, 0, width, height)

                const cx = width * 0.5
                const cy = height * 0.5
                const r = Math.max(2, Math.min(cx, cy) - 2)

                // Deep black vinyl body with subtle radial tone falloff
                const bodyGrad = c.createRadialGradient(cx, cy, r * 0.25, cx, cy, r)
                bodyGrad.addColorStop(0.0, String(root.vinylBase))
                bodyGrad.addColorStop(0.84, String(root.vinylBase))
                bodyGrad.addColorStop(1.0, String(root.vinylOuter))
                c.beginPath()
                c.arc(cx, cy, r, 0, Math.PI * 2)
                c.fillStyle = bodyGrad
                c.fill()

                // Subtle diagonal brushed vinyl light sheen (clipped to disc)
                c.save()
                c.beginPath()
                c.arc(cx, cy, r - 1.5, 0, Math.PI * 2)
                c.clip()
                const sheen = c.createLinearGradient(cx - r * 0.85, cy - r * 0.85, cx + r * 0.85, cy + r * 0.85)
                sheen.addColorStop(0.0, "rgba(255,255,255,0.00)")
                sheen.addColorStop(0.28, "rgba(255,255,255,0.00)")
                sheen.addColorStop(0.42, "rgba(255,255,255,0.09)")
                sheen.addColorStop(0.50, "rgba(255,255,255,0.02)")
                sheen.addColorStop(0.62, "rgba(255,255,255,0.07)")
                sheen.addColorStop(0.76, "rgba(255,255,255,0.00)")
                sheen.addColorStop(1.0, "rgba(255,255,255,0.00)")
                c.fillStyle = sheen
                c.fillRect(0, 0, width, height)

                // Soft theme-tinted specular wedge along upper-left vinyl contour
                const tintSheen = c.createRadialGradient(cx - r * 0.35, cy - r * 0.42, r * 0.05, cx, cy, r)
                tintSheen.addColorStop(0.0, String(root.vinylSheen))
                tintSheen.addColorStop(0.55, "rgba(0,0,0,0)")
                c.globalAlpha = 0.42
                c.fillStyle = tintSheen
                c.fillRect(0, 0, width, height)
                c.globalAlpha = 1.0

                // Fine concentric vinyl micro-grooves
                if (!root.prefs || root.prefs.grooves !== false) {
                    c.strokeStyle = String(root.vinylGroove)
                    c.lineWidth = 1
                    const rings = [0.91, 0.84, 0.77, 0.70, 0.63]
                    for (let i = 0; i < rings.length; i++) {
                        c.globalAlpha = 0.52 - i * 0.05
                        c.beginPath()
                        c.arc(cx, cy, r * rings[i], 0, Math.PI * 2)
                        c.stroke()
                    }
                    c.globalAlpha = 1.0
                }
                c.restore()

                // Machined outer platter bezel
                c.beginPath()
                c.arc(cx, cy, r - 1, 0, Math.PI * 2)
                c.lineWidth = Math.max(1.5, width * 0.014)
                c.strokeStyle = String(root.vinylRim)
                c.stroke()

                // Clean upper deck-identity / sync arc along the rim (not a watch bezel)
                c.beginPath()
                c.arc(cx, cy, r - 1, -Math.PI * 0.84, -Math.PI * 0.16)
                c.lineWidth = Math.max(2.2, width * 0.020)
                c.lineCap = "round"
                c.strokeStyle = String(root.ringAccent)
                c.stroke()
            }
        }

        // Playhead-driven rotating vinyl slip-cue needle (GPU-rotated, zero per-frame repaints)
        Item {
            anchors.fill: parent
            rotation: root.angleDeg

            Rectangle {
                visible: !root.prefs || root.prefs.markers !== false
                anchors.horizontalCenter: parent.horizontalCenter
                y: parent.height * 0.032
                width: Math.max(2.5, parent.width * 0.024)
                height: parent.height * 0.185
                radius: width / 2
                color: root.synced ? root.syncColor : "#F5F7FA"
                opacity: (root.info && root.info.playing) ? 0.96 : 0.78
            }

            // Subtle vinyl cue dot on opposite side for rotational velocity perception
            Rectangle {
                visible: !root.prefs || root.prefs.markers !== false
                anchors.horizontalCenter: parent.horizontalCenter
                y: parent.height * 0.895
                width: Math.max(3, parent.width * 0.022)
                height: width
                radius: width / 2
                color: root.ringAccent
                opacity: 0.55
            }
        }

        // Stationary solid center vinyl label — compact BPM & remaining time readout
        Rectangle {
            id: centerLabel
            anchors.centerIn: parent
            width: parent.width * 0.56
            height: width
            radius: width / 2
            color: root.labelBg
            border.width: Math.max(1.5, parent.width * 0.012)
            border.color: root.synced ? root.syncColor : root.labelBorder

            // Subtle inner accent hair-ring on the vinyl label
            Rectangle {
                anchors.fill: parent
                anchors.margins: Math.max(2, parent.width * 0.04)
                radius: width / 2
                color: "transparent"
                border.width: 1
                border.color: root.ringAccent
                opacity: root.themeKey === "club_classic" ? 0.35 : 0.45
            }

            Column {
                anchors.centerIn: parent
                width: parent.width * 0.86
                spacing: Math.max(1, Math.round(parent.height * 0.02))

                // Compact deck / play status mark at top of label
                Row {
                    anchors.horizontalCenter: parent.horizontalCenter
                    spacing: 4
                    Rectangle {
                        width: Math.max(5, centerLabel.width * 0.065)
                        height: width
                        radius: width / 2
                        anchors.verticalCenter: parent.verticalCenter
                        color: (root.info && root.info.decodeFailed) ? root.dangerColor
                             : (root.info && root.info.playing) ? root.ringAccent
                             : root.labelMuted
                    }
                    Text {
                        text: root.alertStatus !== "" ? root.alertStatus
                            : ("DECK " + (root.deckIndex === 1 ? "B" : root.deckIndex === 2 ? "C" : root.deckIndex === 3 ? "D" : "A"))
                        color: root.alertStatus === "ERROR" ? root.dangerColor
                             : root.alertStatus === "BUFFER" ? root.warnColor
                             : root.labelMuted
                        font.pixelSize: Math.max(7, Math.round(centerLabel.width * 0.11))
                        font.bold: true
                        font.letterSpacing: 0.6
                    }
                }

                // Primary compact BPM readout
                Text {
                    anchors.horizontalCenter: parent.horizontalCenter
                    objectName: "phantomPlatterBpm" + root.deckIndex
                    text: root.bpmText
                    color: root.labelText
                    font.pixelSize: Math.max(11, Math.round(centerLabel.width * 0.255))
                    font.bold: true
                }

                Text {
                    visible: centerLabel.width >= 86
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: root.info && root.info.bpmState === "queued" ? "QUEUED" : root.info && (root.info.bpmState === "pending" || root.info.bpmPending) ? "ANALYZING" : root.info && root.info.count > 0 && !(root.info.bpm > 0) ? "UNKNOWN" : "BPM"
                    color: root.labelMuted
                    font.pixelSize: Math.max(6, Math.round(centerLabel.width * 0.095))
                    font.bold: true
                    font.letterSpacing: 0.8
                }

                // Compact remaining time display
                Text {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: root.timeText
                    color: root.labelMuted
                    font.pixelSize: Math.max(8, Math.round(centerLabel.width * 0.132))
                    font.family: "monospace"
                    font.bold: true
                }
            }
        }

        MultiPointTouchArea {
            id: touchWheel
            anchors.fill: parent
            enabled: Qt.platform.os === "android"
            mouseEnabled: false
            minimumTouchPoints: 1
            maximumTouchPoints: 1
            touchPoints: [TouchPoint { id: platterFinger }]
            property real lastX: 0
            property bool dragging: false
            property bool movedSinceTick: false
            function releaseGesture() {
                if (!dragging) return
                dragging = false
                root.gesture(0, 0.0, false)
            }
            Component.onDestruction: releaseGesture()
            onPressed: {
                lastX = platterFinger.x
                movedSinceTick = false
                dragging = true
                root.gesture(0, 0, true)
            }
            onUpdated: {
                if (!dragging || !platterFinger.pressed) return
                movedSinceTick = true
                const vel = Math.max(-3.0, Math.min(3.0, (platterFinger.x - lastX) * 0.08))
                lastX = platterFinger.x
                root.gesture(0, vel, true)
            }
            onReleased: releaseGesture()
            onCanceled: releaseGesture()
            onEnabledChanged: if (!enabled) releaseGesture()
            onVisibleChanged: if (!visible) releaseGesture()
            // Keep a stationary touch at zero velocity, without releasing the
            // deck or allowing the remote scratch watchdog to mistake it for
            // a dead controller. Moving samples still come from touch events.
            Timer {
                interval: 30
                repeat: true
                running: touchWheel.dragging && touchWheel.visible && touchWheel.enabled && root.appForeground
                onTriggered: {
                    if (!touchWheel.dragging) return
                    if (!touchWheel.movedSinceTick) root.gesture(0, 0.0, true)
                    touchWheel.movedSinceTick = false
                }
            }
        }

        MouseArea {
            id: mouseWheel
            anchors.fill: parent
            enabled: Qt.platform.os !== "android"
            property real lastX: 0
            property bool dragging: false
            property bool movedSinceTick: false
            function releaseGesture() {
                if (!dragging) return
                dragging = false
                root.gesture(0, 0.0, false)
            }
            Component.onDestruction: releaseGesture()
            onPressed: m => { lastX = m.x; movedSinceTick = false; dragging = true; root.gesture(0, 0, true) }
            onPositionChanged: m => {
                if (pressed && dragging) {
                    movedSinceTick = true
                    const vel = Math.max(-3.0, Math.min(3.0, (m.x - lastX) * 0.08))
                    lastX = m.x
                    root.gesture(0, vel, true)
                }
            }
            onReleased: releaseGesture()
            onCanceled: releaseGesture()
            onEnabledChanged: if (!enabled) releaseGesture()
            onVisibleChanged: if (!visible) releaseGesture()
            Timer {
                interval: 30
                repeat: true
                running: mouseWheel.dragging && mouseWheel.visible && mouseWheel.enabled && root.appForeground
                onTriggered: {
                    if (!mouseWheel.dragging) return
                    if (!mouseWheel.movedSinceTick) root.gesture(0, 0.0, true)
                    mouseWheel.movedSinceTick = false
                }
            }
        }
    }
}

