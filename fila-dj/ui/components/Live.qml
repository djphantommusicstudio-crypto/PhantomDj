import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts

Rectangle {
    id: liveView
    required property var prefs
    property var theme: defaultTheme
    signal desk()
    signal link()
    signal workspaceRequested(int workspace)
    signal libraryRequested()
    signal settingsRequested()
    property bool desktopLayoutAllowed: false
    property url desktopBrandSource: ""
    color: th.bg

    // Self-contained Spectre fallback so legacy compatibility shells (e.g. Main.qml)
    // that do not pass an external PhantomTheme instance still render with zero warnings.
    QtObject {
        id: defaultTheme
        readonly property string activeId: "spectre"
        readonly property color bg: "#090A0F"
        readonly property color surface: "#12141E"
        readonly property color surfaceRaised: "#191C2A"
        readonly property color controlBg: "#1A1E2B"
        readonly property color controlPressed: "#282E42"
        readonly property color border: "#272C40"
        readonly property color borderStrong: "#3D4561"
        readonly property color textPrimary: "#F1F3F7"
        readonly property color textSecondary: "#B5BDD0"
        readonly property color textMuted: "#8793A8"
        readonly property color accent: "#9B6DFF"
        readonly property color accentSecondary: "#DFC08E"
        readonly property color deckA: "#9B6DFF"
        readonly property color deckB: "#DFC08E"
        readonly property color playDeckA: "#8B5CF6"
        readonly property color playDeckB: "#C9A46B"
        readonly property color playText: "#090A0F"
        readonly property color syncActive: "#34D399"
        readonly property color cueAccent: "#DFC08E"
        readonly property color loopActive: "#34D399"
        readonly property color keyLockActive: "#9B6DFF"
        readonly property color waveBg: "#08090E"
        readonly property color waveOverviewBg: "#0C0E16"
        readonly property var waveAR: [139, 196, 243]
        readonly property var waveAG: [92, 181, 232]
        readonly property var waveAB: [246, 253, 210]
        readonly property var waveBR: [217, 231, 245]
        readonly property var waveBG: [167, 202, 240]
        readonly property var waveBB: [96, 155, 255]
        readonly property color waveCoreA: "#EDE9FE"
        readonly property color waveCoreB: "#FEF3C7"
        readonly property color beatGridDownbeat: "#4A526B"
        readonly property color beatGrid: "#1E2333"
        readonly property color playheadLine: "#F8FAFC"
        readonly property bool padSolidCueFill: false
        readonly property var cuePalette: ["#9B6DFF", "#DFC08E", "#4CC9F0", "#E47B86", "#34D399", "#C4B5FD", "#F59E0B", "#A78BFA"]
        readonly property color meterOff: "#171A24"
        readonly property color meterSafe: "#22C55E"
        readonly property color meterWarn: "#F59E0B"
        readonly property color meterClip: "#EF4444"
        readonly property color danger: "#EF4444"
        readonly property color warning: "#F59E0B"
        readonly property color ok: "#22C55E"
    }
    readonly property var th: theme || defaultTheme

    objectName: "phantomOriginalLive"
    property var audioHardware: studio.hardwareCapsMap()
    property bool externalModalOpen: false
    readonly property bool coveredByOverlay: expanded.visible || library.visible || rename.visible || confirmReplacePlaying.visible || externalModalOpen
    readonly property bool appForeground: Qt.application.state !== Qt.ApplicationSuspended && Qt.application.state !== Qt.ApplicationHidden
    Timer {
        id: hwCapsThrottle
        interval: 400
        repeat: false
        onTriggered: if (liveView.visible && liveView.appForeground) liveView.audioHardware = studio.hardwareCapsMap()
    }
    Connections {
        target: studio
        function onChanged() {
            if (!liveView.visible || !liveView.appForeground) return
            if (!hwCapsThrottle.running) hwCapsThrottle.start()
            liveView.syncAutomateStatus()
            if (liveView.hubOpen) liveView.stateTick = (liveView.stateTick + 1) & 0x7fffffff
        }
        function onLoaded(deck) {
            if (liveView.visible && liveView.appForeground && deck >= 0 && deck < 2) liveView.refreshDeckMedia(deck)
        }
        function onAnalysisReady(deck) {
            if (liveView.visible && liveView.appForeground && deck >= 0 && deck < 2) liveView.refreshDeckMedia(deck)
        }
    }
    property var session: studio.linkState()
    property var remoteState: ({})
    property bool remote: session.role === "client"
    property bool ready: !remote || (session.state === 4 && remoteState.kind === "snapshot" && !!remoteState.decks && remoteState.decks.length >= 2)
    readonly property bool mixerAllowed: ready && (!remote || !!session.allowMixer)
    readonly property bool libraryAllowed: ready && (!remote || !!session.allowLibrary)
    readonly property bool phone: Qt.platform.os === "android"
    // Writable only to let desktop regression tests exercise the Android controls.
    property bool touchMixer: phone
    property int mixerGestureEpoch: 0
    onPortraitChanged: mixerGestureEpoch++
    onHubOpenChanged: {
        mixerGestureEpoch++
        if (hubOpen) {
            syncAutomateStatus()
            stateTick = (stateTick + 1) & 0x7fffffff
        }
    }
    onReadyChanged: mixerGestureEpoch++
    onMixerAllowedChanged: mixerGestureEpoch++
    onCoveredByOverlayChanged: {
        if (!coveredByOverlay) {
            if (waveA) waveA.safeRequestPaint()
            if (waveB) waveB.safeRequestPaint()
            if (phaseSeam) phaseSeam.safeRequestPaint()
            if (strips) {
                for (let i = 0; i < strips.count; ++i) {
                    const s = strips.itemAt(i)
                    if (s && s.repaintOverview) s.repaintOverview()
                }
            }
        } else {
            if (waveA && waveA.stopMotionTimer) waveA.stopMotionTimer()
            if (waveB && waveB.stopMotionTimer) waveB.stopMotionTimer()
            if (phaseSeam && phaseSeam.stopMotionTimer) phaseSeam.stopMotionTimer()
        }
    }
    readonly property var emptyTrack: ({mediaRev:0, waveProvisional:false, count:0,
        frame:0, rate:48000, speed:1, bpm:0, bpmState:"empty", beatFrame:0, playing:false, cues:[],
        cueMask:0, keyLock:false, pfl:false, loop:false, peak:0, syncState:0, syncLabel:"Off"})
    readonly property var emptyMedia: ({mediaRev:0, name:"", key:"", camelot:"", energy:0,
        wave:"", smallWave:"", waveFrameCount:0, cover:"", suggestedCues:[]})
    // Publish both decks together. Repeater.itemAt() is not a QML notify
    // property, so a binding evaluated before delegate creation can stay
    // attached to an empty object indefinitely.
    property var deckSnapshots: [emptyTrack, emptyTrack]
    property var deckMedia: [emptyMedia, emptyMedia]
    property int mediaMetaFetchCount: 0
    property var lastProvisionalWaveMs: [0, 0]
    property bool mediaCacheRemote: false
    function provisionalFetchedAt(i) { return Number(lastProvisionalWaveMs[i] || 0) }
    property string lastHubMixerSig: ""
    property int stateTick: 0

    // Visible Automate status with automatic expiry once idle (never lingers stale).
    property string liveAutomateStatus: ""
    property string lastSeenAutomateRaw: ""
    property bool automateWasActive: false
    Timer {
        id: automateStatusHideTimer
        interval: 5000
        repeat: false
        onTriggered: if (!(liveView.remote ? liveView.autoMixOn : studio.automix())) liveView.liveAutomateStatus = ""
    }
    function syncAutomateStatus() {
        if (!ready || remote) {
            automateStatusHideTimer.stop()
            lastSeenAutomateRaw = ""
            automateWasActive = false
            liveAutomateStatus = ready && remote && autoMixOn ? "Automate active on host" : ""
            return
        }
        const raw = String(studio.automixStatus() || "")
        // Native changed() can arrive before the next deckSnapshots tick.
        // Use the authoritative control-plane flag for the active-to-idle edge.
        const active = studio.automix()
        const wasActive = automateWasActive
        automateWasActive = active
        if (active) {
            automateStatusHideTimer.stop()
            lastSeenAutomateRaw = raw
            liveAutomateStatus = raw.length > 0 ? raw : "Automate running"
            return
        }
        if (wasActive || raw !== lastSeenAutomateRaw) {
            lastSeenAutomateRaw = raw
            liveAutomateStatus = raw
            if (raw.length > 0) automateStatusHideTimer.restart()
            else automateStatusHideTimer.stop()
        }
    }

    function refreshDeckMedia(targetDeck) {
        if (!visible || !appForeground) return
        if (mediaCacheRemote !== liveView.remote) targetDeck = -1
        const cur = deckMedia || [emptyMedia, emptyMedia]
        const next = [cur[0] || emptyMedia, cur[1] || emptyMedia]
        const fetched = [provisionalFetchedAt(0), provisionalFetchedAt(1)]
        let changed = false
        for (let i = 0; i < 2; ++i) {
            if (targetDeck !== undefined && targetDeck >= 0 && targetDeck !== i) continue
            if (liveView.remote) {
                const rd = (liveView.ready && liveView.remoteState.decks && liveView.remoteState.decks[i]) ? liveView.remoteState.decks[i] : null
                const rWave = rd ? String(rd.wave || "") : ""
                const rSmall = rd ? String(rd.smallWave || "") : ""
                const rName = rd ? String(rd.name || "") : ""
                const rKey = rd ? String(rd.key || "") : ""
                const rCover = rd ? String(rd.cover || "") : ""
                // Older remote peers have no static axis; zero deliberately falls back to transport count.
                const axis = rd ? Number(rd.waveFrameCount || 0) : 0
                const rev = rd ? Number(rd.mediaRev || 0) : 0
                const rAxis = isFinite(axis) && axis > 0 ? axis : 0
                const rRev = isFinite(rev) && rev > 0 ? rev : 0
                if (!next[i] || next[i].name !== rName || next[i].key !== rKey ||
                    next[i].cover !== rCover || next[i].wave !== rWave || next[i].smallWave !== rSmall ||
                    next[i].waveFrameCount !== rAxis || next[i].mediaRev !== rRev) {
                    next[i] = {mediaRev: rRev, name: rName, key: rKey, camelot: "", energy: 0,
                               cover: rCover, wave: rWave, smallWave: rSmall, waveFrameCount: rAxis, suggestedCues: []}
                    changed = true
                }
            } else {
                const meta = (typeof studio.deckMediaMeta === "function")
                    ? studio.deckMediaMeta(i)
                    : studio.state(i)
                const incoming = meta || emptyMedia
                const previous = next[i]
                fetched[i] = Date.now()
                mediaMetaFetchCount++
                // Repeated provisional polls must not invalidate the whole
                // waveform cache when the decoder has published no new bins.
                if (mediaCacheRemote !== liveView.remote ||
                    typeof studio.deckMediaMeta !== "function" ||
                    incoming.mediaRev !== previous.mediaRev ||
                    incoming.wave !== previous.wave ||
                    incoming.smallWave !== previous.smallWave ||
                    incoming.waveFrameCount !== previous.waveFrameCount ||
                    incoming.name !== previous.name || incoming.key !== previous.key ||
                    incoming.cover !== previous.cover || incoming.camelot !== previous.camelot ||
                    incoming.energy !== previous.energy) {
                    next[i] = incoming
                    changed = true
                }
            }
        }
        if (changed) liveView.deckMedia = next
        // Record polling time even when the content is identical.
        liveView.lastProvisionalWaveMs = fetched
        liveView.mediaCacheRemote = liveView.remote
    }

    // Match the native engine's deck ownership, not the obsolete assignment=19 constant.
    function deckAllowed(i){ return i >= 0 && i < 4 && ready && (!remote || !!(Number(session.deckMask) & (1 << i))) }
    function closeTopOverlay() {
        if (confirmReplacePlaying.visible) { confirmReplacePlaying.close(); return true }
        if (rename.visible) { rename.close(); return true }
        if (library.visible) { library.close(); return true }
        if (expanded.visible) { expanded.close(); return true }
        if (hubOpen) { hubOpen = false; return true }
        return false
    }
    function closeAllPopups() {
        if (confirmReplacePlaying.visible) confirmReplacePlaying.close()
        if (rename.visible) rename.close()
        if (library.visible) library.close()
        if (expanded.visible) expanded.close()
        hubOpen = false
    }
    function refreshState(){
        if(!strips || !cross || !library) return
        liveView.session = studio.linkState()
        liveView.remoteState = liveView.remote && liveView.session.state === 4 ? studio.linkRemoteState() : ({})
        const next = []
        const hasFastApi = (typeof studio.deckTransportState === "function")
        for(let i=0; i<2; ++i){
            next.push(liveView.remote ?
                (liveView.ready && liveView.remoteState.decks[i] ? liveView.remoteState.decks[i] : liveView.emptyTrack)
                : (hasFastApi ? studio.deckTransportState(i) : studio.state(i)))
        }
        liveView.deckSnapshots = next
        if (liveView.remote || liveView.mediaCacheRemote) {
            // A remote media revision is always zero and cannot be compared
            // to an empty local deck's zero revision after disconnect.
            refreshDeckMedia(-1)
        } else {
            const nowMs = Date.now()
            for (let i = 0; i < 2; ++i) {
                const tr = next[i] || emptyTrack
                const dm = deckMedia[i] || emptyMedia
                const revChanged = Number(tr.mediaRev || 0) !== Number(dm.mediaRev || 0)
                const needsProvisional = !!tr.waveProvisional && (nowMs - provisionalFetchedAt(i)) >= 500
                if (revChanged || needsProvisional) refreshDeckMedia(i)
            }
        }
        if(!cross.pressed && liveView.ready) cross.value = liveView.value(0)
        syncAutomateStatus()
        if(liveView.hubOpen) {
            const sig = [
                Math.round(liveView.value(1) * 1000),
                Math.round(liveView.value(2) * 1000), Math.round(liveView.value(3) * 1000),
                Math.round(liveView.value(4) * 1000), Math.round(liveView.value(5) * 1000),
                Math.round(liveView.value(6) * 1000), Math.round(liveView.value(7) * 1000),
                Math.round(liveView.value(8) * 1000), Math.round(liveView.value(9) * 1000),
                liveView.remote ? Number(liveView.remoteState.curve || 0) : studio.curve(),
                liveView.liveAutomateStatus
            ].join("|")
            if (sig !== liveView.lastHubMixerSig) {
                liveView.lastHubMixerSig = sig
                liveView.stateTick = (liveView.stateTick + 1) & 0x7fffffff
            }
        }
        if(library.opened && liveView.remote && !liveView.libraryAllowed && library.rows.length) library.rows = []
    }
    property int zoom: 1
    // Workstation time scale is measured in source beats, never a cosmetic animation.
    // It stays stable when the rate changes, and both synced decks cover the same beat count.
    function waveSourceSpan(t, beatScale) {
        const rate = Math.max(1, Number(t && t.rate || 48000))
        const z = Math.max(1, Number(liveView.zoom || 1))
        if (!beatScale) return 10 * rate * Math.max(0.1, Number(t && t.speed || 1)) / z
        const bpm = Number(t && t.bpm || 0)
        // No invented 120 BPM grid: unknown tempo uses a calm source-time window.
        return (isFinite(bpm) && bpm > 0 && bpm <= 400 ? 32 * rate * 60 / bpm : 16 * rate) / z
    }
    property int big: -1
    property int selected: 0
    property bool hubOpen: false

    // Keep both decks visible on phones; reserve explicit regions for every control.
    readonly property bool portrait: height > width
    // Desktop workstation geometry is intentionally separate from Android,
    // portrait, remote and short-window controls. All transport actions stay shared.
    readonly property bool desktopWorkstation: desktopLayoutAllowed && Qt.platform.os === "windows" && !remote && !touchMixer && !portrait && ((width >= 1000 && height >= 310) || (width >= 860 && height >= 285))
    readonly property int desktopRail: desktopWorkstation ? 34 : 0
    readonly property int head: desktopWorkstation ? desktopRail + 54 : (portrait ? 84 : Math.round(Math.max(50, Math.min(70, height * 0.165))))
    readonly property int bar: desktopWorkstation ? 30 : (portrait ? 52 : Math.round(Math.max(phone ? 44 : 32, Math.min(44, height * 0.098))))
    readonly property int foot: desktopWorkstation ? 0 : (portrait ? Math.round(Math.max(180, Math.min(212, height * 0.25))) : Math.round(Math.max(phone ? 120 : 94, Math.min(132, height * 0.315))))
    readonly property int midY: head + 3
    readonly property int midH: Math.max(80, height - head - foot - bar - 7)
    readonly property int meterW: portrait ? (phone ? 16 : 12) : Math.max(14, Math.min(20, Math.round(width * 0.022)))
    readonly property int desktopWaveWidth: Math.min(360, Math.round(width * 0.24))
    readonly property int desktopWingW: Math.max(1, Math.round((width-desktopWaveWidth)/2)-36)
    readonly property int desktopPadW: Math.max(110, Math.min(210, Math.round(desktopWingW * .36)))
    readonly property int platterSize: desktopWorkstation
        ? Math.max(90, Math.min(midH-39, desktopWingW-desktopPadW-68, 240))
        : (portrait ? Math.round(Math.min(width * 0.42, midH * 0.55))
        : Math.round(Math.min(midH - 4, width * 0.232)))
    // Desktop-only compact center lanes. The phone, tablet and remote
    // controller use their original responsive layout verbatim.
    readonly property int rawWaveX: portrait ? 6 : meterW + platterSize + 14
    readonly property int rawWaveW: portrait ? Math.max(1, width - 12) : Math.max(80, width - 2 * rawWaveX)
    readonly property bool compactDesktopWaves: desktopWorkstation || (Qt.platform.os === "windows" && !remote && !touchMixer && !portrait && width >= 1000 && midH >= 180 && rawWaveW >= 180)
    readonly property int waveW: desktopWorkstation ? desktopWaveWidth : (compactDesktopWaves ? Math.min(rawWaveW, Math.min(360, Math.round(width * 0.24))) : rawWaveW)
    readonly property int waveX: compactDesktopWaves ? Math.round((width - waveW) / 2) : rawWaveX
    readonly property int waveH: portrait ? Math.max(44, midH - platterSize - 8) : (compactDesktopWaves ? Math.min(midH, 320) : midH)
    readonly property int waveY: compactDesktopWaves ? midY + Math.round((midH-waveH)/2) : midY
    // Vertical lanes are a desktop-only layout, not a separate playback mode.
    readonly property bool verticalWaveforms: !phone && !touchMixer && !portrait && waveW >= 180 && ((desktopWorkstation && waveH >= 155) || (width >= 1000 && waveH >= 180))
    readonly property int wheelY: portrait ? midY + waveH + 5 : midY
    readonly property int wheelH: portrait ? platterSize : midH

    readonly property var cuePalette: th.cuePalette
    readonly property var padFxNames: ["Echo 1/2","Echo 1","Dub 3/4","LP Sweep","HP Sweep","Half Spd","Back 2b","FX Off"]
    readonly property var samplerNames: ["Air Horn","Sub Drop","Siren","Riser","Scratch","Clap","Kick","Hi-Hat"]
    readonly property var primaryTrack: deckSnapshots[0] || emptyTrack
    readonly property bool splitCueOn: !!primaryTrack.splitCue
    readonly property real cueMixVal: primaryTrack.cueMix !== undefined ? primaryTrack.cueMix : 0.25
    readonly property bool autoMixOn: !!primaryTrack.automix
    readonly property bool ghostMixOn: !remote && studio.ghostMixEnabled
    readonly property string automateStatusText: ghostMixOn ? studio.ghostMixStatus : liveAutomateStatus

    function value(k){ return remote ? (ready && remoteState.mixer && remoteState.mixer[k] !== undefined ? Number(remoteState.mixer[k]) : (k === 0 ? 0.5 : 0)) : studio.value(k) }
    function send(i,op,k=0,v=0){
        if(!ready || (i >= 0 && i < 2 && !deckAllowed(i))) return
        if(["level","curve","splitCue","cueMix","automix"].includes(op) && !mixerAllowed) return
        studio.perform({id:i,op:op,k:k,value:v})
        if (op === "automix") syncAutomateStatus()
    }
    function sendWheel(i,frame,bend,drag){
        if(i >= 0 && i < 2 && deckAllowed(i)) studio.perform({op:"wheel",id:i,value:frame,bend:bend,drag:drag})
    }
    function deckTrack(i){ return deckSnapshots[i] || emptyTrack }
    function deckEchoAllowed(i) {
        const t = deckTrack(i)
        return deckAllowed(i) && t.count > 0 && !t.cuePreview && !remote &&
            !studio.safeMode && !studio.controlsLocked && appForeground && !coveredByOverlay
    }
    function deckBpmText(t) {
        if (t && Number(t.bpm) > 0) return (Number(t.bpm) * Number(t.speed || 1)).toFixed(1) + " BPM"
        if (!t || !t.count) return "— BPM"
        if (t.bpmState === "pending" || t.bpmPending) return "Analyzing…"
        if (t.bpmState === "queued") return "BPM queued"
        return "BPM unknown"
    }
    function libraryBpmText(t) {
        if (t && Number(t.bpm) > 0) return Number(t.bpm).toFixed(1) + " BPM"
        return t && t.bpm !== undefined ? "BPM unknown" : "BPM not analyzed"
    }
    function deckMediaFor(i){ return deckMedia[i] || emptyMedia }
    function isSynced(i){ return Number(deckTrack(i).syncState || 0) >= 2 }
    function syncLabel(i){ const st=Number(deckTrack(i).syncState||0); return st===3 ? "SYNC\nPHRASE" : st===2 ? "SYNC\nBEAT" : st===1 ? "SYNC\nBPM" : "SYNC" }
    function syncDescription(i) {
        if (studio.controlsLocked) return "Unlock controls to sync."
        for (const k of [i, 1 - i]) {
            const t = deckTrack(k), name = "Deck " + (k === 0 ? "A" : "B")
            if (!t.count) return name + " needs a loaded track."
            if (!(Number(t.bpm) > 0)) {
                if (t.bpmPending || t.bpmState === "pending") return name + " BPM is analyzing."
                if (t.bpmState === "queued") return name + " BPM analysis is queued."
                return name + " BPM is unknown. Set BPM in Smart."
            }
        }
        return "Match Deck " + (i === 0 ? "A to B" : "B to A") + "."
    }
    function camelotCode(key){
        if(!key) return ""
        let minor = key.endsWith("m")
        let n = ["C","C#","D","Eb","E","F","F#","G","Ab","A","Bb","B"].indexOf(minor ? key.slice(0,-1) : key)
        if(n < 0) return key
        return ((n*7 + (minor ? 4 : 7)) % 12 + 1) + (minor ? "A" : "B")
    }
    function shortClock(frames, rate){
        if(!frames || !rate) return "0:00"
        let s = Math.max(0, Math.floor(frames / rate))
        return Math.floor(s/60) + ":" + String(s%60).padStart(2,"0")
    }
    function commitTrackLoad(deckIdx, path, isRemote, isUrlImport) {
        if (!path || deckIdx < 0 || deckIdx >= 2 || !deckAllowed(deckIdx) || !libraryAllowed || !!isRemote !== remote) return false
        if (isRemote) {
            studio.linkLoadRemoteTrack(deckIdx, path)
            return true
        }
        if (isUrlImport) return studio.load(deckIdx, path)
        return studio.openTrack(deckIdx, path)
    }
    function requestLoadTrack(deckIdx, path, trackLabel, isRemote, isUrlImport) {
        if (!path || deckIdx < 0 || deckIdx >= 2 || !deckAllowed(deckIdx) || !libraryAllowed || !!isRemote !== remote) return false
        // Local loads must not rely on the preceding 30ms UI snapshot.
        const tr = isRemote ? deckTrack(deckIdx) : ((typeof studio.deckTransportState === "function")
            ? studio.deckTransportState(deckIdx) : studio.state(deckIdx))
        if (tr && tr.playing) {
            confirmReplacePlaying.targetDeck = deckIdx
            confirmReplacePlaying.targetPath = path
            confirmReplacePlaying.targetLabel = trackLabel || String(path)
            confirmReplacePlaying.targetRemote = !!isRemote
            confirmReplacePlaying.targetUrlImport = !!isUrlImport
            confirmReplacePlaying.open()
            return false
        }
        return commitTrackLoad(deckIdx, path, !!isRemote, !!isUrlImport)
    }

    Timer {
        interval: 30; running: liveView.visible && liveView.appForeground; repeat: true
        onTriggered: liveView.refreshState()
    }
    Component.onCompleted: if (visible && appForeground) { refreshDeckMedia(-1); refreshState() }
    onVisibleChanged: {
        if (visible && appForeground) { liveView.audioHardware = studio.hardwareCapsMap(); refreshDeckMedia(-1); refreshState() }
        else mixerGestureEpoch++
    }
    onAppForegroundChanged: {
        if (appForeground && visible) { liveView.audioHardware = studio.hardwareCapsMap(); refreshDeckMedia(-1); refreshState() }
        else mixerGestureEpoch++
    }
    Connections {
        target: studio
        function onLinkUpdated() { if(liveView.visible && liveView.appForeground) liveView.refreshState() }
        function onLinkRemoteLibraryUpdated() {
            if(library.opened && liveView.remote && liveView.libraryAllowed) library.rows = studio.linkRemoteLibrary()
        }
        function onCatalogChanged() {
            if (!library.opened || liveView.remote) return
            if (studio.libraryScanning) {
                if (!libraryCatalogThrottle.running) libraryCatalogThrottle.start()
            } else {
                libraryCatalogThrottle.stop()
                library.refreshRows()
            }
        }
        function onLibraryScanChanged() {
            if (library.opened && !liveView.remote && !studio.libraryScanning) {
                libraryCatalogThrottle.stop()
                library.refreshRows()
            }
        }
    }

    component Key: Button {
        property color tint: liveView.th.textSecondary
        property color fill: liveView.th.controlBg
        // Darker active fill guarantees >= 4.5:1 WCAG AA contrast even on bright tints (Ice Deck B, Mono Loop).
        property color activeFill: Qt.darker(tint, 2.25)
        property color activeBorder: tint
        property color idleBorder: liveView.th.border
        property color activeTextColor: "#FFFFFF"
        property int rad: 6
        font.pixelSize: Math.max(9, Math.min(12, height * 0.38))
        font.bold: true
        padding: 2
        contentItem: Text {
            text: parent.text
            color: parent.down ? liveView.th.bg : (parent.highlighted ? parent.activeTextColor : parent.tint)
            font: parent.font
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
            wrapMode: Text.WordWrap
            maximumLineCount: 2
        }
        background: Rectangle {
            radius: parent.rad
            color: parent.down ? parent.tint : (parent.highlighted ? parent.activeFill : parent.fill)
            border.width: 1
            border.color: parent.highlighted ? parent.activeBorder : parent.idleBorder
            opacity: parent.enabled ? 1.0 : 0.42
        }
    }

    component Scope: Canvas {
        id: scope
        required property var dataNow
        required property var mediaNow
        required property int deckId
        property bool overview: false
        property bool vertical: false
        readonly property real timeLength: vertical ? height : width
        readonly property real amplitudeDepth: vertical ? width : height
        readonly property real sourceSpan: overview ? Math.max(1, Number(dataNow && dataNow.count || 1))
            : liveView.waveSourceSpan(dataNow, liveView.desktopWorkstation)
        property int paintCount: 0
        property int paintRequestCount: 0
        readonly property bool desktopMotionBudget: !liveView.phone && !liveView.touchMixer
        property string lastRequestedStaticKey: ""
        property double lastPaintRequestMs: 0
        property string overviewColumnKey: ""
        property var overviewColumns: []
        property int overviewBuildCount: 0
        // Static waveform samples come from deckMedia (updated only on load/analysis),
        // preventing 66 Hz JS string churn on 30 ms transport ticks.
        readonly property string waveSamples: mediaNow ? String((overview && mediaNow.smallWave) || mediaNow.wave || "") : ""
        readonly property real waveFrameCount: {
            const axis = Number(mediaNow && mediaNow.waveFrameCount || 0)
            return axis > 0 && isFinite(axis) ? axis : Math.max(1, Number(dataNow && dataNow.count || 1))
        }
        // The overview reducer packs 16 detail bins per byte; its last group
        // can be short. Use fractional logical length to preserve the detail axis.
        readonly property real logicalWaveBins: overview && mediaNow && mediaNow.smallWave && mediaNow.wave
            ? String(mediaNow.wave).length / 16 : waveSamples.length
        function waveBinAtFrame(frame) { return Number(frame) * logicalWaveBins / waveFrameCount }
        readonly property string paintKey: {
            const t = dataNow || ({})
            return [t.count, t.frame, t.rate, t.speed, t.bpm, t.beatFrame,
                    t.loop, t.start, t.end, String(t.cues || ""), liveView.zoom, overview,
                    vertical, waveFrameCount, logicalWaveBins, Number(mediaNow && mediaNow.mediaRev || 0), liveView.th.activeId].join("|")
        }
        // Pixel-quantized renderKey skips sub-pixel repaints (e.g. ~3 Hz instead of 33 Hz on overview,
        // and 0 Hz when paused or moving < 1 px on main waveforms).
        readonly property string renderKey: {
            const t = dataNow || ({})
            const wPx = Math.max(1, Math.round(timeLength))
            const span = sourceSpan
            const framesPerPx = Math.max(1, span / wPx)
            const framePx = Math.round((t.frame || 0) / framesPerPx)
            return [t.count, framePx, sourceSpan, t.rate, t.speed, t.bpm, t.beatFrame,
                    t.loop, t.start, t.end, String(t.cues || ""), liveView.zoom, overview,
                    vertical, waveFrameCount, logicalWaveBins, Number(mediaNow && mediaNow.mediaRev || 0), liveView.th.activeId].join("|")
        }
        readonly property string staticRenderKey: {
            const t = dataNow || ({})
            return [t.count,sourceSpan,t.rate,t.speed,t.bpm,t.beatFrame,t.loop,t.start,t.end,
                    t.playing,t.scratching,String(t.cues || ""),liveView.zoom,overview,
                    vertical,waveFrameCount,logicalWaveBins,Number(mediaNow && mediaNow.mediaRev || 0),liveView.th.activeId].join("|")
        }
        Timer { id: motionPaintTimer; repeat: false; onTriggered: scope.safeRequestPaint() }
        function stopMotionTimer() { if (motionPaintTimer && motionPaintTimer.running) motionPaintTimer.stop() }
        function safeRequestPaint() {
            if (motionPaintTimer && motionPaintTimer.running) motionPaintTimer.stop()
            if (liveView.visible && !liveView.coveredByOverlay && visible && available && width >= 1 && height >= 1 && liveView.appForeground) {
                lastRequestedStaticKey = staticRenderKey
                lastPaintRequestMs = Date.now()
                paintRequestCount++
                requestPaint()
            }
        }
        // Keep Canvas work bounded even with the independent Windows audio worker. Coalesce only
        // routine playing motion; geometry, content and gestures stay immediate.
        function scheduleMotionPaint() {
            if (!desktopMotionBudget || overview || !dataNow || !dataNow.playing ||
                dataNow.scratching || lastRequestedStaticKey !== staticRenderKey) {
                safeRequestPaint(); return
            }
            if (!liveView.visible || liveView.coveredByOverlay || !visible || !available || !liveView.appForeground) return
            const remaining = 50 - (Date.now() - lastPaintRequestMs)
            if (remaining <= 0 || remaining > 50) { safeRequestPaint(); return }
            if (motionPaintTimer && !motionPaintTimer.running) {
                motionPaintTimer.interval = Math.ceil(remaining)
                motionPaintTimer.start()
            }
        }
        onRenderKeyChanged: scheduleMotionPaint()
        onStaticRenderKeyChanged: if (lastRequestedStaticKey !== staticRenderKey) safeRequestPaint()
        onWaveSamplesChanged: {
            overviewColumnKey = ""
            overviewColumns = []
            safeRequestPaint()
        }
        onVisibleChanged: {
            if (visible) safeRequestPaint()
            else stopMotionTimer()
        }
        onAvailableChanged: if(available) safeRequestPaint()
        onWidthChanged: safeRequestPaint()
        onHeightChanged: safeRequestPaint()
        onPaint: {
            if(!liveView.appForeground || liveView.coveredByOverlay || !visible || width < 1 || height < 1) return
            let c = getContext("2d")
            if(!c) return
            paintCount++
            let t = dataNow
            const th = liveView.th
            c.fillStyle = String(overview ? th.waveOverviewBg : th.waveBg)
            c.fillRect(0, 0, width, height)
            // All drawing below uses (time, depth); only the canvas mapping changes.
            const len = timeLength, depth = amplitudeDepth
            function rect(time, amp, duration, breadth) {
                if (vertical) c.fillRect(amp, time, breadth, duration)
                else c.fillRect(time, amp, duration, breadth)
            }
            if(!t || !t.count || !waveSamples || !t.rate || !(t.speed > 0)) {
                c.fillStyle = String(th.border)
                rect(0, depth/2, len, 1)
                return
            }
            let span = sourceSpan
            if(!(span > 0)) return
            let start = overview ? 0 : (t.frame - span / 2)
            function px(v){ return (v - start) * len / span }

            // Subtle horizon hairline anchoring quiet passages
            c.fillStyle = "rgba(255, 255, 255, 0.06)"
            rect(0, Math.floor(depth / 2), len, 1)

            if(t.loop){
                const lc = th.loopActive
                c.fillStyle = Qt.rgba(lc.r, lc.g, lc.b, 0.20)
                let lx = px(t.start), lw = Math.max(2, px(t.end) - lx)
                rect(lx, 0, lw, depth)
                c.fillStyle = String(lc)
                rect(lx, 0, 1.5, depth)
                rect(lx + lw - 1.5, 0, 1.5, depth)
            }

            if(!overview && t.bpm > 0){
                let beat = t.rate * 60 / t.bpm
                if(beat >= 100 && isFinite(beat)){
                    let bf = t.beatFrame || 0
                    let first = Math.ceil((start - bf) / beat)
                    c.font = "bold 9px monospace"
                    for(let n = first, drawn = 0; bf + n * beat < start + span && drawn < 512; n++, drawn++){
                        let pos = bf + n * beat
                        if(pos < 0) continue
                        let x = px(pos)
                        let downbeat = ((n % 4) + 4) % 4 === 0
                        c.fillStyle = String(downbeat ? th.beatGridDownbeat : th.beatGrid)
                        rect(x, 0, downbeat ? 1.5 : 1, depth)
                        if(downbeat && depth >= 48){
                            c.fillStyle = String(th.textMuted)
                            if (vertical) c.fillText(String(Math.floor(n/4) + 1), 3, x + 10)
                            else c.fillText(String(Math.floor(n/4) + 1), x + 3, 10)
                        }
                    }
                }
            }

            // Real audio-derived 3-band spectral waveform with multi-bin peak pooling & smooth RGB blending
            const palR = deckId === 0 ? th.waveAR : th.waveBR
            const palG = deckId === 0 ? th.waveAG : th.waveBG
            const palB = deckId === 0 ? th.waveAB : th.waveBB
            const coreCol = String(deckId === 0 ? th.waveCoreA : th.waveCoreB)
            const wLen = waveSamples.length
            const binsPerPx = waveBinAtFrame(span / len)
            const playX = overview ? px(t.frame) : (len * 0.5)
            const maxBarH = Math.max(2, depth - 4)
            const cols = Math.ceil(len)
            // The full-track overview's spectral geometry/color never depends
            // on the playhead. Cache exact columns on both desktop and Android.
            const cacheOverview = overview
            const colKey = cacheOverview ? [t.count,len,depth,waveFrameCount,logicalWaveBins,
                Number(mediaNow && mediaNow.mediaRev || 0),th.activeId,palR.join(","),palG.join(","),palB.join(",")].join("|") : ""
            const cachedOverview = cacheOverview && overviewColumnKey === colKey
            const cachedColumns = cachedOverview ? overviewColumns : null
            const newOverview = cacheOverview && !cachedOverview ? new Array(cols) : null
            for(let x = 0; x < cols; x++){
                if (cachedOverview) {
                    const col = cachedColumns[x]
                    if (!col) continue
                    c.globalAlpha = x < playX ? 0.38 : 0.95
                    c.fillStyle = col[1]
                    rect(x,(depth-col[0])*0.5,1,col[0])
                    continue
                }
                const sourceStart = start + x * span / len
                const sourceEnd = sourceStart + span / len
                if(sourceStart >= t.count) break
                if(sourceEnd <= 0) continue
                const f0 = waveBinAtFrame(Math.max(0, sourceStart))
                const f1 = waveBinAtFrame(Math.min(t.count, sourceEnd))
                const i0 = Math.floor(f0)
                if(i0 >= wLen) break
                const i1 = Math.min(wLen, Math.max(i0 + 1, Math.ceil(f1)))
                if(i1 <= 0) continue
                const s0 = Math.max(0, i0)
                const step = Math.max(1, Math.floor((i1 - s0) / 12))
                let maxAmp = 0, e0 = 0, e1 = 0, e2 = 0
                for(let k = s0; k < i1; k += step){
                    const code = waveSamples.charCodeAt(k)
                    if (code < 48 || code > 95) continue // unavailable provisional bins
                    const v = code - 48
                    const a = (v & 15) / 15.0
                    const b = Math.min(2, Math.max(0, v >> 4))
                    if(a > maxAmp) maxAmp = a
                    if(b === 0){ if(a > e0) e0 = a }
                    else if(b === 1){ if(a > e1) e1 = a }
                    else { if(a > e2) e2 = a }
                }
                // Light neighbor spectral blend when zoomed in past 1 bin/px
                if(binsPerPx < 1.0 && s0 > 0 && s0 + 1 < wLen && (s0 + 1) * waveFrameCount / Math.max(1, logicalWaveBins) < t.count){
                    const code = waveSamples.charCodeAt(s0 + 1)
                    if (code >= 48 && code <= 95) {
                        const vn = code - 48
                        const an = ((vn & 15) / 15.0) * 0.35
                        const bn = Math.min(2, Math.max(0, vn >> 4))
                        if(bn === 0) e0 += an; else if(bn === 1) e1 += an; else e2 += an
                    }
                }
                // A silence/absent bin is the neutral hairline only, not a colored peak.
                if (maxAmp <= 0) continue
                const eSum = e0 + e1 + e2
                let r = palR[0], g = palG[0], bl = palB[0]
                if(eSum > 0.001){
                    r = Math.round((palR[0]*e0 + palR[1]*e1 + palR[2]*e2) / eSum)
                    g = Math.round((palG[0]*e0 + palG[1]*e1 + palG[2]*e2) / eSum)
                    bl = Math.round((palB[0]*e0 + palB[1]*e1 + palB[2]*e2) / eSum)
                }
                const h = Math.max(1.5, maxAmp * maxBarH)
                const past = x < playX
                c.globalAlpha = overview ? (past ? 0.38 : 0.95) : (past ? 0.76 : 0.98)
                const columnColor = "rgb(" + r + "," + g + "," + bl + ")"
                if (newOverview) newOverview[x] = [h,columnColor]
                c.fillStyle = columnColor
                rect(x, (depth - h) * 0.5, 1, h)
                if(!overview && maxAmp > 0.18){
                    const coreH = Math.max(1, h * (0.32 + 0.18 * (e2 / Math.max(0.01, eSum))))
                    c.globalAlpha = past ? 0.22 : 0.36
                    c.fillStyle = coreCol
                    rect(x, (depth - coreH) * 0.5, 1, coreH)
                }
            }
            if (newOverview) {
                overviewColumns = newOverview
                overviewColumnKey = colKey
                overviewBuildCount++
            }
            c.globalAlpha = 1.0

            if(t.cues){
                for(let q = 0; q < 8; q++){
                    let cf = t.cues[q]
                    if(cf >= 0){
                        let cx = px(cf)
                        if(cx >= -2 && cx <= len + 2){
                            c.fillStyle = String(liveView.cuePalette[q])
                            rect(cx, 0, 2, depth * (overview ? 0.85 : 0.65))
                            rect(cx - 2, 0, 6, 4)
                        }
                    }
                }
            }

            if(overview){
                c.fillStyle = String(th.playheadLine)
                rect(px(t.frame), 0, 2, depth)
            }
        }
    }

    // Desktop navigation uses real existing workspaces and settings.
    Rectangle {
        objectName: "phantomDesktopNav"
        visible: liveView.desktopWorkstation
        z: 4; x: 0; y: 0; width: liveView.width; height: liveView.desktopRail
        color: liveView.th.surface; border.color: liveView.th.border
        Row {
            anchors.left: parent.left; anchors.leftMargin: 12
            anchors.verticalCenter: parent.verticalCenter; spacing: 5
            Image { width: 24; height: 24; visible: source.toString().length > 0; source: liveView.desktopBrandSource; fillMode: Image.PreserveAspectFit; anchors.verticalCenter: parent.verticalCenter }
            Text { text: "PHANTOM"; color: liveView.th.textPrimary; font.bold: true; font.pixelSize: 17; anchors.verticalCenter: parent.verticalCenter }
            Item { width: 24; height: 1 }
            Key { text: "DJ"; width: 64; height: 28; highlighted: true; tint: liveView.th.accent; onClicked: liveView.workspaceRequested(0) }
            Key { text: "Library"; width: 76; height: 28; onClicked: liveView.libraryRequested() }
            Key { text: "Prepare"; width: 76; height: 28; onClicked: liveView.workspaceRequested(8) }
            Key { text: "Smart"; width: 68; height: 28; onClicked: liveView.workspaceRequested(4) }
            Key { text: "Settings"; width: 78; height: 28; onClicked: liveView.settingsRequested() }
        }
        Text { anchors.right: parent.right; anchors.rightMargin: 12; anchors.verticalCenter: parent.verticalCenter
            text: liveView.audioHardware.outputActive ? "LOCAL AUDIO" : "LOCAL"; color: liveView.th.textMuted; font.bold: true; font.pixelSize: 10 }
    }

    // ==================== TOP SECTION: Center PHANTOM Emblem ====================
    Rectangle {
        visible: !liveView.desktopWorkstation
        z: 3
        x: (liveView.width - width) / 2
        y: 3
        width: liveView.portrait ? 104 : Math.min(72, liveView.width * 0.10)
        height: liveView.portrait ? 22 : Math.round(liveView.head * 0.56)
        radius: 6
        color: liveView.th.surface
        border.color: liveView.remote ? (liveView.ready ? liveView.th.ok : liveView.th.warning) : liveView.th.border
        Row {
            anchors.centerIn: parent; spacing: 0
            Text { text: "PHAN"; color: liveView.th.textPrimary; font.bold: true; font.pixelSize: Math.max(10, parent.parent.height * 0.42) }
            Text { text: "TOM"; color: liveView.th.accent; font.bold: true; font.pixelSize: Math.max(10, parent.parent.height * 0.42) }
        }
        MouseArea { anchors.fill: parent; onClicked: liveView.link() }
    }

    // ==================== CENTRAL STACKED WAVEFORMS (MIDDLE SECTION) ====================
    Rectangle {
        id: waveArena
        readonly property bool vertical: liveView.verticalWaveforms
        readonly property real laneTimeLength: vertical ? height : width
        visible: !(liveView.touchMixer && liveView.hubOpen)
        x: liveView.waveX
        y: liveView.waveY
        width: liveView.waveW
        height: liveView.waveH
        radius: 6
        color: liveView.th.waveBg
        border.color: liveView.th.border
        clip: true

        Scope {
            id: waveA
            objectName: "phantomWaveA"
            vertical: waveArena.vertical
            x: 0; y: 0
            width: vertical ? Math.max(1, (parent.width - 8) / 2) : parent.width
            height: vertical ? parent.height : Math.max(1, (parent.height - 8) / 2)
            deckId: 0
            dataNow: liveView.deckSnapshots[0]
            mediaNow: liveView.deckMedia[0]
            MouseArea {
                anchors.fill: parent
                enabled: liveView.deckAllowed(0)
                property real startPos: 0
                property real startFrac: 0
                property bool startVertical: false
                onPressed: m => { startVertical = waveA.vertical; startPos = startVertical ? m.y : m.x; let t = waveA.dataNow; startFrac = (t && t.count > 0) ? t.frame / t.count : 0 }
                onPositionChanged: m => {
                    let t = waveA.dataNow
                    const len = waveA.timeLength
                    if(pressed && startVertical === waveA.vertical && len > 0 && t && t.count > 0 && t.rate > 0 && t.speed > 0){
                        let spanFrac = waveA.sourceSpan / t.count
                        const pos = startVertical ? m.y : m.x
                        liveView.send(0, "seek", 0, Math.max(0, Math.min(1, startFrac - ((pos - startPos) / len) * spanFrac)))
                    }
                }
            }
        }

        // Beat-phase visual comparison seam between Deck A and Deck B
        Rectangle {
            x: waveArena.vertical ? Math.max(0, (parent.width - 8) / 2) : 0
            y: waveArena.vertical ? 0 : Math.max(0, (parent.height - 8) / 2)
            width: waveArena.vertical ? 8 : parent.width
            height: waveArena.vertical ? parent.height : 8
            color: liveView.th.surface
            Canvas {
                id: phaseSeam
                objectName: "phantomPhaseSeam"
                anchors.fill: parent
                property int paintCount: 0
                property int paintRequestCount: 0
                property string lastRequestedStaticKey: ""
                property double lastPaintRequestMs: 0
                readonly property string staticRenderKey: {
                    const a = liveView.deckSnapshots[0] || liveView.emptyTrack
                    const b = liveView.deckSnapshots[1] || liveView.emptyTrack
                    return [a.count,a.rate,a.speed,a.bpm,a.beatFrame,a.syncState,a.gridConfirmed,a.playing,a.scratching,
                            b.count,b.rate,b.speed,b.bpm,b.beatFrame,b.syncState,b.gridConfirmed,b.playing,b.scratching,
                            liveView.zoom,waveArena.vertical,liveView.desktopWorkstation,liveView.th.activeId].join("|")
                }
                Timer { id: seamMotionTimer; repeat: false; onTriggered: phaseSeam.safeRequestPaint() }
                function stopMotionTimer() { if (seamMotionTimer && seamMotionTimer.running) seamMotionTimer.stop() }
                readonly property string paintKey: {
                    const a = liveView.deckSnapshots[0] || liveView.emptyTrack
                    const b = liveView.deckSnapshots[1] || liveView.emptyTrack
                    return [Math.floor((a.frame || 0) / 256), a.count, a.rate, a.speed, a.bpm, a.beatFrame, a.syncState, a.gridConfirmed,
                            Math.floor((b.frame || 0) / 256), b.count, b.rate, b.speed, b.bpm, b.beatFrame, b.syncState, b.gridConfirmed,
                            liveView.zoom, waveArena.vertical, liveView.th.activeId].join("|")
                }
                // Pixel-quantized renderKey skips sub-pixel repaints while keeping beat ticks crisp.
                readonly property string renderKey: {
                    const a = liveView.deckSnapshots[0] || liveView.emptyTrack
                    const b = liveView.deckSnapshots[1] || liveView.emptyTrack
                    const wPx = Math.max(1, Math.round(waveArena.laneTimeLength))
                    const spanA = liveView.waveSourceSpan(a, liveView.desktopWorkstation)
                    const spanB = liveView.waveSourceSpan(b, liveView.desktopWorkstation)
                    const fpxA = Math.max(1, spanA / wPx)
                    const fpxB = Math.max(1, spanB / wPx)
                    return [Math.round((a.frame || 0) / fpxA), spanA, spanB, a.count, a.rate, a.speed, a.bpm, a.beatFrame, a.syncState, a.gridConfirmed,
                            Math.round((b.frame || 0) / fpxB), b.count, b.rate, b.speed, b.bpm, b.beatFrame, b.syncState, b.gridConfirmed,
                            liveView.zoom, waveArena.vertical, liveView.th.activeId].join("|")
                }
                function safeRequestPaint() {
                    if (seamMotionTimer && seamMotionTimer.running) seamMotionTimer.stop()
                    if (liveView.visible && !liveView.coveredByOverlay && visible && available && width >= 1 && height >= 1 && liveView.appForeground) {
                        lastRequestedStaticKey = staticRenderKey
                        lastPaintRequestMs = Date.now()
                        paintRequestCount++
                        requestPaint()
                    }
                }
                function scheduleMotionPaint() {
                    const a = liveView.deckSnapshots[0] || liveView.emptyTrack
                    const b = liveView.deckSnapshots[1] || liveView.emptyTrack
                    if (liveView.phone || liveView.touchMixer || (!a.playing && !b.playing) ||
                        a.scratching || b.scratching || lastRequestedStaticKey !== staticRenderKey) {
                        safeRequestPaint(); return
                    }
                    if (!liveView.visible || liveView.coveredByOverlay || !visible || !available || !liveView.appForeground) return
                    const remaining = 50 - (Date.now() - lastPaintRequestMs)
                    if (remaining <= 0 || remaining > 50) { safeRequestPaint(); return }
                    if (seamMotionTimer && !seamMotionTimer.running) {
                        seamMotionTimer.interval = Math.ceil(remaining)
                        seamMotionTimer.start()
                    }
                }
                onRenderKeyChanged: scheduleMotionPaint()
                onStaticRenderKeyChanged: if (lastRequestedStaticKey !== staticRenderKey) safeRequestPaint()
                onWidthChanged: safeRequestPaint()
                onHeightChanged: safeRequestPaint()
                onVisibleChanged: {
                    if (visible) safeRequestPaint()
                    else stopMotionTimer()
                }
                onAvailableChanged: if(available) safeRequestPaint()
                onPaint: {
                    if(!liveView.appForeground || liveView.coveredByOverlay || !visible || width < 1 || height < 1) return
                    let c = getContext("2d")
                    if(!c) return
                    paintCount++
                    c.clearRect(0, 0, width, height)
                    const len = waveArena.laneTimeLength
                    const depth = waveArena.vertical ? width : height
                    function rect(time, amp, duration, breadth) {
                        if (waveArena.vertical) c.fillRect(amp, time, breadth, duration)
                        else c.fillRect(time, amp, duration, breadth)
                    }
                    const deckCols = [liveView.th.deckA, liveView.th.deckB]
                    for(let dIdx = 0; dIdx < 2; dIdx++){
                        let t = liveView.deckSnapshots[dIdx]
                        if(!t || !t.count || !t.bpm || !(t.rate > 0) || !(t.speed > 0)) continue
                        let span = liveView.waveSourceSpan(t, liveView.desktopWorkstation)
                        let start = t.frame - span / 2
                        let beat = t.rate * 60 / t.bpm
                        if(!(beat >= 100 && isFinite(beat))) continue
                        let bf = t.beatFrame || 0
                        c.fillStyle = String(deckCols[dIdx])
                        for(let n = Math.ceil((start - bf) / beat), drawn = 0; bf + n * beat < start + span && drawn < 512; n++, drawn++){
                            let pos = bf + n * beat
                            if(pos < 0) continue
                            let x = (pos - start) * len / span
                            let downbeat = ((n % 4) + 4) % 4 === 0
                            c.globalAlpha = downbeat ? 1.0 : 0.72
                            rect(x - (downbeat ? 1.25 : 0.75), dIdx === 0 ? 0 : depth / 2, downbeat ? 2.5 : 1.5, depth / 2)
                        }
                    }
                    c.globalAlpha = 1.0
                    // Show green beat-lock glow only when authoritative engine syncState confirms
                    // matched tempo + beat alignment on trusted/confirmed grids; otherwise stay neutral.
                    const a = liveView.deckSnapshots[0] || liveView.emptyTrack
                    const b = liveView.deckSnapshots[1] || liveView.emptyTrack
                    const syncA = Number(a.syncState || 0), syncB = Number(b.syncState || 0)
                    const gridTrusted = t => !!t.gridConfirmed || Number(t.bpmConfidence || 0) >= 0.5
                    const verifiedBeatLock = syncA >= 2 && syncB >= 2 && gridTrusted(a) && gridTrusted(b)
                    if(verifiedBeatLock){
                        const sc = liveView.th.syncActive
                        c.fillStyle = Qt.rgba(sc.r, sc.g, sc.b, 0.35)
                        rect(len / 2 - 10, 0, 20, depth)
                    } else if(syncA >= 1 && syncB >= 1){
                        c.fillStyle = "rgba(148, 163, 184, 0.22)"
                        rect(len / 2 - 6, 0, 12, depth)
                    }
                }
            }
        }

        Scope {
            id: waveB
            objectName: "phantomWaveB"
            vertical: waveArena.vertical
            x: vertical ? (parent.width + 8) / 2 : 0
            y: vertical ? 0 : (parent.height + 8) / 2
            width: vertical ? Math.max(1, (parent.width - 8) / 2) : parent.width
            height: vertical ? parent.height : Math.max(1, (parent.height - 8) / 2)
            deckId: 1
            dataNow: liveView.deckSnapshots[1]
            mediaNow: liveView.deckMedia[1]
            MouseArea {
                anchors.fill: parent
                enabled: liveView.deckAllowed(1)
                property real startPos: 0
                property real startFrac: 0
                property bool startVertical: false
                onPressed: m => { startVertical = waveB.vertical; startPos = startVertical ? m.y : m.x; let t = waveB.dataNow; startFrac = (t && t.count > 0) ? t.frame / t.count : 0 }
                onPositionChanged: m => {
                    let t = waveB.dataNow
                    const len = waveB.timeLength
                    if(pressed && startVertical === waveB.vertical && len > 0 && t && t.count > 0 && t.rate > 0 && t.speed > 0){
                        let spanFrac = waveB.sourceSpan / t.count
                        const pos = startVertical ? m.y : m.x
                        liveView.send(1, "seek", 0, Math.max(0, Math.min(1, startFrac - ((pos - startPos) / len) * spanFrac)))
                    }
                }
            }
        }

        // Common fixed central playback marker across both stacked waveforms
        Rectangle {
            objectName: "phantomWavePlayhead"
            x: waveArena.vertical ? 0 : parent.width / 2 - 1
            y: waveArena.vertical ? parent.height / 2 - 1 : 0
            width: waveArena.vertical ? parent.width : 2
            height: waveArena.vertical ? 2 : parent.height
            color: liveView.th.playheadLine
        }

        // Compact floating waveform zoom controls (larger touch targets on Android)
        Row {
            anchors.right: parent.right; anchors.top: parent.top; anchors.margins: 3; spacing: 3
            readonly property int btnW: liveView.phone ? 38 : 26
            readonly property int btnH: liveView.phone ? 34 : 22
            Key { objectName: "phantomWaveZoomOut"; width: parent.btnW; height: parent.btnH; rad: 5; text: "−"; onClicked: liveView.zoom = Math.max(1, liveView.zoom / 2) }
            Rectangle {
                width: liveView.phone ? 34 : 28; height: parent.btnH; radius: 5; color: liveView.th.surface; border.color: liveView.th.border
                Text { anchors.centerIn: parent; text: liveView.zoom + "×"; color: liveView.th.textSecondary; font.pixelSize: liveView.phone ? 10 : 9; font.bold: true }
                // The zoom badge doubles as a desktop-only spectral key on hover.
                // Low/mid/high describe frequency energy, never separated stems.
                HoverHandler { id: bandHover; enabled: waveArena.vertical; acceptedDevices: PointerDevice.Mouse }
                ToolTip {
                    visible: waveArena.vertical && bandHover.hovered
                    delay: 700
                    timeout: 5000
                    contentItem: Text {
                        textFormat: Text.RichText
                        color: liveView.th.textPrimary
                        function spectrumKey(deck) {
                            const r = deck === 0 ? liveView.th.waveAR : liveView.th.waveBR
                            const g = deck === 0 ? liveView.th.waveAG : liveView.th.waveBG
                            const b = deck === 0 ? liveView.th.waveAB : liveView.th.waveBB
                            function hex(v) { return Math.round(v).toString(16).padStart(2, "0") }
                            return ["Low", "Mid", "High"].map((name, i) =>
                                "<span style='color:#" + hex(r[i]) + hex(g[i]) + hex(b[i]) + "'>■</span> " + name).join(" &nbsp; ")
                        }
                        text: "Deck A &nbsp; " + spectrumKey(0) + "<br>Deck B &nbsp; " + spectrumKey(1)
                            + "<br>Audio frequency energy, not isolated instruments"
                    }
                }
            }
            Key { objectName: "phantomWaveZoomIn"; width: parent.btnW; height: parent.btnH; rad: 5; text: "+"; onClicked: liveView.zoom = Math.min(8, liveView.zoom * 2) }
        }
    }

    // ==================== DECK A & DECK B MIRRORED WINGS ====================
    Repeater {
        id: strips; model: 2
        Item {
            id: d
            required property int index
            property var track: liveView.deckSnapshots[index]
            property var media: liveView.deckMedia[index]
            property color ink: index === 0 ? liveView.th.deckA : liveView.th.deckB
            property color playCol: index === 0 ? liveView.th.playDeckA : liveView.th.playDeckB
            property int mode: 0 // 0=Hot Cues, 1=Loops, 2=Jump, 3=Pad FX, 4=Sampler
            property var labels: studio.screenValue("liveLabels"+index, ["Intro","Build","Drop","Break","Outro","Cue 6","Cue 7","Cue 8"])
            property var jumps: [-16,-8,-4,-1,1,4,8,16]
            property var loops: [1,2,4,8,16,32,3,6]
            readonly property bool rightSide: index === 1
            readonly property real halfW: liveView.width / 2
            readonly property bool workstation: liveView.desktopWorkstation
            readonly property real wingX: rightSide ? liveView.waveX + liveView.waveW + 30 : 6
            readonly property real wingW: liveView.desktopWingW
            readonly property bool mirroredInfo: rightSide && !workstation

            x: 0; y: 0; width: liveView.width; height: liveView.height
            enabled: liveView.deckAllowed(index)

            function cmd(op,k=0,v=0){ liveView.send(index,op,k,v) }
            function repaintOverview() { if (overviewScope) overviewScope.safeRequestPaint() }

            Rectangle {
                objectName: "phantomDesktopDeckPanel" + d.index
                visible: d.workstation
                x: d.wingX; y: liveView.desktopRail + 3
                width: d.wingW; height: Math.max(1, liveView.height-y-liveView.bar-3)
                radius: 6; color: liveView.th.surface; border.color: liveView.th.border
            }
            // ---------- TOP SECTION: Mirrored Track Info, Artwork Tile, Camelot Key & Overview ----------
            Item {
                x: d.workstation ? d.wingX + 6 : (liveView.portrait ? (d.rightSide ? d.halfW + 3 : 5) : (d.rightSide ? d.halfW + 38 : 4))
                y: d.workstation ? liveView.desktopRail + 5 : (liveView.portrait ? 27 : 2)
                width: d.workstation ? d.wingW - 12 : (liveView.portrait ? d.halfW - 8 : d.halfW - 42)
                height: d.workstation ? 31 : (liveView.portrait ? 32 : Math.round(liveView.head * 0.58))

                // Outer Album Art / Load Tile
                Rectangle {
                    id: artTile
                    x: d.mirroredInfo ? parent.width - width : 0
                    y: 1
                    width: parent.height + 4
                    height: parent.height - 2
                    radius: 5
                    color: liveView.th.surfaceRaised
                    border.color: d.ink
                    Image {
                        anchors.fill: parent; anchors.margins: 2
                        fillMode: Image.PreserveAspectCrop
                        opacity: 0.45
                        source: (!liveView.remote && d.media && d.media.cover) || liveView.prefs.art || "../assets/Phantom_App_Icon.png"
                        sourceSize.width: 96; sourceSize.height: 96; asynchronous: true
                    }
                    Text {
                        anchors.centerIn: parent
                        text: d.rightSide ? "B" : "A"
                        color: liveView.th.textPrimary
                        font.bold: true; font.pixelSize: Math.max(11, parent.height * 0.46)
                    }
                    MouseArea {
                        anchors.fill: parent
                        enabled: liveView.deckAllowed(d.index)
                        onClicked: if(liveView.libraryAllowed) { liveView.selected = d.index; library.open() }
                        // On portrait phones the existing expanded platter is
                        // available by holding the art tile, not the scratch surface.
                        onPressAndHold: if(liveView.phone && liveView.portrait) { liveView.big = d.index; expanded.open() }
                    }
                }

                // Inner Camelot + Key + Duration Badge
                Column {
                    id: keyBox
                    width: Math.min(Math.max(keyBadgeRow.implicitWidth, bpmBadge.implicitWidth), Math.max(0, parent.width - artTile.width - 36))
                    clip: true
                    x: d.mirroredInfo ? 0 : parent.width - width
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 1
                    Row {
                        id: keyBadgeRow
                        spacing: 3
                        layoutDirection: d.mirroredInfo ? Qt.LeftToRight : Qt.RightToLeft
                        Rectangle {
                            visible: !!(d.media && d.media.key)
                            width: camTxt.implicitWidth + 8; height: Math.max(13, artTile.height * 0.46); radius: 3
                            color: Qt.darker(d.ink, 2.4)
                            border.color: d.ink
                            Text {
                                id: camTxt; anchors.centerIn: parent
                                text: liveView.camelotCode(d.media ? d.media.key : "")
                                color: liveView.th.textPrimary; font.bold: true; font.pixelSize: 9
                            }
                        }
                        Text {
                            text: liveView.shortClock(d.track.count, d.track.rate)
                            color: liveView.th.textSecondary; font.pixelSize: 10; font.family: "monospace"
                            anchors.verticalCenter: parent.verticalCenter
                        }
                    }
                    Text {
                        id: bpmBadge
                        anchors.right: d.mirroredInfo ? undefined : parent.right
                        objectName: "phantomDeckBpm" + d.index
                        text: liveView.deckBpmText(d.track)
                        width: Math.min(implicitWidth, keyBox.width)
                        color: d.ink; font.bold: true; font.pixelSize: liveView.portrait ? 11 : 12; font.family: "monospace"
                        elide: Text.ElideRight
                    }
                }

                // Track Name & Original BPM
                Column {
                    objectName: "phantomDeckTitleRegion" + d.index
                    x: d.mirroredInfo ? keyBox.width + 6 : artTile.width + 6
                    width: Math.max(0, parent.width - artTile.width - keyBox.width - 12)
                    anchors.verticalCenter: parent.verticalCenter
                    Text {
                        width: parent.width
                        horizontalAlignment: d.mirroredInfo ? Text.AlignRight : Text.AlignLeft
                        color: liveView.th.textPrimary; font.bold: true
                        font.pixelSize: Math.max(11, artTile.height * 0.38)
                        elide: Text.ElideRight
                        text: (d.media && d.media.name) || (d.rightSide ? "Tap B to load track" : "Tap A to load track")
                    }
                    Text {
                        width: parent.width
                        horizontalAlignment: d.mirroredInfo ? Text.AlignRight : Text.AlignLeft
                        color: liveView.th.textMuted; font.pixelSize: 9
                        elide: Text.ElideRight
                        text: (d.track.decodeFailed ? "Decode failed · retry Play" : d.track.buffering && d.track.playing ? "Buffering audio" : !liveView.remote && !liveView.audioHardware.outputActive ? (liveView.audioHardware.outputError ? "No audio output" : (d.track.count ? "Ready · press Play" : "WAV / MP3")) : ((d.media && d.media.key) ? (d.media.key + (d.track.bpm > 0 ? " · orig " + d.track.bpm.toFixed(1) : "")) : (d.track.count ? "Local audio ready" : "WAV / MP3")))
                            + (d.track.keyLock ? " · MT" : "") + (d.track.pfl ? " · PFL" : "")
                    }
                }
            }

            // Full-Track Overview Waveform
            Scope {
                id: overviewScope
                objectName: "phantomOverview" + d.index
                x: d.workstation ? d.wingX + 6 : (d.rightSide ? d.halfW + 2 : 4)
                y: d.workstation ? liveView.desktopRail + 38 : (liveView.portrait ? 62 : Math.round(liveView.head * 0.62))
                width: d.workstation ? d.wingW - 12 : d.halfW - 6
                height: Math.max(d.workstation ? 15 : 16, liveView.head - y - 1)
                deckId: d.index
                dataNow: d.track
                mediaNow: d.media
                overview: true
                MouseArea {
                    anchors.fill: parent
                    onPressed: m => { if(width > 0 && d.track.count > 0) d.cmd("seek", 0, Math.max(0, Math.min(1, m.x / width))) }
                    onPositionChanged: m => { if(pressed && width > 0 && d.track.count > 0) d.cmd("seek", 0, Math.max(0, Math.min(1, m.x / width))) }
                }
            }

            // ---------- MIDDLE SECTION: Outer Segmented LED Level Meter + Crate Button + Touch-Vinyl Platter ----------
            Item {
                visible: !(liveView.touchMixer && liveView.hubOpen)
                z: 2
                x: d.workstation ? (d.rightSide ? liveView.waveX + liveView.waveW + 4 : liveView.waveX - 28) : (d.rightSide ? liveView.width - width - 3 : 3)
                y: d.workstation ? liveView.waveY : liveView.wheelY
                width: Math.max(liveView.meterW, liveView.touchMixer ? 38 : 26)
                height: d.workstation ? liveView.waveH : liveView.wheelH
                // Reserve the full crate hit target within this wing and place
                // its overlapping lower corner above the platter's touch area.
                // The thin LED meter and platter geometry remain unchanged.
                readonly property int crateSize: width

                Column {
                    x: d.rightSide ? parent.width - liveView.meterW + 2 : 2; y: 2
                    width: liveView.meterW - 4
                    height: Math.max(24, parent.height - parent.crateSize - 6)
                    spacing: 1.5
                    Repeater {
                        model: 16
                        Rectangle {
                            required property int index
                            width: parent.width
                            height: Math.max(2, (parent.height - 15 * 1.5) / 16)
                            radius: 1
                            readonly property real thresh: (15 - index) / 16.0
                            readonly property bool lit: (d.track.peak || 0) > thresh
                            // Top 2 segments always stay invariant red (#EF4444) for clipping safety.
                            color: !lit ? liveView.th.meterOff
                                 : (index < 2 ? liveView.th.meterClip
                                 : (index < 5 ? liveView.th.meterWarn : liveView.th.meterSafe))
                        }
                    }
                }

                Key {
                    objectName: "phantomCrateBtn" + d.index
                    anchors.bottom: parent.bottom
                    x: d.rightSide ? parent.width - width : 0
                    width: parent.crateSize; height: parent.crateSize
                    rad: 6; text: "♫"; tint: d.ink; fill: liveView.th.surfaceRaised
                    enabled: liveView.libraryAllowed
                    onClicked: { liveView.selected = d.index; library.open() }
                }
            }

            Platter {
                id: wheel
                visible: !(liveView.touchMixer && liveView.hubOpen)
                objectName: "phantomPlatter" + d.index
                info: d.track
                prefs: liveView.prefs
                theme: liveView.th
                deckIndex: d.index
                accent: d.ink
                synced: liveView.isSynced(d.index)
                width: liveView.platterSize; height: width
                x: d.workstation ? d.wingX + 52 + Math.max(0, (d.wingW-liveView.desktopPadW-64-width)/2) : (d.rightSide ? (liveView.width - liveView.meterW - width - 8) : (liveView.meterW + 8))
                y: d.workstation ? liveView.midY + 35 + Math.max(0,(liveView.midH-35-height)/2) : liveView.wheelY + (liveView.wheelH - height) / 2
                onGesture: (frame,bend,drag) => liveView.sendWheel(d.index,frame,bend,drag)
            }

            // Desktop tempo uses the existing coalesced, authoritative rate control.
            Item {
                objectName: "phantomDesktopTempoRegion" + d.index
                visible: d.workstation && !liveView.hubOpen
                x: d.wingX + 7; y: liveView.midY + 35
                width: 42; height: Math.max(60,liveView.midH-40)
                Column {
                    anchors.fill: parent; spacing: 2
                    Text { width: parent.width; text: "TEMPO"; color: liveView.th.textMuted; font.bold: true; font.pixelSize: 9; horizontalAlignment: Text.AlignHCenter }
                    Text { width: parent.width; text: (100*(deskTempo.shown-1)).toFixed(1)+"%"; color: d.ink; font.pixelSize: 10; horizontalAlignment: Text.AlignHCenter }
                    // A dedicated vertical hit surface avoids style-dependent
                    // Slider handle hit-testing and keeps the final rate visible
                    // until the authoritative transport snapshot acknowledges it.
                    Item {
                        id: deskTempo
                        objectName: "phantomDesktopTempo" + d.index
                        width: parent.width; height: Math.max(24,parent.height-32)
                        enabled: d.track.count > 0 && !studio.controlsLocked &&
                            liveView.appForeground && !liveView.coveredByOverlay
                        activeFocusOnTab: enabled
                        opacity: enabled ? 1 : .45
                        Accessible.role: Accessible.Slider
                        Accessible.name: "Tempo Deck " + (d.index===0 ? "A" : "B")
                        Accessible.description: ((shown-1)*100).toFixed(1) + " percent"
                        readonly property real engineValue: Number(d.track.baseSpeed || d.track.speed || 1)
                        property real localValue: 1
                        property real lastSent: -1
                        property bool dragging: false
                        property bool awaiting: false
                        readonly property real shown: dragging || awaiting ? localValue : engineValue
                        signal moved()
                        function stage(y) {
                            localValue = Math.round(Math.max(.5, Math.min(2, 2 - 1.5 * (y-rail.y)/rail.height))*1000)/1000
                        }
                        function flush() {
                            if (!enabled || !visible || Math.abs(localValue-lastSent)<.0005) return
                            lastSent=localValue
                            d.cmd("tempo",0,localValue)
                            moved()
                        }
                        function finish() {
                            flush()
                            awaiting=Math.abs(engineValue-localValue)>.001
                            dragging=false
                            if (awaiting) tempoAck.restart()
                        }
                        function cancel() {
                            dragging=false; awaiting=false; lastSent=-1
                            tempoAck.stop()
                        }
                        function nudge(delta) {
                            if (!enabled || !visible) return
                            localValue=Math.round(Math.max(.5,Math.min(2,shown+delta))*1000)/1000
                            lastSent=-1; finish()
                        }
                        onEngineValueChanged: if (!dragging && awaiting && Math.abs(engineValue-localValue)<=.001) { awaiting=false; tempoAck.stop() }
                        onEnabledChanged: if (!enabled) cancel()
                        onVisibleChanged: if (!visible) cancel()
                        Connections { target: liveView; function onMixerGestureEpochChanged() { deskTempo.cancel() } }
                        Keys.onUpPressed: event => { deskTempo.nudge(.01); event.accepted=true }
                        Keys.onDownPressed: event => { deskTempo.nudge(-.01); event.accepted=true }
                        Timer { interval: 34; repeat: true; running: deskTempo.dragging; onTriggered: deskTempo.flush() }
                        Timer { id: tempoAck; interval: 600; onTriggered: deskTempo.awaiting=false }
                        Rectangle {
                            id: rail
                            anchors.horizontalCenter: parent.horizontalCenter
                            y: 8; width: 5; height: Math.max(1,parent.height-16)
                            radius: 2; color: liveView.th.borderStrong
                            Rectangle {
                                width: 16; height: 2; radius: 1
                                anchors.horizontalCenter: parent.horizontalCenter
                                y: parent.height*2/3-1; color: liveView.th.textSecondary
                            }
                            Rectangle {
                                width: 24; height: 13; radius: 3
                                anchors.horizontalCenter: parent.horizontalCenter
                                y: parent.height*(2-deskTempo.shown)/1.5-height/2
                                color: liveView.th.surfaceRaised
                                border.width: 2; border.color: d.ink
                            }
                        }
                        MouseArea {
                            anchors.fill: parent
                            preventStealing: true
                            acceptedButtons: Qt.LeftButton
                            onPressed: m => {
                                deskTempo.forceActiveFocus()
                                tempoAck.stop()
                                deskTempo.lastSent=-1
                                deskTempo.dragging=true
                                deskTempo.stage(m.y)
                                deskTempo.flush()
                            }
                            onPositionChanged: m => { if (pressed && deskTempo.dragging) deskTempo.stage(m.y) }
                            onReleased: m => {
                                if (!deskTempo.dragging) return
                                deskTempo.stage(m.y)
                                deskTempo.finish()
                            }
                            onCanceled: deskTempo.cancel()
                        }
                    }
                }
            }

            // ---------- Transport and dynamic pads; desktop pads sit beside the wheel ----------
            Item {
                objectName: "phantomDeckControlRegion" + d.index
                visible: !(liveView.touchMixer && liveView.hubOpen)
                x: d.workstation ? d.wingX + 6 : (d.rightSide ? d.halfW + 2 : 4)
                y: d.workstation ? liveView.midY + 2 : liveView.height - liveView.bar - liveView.foot
                width: d.workstation ? d.wingW - 12 : d.halfW - 6
                height: d.workstation ? liveView.midH - 3 : liveView.foot

                readonly property int transH: d.workstation ? 29 : (liveView.portrait ? 42 : Math.round(height * 0.32))
                readonly property int utilH: liveView.portrait ? 37 : 0
                readonly property int padsY: d.workstation ? transH + 34 : transH + utilH + (liveView.portrait ? 8 : 3)
                readonly property int padsH: d.workstation ? Math.max(30, Math.min(80, height-padsY-44)) : Math.max(24, height - padsY - 2)
                readonly property int modeW: Math.max(44, Math.min(60, Math.round(width * 0.145)))
                readonly property int gridW: d.workstation ? liveView.desktopPadW : Math.max(40, liveView.portrait ? width : width - modeW - 4)

                // Mirrored Transport Strip (outer Mix + rounded Play pill + Cue + Sync + Loop 4 + Expand)
                Row {
                    x: 0; y: 0; width: parent.width; height: parent.transH
                    spacing: 3
                    layoutDirection: d.rightSide && !liveView.portrait && !d.workstation ? Qt.RightToLeft : Qt.LeftToRight

                    Key {
                        visible: !liveView.portrait
                        width: Math.round((parent.width - 15) * 0.13); height: parent.height; rad: height/2
                        text: "Mix"; tint: d.ink; highlighted: liveView.hubOpen
                        onClicked: liveView.hubOpen = !liveView.hubOpen
                    }
                    Key {
                        width: liveView.portrait ? (parent.width - 9) / 4 : Math.round((parent.width - 15) * 0.21); height: parent.height; rad: height/2
                        text: d.track.playing ? "II" : "PLAY"
                        tint: liveView.th.textPrimary
                        fill: Qt.rgba(d.playCol.r, d.playCol.g, d.playCol.b, 0.26)
                        idleBorder: d.playCol
                        activeFill: d.playCol
                        activeBorder: Qt.lighter(d.playCol, 1.2)
                        activeTextColor: liveView.th.playText
                        highlighted: d.track.playing
                        enabled: d.track.count > 0
                        onClicked: d.cmd("play", 0, d.track.playing ? 0 : 1)
                    }
                    Key {
                        width: liveView.portrait ? (parent.width - 9) / 4 : Math.round((parent.width - 15) * 0.16); height: parent.height; rad: height/2
                        id: transportCueKey
                        objectName: "phantomTransportCue" + d.index
                        text: liveView.remote ? "CUE N/A" : "CUE"; tint: liveView.th.cueAccent
                        property double cueToken: 0
                        highlighted: !!d.track.transportCueHeld
                        enabled: d.track.count > 0 && liveView.deckAllowed(d.index) && !liveView.remote && !studio.controlsLocked && liveView.appForeground && !liveView.coveredByOverlay
                        ToolTip.visible: hovered
                        ToolTip.text: liveView.remote ? "Momentary transport CUE unavailable in remote mode" : "Set/return to transport cue; hold to audition"
                        function releaseCue() {
                            if (cueToken !== 0) { const token = cueToken; cueToken = 0; studio.transportCue(d.index, false, token) }
                        }
                        onPressed: cueToken = studio.transportCue(d.index, true, 0)
                        onReleased: releaseCue()
                        onCanceled: releaseCue()
                        onEnabledChanged: if (!enabled) releaseCue()
                        onVisibleChanged: if (!visible) releaseCue()
                        Component.onDestruction: releaseCue()
                    }
                    Key {
                        width: liveView.portrait ? (parent.width - 9) / 4 : Math.round((parent.width - 15) * 0.20); height: parent.height; rad: height/2
                        objectName: "phantomDeckSync" + d.index
                        text: liveView.syncLabel(d.index)
                        tint: liveView.isSynced(d.index) ? liveView.th.syncActive : ((d.track.bpm > 0 && liveView.deckTrack(1 - d.index).bpm > 0) ? d.ink : liveView.th.textMuted)
                        highlighted: liveView.isSynced(d.index)
                        enabled: liveView.deckAllowed(d.index) && !studio.controlsLocked
                        Accessible.name: "Sync Deck " + (d.index === 0 ? "A" : "B")
                        Accessible.description: liveView.syncDescription(d.index)
                        ToolTip.visible: hovered
                        ToolTip.text: liveView.syncDescription(d.index)
                        onClicked: d.cmd("match")
                    }
                    Key {
                        width: liveView.portrait ? (parent.width - 9) / 4 : Math.round((parent.width - 15) * 0.17); height: parent.height; rad: height/2
                        text: d.track.loop ? "EXIT" : "LOOP 4"
                        tint: liveView.th.loopActive; highlighted: d.track.loop
                        enabled: d.track.count > 0 && (d.track.loop || d.track.bpm > 0)
                        onClicked: d.cmd("loop", 4)
                    }
                    Key {
                        visible: !liveView.portrait
                        width: Math.max(28, parent.width - 15 - Math.round((parent.width-15)*0.13) - Math.round((parent.width-15)*0.21) - Math.round((parent.width-15)*0.16) - Math.round((parent.width-15)*0.20) - Math.round((parent.width-15)*0.17))
                        height: parent.height; rad: height/2
                        text: "BIG"; tint: d.ink
                        onClicked: { liveView.big = d.index; expanded.open() }
                    }
                }

                // Outer Vertical Pad Mode Tile (cycles Hot Cues, Loops, Jump, Pad FX, Sampler)
                Key {
                    objectName: "phantomPadModeBtn" + d.index
                    x: d.workstation ? parent.width-parent.gridW : (liveView.portrait ? 0 : (d.rightSide ? parent.width - parent.modeW : 0))
                    y: d.workstation ? parent.transH+5 : (liveView.portrait ? parent.transH + 4 : parent.padsY)
                    width: d.workstation ? parent.gridW : (liveView.portrait ? (parent.width - 8) * 0.52 : parent.modeW)
                    height: d.workstation ? 25 : (liveView.portrait ? parent.utilH : parent.padsH)
                    rad: 6
                    tint: d.ink
                    fill: liveView.th.surface
                    text: d.workstation ? ["HOT CUES","LOOPS","BEAT JUMP","PAD FX","SAMPLER"][d.mode] + "  ▾" : (liveView.portrait ? "" : "PADS\n") + ["CUES","LOOPS","JUMP","FX","SMPL"][d.mode]
                    onClicked: d.mode = (d.mode + 1) % 5
                }

                Row {
                    visible: liveView.portrait
                    x: (parent.width - 8) * 0.52 + 4; y: parent.transH + 4
                    width: parent.width - x; height: parent.utilH; spacing: 3
                    Key {
                        width: (parent.width - 3) / 2; height: parent.height
                        text: "MT"; tint: liveView.th.keyLockActive; highlighted: !!d.track.keyLock
                        onClicked: d.cmd("keyLock", 0, d.track.keyLock ? 0 : 1)
                    }
                    Key {
                        width: (parent.width - 3) / 2; height: parent.height
                        text: "PFL"; tint: liveView.th.cueAccent; highlighted: !!d.track.pfl
                        onClicked: d.cmd("pfl", 0, d.track.pfl ? 0 : 1)
                    }
                }

                // 2x4 Dynamic Performance Pad Grid
                Grid {
                    objectName: "phantomDesktopPadGrid" + d.index
                    x: d.workstation ? parent.width-parent.gridW : (liveView.portrait ? 0 : (d.rightSide ? 0 : parent.modeW + 4))
                    y: parent.padsY
                    width: parent.gridW
                    height: parent.padsH
                    columns: 4; rows: 2; spacing: 3

                    Repeater {
                        model: 8
                        Key {
                            required property int index
                            objectName: d.mode === 3 ? ("phantomDeck" + d.index + "FxPad" + index) : ""
                            width: Math.max(1, (parent.width - 9) / 4)
                            height: Math.max(1, (parent.height - 3) / 2)
                            rad: 5
                            readonly property bool hasCue: !!(d.track.cueMask & (1 << index))
                            readonly property color cueCol: liveView.cuePalette[index]
                            readonly property bool fxLit: d.mode === 3 && index < 6 && d.track.fxSlot === index
                            readonly property bool fxQueued: d.mode === 3 && ((index < 6 && d.track.fxPendingSlot === index) || (index === 6 && !!d.track.backJumpPending))
                            readonly property string cueLabel: String((d.labels && d.labels[index]) || ("Cue " + (index + 1)))
                            ToolTip.visible: hovered && ((d.workstation && d.mode === 0) || (d.mode === 3 && index < 7))
                            ToolTip.text: d.mode === 0 ? cueLabel : index === 5 ? "Vinyl half speed; Key Lock off, base tempo at least 1×. FX Off restores base." : index === 6 ? (d.track.backJumpResult === 4 ? "Jump unavailable; retry when earlier audio is cached" : "Jump back two beats (known tempo and enough history)") : index === 2 ? "3/4 beat filtered delay" :
                                (index === 3 || index === 4 ? "Four-beat sweep; holds until FX Off" : "Beat-based delay")
                            readonly property bool classicCue: d.mode === 0 && liveView.th.padSolidCueFill
                            enabled: d.mode === 3 ? (!liveView.remote && (index === 7 ||
                                ((index < 6 || index === 6) && (index === 6 ? !!d.track.padFxBack : !!d.track[["padFxHalf","padFxWhole","padFxDub","padFxLp","padFxHp","padFxHalfSpeed"][index]]) && !studio.safeMode && !studio.controlsLocked && liveView.appForeground && !liveView.coveredByOverlay))) :
                                (d.mode === 4 || (d.track.count > 0 && (d.mode === 0 || d.track.bpm > 0)))
                            tint: d.mode === 0 ? (hasCue ? "#FFFFFF" : liveView.th.textMuted)
                                : d.mode === 3 && !enabled ? liveView.th.textMuted : d.ink
                            fill: classicCue ? Qt.rgba(cueCol.r, cueCol.g, cueCol.b, 0.24) : liveView.th.controlBg
                            idleBorder: classicCue ? Qt.rgba(cueCol.r, cueCol.g, cueCol.b, 0.58) : liveView.th.border
                            activeFill: d.mode === 0 ? (classicCue ? cueCol : Qt.darker(cueCol, 1.55)) : Qt.darker(d.ink, 1.55)
                            activeBorder: d.mode === 0 ? Qt.lighter(cueCol, 1.25) : d.ink
                            activeTextColor: classicCue && (index === 1 || index === 3) ? "#0B0D12" : "#FFFFFF"
                            highlighted: (d.mode === 0 && hasCue) || fxLit
                            Accessible.name: d.mode === 0 ? ("Hot cue " + (index + 1) + ": " + cueLabel) : text
                            text: d.mode === 0 ? (d.workstation ? String(index + 1) : cueLabel.toUpperCase())
                                : d.mode === 1 ? ("L " + d.loops[index])
                                : d.mode === 2 ? ((d.jumps[index] > 0 ? "+" : "") + d.jumps[index])
                                : d.mode === 3 ? (liveView.padFxNames[index] + (index === 5 && d.track.keyLock ? "\nKey Off" : index === 5 && Number(d.track.baseSpeed || 1)<1 ? "\n≥1×" : "") + (fxQueued ? "…" : (index === 6 && d.track.backJumpResult === 4 ? "\nRetry" : "")))
                                : liveView.samplerNames[index]
                            onPressAndHold: {
                                if(d.mode === 0 && !liveView.remote){
                                    rename.strip = d; rename.pad = index
                                    labelEdit.text = String((d.labels && d.labels[index]) || ("Cue " + (index + 1)))
                                    rename.open()
                                }
                            }
                            onClicked: {
                                if(d.mode === 0) d.cmd("pad", index)
                                else if(d.mode === 1) d.cmd("loop", d.loops[index])
                                else if(d.mode === 2) d.cmd("jump", d.jumps[index])
                                else if(d.mode === 3 && (index < 6 || index === 6 || index === 7)) d.cmd("padFx", index)
                                else if(d.mode === 4) d.cmd("sampler", index)
                            }
                        }
                    }
                }
                Grid {
                    visible: d.workstation && parent.height >= parent.padsY+parent.padsH+48
                    x: parent.width-parent.gridW; y: parent.padsY+parent.padsH+6
                    width: parent.gridW; height: 42; columns: 3; rows: 2; spacing: 3
                    Repeater {
                        model: [1,2,4,8,16,32]
                        Key {
                            required property int modelData
                            width: (parent.width-6)/3; height: (parent.height-3)/2
                            text: String(modelData); tint: liveView.th.loopActive
                            enabled: d.track.count > 0 && d.track.bpm > 0
                            onClicked: d.cmd("loop",modelData)
                        }
                    }
                }
                Rectangle {
                    objectName: "phantomDeck" + d.index + "FxUnavailableBadge"
                    // Partial availability is shown on each unsupported pad.
                    visible: false
                    x: liveView.portrait ? 4 : (d.rightSide ? 4 : parent.modeW + 8)
                    y: parent.padsY + Math.max(2, (parent.padsH - height) / 2)
                    width: Math.max(40, parent.gridW - 8)
                    height: Math.min(parent.padsH - 4, 24)
                    radius: 5
                    color: Qt.rgba(liveView.th.surface.r, liveView.th.surface.g, liveView.th.surface.b, 0.92)
                    border.color: liveView.th.borderStrong
                    Text {
                        anchors.centerIn: parent
                        width: parent.width - 10
                        horizontalAlignment: Text.AlignHCenter
                        elide: Text.ElideRight
                        text: "Deck Pad FX unavailable"
                        color: liveView.th.textSecondary
                        font.pixelSize: 10
                        font.bold: true
                    }
                }
            }
        }
    }

    // Mobile-only horizontal controls. One latest-value timer per active gesture;
    // release flushes the final value and holds it until the engine snapshot
    // acknowledges it (or a bounded timeout). No generic changed() dependency.
    component TouchFader: Item {
        id: fader
        required property int deckId
        required property string operation
        property int mixerKey: 0
        required property string label
        required property color tint
        property real from: 0
        property real to: 1
        property real neutral: -999
        property real engineValue: 0
        property real step: 0.01
        property string unit: "percent"
        property real baseBpm: 0
        property string bpmState: ""
        property bool dragging: false
        property bool awaiting: false
        property bool dirty: false
        property real localValue: from
        property real lastSent: -999
        readonly property real shown: dragging || awaiting ? localValue : bounded(engineValue)
        readonly property real fraction: (shown - from) / Math.max(0.001, to - from)
        height: 48
        opacity: enabled ? 1 : 0.48

        function bounded(v) {
            return Math.max(from, Math.min(to, Number.isFinite(v) ? v : from))
        }
        function quantized(v) {
            return bounded(Math.round(bounded(v) / step) * step)
        }
        function display(v) {
            if (unit === "tempo") {
                const pct = (v - 1) * 100
                const bpmStr = baseBpm > 0
                    ? (baseBpm * v).toFixed(1) + " BPM"
                    : (bpmState === "pending" ? "Analyzing…" : bpmState === "queued" ? "BPM queued" : bpmState === "unknown" ? "BPM unknown" : "— BPM")
                return bpmStr + "  ·  " + (pct > 0 ? "+" : "") + pct.toFixed(1) + "%"
            }
            if (unit === "eq") {
                const db = (v - 1) * 18
                return (db > 0 ? "+" : "") + db.toFixed(1) + " dB"
            }
            if (unit === "filter") return Math.abs(v) < 0.005 ? "Off" :
                ((v < 0 ? "LP " : "HP ") + Math.round(Math.abs(v) * 100) + "%")
            return Math.round(v * 100) + "%"
        }
        function stage(v) {
            localValue = quantized(v)
            dirty = Math.abs(localValue - lastSent) > step / 2
        }
        function flush() {
            if (!enabled || !visible || !dirty) return
            lastSent = localValue
            dirty = false
            liveView.send(deckId, operation, mixerKey, localValue)
        }
        function finish() {
            if (!dragging) return
            flush()
            awaiting = Math.abs(engineValue - localValue) > step / 2
            dragging = false
            if (awaiting) ack.restart()
        }
        function nudge(v) {
            if (!enabled || !visible) return
            lastSent = -999
            dragging = true
            stage(v)
            finish()
        }
        function cancelGesture() {
            dragging = false
            dirty = false
            awaiting = false
            lastSent = -999
            ack.stop()
        }
        onEngineValueChanged: {
            if (!dragging && awaiting && Math.abs(engineValue - localValue) <= step / 2) {
                awaiting = false
                ack.stop()
            }
        }
        onEnabledChanged: if (!enabled) cancelGesture()
        onVisibleChanged: if (!visible) cancelGesture()
        Connections { target: liveView; function onMixerGestureEpochChanged() { fader.cancelGesture() } }
        Timer { interval: 34; repeat: true; running: fader.dragging; onTriggered: fader.flush() }
        Timer { id: ack; interval: 600; onTriggered: fader.awaiting = false }

        // Full-height hit target. Wait for horizontal intent before claiming
        // the gesture. A vertical swipe can still scroll even from the fader.
        Text {
            anchors.left: parent.left; anchors.right: readout.left
            anchors.top: parent.top; anchors.topMargin: 1
            text: fader.label; color: liveView.th.textSecondary; font.pixelSize: 12; font.bold: true
        }
        Text {
            id: readout
            anchors.right: parent.right; anchors.top: parent.top; anchors.topMargin: 1
            text: fader.display(fader.shown); color: fader.tint
            font.pixelSize: 12; font.bold: true; font.family: "monospace"
        }
        Rectangle {
            id: rail
            x: 11; width: Math.max(1, parent.width - 22)
            y: parent.height - 19; height: 5; radius: 3; color: liveView.th.border
            Rectangle { height: parent.height; width: parent.width * fader.fraction; radius: 3; color: fader.tint; opacity: 0.7 }
            Rectangle {
                visible: fader.neutral >= fader.from && fader.neutral <= fader.to
                x: parent.width * (fader.neutral - fader.from) / Math.max(0.001,fader.to-fader.from) - 1
                width: 2; height: 11; anchors.verticalCenter: parent.verticalCenter; color: liveView.th.textPrimary
            }
            Rectangle {
                x: parent.width * fader.fraction - width / 2
                width: 22; height: 22; radius: 11; anchors.verticalCenter: parent.verticalCenter
                color: fader.dragging ? fader.tint : liveView.th.surfaceRaised
                border.width: 2; border.color: fader.tint
            }
        }
        MouseArea {
            anchors.fill: parent
            preventStealing: fader.dragging
            enabled: fader.enabled
            property real startX: 0
            property real startY: 0
            property int pressEpoch: -1
            function at(x) { return fader.from + (x - rail.x) / rail.width * (fader.to - fader.from) }
            onPressed: m => {
                startX = m.x
                startY = m.y
                pressEpoch = liveView.mixerGestureEpoch
            }
            onPositionChanged: m => {
                if (!pressed || pressEpoch !== liveView.mixerGestureEpoch) return
                if (!fader.dragging) {
                    const dx = Math.abs(m.x - startX), dy = Math.abs(m.y - startY)
                    if (dx < 8 || dx <= dy) return
                    ack.stop()
                    fader.lastSent = -999
                    fader.dragging = true
                    fader.stage(at(m.x))
                    fader.flush()
                } else fader.stage(at(m.x))
            }
            onReleased: m => {
                if (pressEpoch !== liveView.mixerGestureEpoch) return
                if (fader.dragging) {
                    fader.stage(at(m.x))
                    fader.finish()
                } else if (Math.abs(m.x - startX) < 8 && Math.abs(m.y - startY) < 8) {
                    fader.nudge(at(m.x))
                }
            }
            onCanceled: { pressEpoch = -1; fader.cancelGesture() }
        }
    }

    component TouchDeckMixer: Rectangle {
        id: channel
        required property int deckId
        readonly property var trk: liveView.deckTrack(deckId)
        readonly property color tint: deckId === 0 ? liveView.th.deckA : liveView.th.deckB
        enabled: liveView.deckAllowed(deckId)
        radius: 9; color: liveView.th.surface; border.color: liveView.th.border
        height: controls.implicitHeight + 20
        Column {
            id: controls
            anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top
            anchors.margins: 10; spacing: 4
            Row {
                width: parent.width; height: 44; spacing: 6
                Text { width: parent.width - 154; anchors.verticalCenter: parent.verticalCenter
                    text: "DECK " + (channel.deckId ? "B" : "A"); color: channel.tint; font.pixelSize: 15; font.bold: true }
                Key { width: 72; height: 44; text: "Key Lock"; tint: channel.tint; highlighted: !!channel.trk.keyLock
                    onClicked: liveView.send(channel.deckId,"keyLock",0,channel.trk.keyLock ? 0 : 1) }
                Key { width: 70; height: 44; text: "PFL"; tint: liveView.th.cueAccent; highlighted: !!channel.trk.pfl
                    onClicked: liveView.send(channel.deckId,"pfl",0,channel.trk.pfl ? 0 : 1) }
            }
            TouchFader {
                id: tempo
                objectName: "phantomTempo" + (channel.deckId ? "B" : "A")
                width: parent.width; deckId: channel.deckId; operation: "tempo"; label: "Tempo"; tint: channel.tint
                from: 0.5; to: 2; neutral: 1; step: 0.001; unit: "tempo"; baseBpm: channel.trk.bpm || 0
                bpmState: channel.trk.bpmState || ""
                engineValue: channel.trk.baseSpeed ?? channel.trk.speed ?? 1
                enabled: channel.enabled && channel.trk.count > 0
            }
            Row {
                width: parent.width; height: 44; spacing: 6
                Key { width: (parent.width - 12) / 3; height: parent.height; text: "− 0.1%"; tint: channel.tint; enabled: tempo.enabled
                    onClicked: tempo.nudge(tempo.shown - 0.001) }
                Key { width: (parent.width - 12) / 3; height: parent.height; text: "Reset"; enabled: tempo.enabled
                    onClicked: tempo.nudge(1) }
                Key { width: (parent.width - 12) / 3; height: parent.height; text: "+ 0.1%"; tint: channel.tint; enabled: tempo.enabled
                    onClicked: tempo.nudge(tempo.shown + 0.001) }
            }
            Rectangle { width: parent.width; height: 1; color: liveView.th.border }
            Repeater {
                model: ["Gain", "Low", "Mid", "High", "Filter", "Volume", "Echo"]
                TouchFader {
                    required property int index
                    required property string modelData
                    width: controls.width; deckId: channel.deckId; tint: channel.tint
                    objectName: index === 6 ? ("phantomDeck" + channel.deckId + "EchoFader") : ""
                    label: index === 6 ? (liveView.remote ? "Echo · local only" : studio.safeMode ? "Echo · Safe bypass" : "Echo · 250 ms") : modelData
                    operation: index === 0 ? "trim" : index === 4 ? "filter" : index === 6 ? "echo" : "level"
                    mixerKey: 2 + channel.deckId * 4 + (index === 5 ? 0 : index)
                    from: index === 4 ? -1 : 0
                    to: index >= 4 ? 1 : 2
                    neutral: index === 4 || index === 6 ? 0 : index < 4 ? 1 : -999
                    unit: index >= 1 && index <= 3 ? "eq" : index === 4 ? "filter" : "percent"
                    engineValue: index === 0 ? (channel.trk.trim ?? 1) :
                        index === 4 ? (channel.trk.filter ?? 0) :
                        index === 6 ? (channel.trk.echo ?? 0) :
                        (liveView.stateTick >= 0 ? liveView.value(mixerKey) : 0)
                    enabled: index === 6 ? liveView.deckEchoAllowed(channel.deckId) :
                        channel.enabled && (index === 0 || index === 4 || liveView.mixerAllowed)
                }
            }
        }
    }

    // Mobile mixer uses an opaque surface, keeping only the two track headers and
    // the pinned crossfader visible. Desktop retains its existing rotary layout.
    Component {
        id: touchHubComponent
        Item {
            id: touchHub
            property int selectedDeck: 0
            enabled: liveView.appForeground
            Row {
                id: touchHeader
                width: parent.width; height: 44; spacing: 6
                Text {
                    width: liveView.portrait ? 64 : parent.width
                    anchors.verticalCenter: parent.verticalCenter
                    color: liveView.th.textPrimary; text: "MIXER"; font.pixelSize: 14; font.bold: true
                }
                Repeater {
                    model: 2
                    Key {
                        required property int index
                        visible: liveView.portrait
                        width: Math.max(0,(touchHeader.width - 76) / 2); height: 44
                        text: "Deck " + (index ? "B" : "A"); tint: index === 0 ? liveView.th.deckA : liveView.th.deckB
                        highlighted: touchHub.selectedDeck === index
                        objectName: "phantomMixerDeck" + (index ? "B" : "A")
                        enabled: liveView.deckAllowed(index)
                        onClicked: {
                            liveView.mixerGestureEpoch++
                            touchHub.selectedDeck = index
                            touchScroll.contentY = 0
                        }
                    }
                }
            }
            Flickable {
                id: touchScroll
                objectName: "phantomTouchMixerScroll"
                anchors.top: touchHeader.bottom; anchors.topMargin: 6
                anchors.bottom: parent.bottom; width: parent.width
                contentWidth: width; contentHeight: touchContent.implicitHeight
                clip: true; boundsBehavior: Flickable.StopAtBounds
                flickableDirection: Flickable.VerticalFlick
                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded; interactive: true }
                Column {
                    id: touchContent
                    width: Math.max(1, touchScroll.width - 16); spacing: 8
                    Row {
                        width: parent.width; spacing: 8
                        Repeater {
                            model: 2
                            TouchDeckMixer {
                                required property int index
                                deckId: index
                                visible: !liveView.portrait || touchHub.selectedDeck === index
                                width: liveView.portrait ? touchContent.width : (touchContent.width - 8) / 2
                            }
                        }
                    }
                    Rectangle {
                        width: parent.width; height: masterControls.implicitHeight + 20
                        radius: 9; color: liveView.th.surface; border.color: liveView.th.border
                        Column {
                            id: masterControls
                            anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top
                            anchors.margins: 10; spacing: 5
                            Text { text: "MASTER / MONITOR"; color: liveView.th.textPrimary; font.pixelSize: 14; font.bold: true }
                            TouchFader {
                                width: parent.width; deckId: 4; operation: "level"; mixerKey: 1
                                label: "Master volume"; tint: liveView.th.accent; enabled: liveView.mixerAllowed
                                engineValue: liveView.stateTick >= 0 ? liveView.value(1) : 0.45
                            }
                            Row {
                                width: parent.width; height: 44; spacing: 6
                                Key { width: (parent.width - 6) / 2; height: parent.height; text: "Split cue"; tint: liveView.th.cueAccent
                                    highlighted: liveView.splitCueOn; enabled: liveView.mixerAllowed
                                    onClicked: liveView.send(4,"splitCue",0,liveView.splitCueOn ? 0 : 1) }
                                Key { width: (parent.width - 6) / 2; height: parent.height; text: liveView.autoMixOn ? "Take over" : "Automate"; tint: liveView.th.syncActive
                                    highlighted: liveView.autoMixOn; enabled: liveView.mixerAllowed
                                    onClicked: liveView.send(4,"automix",0,liveView.autoMixOn ? 0 : 1) }
                            }
                            Text {
                                width: parent.width; visible: liveView.automateStatusText.length > 0
                                text: liveView.automateStatusText; color: liveView.th.textSecondary
                                font.pixelSize: 11; wrapMode: Text.WordWrap
                            }
                            TouchFader {
                                width: parent.width; deckId: 4; operation: "cueMix"; label: "Cue / Master"
                                tint: liveView.th.cueAccent; enabled: liveView.mixerAllowed && liveView.splitCueOn
                                engineValue: liveView.cueMixVal
                            }
                            Text { text: "Crossfader curve"; color: liveView.th.textSecondary; font.pixelSize: 12; font.bold: true }
                            Row {
                                width: parent.width; height: 44; spacing: 6
                                Repeater {
                                    model: ["Linear","Smooth","Cut"]
                                    Key {
                                        required property int index
                                        required property string modelData
                                        width: (masterControls.width - 12) / 3; height: 44; text: modelData
                                        highlighted: (liveView.remote ? Number(liveView.remoteState.curve || 0) : studio.curve()) === index
                                        enabled: liveView.mixerAllowed
                                        onClicked: liveView.send(4,"curve",index,index)
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    // ==================== EXPANDABLE SMART MIXER & FX HUB ====================
    // Keeps both Top Track Headers AND Pinned Bottom Crossfader visible & operational!
    Rectangle {
        id: smartHub
        visible: liveView.hubOpen
        z: 10
        x: 4; y: liveView.head + 2
        width: Math.max(1, liveView.width - 8)
        height: Math.max(40, liveView.height - liveView.head - liveView.bar - 4)
        radius: 8
        color: liveView.touchMixer ? liveView.th.bg : Qt.rgba(liveView.th.bg.r, liveView.th.bg.g, liveView.th.bg.b, 0.95)
        border.color: liveView.th.borderStrong
        Loader {
            anchors.fill: parent; anchors.margins: 8
            active: liveView.touchMixer && liveView.hubOpen
            sourceComponent: touchHubComponent
        }

        Flickable {
            id: hubScroll
            visible: !liveView.touchMixer
            anchors.fill: parent; anchors.margins: 6
            contentWidth: width; contentHeight: hubContent.height
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            Column {
            id: hubContent
            width: hubScroll.width
            height: liveView.portrait ? implicitHeight : hubScroll.height
            spacing: 4

            Repeater {
                model: 2
                Flow {
                    id: chRow
                    required property int index
                    width: parent.width
                    height: liveView.portrait ? 204 : Math.max(48, (parent.height - (liveView.automateStatusText.length > 0 ? 58 : 38)) / 2)
                    spacing: 4
                    enabled: liveView.deckAllowed(index)
                    readonly property var trk: liveView.deckTrack(index)
                    readonly property color col: index === 0 ? liveView.th.deckA : liveView.th.deckB

                    Rectangle {
                        width: liveView.portrait ? 38 : 26; height: liveView.portrait ? 34 : parent.height; radius: 5
                        color: Qt.darker(chRow.col, 2.8); border.color: chRow.col
                        Text { anchors.centerIn: parent; text: "ABCD"[chRow.index]; color: liveView.th.textPrimary; font.bold: true; font.pixelSize: 13 }
                    }

                    Grid {
                        columns: liveView.portrait ? 2 : 1
                        width: liveView.portrait ? Math.max(40, chRow.width - 42) : 40
                        height: liveView.portrait ? 34 : parent.height; spacing: 2
                        Key {
                            width: liveView.portrait ? (parent.width - 2) / 2 : parent.width; height: liveView.portrait ? parent.height : (parent.height - 2) / 2; rad: 4
                            text: "MT"; tint: liveView.th.keyLockActive
                            highlighted: !!chRow.trk.keyLock
                            onClicked: liveView.send(chRow.index, "keyLock", 0, chRow.trk.keyLock ? 0 : 1)
                        }
                        Key {
                            width: liveView.portrait ? (parent.width - 2) / 2 : parent.width; height: liveView.portrait ? parent.height : (parent.height - 2) / 2; rad: 4
                            text: "PFL"; tint: liveView.th.cueAccent
                            highlighted: !!chRow.trk.pfl
                            onClicked: liveView.send(chRow.index, "pfl", 0, chRow.trk.pfl ? 0 : 1)
                        }
                    }

                    Repeater {
                        model: ["Gain","Low","Mid","High","Filter","Echo","Vol","Tempo"]
                        Column {
                            required property int index
                            required property string modelData
                            width: Math.max(24, Math.floor(liveView.portrait ? (chRow.width - 12) / 4 : (chRow.width - 102) / 8))
                            height: liveView.portrait ? 80 : chRow.height
                            opacity: index === 5 && !liveView.deckEchoAllowed(chRow.index) ? 0.42 : 1.0
                            Text {
                                anchors.horizontalCenter: parent.horizontalCenter
                                text: modelData; color: index === 5 && !liveView.deckEchoAllowed(chRow.index) ? liveView.th.textMuted : chRow.col; font.pixelSize: 9; font.bold: true
                            }
                            Dial {
                                id: hubDial
                                objectName: index === 5 ? ("phantomDeck" + chRow.index + "EchoDial") : ""
                                width: Math.max(16, Math.min(parent.width, parent.height - 14)); height: width
                                anchors.horizontalCenter: parent.horizontalCenter
                                property int kKnob: 2 + chRow.index * 4 + (index === 6 ? 0 : (index - 1))
                                from: index === 4 ? -1 : (index === 7 ? 0.5 : 0)
                                to: (index === 5 || index === 6 || index === 4) ? 1 : 2
                                readonly property real engineValue: (liveView.touchMixer || !liveView.hubOpen || !liveView.ready) ? -999
                                    : index === 0 ? (chRow.trk.trim ?? 1)
                                    : (index >= 1 && index <= 3) ? (liveView.stateTick >= 0 ? liveView.value(2 + chRow.index * 4 + index) : 0)
                                    : index === 4 ? (chRow.trk.filter ?? 0)
                                    : index === 5 ? (chRow.trk.echo ?? 0)
                                    : index === 6 ? (liveView.stateTick >= 0 ? liveView.value(2 + chRow.index * 4) : 0)
                                    : (chRow.trk.baseSpeed ?? chRow.trk.speed ?? 1)
                                onEngineValueChanged: if(engineValue > -998 && !pressed) value = engineValue
                                onPressedChanged: if(!pressed && engineValue > -998) value = engineValue
                                stepSize: index === 5 ? 0.01 : 0
                                enabled: index === 5 ? liveView.deckEchoAllowed(chRow.index) : liveView.deckAllowed(chRow.index) && ((index >= 1 && index <= 3) || index === 6 ? liveView.mixerAllowed : true)
                                ToolTip.visible: index === 5 && hovered
                                ToolTip.text: liveView.remote ? "Echo is local-only" : studio.safeMode ? "Echo bypassed in Safe Mode" : "Deck Echo · fixed 250 ms delay (not beat-synced)"
                                onMoved: {
                                    if(index === 0) liveView.send(chRow.index, "trim", 0, value)
                                    else if(index >= 1 && index <= 3) liveView.send(chRow.index, "level", 2 + chRow.index * 4 + index, value)
                                    else if(index === 4) liveView.send(chRow.index, "filter", 0, value)
                                    else if(index === 5) liveView.send(chRow.index, "echo", 0, value)
                                    else if(index === 6) liveView.send(chRow.index, "level", 2 + chRow.index * 4, value)
                                    else if(index === 7) liveView.send(chRow.index, "tempo", 0, value)
                                }
                            }
                        }
                    }
                }
            }

            Flow {
                width: parent.width; height: liveView.portrait ? implicitHeight : 30; spacing: 4
                Key { width: 54; height: 30; text: "▼ Hub"; tint: liveView.th.accent; onClicked: liveView.hubOpen = false }
                Text { text: "Mst"; color: liveView.th.textSecondary; font.pixelSize: 10; height: 26; verticalAlignment: Text.AlignVCenter }
                Slider {
                    id: masterHubSlider
                    width: parent.width * 0.18; height: 26
                    readonly property real engineValue: (liveView.touchMixer || !liveView.hubOpen || !liveView.ready) ? -999
                        : (liveView.stateTick >= 0 ? liveView.value(1) : 0.45)
                    onEngineValueChanged: if(engineValue > -998 && !pressed) value = engineValue
                    onPressedChanged: if(!pressed && engineValue > -998) value = engineValue
                    enabled: liveView.mixerAllowed
                    onMoved: liveView.send(4, "level", 1, value)
                }
                Key {
                    width: 48; height: 26; text: "Split"; tint: liveView.th.cueAccent
                    highlighted: liveView.splitCueOn
                    enabled: liveView.mixerAllowed
                    onClicked: liveView.send(4, "splitCue", 0, liveView.splitCueOn ? 0 : 1)
                }
                Slider {
                    id: cueMixSlider
                    width: parent.width * 0.14; height: 26
                    enabled: liveView.mixerAllowed && liveView.splitCueOn
                    from: 0; to: 1
                    readonly property real engineValue: (liveView.touchMixer || !liveView.hubOpen) ? -999 : liveView.cueMixVal
                    onEngineValueChanged: if(engineValue > -998 && !pressed) value = engineValue
                    onPressedChanged: if(!pressed && engineValue > -998) value = engineValue
                    onMoved: liveView.send(4, "cueMix", 0, value)
                }
                Key {
                    width: 76; height: 26; text: liveView.autoMixOn ? "Take over" : "Automate"; tint: liveView.th.syncActive
                    ToolTip.visible: hovered && liveView.automateStatusText.length > 0
                    ToolTip.text: liveView.automateStatusText
                    highlighted: liveView.autoMixOn
                    enabled: liveView.mixerAllowed
                    onClicked: liveView.send(4, "automix", 0, liveView.autoMixOn ? 0 : 1)
                }
                Repeater {
                    model: ["Lin","Smth","Cut"]
                    Key {
                        required property int index
                        required property string modelData
                        width: 42; height: 26
                        text: modelData; highlighted: (liveView.remote ? Number(liveView.remoteState.curve || 0) : studio.curve()) === index
                        enabled: liveView.mixerAllowed
                        onClicked: liveView.send(4, "curve", index, index)
                    }
                }
            }
            Text {
                objectName: "phantomHubAutomateStatus"
                width: parent.width
                visible: liveView.automateStatusText.length > 0
                text: liveView.automateStatusText
                color: liveView.autoMixOn ? liveView.th.syncActive : liveView.th.textSecondary
                font.pixelSize: 10
                font.bold: liveView.autoMixOn
                elide: Text.ElideRight
            }
            }
        }
    }

    // ==================== FLOATING NON-BLOCKING AUTOMATE STATUS BANNER ====================
    Rectangle {
        id: automateBanner
        objectName: "phantomAutomateStatusBanner"
        z: 12
        visible: liveView.automateStatusText.length > 0 && !liveView.hubOpen
        anchors.horizontalCenter: parent.horizontalCenter
        y: Math.max(4, liveView.height - liveView.bar - height - 4)
        width: Math.min(Math.max(40, liveView.width - 16), automateBannerText.implicitWidth + 24)
        height: Math.max(22, automateBannerText.implicitHeight + 8)
        radius: 11
        color: Qt.rgba(liveView.th.surfaceRaised.r, liveView.th.surfaceRaised.g, liveView.th.surfaceRaised.b, 0.94)
        border.color: liveView.autoMixOn ? liveView.th.syncActive : liveView.th.borderStrong
        Text {
            id: automateBannerText
            anchors.centerIn: parent
            width: Math.min(implicitWidth, Math.max(24, liveView.width - 40))
            horizontalAlignment: Text.AlignHCenter
            elide: Text.ElideRight
            text: liveView.automateStatusText
            color: liveView.autoMixOn ? liveView.th.syncActive : liveView.th.textPrimary
            font.pixelSize: 11
            font.bold: liveView.autoMixOn
        }
    }

    // ==================== PINNED BOTTOM BAR: Link + Smart Hub + Automate + Permanent Crossfader + Studio ====================
    Rectangle {
        y: liveView.height - liveView.bar
        width: liveView.width; height: liveView.bar
        color: liveView.th.surface
        border.color: liveView.th.border

        Row {
            anchors.fill: parent; anchors.leftMargin: 4; anchors.rightMargin: 4; spacing: 4

            Key {
                id: linkButton
                width: liveView.portrait ? 44 : 62; height: parent.height - 4; anchors.verticalCenter: parent.verticalCenter
                text: liveView.remote ? (liveView.ready ? "PC Link" : "Offline") : "Link"
                tint: liveView.remote ? liveView.th.ok : liveView.th.textSecondary
                highlighted: liveView.remote && liveView.ready
                onClicked: liveView.link()
            }
            Key {
                id: hubButton
                objectName: "phantomMixerHubButton"
                width: liveView.portrait ? 46 : 54; height: parent.height - 4; anchors.verticalCenter: parent.verticalCenter
                text: liveView.hubOpen ? "▼ Hub" : "▲ Hub"
                tint: liveView.th.accent; highlighted: liveView.hubOpen
                onClicked: liveView.hubOpen = !liveView.hubOpen
            }
            Key {
                id: quickAutomateButton
                objectName: "phantomQuickAutomateButton"
                width: liveView.portrait ? 62 : (liveView.phone ? 76 : 80)
                height: parent.height - 4; anchors.verticalCenter: parent.verticalCenter
                text: liveView.ghostMixOn ? "Ghost off" : (liveView.autoMixOn ? "Take over" : "Automate")
                tint: liveView.th.syncActive
                highlighted: liveView.autoMixOn || liveView.ghostMixOn
                enabled: liveView.mixerAllowed
                ToolTip.visible: hovered && liveView.automateStatusText.length > 0
                ToolTip.text: liveView.automateStatusText
                onClicked: {
                    if (liveView.ghostMixOn) studio.setGhostMix(false)
                    else liveView.send(4, "automix", 0, liveView.autoMixOn ? 0 : 1)
                }
            }
            Text { id: crossA; text: "A"; color: liveView.th.deckA; font.bold: true; font.pixelSize: 11; anchors.verticalCenter: parent.verticalCenter }
            Slider {
                id: cross
                objectName: "phantomCrossfader"
                width: Math.max(40, parent.width - linkButton.width - hubButton.width - quickAutomateButton.width - crossA.width - crossB.width - studioButton.width - parent.spacing * 6)
                height: parent.height
                enabled: liveView.mixerAllowed
                onMoved: liveView.send(4, "level", 0, value)
            }
            Text { id: crossB; text: "B"; color: liveView.th.deckB; font.bold: true; font.pixelSize: 11; anchors.verticalCenter: parent.verticalCenter }
            Key {
                id: studioButton
                objectName: "phantomStudioButton"
                width: liveView.portrait ? 48 : 64; height: parent.height - 4; anchors.verticalCenter: parent.verticalCenter
                text: liveView.remote ? "Mixer" : "Studio"
                onClicked: { if(liveView.remote) liveView.hubOpen = !liveView.hubOpen; else liveView.desk() }
            }
        }
    }

    // ==================== EXPANDED PRECISION SCRATCH PLATTER MODAL ====================
    Popup {
        id: expanded; objectName: "phantomExpandedPlatter"; anchors.centerIn: parent
        width: Math.max(120, Math.min(liveView.width * 0.9, liveView.height * 0.94)); height: width
        modal: true; padding: 6
        onClosed: liveView.big = -1
        background: Rectangle { radius: 14; color: Qt.rgba(liveView.th.bg.r, liveView.th.bg.g, liveView.th.bg.b, 0.96); border.color: liveView.th.borderStrong }
        Platter {
            anchors.fill: parent
            info: liveView.deckTrack(Math.max(0, liveView.big))
            prefs: liveView.prefs
            theme: liveView.th
            deckIndex: Math.max(0, liveView.big)
            accent: Math.max(0, liveView.big) === 0 ? liveView.th.deckA : liveView.th.deckB
            synced: liveView.isSynced(Math.max(0, liveView.big))
            enabled: liveView.big >= 0 && liveView.deckAllowed(liveView.big)
            onGesture: (frame,bend,drag) => liveView.sendWheel(liveView.big,frame,bend,drag)
        }
        Key { anchors.top: parent.top; anchors.right: parent.right; width: liveView.phone ? 76 : 64; height: liveView.phone ? 38 : 30; text: "Close"; onClicked: expanded.close() }
    }

    // ==================== RENAME OR CLEAR HOT CUE DIALOG ====================
    Dialog {
        id: rename; objectName: "phantomRenameDialog"; property var strip; property int pad
        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(340, Math.max(220, liveView.width - 28))
        modal: true; title: "Hot Cue " + (pad + 1)
        standardButtons: Dialog.Save | Dialog.Reset | Dialog.Cancel
        background: Rectangle { radius: 10; color: liveView.th.surface; border.color: liveView.th.borderStrong; border.width: 1 }
        onClosed: strip = null
        contentItem: ColumnLayout {
            TextField { id: labelEdit; Layout.fillWidth: true; maximumLength: 12; placeholderText: "Intro, Drop, Break…" }
        }
        onAccepted: {
            if(!strip) return
            let copy = Array.isArray(strip.labels) ? strip.labels.slice() : ["Intro","Build","Drop","Break","Outro","Cue 6","Cue 7","Cue 8"]
            while (copy.length < 8) copy.push("Cue " + (copy.length + 1))
            copy[pad] = labelEdit.text.trim() || ("Cue " + (pad + 1))
            strip.labels = copy
            studio.setScreenValue("liveLabels" + strip.index, copy)
        }
        onReset: {
            if(!strip) return
            strip.cmd("clearCue", pad)
            rename.close()
        }
    }

    // ==================== CONFIRM REPLACING A PLAYING DECK (D-DISC1) ====================
    Dialog {
        id: confirmReplacePlaying
        objectName: "phantomConfirmReplacePlayingDialog"
        property int targetDeck: 0
        property var targetPath: ""
        property string targetLabel: ""
        property bool targetRemote: false
        property bool targetUrlImport: false
        anchors.centerIn: parent
        width: Math.min(380, Math.max(240, liveView.width - 28))
        modal: true
        title: "Deck " + (targetDeck === 0 ? "A" : "B") + " is playing"
        background: Rectangle { radius: 10; color: liveView.th.surface; border.color: liveView.th.warning; border.width: 1 }
        contentItem: ColumnLayout {
            spacing: 10
            Label {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                color: liveView.th.textPrimary
                text: "Replace the currently playing track on Deck " + (confirmReplacePlaying.targetDeck === 0 ? "A" : "B")
                    + (confirmReplacePlaying.targetLabel ? (" with \"" + confirmReplacePlaying.targetLabel + "\"?") : "?")
            }
            Label {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                color: liveView.th.textMuted
                font.pixelSize: 11
                text: "Playback on the other deck will continue uninterrupted."
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                Key {
                    objectName: "phantomConfirmReplaceCancel"
                    Layout.fillWidth: true
                    Layout.preferredHeight: 40
                    text: "Cancel"
                    tint: liveView.th.textSecondary
                    onClicked: confirmReplacePlaying.reject()
                }
                Key {
                    objectName: "phantomConfirmReplaceAccept"
                    Layout.fillWidth: true
                    Layout.preferredHeight: 40
                    text: "Replace deck"
                    tint: liveView.th.warning
                    highlighted: true
                    onClicked: confirmReplacePlaying.accept()
                }
            }
        }
        onAccepted: {
            if (liveView.commitTrackLoad(targetDeck, targetPath, targetRemote, targetUrlImport) && library.visible)
                library.close()
        }
    }

    FileDialog {
        id: picker
        nameFilters: ["Audio files (*.wav *.WAV *.mp3 *.MP3 *.flac *.aac *.m4a *.ogg *.opus *.aiff *.aif)", "MP3 (*.mp3 *.MP3)", "PCM WAV (*.wav *.WAV)"]
        onAccepted: {
            if(!liveView.remote) liveView.requestLoadTrack(liveView.selected, selectedFile, String(selectedFile), false, true)
            studio.setPlatformPickerActive(false)
        }
        onRejected: studio.setPlatformPickerActive(false)
    }
    FolderDialog {
        id: musicFolderPicker
        currentFolder: studio.musicFolder()
        onAccepted: { studio.scanFolder(selectedFolder); studio.setPlatformPickerActive(false) }
        onRejected: studio.setPlatformPickerActive(false)
    }
    Popup {
        id: library
        objectName: "phantomLiveLibraryPopup"
        property var rows: []
        property var haystacks: []
        property string appliedSearch: ""
        anchors.centerIn: parent
        width: Math.max(120, liveView.phone ? liveView.width : Math.min(liveView.width * 0.92, 840))
        height: Math.max(120, liveView.phone ? liveView.height : liveView.height * 0.82)
        modal: true
        background: Rectangle { radius: 8; color: liveView.th.surface; border.color: liveView.th.borderStrong }
        Timer {
            id: libraryCatalogThrottle
            interval: 250
            repeat: false
            onTriggered: if (library.opened && !liveView.remote) library.refreshRows()
        }
        Timer {
            id: localSearchDebounce
            interval: 120
            repeat: false
            onTriggered: library.appliedSearch = searchField.text
        }
        function refreshRows() {
            if(liveView.remote) {
                rows = []
                haystacks = []
                if(liveView.libraryAllowed) studio.linkBrowseRemoteLibrary(searchField.text, 0, 200)
            } else {
                const listRows = studio.libraryEntries() || []
                const hays = new Array(listRows.length)
                for (let i = 0; i < listRows.length; ++i) {
                    const t = listRows[i]
                    hays[i] = t ? [t.name, t.artist, t.album, t.bpm, t.key, liveView.camelotCode(t.key), t.playlist].join(" ").toLowerCase() : ""
                }
                haystacks = hays
                rows = listRows
            }
        }
        onOpened: { appliedSearch = searchField.text; refreshRows() }
        onClosed: { searchDelay.stop(); localSearchDebounce.stop(); libraryCatalogThrottle.stop() }
        ColumnLayout {
            anchors.fill: parent
            RowLayout {
                Layout.fillWidth: true
                Label { text: "Load Deck " + (liveView.selected === 0 ? "A" : "B"); color: liveView.selected === 0 ? liveView.th.deckA : liveView.th.deckB; Layout.fillWidth: true }
                Key { Layout.preferredWidth: 96; Layout.preferredHeight: 44; text: "＋ Import"; tint: liveView.th.accent; visible: !liveView.remote; onClicked: { library.close(); studio.setPlatformPickerActive(true); picker.open() } }
                Key { Layout.preferredWidth: 72; Layout.preferredHeight: 44; text: "Close"; onClicked: library.close() }
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 4
                TextField {
                    id: searchField
                    Layout.fillWidth: true
                    Layout.preferredHeight: 44
                    placeholderText: "Title, artist, album, BPM or key"
                    onTextChanged: {
                        if (!library.opened) return
                        if (liveView.remote) searchDelay.restart()
                        else if (text.length === 0) { localSearchDebounce.stop(); library.appliedSearch = "" }
                        else localSearchDebounce.restart()
                    }
                    Keys.onEscapePressed: if(text.length > 0) text = ""; else library.close()
                }
                Key {
                    objectName: "phantomLiveScanButton"
                    visible: !liveView.remote
                    Layout.preferredWidth: Math.max(108, implicitWidth + 14)
                    Layout.preferredHeight: 44
                    tint: liveView.th.accent
                    text: studio.libraryScanning ? "Cancel scan" : (Qt.platform.os === "android" ? "Find music" : "Scan folder")
                    enabled: studio.libraryScanning || !studio.concertMode
                    onClicked: {
                        if (studio.libraryScanning) studio.cancelLibraryScan()
                        else if (Qt.platform.os === "android") studio.discoverMusic()
                        else { studio.setPlatformPickerActive(true); musicFolderPicker.open() }
                    }
                }
                Key {
                    objectName: "phantomLiveRescanButton"
                    visible: !liveView.remote && Qt.platform.os !== "android" && studio.libraryHasRoots && !studio.libraryScanning
                    Layout.preferredWidth: Math.max(76, implicitWidth + 12)
                    Layout.preferredHeight: 44
                    tint: liveView.th.textSecondary
                    text: "Rescan"
                    enabled: !studio.concertMode
                    onClicked: studio.rescanMusic()
                }
                Key {
                    visible: searchField.text.length > 0
                    Layout.preferredWidth: 40
                    Layout.preferredHeight: 44
                    text: "✕"
                    onClicked: searchField.text = ""
                }
            }
            Timer { id: searchDelay; interval: 250; onTriggered: if (library.opened) library.refreshRows() }
            Label {
                visible: !liveView.remote && studio.libraryScanStatus.length > 0
                Layout.fillWidth: true
                text: studio.libraryScanStatus
                wrapMode: Text.Wrap
                color: liveView.th.textSecondary
            }
            Label {
                visible: liveView.remote && !liveView.libraryAllowed
                text: "Host library unavailable"
                color: liveView.th.warning
            }
            ListView {
                id: list
                Layout.fillWidth: true; Layout.fillHeight: true; clip: true; spacing: 3
                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
                model: {
                    if(liveView.remote) return library.rows
                    const tokens = library.appliedSearch.trim().toLowerCase().split(/\s+/).filter(Boolean)
                    const rows = library.rows || []
                    if(!tokens.length) return rows
                    const hays = library.haystacks || []
                    const out = []
                    for (let i = 0; i < rows.length; ++i) {
                        const t = rows[i]
                        if (!t) continue
                        const hay = hays[i] !== undefined ? hays[i] : ""
                        let ok = true
                        for (let k = 0; k < tokens.length; ++k) {
                            if (hay.indexOf(tokens[k]) < 0) { ok = false; break }
                        }
                        if (ok) out.push(t)
                    }
                    return out
                }
                delegate: Key {
                    required property var modelData
                    readonly property string itemMeta: modelData ? ("  ·  " +
                        liveView.libraryBpmText(modelData) +
                        (modelData.key ? " · " + liveView.camelotCode(modelData.key) : "")) : ""
                    width: list.width; height: liveView.phone ? 48 : 38
                    text: modelData ? ((modelData.favorite ? "★ " : "") + (modelData.name || "") + itemMeta) : ""
                    enabled: !!modelData && liveView.libraryAllowed && liveView.deckAllowed(liveView.selected) && modelData.exists !== false
                    onClicked: {
                        if(!modelData || !modelData.path) return
                        if (liveView.requestLoadTrack(liveView.selected, modelData.path, modelData.name || modelData.path, liveView.remote, false))
                            library.close()
                    }
                }
            }
        }
    }
}

