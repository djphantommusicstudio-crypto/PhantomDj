import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "components"

Item {
    id: root
    required property var prefs
    signal openLibrary()
    signal openLink()

    // Automatic screen & orientation adaptation (zero manual layout setup required)
    readonly property bool isPortrait: height > width
    readonly property bool isNarrowPortrait: isPortrait && width < 420
    readonly property bool isCompactLandscape: !isPortrait && height < 480
    readonly property color colorA: "#20D8FF"
    readonly property color colorB: "#FF982E"
    readonly property color violet: "#9B6DFF"

    property int focusedDeck: 0
    property int waveZoom: 1
    property bool mixerOpen: false
    property bool senseOpen: false
    property var deckA: studio.state(0)
    property var deckB: studio.state(1)
    property var diag: studio.diagnosticsMap()
    property var alerts: studio.actionableAlerts()
    property var recs: studio.smartRecommendations(focusedDeck)
    property var plan: studio.smartTransitionPlan(0, 1)
    property int smartModeVal: studio.smartMode()
    property int previewDeck: studio.transitionPreviewDeck()

    function refreshAll() {
        root.deckA = studio.state(0)
        root.deckB = studio.state(1)
        root.diag = studio.diagnosticsMap()
        root.alerts = studio.actionableAlerts()
        root.smartModeVal = studio.smartMode()
        root.previewDeck = studio.transitionPreviewDeck()
        if (root.senseOpen) {
            root.recs = studio.smartRecommendations(root.focusedDeck)
            root.plan = studio.smartTransitionPlan(0, 1)
        }
        if (!xfader.pressed) xfader.value = studio.value(0)
    }

    function fmtClock(frames, rate) {
        if (!frames || !rate || frames <= 0) return "0:00"
        const s = Math.max(0, Math.floor(frames / rate))
        return Math.floor(s / 60) + ":" + String(s % 60).padStart(2, "0")
    }

    function fmtRemain(frame, count, rate) {
        if (!count || !rate || count <= 0) return "-0:00"
        const s = Math.max(0, Math.floor((count - (frame || 0)) / rate))
        return "-" + Math.floor(s / 60) + ":" + String(s % 60).padStart(2, "0")
    }

    function syncButtonText(info) {
        if (!info || !info.ready) return "SYNC"
        const st = info.syncState || 0
        if (st === 3) return "PHRASE"
        if (st === 2) return "BEAT"
        if (st === 1) return "TEMPO"
        return "SYNC"
    }

    Timer {
        interval: 40
        running: root.visible
        repeat: true
        onTriggered: root.refreshAll()
    }

    Connections {
        target: studio
        function onChanged() { root.refreshAll() }
        function onLoaded(deck) { root.refreshAll() }
        function onCatalogChanged() { root.recs = studio.smartRecommendations(root.focusedDeck) }
    }

    // Reusable scrolling beat-aligned 3-band spectral waveform
    component WaveLane: Canvas {
        required property var trackInfo
        required property int deckId
        required property color deckColor
        readonly property string waveSamples: trackInfo ? String(trackInfo.wave || "") : ""
        readonly property string paintKey: {
            const t = trackInfo || ({})
            return [t.count, t.frame, t.rate, t.speed, t.bpm, t.beatFrame,
                    t.loop, t.start, t.end, String(t.cues || ""),
                    t.suggestedCues ? t.suggestedCues.length : 0, root.waveZoom].join("|")
        }
        onPaintKeyChanged: requestPaint()
        onWaveSamplesChanged: requestPaint()
        onVisibleChanged: if (visible) requestPaint()
        onWidthChanged: requestPaint()
        onHeightChanged: requestPaint()

        onPaint: {
            if (width <= 0 || height <= 0) return
            const c = getContext("2d")
            c.fillStyle = "#080A12"
            c.fillRect(0, 0, width, height)
            const t = trackInfo
            if (!t || !t.count || !waveSamples || !(t.speed > 0)) {
                c.fillStyle = "#1E2438"
                c.fillRect(0, height / 2, width, 1)
                return
            }
            const span = Math.max(48000, (10 * (t.rate || 48000) * (t.speed || 1.0)) / Math.max(1, root.waveZoom))
            const start = (t.frame || 0) - span / 2
            const px = v => ((v - start) * width) / span

            c.fillStyle = "rgba(255, 255, 255, 0.06)"
            c.fillRect(0, Math.floor(height / 2), width, 1)

            // Active loop highlight
            if (t.loop) {
                const lx = px(t.start)
                const lw = Math.max(2, px(t.end) - lx)
                c.fillStyle = "rgba(155, 109, 255, 0.20)"
                c.fillRect(lx, 0, lw, height)
                c.fillStyle = "#9B6DFF"
                c.fillRect(lx, 0, 1.5, height)
                c.fillRect(lx + lw - 1.5, 0, 1.5, height)
            }

            // Beat & downbeat grid
            if (t.bpm > 0) {
                const beat = (t.rate || 48000) * 60 / t.bpm
                const bf = t.beatFrame || 0
                const first = Math.ceil((start - bf) / beat)
                for (let n = first; bf + n * beat < start + span; ++n) {
                    const pos = bf + n * beat
                    if (pos < 0) continue
                    const x = px(pos)
                    const downbeat = ((n % 4) + 4) % 4 === 0
                    c.fillStyle = downbeat ? "#4B5675" : "#1C2236"
                    c.fillRect(x, 0, downbeat ? 1.5 : 1, height)
                }
            }

            // Spectral waveform bars with multi-bin peak pooling & smooth RGB blending
            const palR = deckId === 0 ? [32, 80, 155] : [255, 255, 155]
            const palG = deckId === 0 ? [216, 227, 109] : [152, 194, 109]
            const palB = deckId === 0 ? [255, 194, 255] : [46, 71, 255]
            const coreCol = deckId === 0 ? "#c8f6ff" : "#fff1c7"
            const wLen = waveSamples.length
            const binsPerPx = (span / width) * (wLen / t.count)
            const maxBarH = Math.max(2, height - 4)
            const cols = Math.ceil(width)
            for (let x = 0; x < cols; ++x) {
                const f0 = ((start + (x * span) / width) * wLen) / t.count
                const i0 = Math.floor(f0)
                if (i0 >= wLen) break
                const i1 = Math.min(wLen, Math.max(i0 + 1, Math.ceil(f0 + binsPerPx)))
                if (i1 <= 0) continue
                const s0 = Math.max(0, i0)
                const step = Math.max(1, Math.floor((i1 - s0) / 12))
                let maxAmp = 0, e0 = 0, e1 = 0, e2 = 0
                for (let k = s0; k < i1; k += step) {
                    const v = waveSamples.charCodeAt(k) - 48
                    const a = (v & 15) / 15.0
                    const b = Math.min(2, Math.max(0, v >> 4))
                    if (a > maxAmp) maxAmp = a
                    if (b === 0) { if (a > e0) e0 = a }
                    else if (b === 1) { if (a > e1) e1 = a }
                    else { if (a > e2) e2 = a }
                }
                if (binsPerPx < 1.0 && s0 > 0 && s0 + 1 < wLen) {
                    const vn = waveSamples.charCodeAt(s0 + 1) - 48
                    const an = ((vn & 15) / 15.0) * 0.35
                    const bn = Math.min(2, Math.max(0, vn >> 4))
                    if (bn === 0) e0 += an; else if (bn === 1) e1 += an; else e2 += an
                }
                const eSum = e0 + e1 + e2
                let r = palR[0], g = palG[0], bl = palB[0]
                if (eSum > 0.001) {
                    r = Math.round((palR[0] * e0 + palR[1] * e1 + palR[2] * e2) / eSum)
                    g = Math.round((palG[0] * e0 + palG[1] * e1 + palG[2] * e2) / eSum)
                    bl = Math.round((palB[0] * e0 + palB[1] * e1 + palB[2] * e2) / eSum)
                }
                const h = Math.max(1.5, maxAmp * maxBarH)
                const past = x < width * 0.5
                c.globalAlpha = past ? 0.76 : 0.98
                c.fillStyle = "rgb(" + r + "," + g + "," + bl + ")"
                c.fillRect(x, (height - h) * 0.5, 1, h)
                if (maxAmp > 0.18) {
                    const coreH = Math.max(1, h * (0.32 + 0.18 * (e2 / Math.max(0.01, eSum))))
                    c.globalAlpha = past ? 0.22 : 0.36
                    c.fillStyle = coreCol
                    c.fillRect(x, (height - coreH) * 0.5, 1, coreH)
                }
            }
            c.globalAlpha = 1.0

            // Suggested Phantom Sense cues (electric violet)
            if (t.suggestedCues) {
                for (let s = 0; s < t.suggestedCues.length; ++s) {
                    const sx = px(t.suggestedCues[s].frame)
                    if (sx >= 0 && sx <= width) {
                        c.fillStyle = "#9B6DFF"
                        c.fillRect(sx, height * 0.68, 2, height * 0.32)
                    }
                }
            }

            // User-saved hot cues (deck color)
            if (t.cues) {
                for (let q = 0; q < t.cues.length; ++q) {
                    if (t.cues[q] >= 0) {
                        const cx = px(t.cues[q])
                        if (cx >= 0 && cx <= width) {
                            c.fillStyle = deckColor
                            c.fillRect(cx, 0, 2, height * 0.55)
                            c.fillRect(cx - 2, 0, 6, 4)
                        }
                    }
                }
            }

            // Center fixed playhead
            c.fillStyle = "#F1F3F7"
            c.fillRect(width / 2 - 1, 0, 2, height)
        }

        MouseArea {
            anchors.fill: parent
            property real startX: 0
            property real startFrac: 0
            onPressed: m => {
                startX = m.x
                startFrac = (trackInfo && trackInfo.count > 0) ? (trackInfo.frame / trackInfo.count) : 0
            }
            onPositionChanged: m => {
                if (pressed && width > 0 && trackInfo && trackInfo.count > 0 && (trackInfo.speed || 0) > 0) {
                    const spanFrac = (10 * (trackInfo.rate || 48000) * (trackInfo.speed || 1.0) / Math.max(1, root.waveZoom)) / trackInfo.count
                    const target = Math.max(0, Math.min(1, startFrac - ((m.x - startX) / width) * spanFrac))
                    studio.perform({ id: deckId, op: "seek", value: target })
                }
            }
        }
    }

    // Reusable Deck Panel (adapts cleanly to Landscape, Dual-Portrait & Narrow-Portrait)
    component DeckPane: Rectangle {
        id: pane
        required property int deckId
        required property var info
        required property color accent
        property bool compact: false
        property int padMode: 0 // 0=Cues, 1=Loops, 2=FX, 3=Sampler, 4=Stems (N/A)

        readonly property var padModeNames: ["CUES", "LOOPS", "FX", "SMPL", "STEMS (N/A)"]
        readonly property var loopSizes: [1, 2, 4, 8, 16, 32, 0.5, 0.25]
        readonly property var samplerNames: ["Air Horn", "Sub Drop", "Siren", "Riser", "Scratch", "Clap", "Kick", "Hi-Hat"]
        readonly property var fxNames: ["Echo 1/2", "Echo 1", "Dub 3/4", "LP Sweep", "HP Sweep", "Half Spd", "Back 2b", "FX Off"]

        color: "#111422"
        radius: 10
        border.width: 1
        border.color: info && info.playing ? accent : "#252B42"
        clip: true

        ColumnLayout {
            anchors.fill: parent
            anchors.margins: pane.compact ? 4 : 8
            spacing: pane.compact ? 4 : 7

            // Track Info Header: Deck Badge + Title + BPM + Key + Elapsed/Remaining
            RowLayout {
                Layout.fillWidth: true
                spacing: 6

                Rectangle {
                    width: 24; height: 24; radius: 6
                    color: pane.accent
                    Text {
                        anchors.centerIn: parent
                        text: pane.deckId === 0 ? "A" : "B"
                        color: "#090B13"; font.bold: true; font.pixelSize: 13
                    }
                    MouseArea { anchors.fill: parent; onClicked: root.openLibrary() }
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 1
                    Label {
                        Layout.fillWidth: true
                        text: (pane.info && pane.info.name) ? pane.info.name : ("Load Deck " + (pane.deckId === 0 ? "A" : "B"))
                        color: "#F1F3F7"; font.bold: true; font.pixelSize: 12; elide: Text.ElideRight
                    }
                    RowLayout {
                        spacing: 6
                        Label {
                            text: (pane.info && pane.info.ready && pane.info.bpm > 0)
                                ? (Number(pane.info.bpm * (pane.info.speed || 1)).toFixed(1) + " BPM")
                                : "— BPM"
                            color: pane.accent; font.bold: true; font.pixelSize: 11
                        }
                        Label {
                            visible: !!(pane.info && (pane.info.camelot || pane.info.key))
                            text: pane.info ? (pane.info.camelot || pane.info.key || "") : ""
                            color: "#9B6DFF"; font.bold: true; font.pixelSize: 11
                        }
                        Label {
                            text: (pane.info && pane.info.ready)
                                ? (root.fmtClock(pane.info.frame, pane.info.rate) + " / " + root.fmtRemain(pane.info.frame, pane.info.count, pane.info.rate))
                                : "0:00 / -0:00"
                            color: "#9099B0"; font.pixelSize: 10
                        }
                        Label {
                            visible: !!(pane.info && pane.info.ready)
                            text: (pane.info && pane.info.gridConfirmed) ? "GRID ✓" : "EST"
                            color: (pane.info && pane.info.gridConfirmed) ? "#22C55E" : "#9099B0"
                            font.pixelSize: 9; font.bold: true
                        }
                    }
                }

                Button {
                    text: "♫"
                    implicitWidth: 34; implicitHeight: 28
                    onClicked: root.openLibrary()
                }
            }

            // Platter + Channel Level Meter Row
            RowLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                spacing: 8

                // Dark obsidian channel level meter (never white!)
                Rectangle {
                    Layout.preferredWidth: 10
                    Layout.fillHeight: true
                    Layout.maximumHeight: 140
                    Layout.alignment: Qt.AlignVCenter
                    radius: 5
                    color: "#080A12"
                    border.color: "#252B42"
                    Rectangle {
                        anchors.left: parent.left; anchors.right: parent.right; anchors.bottom: parent.bottom
                        anchors.margins: 1
                        radius: 4
                        height: Math.max(0, (parent.height - 2) * Math.min(1, (pane.info && pane.info.peak) ? pane.info.peak : 0))
                        color: (pane.info && pane.info.peak > 0.92) ? "#EF4444" : pane.accent
                    }
                }

                Item {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.minimumHeight: pane.compact ? 96 : 120

                    Platter {
                        anchors.centerIn: parent
                        width: Math.min(parent.width, parent.height)
                        height: width
                        info: pane.info
                        prefs: root.prefs
                        accent: pane.accent
                        synced: !!(pane.info && pane.info.syncState >= 2)
                        onGesture: (frame, bend, drag) => studio.perform({ op: "wheel", id: pane.deckId, value: frame, bend: bend, drag: drag })
                    }
                }
            }

            // Transport Controls (Play/Pause, Cue, Real Sync State, Loop 4)
            RowLayout {
                Layout.fillWidth: true
                spacing: 4

                Button {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    implicitHeight: 36
                    text: (pane.info && pane.info.playing) ? "PAUSE" : "PLAY"
                    enabled: !!(pane.info && pane.info.ready)
                    highlighted: !!(pane.info && pane.info.playing)
                    onClicked: studio.action(pane.deckId, 1)
                }
                Button {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    implicitHeight: 36
                    text: "CUE"
                    objectName: "phantomLegacyTransportCue" + pane.deckId
                    property double cueToken: 0
                    highlighted: !!(pane.info && pane.info.transportCueHeld)
                    enabled: !!(pane.info && pane.info.ready) && !studio.controlsLocked && studio.linkState().role !== "client"
                    function releaseCue() {
                        if (cueToken !== 0) { const token = cueToken; cueToken = 0; studio.transportCue(pane.deckId, false, token) }
                    }
                    onPressed: cueToken = studio.transportCue(pane.deckId, true, 0)
                    onReleased: releaseCue()
                    onCanceled: releaseCue()
                    onEnabledChanged: if (!enabled) releaseCue()
                    onVisibleChanged: if (!visible) releaseCue()
                    Component.onDestruction: releaseCue()
                }
                Button {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    implicitHeight: 36
                    text: root.syncButtonText(pane.info)
                    enabled: !!(pane.info && pane.info.ready)
                    highlighted: !!(pane.info && pane.info.syncState >= 2)
                    onClicked: studio.perform({ id: pane.deckId, op: "match" })
                }
                Button {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    implicitHeight: 36
                    text: (pane.info && pane.info.loop) ? "EXIT" : "LOOP 4"
                    enabled: !!(pane.info && pane.info.ready)
                    highlighted: !!(pane.info && pane.info.loop)
                    onClicked: studio.perform({ id: pane.deckId, op: "loop", k: 4 })
                }
            }

            // Single Pad Mode Selector + 2x4 Pad Bank (distinguishes Empty, Suggested, Saved)
            RowLayout {
                Layout.fillWidth: true
                spacing: 4

                Button {
                    implicitWidth: 68
                    implicitHeight: 28
                    text: pane.padModeNames[pane.padMode]
                    onClicked: pane.padMode = (pane.padMode + 1) % pane.padModeNames.length
                }
                Button {
                    text: "SLIP"
                    implicitHeight: 28
                    highlighted: !!(pane.info && pane.info.slipMode)
                    onClicked: studio.perform({ id: pane.deckId, op: "slip", value: (pane.info && pane.info.slipMode) ? 0 : 1 })
                }
                Button {
                    text: "MT"
                    implicitHeight: 28
                    highlighted: !!(pane.info && pane.info.keyLock)
                    onClicked: studio.perform({ id: pane.deckId, op: "keyLock", value: (pane.info && pane.info.keyLock) ? 0 : 1 })
                }
                Button {
                    text: "PFL"
                    implicitHeight: 28
                    highlighted: !!(pane.info && pane.info.pfl)
                    onClicked: studio.perform({ id: pane.deckId, op: "pfl", value: (pane.info && pane.info.pfl) ? 0 : 1 })
                }
            }

            // Honest Stems Unavailable banner when Stems mode selected (never fakes stems with EQ)
            Rectangle {
                visible: pane.padMode === 4
                Layout.fillWidth: true
                implicitHeight: 62
                radius: 6
                color: "#0D101B"
                border.color: "#252B42"
                Label {
                    anchors.centerIn: parent
                    width: parent.width - 16
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                    text: "Stems unavailable — disabled until a verified local stem separation model is installed."
                    color: "#9099B0"
                    font.pixelSize: 11
                }
            }

            GridLayout {
                visible: pane.padMode !== 4
                Layout.fillWidth: true
                columns: 4
                columnSpacing: 4
                rowSpacing: 4

                Repeater {
                    model: 8
                    Button {
                        required property int index
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        implicitHeight: pane.compact ? 30 : 34
                        readonly property bool fxLit: pane.padMode === 2 && index < 6 && pane.info && pane.info.fxSlot === index
                        readonly property bool fxQueued: pane.padMode === 2 && pane.info && ((index < 6 && pane.info.fxPendingSlot === index) || (index === 6 && !!pane.info.backJumpPending))
                        ToolTip.visible: hovered && pane.padMode === 2 && (index < 6 || index === 6)
                        ToolTip.text: index === 5 ? "Vinyl half speed; Key Lock off, base tempo at least 1×. FX Off restores base." : index === 6 ? (pane.info && pane.info.backJumpResult === 4 ? "Jump unavailable; retry when earlier audio is cached" : "Jump back two beats (known tempo and enough history)") : index === 2 ? "3/4 beat filtered delay" :
                            (index === 3 || index === 4 ? "Four-beat sweep; holds until FX Off" : "Beat-based delay")
                        enabled: pane.padMode !== 2 || (studio.linkState().role !== "client" && (index === 7 || ((index < 6 || index === 6) && pane.info && (index === 6 ? !!pane.info.padFxBack : !!pane.info[["padFxHalf","padFxWhole","padFxDub","padFxLp","padFxHp","padFxHalfSpeed"][index]]) && !studio.controlsLocked && !studio.safeMode)))
                        readonly property bool isSavedCue: pane.padMode === 0 && !!(pane.info && (pane.info.cueMask & (1 << index)))
                        readonly property bool hasSuggestedCue: pane.padMode === 0 && !isSavedCue && !!(pane.info && pane.info.suggestedCues && index < pane.info.suggestedCues.length)

                        text: pane.padMode === 0
                            ? (isSavedCue ? ("CUE " + (index + 1)) : (hasSuggestedCue ? pane.info.suggestedCues[index].label : ("+ " + (index + 1))))
                            : (pane.padMode === 1 ? ("L " + pane.loopSizes[index])
                            : (pane.padMode === 2 ? pane.fxNames[index] + (index === 5 && pane.info && pane.info.keyLock ? "\nKey Off" : index === 5 && pane.info && Number(pane.info.baseSpeed || 1)<1 ? "\n≥1×" : "") + (fxQueued ? "…" : (index === 6 && pane.info && pane.info.backJumpResult === 4 ? "\nRetry" : "")) : pane.samplerNames[index]))

                        background: Rectangle {
                            radius: 6
                            color: isSavedCue || fxLit ? Qt.darker(pane.accent, 1.8)
                                 : (hasSuggestedCue ? "#1D1536" : "#141826")
                            border.width: isSavedCue || hasSuggestedCue ? 1.5 : 1
                            border.color: isSavedCue ? pane.accent : (hasSuggestedCue ? "#9B6DFF" : "#252B42")
                        }
                        contentItem: Text {
                            text: parent.text
                            color: isSavedCue ? "#F1F3F7" : (hasSuggestedCue ? "#D8C4FF" : "#9099B0")
                            font.pixelSize: 10
                            font.bold: isSavedCue || hasSuggestedCue
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                            elide: Text.ElideRight
                        }

                        onClicked: {
                            if (pane.padMode === 0) {
                                if (hasSuggestedCue && pane.info && pane.info.count > 0) {
                                    // Jump to suggested Phantom Sense point cleanly without overwriting saved cues
                                    studio.perform({ id: pane.deckId, op: "seek", value: pane.info.suggestedCues[index].frame / pane.info.count })
                                } else {
                                    studio.perform({ id: pane.deckId, op: "pad", k: index })
                                }
                            } else if (pane.padMode === 1) {
                                studio.perform({ id: pane.deckId, op: "loop", k: Math.max(1, Math.round(pane.loopSizes[index])) })
                            } else if (pane.padMode === 2) {
                                if (index < 6 || index === 6 || index === 7) studio.perform({ id: pane.deckId, op: "padFx", k: index })
                            } else if (pane.padMode === 3) {
                                studio.triggerSampler(index)
                            }
                        }
                        onPressAndHold: {
                            if (pane.padMode === 0 && isSavedCue) studio.perform({ id: pane.deckId, op: "clearCue", k: index })
                        }
                    }
                }
            }
        }
    }

    // ==================== MAIN RESPONSIVE COLUMN ====================
    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 6
        spacing: 6

        // Compact Context Strip: Focused-deck switcher (narrow portrait) + Phantom Sense pill + Demo quick-load
        RowLayout {
            Layout.fillWidth: true
            spacing: 6

            // Narrow-portrait Deck A / Deck B switcher keeping unfocused deck's live status visible
            RowLayout {
                visible: root.isNarrowPortrait
                Layout.fillWidth: true
                spacing: 4

                Button {
                    Layout.fillWidth: true
                    implicitHeight: 32
                    highlighted: root.focusedDeck === 0
                    text: "A · " + ((root.deckA && root.deckA.ready)
                        ? ((root.deckA.playing ? "▶ " : "❚❚ ") + (root.deckA.bpm > 0 ? Number(root.deckA.bpm * (root.deckA.speed || 1)).toFixed(0) : "— BPM"))
                        : "Empty")
                    onClicked: root.focusedDeck = 0
                }
                Button {
                    Layout.fillWidth: true
                    implicitHeight: 32
                    highlighted: root.focusedDeck === 1
                    text: "B · " + ((root.deckB && root.deckB.ready)
                        ? ((root.deckB.playing ? "▶ " : "❚❚ ") + (root.deckB.bpm > 0 ? Number(root.deckB.bpm * (root.deckB.speed || 1)).toFixed(0) : "— BPM"))
                        : "Empty")
                    onClicked: root.focusedDeck = 1
                }
            }

            Item { visible: !root.isNarrowPortrait; Layout.fillWidth: true }

            Button {
                implicitHeight: 30
                text: "♫ Demo"
                visible: !(root.deckA && root.deckA.ready && root.deckB && root.deckB.ready)
                onClicked: studio.loadDemoTracks()
            }

            // Contextual Phantom Sense indicator (electric violet)
            Button {
                implicitHeight: 30
                highlighted: root.senseOpen || root.alerts.length > 0
                text: root.alerts.length > 0
                    ? ("✦ Sense (" + root.alerts.length + ")")
                    : (root.previewDeck >= 0 ? "✦ Sense · PFL" : "✦ Sense")
                onClicked: {
                    root.senseOpen = !root.senseOpen
                    if (root.senseOpen) {
                        root.mixerOpen = false
                        root.recs = studio.smartRecommendations(root.focusedDeck)
                        root.plan = studio.smartTransitionPlan(0, 1)
                    }
                }
            }
        }

        // Single-line Deduplicated Actionable Alert Banner (only when a real engine warning exists)
        Rectangle {
            visible: root.alerts.length > 0
            Layout.fillWidth: true
            implicitHeight: 30
            radius: 6
            color: (root.alerts.length > 0 && root.alerts[0].severity === "danger") ? "#3B1119" : "#22193B"
            border.color: (root.alerts.length > 0 && root.alerts[0].severity === "danger") ? "#EF4444" : "#9B6DFF"

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 8; anchors.rightMargin: 6
                spacing: 6
                Label {
                    Layout.fillWidth: true
                    text: root.alerts.length > 0 ? root.alerts[0].text : ""
                    color: "#F1F3F7"
                    font.pixelSize: 11
                    elide: Text.ElideRight
                }
                Button {
                    implicitHeight: 22; implicitWidth: 26
                    text: "×"
                    onClicked: if (root.alerts.length > 0) studio.dismissAlert(root.alerts[0].id)
                }
            }
        }

        // Stacked Beat-Aligned Waveforms (top in portrait; centered in landscape)
        Rectangle {
            visible: root.isPortrait
            Layout.fillWidth: true
            Layout.preferredHeight: Math.max(76, Math.min(116, root.height * 0.16))
            radius: 8
            color: "#080A12"
            border.color: "#252B42"
            clip: true

            ColumnLayout {
                anchors.fill: parent
                spacing: 1
                WaveLane { Layout.fillWidth: true; Layout.fillHeight: true; deckId: 0; trackInfo: root.deckA; deckColor: root.colorA }
                Rectangle { Layout.fillWidth: true; height: 1; color: "#252B42" }
                WaveLane { Layout.fillWidth: true; Layout.fillHeight: true; deckId: 1; trackInfo: root.deckB; deckColor: root.colorB }
            }
            Row {
                anchors.right: parent.right; anchors.top: parent.top; anchors.margins: 4; spacing: 3
                Button { implicitWidth: 26; implicitHeight: 22; text: "−"; onClicked: root.waveZoom = Math.max(1, root.waveZoom / 2) }
                Button { implicitWidth: 26; implicitHeight: 22; text: "+"; onClicked: root.waveZoom = Math.min(8, root.waveZoom * 2) }
            }
        }

        // ==================== ADAPTIVE DECK STAGE ====================
        // 1. Landscape: Deck A | Central Dual Waveforms | Deck B
        RowLayout {
            visible: !root.isPortrait
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 6

            DeckPane {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumWidth: 0
                Layout.preferredWidth: 40
                deckId: 0
                info: root.deckA
                accent: root.colorA
                compact: root.isCompactLandscape
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumWidth: 0
                Layout.preferredWidth: 20
                radius: 8
                color: "#080A12"
                border.color: "#252B42"
                clip: true

                ColumnLayout {
                    anchors.fill: parent
                    spacing: 2
                    WaveLane { Layout.fillWidth: true; Layout.fillHeight: true; deckId: 0; trackInfo: root.deckA; deckColor: root.colorA }
                    Rectangle { Layout.fillWidth: true; height: 2; color: "#252B42" }
                    WaveLane { Layout.fillWidth: true; Layout.fillHeight: true; deckId: 1; trackInfo: root.deckB; deckColor: root.colorB }
                }
                Row {
                    anchors.right: parent.right; anchors.top: parent.top; anchors.margins: 4; spacing: 3
                    Button { implicitWidth: 26; implicitHeight: 22; text: "−"; onClicked: root.waveZoom = Math.max(1, root.waveZoom / 2) }
                    Button { implicitWidth: 26; implicitHeight: 22; text: "+"; onClicked: root.waveZoom = Math.min(8, root.waveZoom * 2) }
                }
            }

            DeckPane {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumWidth: 0
                Layout.preferredWidth: 40
                deckId: 1
                info: root.deckB
                accent: root.colorB
                compact: root.isCompactLandscape
            }
        }

        // 2. Portrait: Narrow Focused-Deck OR Dual-Portrait Side-by-Side
        RowLayout {
            visible: root.isPortrait
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 6

            DeckPane {
                visible: !root.isNarrowPortrait || root.focusedDeck === 0
                Layout.fillWidth: true
                Layout.fillHeight: true
                deckId: 0
                info: root.deckA
                accent: root.colorA
                compact: true
            }
            DeckPane {
                visible: !root.isNarrowPortrait || root.focusedDeck === 1
                Layout.fillWidth: true
                Layout.fillHeight: true
                deckId: 1
                info: root.deckB
                accent: root.colorB
                compact: true
            }
        }

        // ==================== PERSISTENT CROSSFADER & MASTER METER ====================
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: 46
            radius: 8
            color: "#111422"
            border.color: "#252B42"

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 8; anchors.rightMargin: 8
                spacing: 8

                Button {
                    text: root.mixerOpen ? "Close Mixer" : "Mixer"
                    highlighted: root.mixerOpen
                    implicitHeight: 34
                    onClicked: {
                        root.mixerOpen = !root.mixerOpen
                        if (root.mixerOpen) root.senseOpen = false
                    }
                }

                Label { text: "A"; color: root.colorA; font.bold: true }
                Slider {
                    id: xfader
                    Layout.fillWidth: true
                    from: 0; to: 1
                    value: studio.value(0)
                    onMoved: studio.perform({ id: 4, op: "level", k: 0, value: value })
                }
                Label { text: "B"; color: root.colorB; font.bold: true }

                // Dark obsidian Master Peak Meter (never white!) + Clip indicator
                RowLayout {
                    spacing: 4
                    Rectangle {
                        width: root.width < 380 ? 44 : 74
                        height: 12
                        radius: 6
                        color: "#080A12"
                        border.color: "#252B42"
                        Rectangle {
                            anchors.left: parent.left; anchors.top: parent.top; anchors.bottom: parent.bottom
                            anchors.margins: 1
                            radius: 5
                            width: Math.max(0, (parent.width - 2) * Math.min(1, Math.max(0, ((root.diag.masterTruePeak || 0) + 0.0))))
                            color: (root.diag.clippingEvents || 0) > 0 ? "#EF4444" : "#22C55E"
                        }
                    }
                    Rectangle {
                        visible: (root.diag.clippingEvents || 0) > 0
                        width: 10; height: 10; radius: 5
                        color: "#EF4444"
                    }
                }
            }
        }
    }

    // ==================== CONTEXTUAL MIXER DRAWER (NO PLAYBACK INTERRUPTION) ====================
    Rectangle {
        visible: root.mixerOpen
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.leftMargin: 8; anchors.rightMargin: 8; anchors.bottomMargin: 56
        height: Math.min(parent.height - 96, 300)
        radius: 12
        color: "#F2111422"
        border.color: "#9B6DFF"
        z: 20

        ScrollView {
            anchors.fill: parent
            anchors.margins: 10
            contentWidth: availableWidth

            ColumnLayout {
                width: parent.width
                spacing: 8

                RowLayout {
                    Layout.fillWidth: true
                    Label { text: "MIXER — EQ, GAIN, FILTER & HEADPHONE CUE"; color: "#9B6DFF"; font.bold: true; Layout.fillWidth: true }
                    Button { text: "Close"; onClicked: root.mixerOpen = false }
                }

                GridLayout {
                    Layout.fillWidth: true
                    columns: root.width < 520 ? 1 : 2
                    columnSpacing: 12; rowSpacing: 8

                    Repeater {
                        model: 2
                        Rectangle {
                            required property int index
                            Layout.fillWidth: true
                            implicitHeight: chCol.implicitHeight + 16
                            radius: 8; color: "#0D101B"
                            border.color: index === 0 ? root.colorA : root.colorB

                            ColumnLayout {
                                id: chCol
                                anchors.fill: parent; anchors.margins: 8; spacing: 4
                                Label { text: index === 0 ? "DECK A CHANNEL" : "DECK B CHANNEL"; color: index === 0 ? root.colorA : root.colorB; font.bold: true }
                                RowLayout { Label { text: "Vol"; color: "#9099B0"; Layout.preferredWidth: 36 } Slider { Layout.fillWidth: true; from: 0; to: 1; value: studio.value(2 + index * 4); onMoved: studio.perform({ id: 4, op: "level", k: 2 + index * 4, value: value }) } }
                                RowLayout { Label { text: "Low"; color: "#9099B0"; Layout.preferredWidth: 36 } Slider { Layout.fillWidth: true; from: 0; to: 2; value: studio.value(3 + index * 4); onMoved: studio.perform({ id: 4, op: "level", k: 3 + index * 4, value: value }) } }
                                RowLayout { Label { text: "Mid"; color: "#9099B0"; Layout.preferredWidth: 36 } Slider { Layout.fillWidth: true; from: 0; to: 2; value: studio.value(4 + index * 4); onMoved: studio.perform({ id: 4, op: "level", k: 4 + index * 4, value: value }) } }
                                RowLayout { Label { text: "High"; color: "#9099B0"; Layout.preferredWidth: 36 } Slider { Layout.fillWidth: true; from: 0; to: 2; value: studio.value(5 + index * 4); onMoved: studio.perform({ id: 4, op: "level", k: 5 + index * 4, value: value }) } }
                                RowLayout { Label { text: "Filt"; color: "#9099B0"; Layout.preferredWidth: 36 } Slider { Layout.fillWidth: true; from: -1; to: 1; value: (index === 0 ? root.deckA.filter : root.deckB.filter) || 0; onMoved: studio.perform({ id: index, op: "filter", value: value }) } }
                                RowLayout { Label { text: "Gain"; color: "#9099B0"; Layout.preferredWidth: 36 } Slider { Layout.fillWidth: true; from: 0.25; to: 1.75; value: (index === 0 ? root.deckA.trim : root.deckB.trim) || 1.0; onMoved: studio.perform({ id: index, op: "trim", value: value }) } }
                            }
                        }
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    Label { text: "Master"; color: "#F1F3F7" }
                    Slider { Layout.fillWidth: true; from: 0; to: 1.2; value: studio.value(1); onMoved: studio.perform({ id: 4, op: "level", k: 1, value: value }) }
                    Button { text: studio.splitCue() ? "Split Cue: ON" : "Split Cue"; highlighted: studio.splitCue(); onClicked: studio.setSplitCue(!studio.splitCue()) }
                }
            }
        }
    }

    // ==================== CONTEXTUAL PHANTOM SENSE ASSISTANT SHEET ====================
    Rectangle {
        visible: root.senseOpen
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.margins: 8
        anchors.bottomMargin: 56
        width: Math.min(parent.width - 16, 400)
        radius: 12
        color: "#F5111422"
        border.color: "#9B6DFF"
        z: 22

        ScrollView {
            anchors.fill: parent
            anchors.margins: 10
            contentWidth: availableWidth

            ColumnLayout {
                width: parent.width
                spacing: 10

                RowLayout {
                    Layout.fillWidth: true
                    Label { text: "✦ PHANTOM SENSE"; color: "#9B6DFF"; font.bold: true; font.pixelSize: 15; Layout.fillWidth: true }
                    Button { text: "Close"; onClicked: root.senseOpen = false }
                }

                // Operating Level: Manual / Assisted / Automatic
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 4
                    Button { Layout.fillWidth: true; text: "Manual"; highlighted: root.smartModeVal === 0; onClicked: { studio.setSmartMode(0); root.refreshAll() } }
                    Button { Layout.fillWidth: true; text: "Assisted"; highlighted: root.smartModeVal === 1; onClicked: { studio.setSmartMode(1); root.refreshAll() } }
                    Button { Layout.fillWidth: true; text: "AutoMix"; highlighted: root.smartModeVal === 2; onClicked: { studio.setSmartMode(2); root.refreshAll() } }
                }

                // Transition Assistant + Private Headphone Preview
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: trCol.implicitHeight + 14
                    radius: 8; color: "#0D101B"; border.color: "#252B42"
                    ColumnLayout {
                        id: trCol
                        anchors.fill: parent; anchors.margins: 7; spacing: 5
                        Label {
                            text: "TRANSITION PLAN (A → B) · " + ((root.deckA && root.deckA.gridConfirmed && root.deckB && root.deckB.gridConfirmed) ? "Confirmed Grids" : "Estimated Grids")
                            color: "#9B6DFF"; font.bold: true; font.pixelSize: 11
                        }
                        Label {
                            Layout.fillWidth: true; wrapMode: Text.Wrap; color: "#F1F3F7"; font.pixelSize: 11
                            text: "Style: " + (root.plan.style || "Blend") + " · " + (root.plan.bars || 8) + " bars (" + Number(root.plan.durationSec || 0).toFixed(1) + "s)" +
                                  (root.plan.suggestedExit !== undefined ? (" · Exit @" + Number(root.plan.suggestedExit).toFixed(1) + "s") : "") +
                                  "\n" + (root.plan.eqAdvice || "Balance low-end smoothly across decks.")
                        }
                        Label {
                            visible: !!(root.plan.vocalCollision || root.plan.bassCollision || root.plan.gridWarning)
                            Layout.fillWidth: true; wrapMode: Text.Wrap; color: "#F59E0B"; font.pixelSize: 11
                            text: (root.plan.vocalCollision ? "⚠ Vocal conflict risk  " : "") +
                                  (root.plan.bassCollision ? "⚠ Bass overlap  " : "") +
                                  (root.plan.gridWarning ? "⚠ Uncertain tempo grid" : "")
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            Button {
                                Layout.fillWidth: true
                                text: root.previewDeck >= 0 ? "Stop Cue Preview" : "Preview in Headphones Only"
                                highlighted: root.previewDeck >= 0
                                onClicked: {
                                    if (root.previewDeck >= 0) studio.stopTransitionPreview()
                                    else studio.startTransitionPreview(0, 1)
                                    root.refreshAll()
                                }
                            }
                        }
                    }
                }

                // Beat-Grid Manual Correction (never overwritten by background analysis)
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: grCol.implicitHeight + 14
                    radius: 8; color: "#0D101B"; border.color: "#252B42"
                    ColumnLayout {
                        id: grCol
                        anchors.fill: parent; anchors.margins: 7; spacing: 5
                        Label { text: "BEAT-GRID CORRECTION (DECK " + (root.focusedDeck === 0 ? "A" : "B") + ")"; color: "#9B6DFF"; font.bold: true; font.pixelSize: 11 }
                        Flow {
                            Layout.fillWidth: true; spacing: 4
                            Button { text: "½× BPM"; onClicked: studio.halfBpm(root.focusedDeck) }
                            Button { text: "2× BPM"; onClicked: studio.doubleBpm(root.focusedDeck) }
                            Button { text: "Downbeat Here"; onClicked: studio.setDownbeatHere(root.focusedDeck) }
                            Button { text: "-10ms"; onClicked: studio.nudgeGrid(root.focusedDeck, -10) }
                            Button { text: "+10ms"; onClicked: studio.nudgeGrid(root.focusedDeck, 10) }
                        }
                    }
                }

                // Top-3 Recommended Next Tracks
                Label { text: "NEXT TRACK SUGGESTIONS (UP TO 3)"; color: "#9B6DFF"; font.bold: true; font.pixelSize: 11 }
                Label {
                    visible: root.recs.length === 0
                    text: "Import or scan local tracks in Library to receive local harmonic & BPM suggestions."
                    color: "#9099B0"; wrapMode: Text.Wrap; Layout.fillWidth: true; font.pixelSize: 11
                }
                Repeater {
                    model: root.recs
                    Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: recCol.implicitHeight + 12
                        radius: 8; color: "#0D101B"; border.color: "#252B42"
                        ColumnLayout {
                            id: recCol
                            anchors.fill: parent; anchors.margins: 6; spacing: 4
                            Label {
                                Layout.fillWidth: true; elide: Text.ElideRight; font.bold: true; color: "#F1F3F7"; font.pixelSize: 12
                                text: (modelData.name || "Track") + " · " + (modelData.bpm > 0 ? Number(modelData.bpm).toFixed(1) + " BPM " : "— BPM ") + (modelData.camelot || "")
                            }
                            Label {
                                Layout.fillWidth: true; wrapMode: Text.Wrap; color: "#9099B0"; font.pixelSize: 10
                                text: modelData.reason || ""
                            }
                            RowLayout {
                                spacing: 4
                                Button { text: "Load A"; onClicked: studio.openTrack(0, modelData.path) }
                                Button { text: "Load B"; onClicked: studio.openTrack(1, modelData.path) }
                                Item { Layout.fillWidth: true }
                                Button { text: "Dismiss"; onClicked: { studio.dismissRecommendation(modelData.path); root.recs = studio.smartRecommendations(root.focusedDeck) } }
                            }
                        }
                    }
                }
            }
        }
    }
}
