import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Item {
    id: root
    objectName: "phantomStageView"
    property var theme: null
    function tok(name, fallback) { return (root.theme && root.theme[name] !== undefined) ? root.theme[name] : fallback }
    readonly property bool appForeground: Qt.application.state !== Qt.ApplicationSuspended && Qt.application.state !== Qt.ApplicationHidden
    property var decks: [{count:0, playing:false, bpm:0, speed:1, bpmState:"empty"}, {count:0, playing:false, bpm:0, speed:1, bpmState:"empty"}]
    property var metas: [{name:""}, {name:""}]

    function bpmLabel(t) {
        if (t && Number(t.bpm) > 0) return (Number(t.bpm) * Number(t.speed || 1)).toFixed(1) + " BPM"
        if (!t || !t.count) return "Empty"
        if (t.bpmState === "pending" || t.bpmPending) return "Analyzing…"
        if (t.bpmState === "queued") return "BPM queued"
        return "BPM unknown"
    }
    function refreshDecks() {
        const nextD = []
        const nextM = [metas[0] || ({name:""}), metas[1] || ({name:""})]
        const fast = typeof studio.deckTransportState === "function"
        for (let i = 0; i < 2; ++i) {
            const tr = fast ? studio.deckTransportState(i) : studio.state(i)
            nextD.push(tr || ({count:0, playing:false, bpm:0, speed:1, bpmState:"empty"}))
            if (!nextM[i] || Number(nextM[i].mediaRev || 0) !== Number((tr && tr.mediaRev) || 0)) {
                nextM[i] = (typeof studio.deckMediaMeta === "function") ? studio.deckMediaMeta(i) : (tr || ({name:""}))
            }
        }
        decks = nextD
        metas = nextM
    }
    readonly property bool anyActive: !!(decks[0] && (decks[0].playing || decks[0].waveProvisional || decks[0].bpmPending)) ||
                                      !!(decks[1] && (decks[1].playing || decks[1].waveProvisional || decks[1].bpmPending))
    onVisibleChanged: {
        if (visible && appForeground) refreshDecks()
        else stageRefreshThrottle.stop()
    }
    onAppForegroundChanged: {
        if (visible && appForeground) refreshDecks()
        else stageRefreshThrottle.stop()
    }
    Component.onCompleted: Qt.callLater(function() { if (root && root.visible && root.appForeground) root.refreshDecks() })
    Timer {
        id: stageRefreshThrottle
        interval: 60
        repeat: false
        onTriggered: if (root.visible && root.appForeground) root.refreshDecks()
    }
    Timer {
        interval: root.anyActive ? 150 : 500
        running: root.visible && root.appForeground
        repeat: true
        onTriggered: root.refreshDecks()
    }
    Connections {
        target: studio
        function onLoaded(deck) { if (root.visible && root.appForeground) root.refreshDecks() }
        function onChanged() { if (root.visible && root.appForeground && !stageRefreshThrottle.running) stageRefreshThrottle.start() }
    }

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

            Repeater {
                model: 2
                Button {
                    required property int index
                    objectName: "phantomStageDeckBtn" + index
                    readonly property var trk: root.decks[index] || ({count:0, playing:false, bpm:0, speed:1, bpmState:"empty"})
                    readonly property var meta: root.metas[index] || ({name:""})
                    Layout.fillWidth: true; Layout.fillHeight: true
                    enabled: trk.count > 0 && !studio.controlsLocked
                    highlighted: !!trk.playing
                    text: "DECK " + (index === 0 ? "A" : "B") + " · " + (trk.playing ? "PLAYING (PAUSE)" : trk.count > 0 ? "PAUSED (PLAY)" : "EMPTY") +
                          "\n" + (meta.name || "Load track in DJ Mode") + " · " + root.bpmLabel(trk)
                    font.pixelSize: Math.max(13, Math.min(18, root.width * 0.028)); font.bold: true
                    onClicked: studio.action(index, 1)
                }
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
