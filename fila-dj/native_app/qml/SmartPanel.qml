import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ScrollView {
    id: root
    objectName: "phantomSmartPanel"
    contentWidth: availableWidth
    property var theme: null
    signal requestLoadTrack(int deckIdx, string path, string label)
    function tok(name, fallback) { return (root.theme && root.theme[name] !== undefined) ? root.theme[name] : fallback }
    property var plan: ({ready:false})
    property int mode: 0
    property var profile: ({})
    property var deckState: ({count:0, bpm:0, bpmState:"empty", gridConfirmed:false, playing:false})
    property var deckMeta: ({name:"", key:""})
    property int cachedMediaDeck: -1
    property double cachedMediaRevision: -1
    property var recs: []
    property int recommendationsFetchCount: 0
    readonly property bool recommendationRefreshPending: recommendationsThrottle ? recommendationsThrottle.running : false
    property int mediaMetaFetchCount: 0
    property var alerts: []
    property int previewDeck: -1
    property bool ownsPreview: false
    property var previewTarget: ({count:0, playing:false, scratching:false, cuePreview:false, automix:false})
    property var hwCaps: ({})
    readonly property bool privateCueReady: !!(hwCaps.hasHeadphoneBus || hwCaps.splitCueRouted)
    readonly property string previewUnavailableReason: {
        if (!root.plan.ready) return "Load decks A and B first."
        if (studio.controlsLocked) return "Unlock controls before cue preview."
        if (studio.concertMode || root.previewTarget.automix) return "Stop Automate and exit Concert Mode before preview."
        if (root.previewTarget.playing || root.previewTarget.scratching || root.previewTarget.cuePreview)
            return "Pause Deck B before private cue preview."
        if (!root.privateCueReady) return "Requires an active headphone pair or routed Split Cue."
        if (!root.appForeground) return "Preview requires foreground playback."
        return ""
    }
    readonly property bool appForeground: Qt.application.state !== Qt.ApplicationSuspended && Qt.application.state !== Qt.ApplicationHidden

    function deckBpmSummary(t) {
        if (!t || !t.count) return "Empty deck"
        if (Number(t.bpm) > 0) return Number(t.bpm).toFixed(1) + " BPM" + (t.gridConfirmed ? " · Confirmed" : " · Auto")
        if (t.bpmState === "pending" || t.bpmPending) return "Analyzing…"
        if (t.bpmState === "queued") return "BPM queued"
        return "BPM unknown"
    }
    function refreshTransport() {
        if (!root.visible || !root.appForeground || !targetDeck) return
        const dIdx = Math.max(0, targetDeck.currentIndex)
        const fast = typeof studio.deckTransportState === "function"
        root.mode = studio.smartMode()
        root.deckState = fast ? studio.deckTransportState(dIdx) : studio.state(dIdx)
        root.previewTarget = dIdx === 1 ? root.deckState : (fast ? studio.deckTransportState(1) : studio.state(1))
        const rev = Number(root.deckState.mediaRev || 0)
        if (root.cachedMediaDeck !== dIdx || root.cachedMediaRevision !== rev) {
            root.profile = studio.analysisProfile(dIdx)
            root.deckMeta = (typeof studio.deckMediaMeta === "function") ? studio.deckMediaMeta(dIdx) : root.deckState
            root.cachedMediaDeck = dIdx
            root.cachedMediaRevision = rev
            root.mediaMetaFetchCount++
            if (curve) curve.safeRequestPaint()
        }
        root.plan = studio.smartTransitionPlan(0, 1)
        root.alerts = studio.actionableAlerts()
        root.previewDeck = studio.transitionPreviewDeck()
        root.hwCaps = studio.hardwareCapsMap()
        if (root.previewDeck !== 1) root.ownsPreview = false
    }
    // Recommendation building walks cached SQLite analysis and the catalog.
    // Never perform it on a generic transport/level changed() tick.
    function refreshRecommendations() {
        if (!root.visible || !root.appForeground || !targetDeck || studio.libraryScanning) return
        recommendationsThrottle.stop()
        root.recs = studio.smartRecommendations(Math.max(0, targetDeck.currentIndex))
        root.recommendationsFetchCount++
    }
    function scheduleRecommendations() {
        if (root.visible && root.appForeground && !studio.libraryScanning && recommendationsThrottle) recommendationsThrottle.restart()
    }
    function refresh() {
        refreshTransport()
        scheduleRecommendations()
    }
    function releaseOwnedPreview() {
        if (root.ownsPreview && studio.transitionPreviewDeck() === 1) studio.stopTransitionPreview()
        root.ownsPreview = false
    }
    function suspendView() {
        if (refreshThrottle) refreshThrottle.stop()
        if (recommendationsThrottle) recommendationsThrottle.stop()
        releaseOwnedPreview()
    }
    Timer {
        id: refreshThrottle
        interval: 250
        repeat: false
        onTriggered: root.refreshTransport()
    }
    Timer {
        id: recommendationsThrottle
        interval: 350
        repeat: false
        onTriggered: root.refreshRecommendations()
    }
    onVisibleChanged: {
        if (visible && appForeground) { root.cachedMediaDeck = -1; refresh() }
        else suspendView()
    }
    onAppForegroundChanged: {
        if (visible && appForeground) { root.cachedMediaDeck = -1; refresh() }
        else suspendView()
    }
    Component.onCompleted: if (visible && appForeground) refresh()

    Connections {
        target: studio
        function onLoaded(deck) {
            if (root.visible && root.appForeground) {
                if (targetDeck && deck === Math.max(0, targetDeck.currentIndex)) root.cachedMediaDeck = -1
                root.refresh()
            }
        }
        function onAnalysisReady(deck) {
            if (root.visible && root.appForeground) {
                if (targetDeck && deck === Math.max(0, targetDeck.currentIndex)) root.cachedMediaDeck = -1
                root.refresh()
            }
        }
        function onCatalogChanged() { root.scheduleRecommendations() }
        function onLibraryScanChanged() { if (!studio.libraryScanning) root.scheduleRecommendations() }
        function onChanged() { if (root.visible && root.appForeground && refreshThrottle && !refreshThrottle.running) refreshThrottle.start() }
    }
    ColumnLayout {
        width: root.availableWidth - 24
        x: 12; y: 12; spacing: 12

        Label { text: "PHANTOM QUANTUM DSP — SMART ENGINE (SQLite3 CACHE)"; color: root.tok("accent", "#9B6DFF"); font.bold: true; font.pixelSize: 18; Layout.fillWidth: true; wrapMode: Text.Wrap }

        Rectangle {
            Layout.fillWidth: true
            implicitHeight: ghostOptions.implicitHeight + 16
            radius: 8
            color: root.tok("surfaceRaised", "#191C2A")
            border.color: studio.ghostMixEnabled ? root.tok("syncActive", "#34D399") : root.tok("border", "#272C40")
            ColumnLayout {
                id: ghostOptions
                anchors.fill: parent
                anchors.margins: 8
                spacing: 6
                Label { text: "PHANTOM Ghost Mix"; font.bold: true; color: root.tok("textPrimary", "#F1F3F7"); Layout.fillWidth: true }
                Button {
                    objectName: "phantomGhostMixToggle"
                    Layout.fillWidth: true
                    Layout.minimumHeight: 48
                    text: studio.ghostMixEnabled ? "Turn Ghost Mix off" : "Arm Ghost Mix"
                    highlighted: studio.ghostMixEnabled
                    enabled: studio.ghostMixEnabled || (!studio.safeMode && !studio.controlsLocked && !studio.concertMode)
                    onClicked: studio.setGhostMix(!studio.ghostMixEnabled)
                }
                Label {
                    objectName: "phantomGhostMixStatus"
                    Layout.fillWidth: true
                    color: studio.ghostMixEnabled ? root.tok("syncActive", "#34D399") : root.tok("textSecondary", "#B5BDD0")
                    text: studio.ghostMixStatus
                    wrapMode: Text.Wrap
                }
                Label {
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    color: root.tok("textMuted", "#8793A8")
                    text: "Optional, this session only. With one deck playing, prepares a compatible analyzed track around 12 bars remaining and starts a smooth fade around 8 bars. Manual takeover cancels preparation or mixing. No guessed BPM or beat phase."
                }
            }
        }

        // Actionable Engine Alerts (real StudioBackend::actionableAlerts())
        ColumnLayout {
            objectName: "phantomSmartAlertsCol"
            visible: root.alerts && root.alerts.length > 0
            Layout.fillWidth: true
            spacing: 6
            Repeater {
                model: root.alerts || []
                Rectangle {
                    required property var modelData
                    Layout.fillWidth: true
                    implicitHeight: alertRow.implicitHeight + 12
                    radius: 8
                    color: root.tok("surfaceRaised", "#191C2A")
                    border.color: modelData.severity === "danger" ? root.tok("danger", "#EF4444")
                                : modelData.severity === "warn" ? root.tok("warning", "#F59E0B")
                                : root.tok("accent", "#9B6DFF")
                    RowLayout {
                        id: alertRow
                        anchors.fill: parent; anchors.margins: 6; spacing: 8
                        Label {
                            Layout.fillWidth: true; wrapMode: Text.Wrap
                            text: modelData.text || ""
                            color: modelData.severity === "danger" ? root.tok("danger", "#EF4444") : root.tok("textPrimary", "#F1F3F7")
                            font.pixelSize: 12
                        }
                        Button {
                            objectName: "phantomAlertDismiss_" + modelData.id
                            text: "Dismiss (session)"
                            onClicked: { studio.dismissAlert(modelData.id); root.refreshTransport() }
                        }
                    }
                }
            }
        }

        GridLayout {
            columns: root.width < 580 ? 2 : 4
            Button { text: "1. Manual"; highlighted: root.mode === 0; onClicked: { studio.setSmartMode(0); root.refresh() } }
            Button { text: "2. Assisted"; highlighted: root.mode === 1; onClicked: { studio.setSmartMode(1); root.refresh() } }
            Button { text: "3. Automatic"; highlighted: root.mode === 2; onClicked: { studio.setSmartMode(2); root.refresh() } }
            Button { text: "Refresh Plan"; onClicked: root.refresh() }
        }
        Label {
            objectName: "phantomSmartConfidenceLabel"
            Layout.fillWidth: true; wrapMode: Text.Wrap
            color: !root.plan.ready ? root.tok("textSecondary", "#B5BDD0")
                 : (root.plan.gridWarning ? root.tok("warning", "#F59E0B") : root.tok("ok", "#22C55E"))
            text: !root.plan.ready
                  ? "Load tracks on Decks A and B to inspect beat grid, key & transition plan."
                  : ("Opening estimate · weaker deck confidence   Grid " + Math.round(100 * (root.plan.gridConfidence || 0)) +
                     "%   Key " + Math.round(100 * (root.plan.keyConfidence || 0)) + "%" +
                     (root.plan.gridWarning ? "   Check beats before sync" : ""))
        }

        // Beat Grid Tools (wired to real StudioBackend::correctGrid/halfBpm/doubleBpm/setDownbeatHere/nudgeGrid)
        Rectangle {
            Layout.fillWidth: true
            color: root.tok("surface", "#12141E"); radius: 10; border.color: root.tok("border", "#272C40")
            implicitHeight: gridCol.implicitHeight + 20
            ColumnLayout {
                id: gridCol
                anchors.fill: parent; anchors.margins: 10; spacing: 8
                RowLayout {
                    Layout.fillWidth: true; spacing: 8
                    Label { text: "BEAT GRID"; color: root.tok("accent", "#9B6DFF"); font.bold: true }
                    ComboBox { id: targetDeck; model: ["A","B","C","D"]; onActivated: root.refresh() }
                    Label {
                        Layout.fillWidth: true; elide: Text.ElideRight
                        color: root.tok("textSecondary", "#B5BDD0")
                        text: ((root.deckMeta && root.deckMeta.name) ? (root.deckMeta.name + " · ") : "") + root.deckBpmSummary(root.deckState)
                    }
                }
                Flow {
                    Layout.fillWidth: true; spacing: 6
                    readonly property bool hasBpm: !!(root.deckState && Number(root.deckState.bpm) > 0)
                    Button {
                        objectName: "phantomGridHalfBpmBtn"
                        text: "½× BPM"
                        enabled: parent.hasBpm
                        onClicked: {
                            feedback.text = studio.halfBpm(targetDeck.currentIndex) ? "Halved BPM & confirmed grid." : "Halved BPM would fall outside 40–260 BPM."
                            root.refresh()
                        }
                    }
                    Button {
                        objectName: "phantomGridDoubleBpmBtn"
                        text: "2× BPM"
                        enabled: parent.hasBpm
                        onClicked: {
                            feedback.text = studio.doubleBpm(targetDeck.currentIndex) ? "Doubled BPM & confirmed grid." : "Doubled BPM would fall outside 40–260 BPM."
                            root.refresh()
                        }
                    }
                    Button {
                        objectName: "phantomGridDownbeatBtn"
                        text: "Downbeat Here"
                        enabled: parent.hasBpm
                        onClicked: {
                            feedback.text = studio.setDownbeatHere(targetDeck.currentIndex) ? "Downbeat anchored at playhead." : "Load a track with detected BPM first."
                            root.refresh()
                        }
                    }
                    Button {
                        objectName: "phantomGridNudgeLeftBtn"
                        text: "Nudge −10 ms"
                        enabled: parent.hasBpm
                        onClicked: {
                            feedback.text = studio.nudgeGrid(targetDeck.currentIndex, -10.0) ? "Grid nudged −10 ms." : "Grid nudge unavailable."
                            root.refresh()
                        }
                    }
                    Button {
                        objectName: "phantomGridNudgeRightBtn"
                        text: "Nudge +10 ms"
                        enabled: parent.hasBpm
                        onClicked: {
                            feedback.text = studio.nudgeGrid(targetDeck.currentIndex, 10.0) ? "Grid nudged +10 ms." : "Grid nudge unavailable."
                            root.refresh()
                        }
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    TextField { id: bpm; placeholderText: "Manual BPM (40–260)"; Layout.fillWidth: true }
                    TextField { id: offset; placeholderText: "Offset ms"; Layout.fillWidth: true }
                    Button {
                        text: "Set grid"
                        onClicked: {
                            let ok = studio.correctGrid(targetDeck.currentIndex, Number(bpm.text), Number(offset.text || 0))
                            feedback.text = ok ? "Grid saved" : "Pause a loaded track. Use 40–260 BPM and an offset within one beat."
                            root.refresh()
                        }
                    }
                }
            }
        }

        Canvas {
            id: curve
            Layout.fillWidth: true
            Layout.preferredHeight: 82
            visible: !!root.profile.curve
            readonly property string themeKey: root.tok("activeId", "spectre")
            function safeRequestPaint() {
                if (root.visible && visible && available && width >= 1 && height >= 1 && root.appForeground) requestPaint()
            }
            onThemeKeyChanged: safeRequestPaint()
            onWidthChanged: safeRequestPaint()
            onHeightChanged: safeRequestPaint()
            onVisibleChanged: if (visible) safeRequestPaint()
            onAvailableChanged: if (available) safeRequestPaint()
            onPaint: {
                if (!root.appForeground || !visible || width < 1 || height < 1) return
                let c=getContext("2d")
                if (!c) return
                c.clearRect(0,0,width,height)
                let data=root.profile.curve || []
                const hiCol = String(root.tok("accent", "#9B6DFF"))
                const baseCol = String(root.tok("accentSecondary", "#DFC08E"))
                for(let i=0;i<data.length;i++) {
                    let size=data[i]*height
                    c.fillStyle=data[i]>.8 ? hiCol : baseCol
                    c.fillRect(i*width/data.length,height-size,Math.max(1,width/data.length-1),size)
                }
            }
        }
        Label {
            visible: !!root.profile.curve
            Layout.fillWidth: true; wrapMode: Text.Wrap; color: root.tok("textSecondary", "#B5BDD0")
            text: "Estimated peak energy · " + ["entry","drop","breakdown","exit"]
                  .filter(k => root.profile[k] !== undefined)
                  .map(k => k + " " + Number(root.profile[k]).toFixed(1) + "s").join(" · ") +
                  ((root.profile.tempo || []).length ? "\nLocal BPM by 12 s window · " + root.profile.tempo.map(t => Math.round(t.seconds)+"s "+Math.round(t.bpm)).join("  ") : "")
        }
        Label { id: feedback; objectName: "phantomSmartFeedback"; visible: text.length > 0; color: root.tok("textSecondary", "#B5BDD0"); Layout.fillWidth: true; wrapMode: Text.Wrap }
        Label { text: "Stems disabled · no validated local model and runtime"; color: root.tok("textMuted", "#8793A8"); wrapMode: Text.Wrap; Layout.fillWidth: true }

        // Transition Plan & Private Headphone Preview
        Rectangle {
            Layout.fillWidth: true
            color: root.tok("surface", "#12141E"); radius: 10; border.color: root.tok("border", "#272C40")
            implicitHeight: planCol.implicitHeight + 20
            ColumnLayout {
                id: planCol
                anchors.fill: parent; anchors.margins: 10; spacing: 8
                Label {
                    id: planLbl
                    Layout.fillWidth: true
                    color: root.tok("textPrimary", "#F1F3F7"); wrapMode: Text.Wrap
                    text: !root.plan.ready ? "Load decks A and B for a transition estimate" :
                          "A → B Transition (" + (root.plan.bars || 8) + " bars · " + Number(root.plan.durationSec || 0).toFixed(1) + "s · " + (root.plan.style || "fade") + ")" +
                          (root.plan.suggestedExit !== undefined ? "\nEstimated 8-bar boundary · " + root.plan.suggestedExit.toFixed(1) + "s" : "") +
                          "\nHarmonic: " + (root.plan.keyConfidence < 0.4 ? "UNKNOWN" : (root.plan.harmonic ? "MATCH ESTIMATE" : "NO MATCH ESTIMATE")) +
                          " · Vocal Collision: " + (root.plan.vocalCollision ? "POSSIBLE RISK" : "NOT VERIFIED") +
                          " · Bass Collision: " + (root.plan.bassCollision ? "POSSIBLE RISK" : "NOT VERIFIED") +
                          "\nGain Match: " + Number(root.plan.gainMatchDb || 0).toFixed(1) + " dB" +
                          "\nEQ Advice: " + (root.plan.eqAdvice || "Load tracks on Decks A & B")
                }
                RowLayout {
                    Layout.fillWidth: true
                    Button {
                        objectName: "phantomSmartPreviewButton"
                        text: root.previewDeck >= 0 ? ("Stop Preview (Deck " + ("ABCD"[root.previewDeck] || "B") + ")") : "Preview A → B (Cue)"
                        highlighted: root.previewDeck >= 0
                        enabled: root.previewDeck >= 0 || root.previewUnavailableReason.length === 0
                        onClicked: {
                            root.refreshTransport()
                            if (root.previewDeck >= 0) {
                                studio.stopTransitionPreview()
                                root.ownsPreview = false
                                feedback.text = "Private cue preview stopped."
                            } else if (root.previewUnavailableReason.length === 0) {
                                root.ownsPreview = studio.startTransitionPreview(0, 1)
                                feedback.text = root.ownsPreview ? "Private cue preview started." : "Could not start cue preview. Check deck and output state."
                            } else feedback.text = root.previewUnavailableReason
                            root.refreshTransport()
                        }
                    }
                    Label {
                        Layout.fillWidth: true; wrapMode: Text.Wrap; font.pixelSize: 11
                        color: root.tok("textMuted", "#8793A8")
                        text: root.previewDeck >= 0 ? "Private cue preview active." :
                            (root.previewUnavailableReason || "Deck B is paused. Preview uses private cue only.")
                    }
                }
            }
        }

        // Next-Track Recommendations (wired to real StudioBackend::smartRecommendations())
        Rectangle {
            objectName: "phantomSmartRecsCard"
            Layout.fillWidth: true
            color: root.tok("surface", "#12141E"); radius: 10; border.color: root.tok("border", "#272C40")
            implicitHeight: recsCol.implicitHeight + 20
            ColumnLayout {
                id: recsCol
                anchors.fill: parent; anchors.margins: 10; spacing: 6
                RowLayout {
                    Layout.fillWidth: true
                    Label {
                        text: "NEXT TRACK SUGGESTIONS (FOR DECK " + ("ABCD"[Math.max(0, targetDeck.currentIndex)] || "A") + ")"
                        color: root.tok("accent", "#9B6DFF"); font.bold: true; Layout.fillWidth: true; elide: Text.ElideRight
                    }
                    Button {
                        text: "Reset dismissed"
                        onClicked: { studio.clearDismissedRecommendations(); root.refreshRecommendations() }
                    }
                }
                Label {
                    visible: !root.recs || root.recs.length === 0
                    text: studio.libraryScanning || recommendationsThrottle.running ? "Updating local suggestions…" : "No compatible local library suggestions available yet. Scan or import more tracks."
                    color: root.tok("textMuted", "#8793A8"); wrapMode: Text.Wrap; Layout.fillWidth: true
                }
                Repeater {
                    model: root.recs || []
                    RowLayout {
                        required property var modelData
                        Layout.fillWidth: true; spacing: 6
                        ColumnLayout {
                            Layout.fillWidth: true; spacing: 1
                            Label {
                                Layout.fillWidth: true; elide: Text.ElideRight
                                color: root.tok("textPrimary", "#F1F3F7"); font.bold: true
                                text: (modelData.name || "")
                            }
                            Label {
                                Layout.fillWidth: true; elide: Text.ElideRight; font.pixelSize: 11
                                color: root.tok("textSecondary", "#B5BDD0")
                                text: [modelData.bpm > 0 ? Number(modelData.bpm).toFixed(1) + " BPM" : "BPM unknown",
                                       modelData.camelot || "", modelData.reason || ""].filter(Boolean).join(" · ")
                            }
                        }
                        Button {
                            text: "A"
                            onClicked: if (modelData.path) root.requestLoadTrack(0, modelData.path, modelData.name || modelData.path)
                        }
                        Button {
                            text: "B"
                            onClicked: if (modelData.path) root.requestLoadTrack(1, modelData.path, modelData.name || modelData.path)
                        }
                        Button {
                            text: "✕"
                            onClicked: if (modelData.path) { studio.dismissRecommendation(modelData.path); root.refreshRecommendations() }
                        }
                    }
                }
            }
        }
    }
}
