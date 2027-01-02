import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ColumnLayout {
    id: root
    objectName: "phantomFourDeckView"
    spacing: 6
    property var theme: null
    function tok(name, fallback) { return (root.theme && root.theme[name] !== undefined) ? root.theme[name] : fallback }
    property bool vertical: false
    property bool seekUnlocked: false
    property real zoom: 1
    property int mediaMetaFetchCount: 0
    property int pollCount: 0
    property bool fastPoll: false
    readonly property var deckColors: tok("deckColors", ["#9B6DFF","#DFC08E","#4CC9F0","#34D399"])
    readonly property bool appForeground: Qt.application.state !== Qt.ApplicationSuspended && Qt.application.state !== Qt.ApplicationHidden
    function deckBpmText(t) {
        if (t && Number(t.bpm) > 0) return (Number(t.bpm) * Number(t.speed || 1)).toFixed(1) + " BPM"
        if (!t || !t.count) return ""
        if (t.bpmState === "pending" || t.bpmPending) return "Analyzing…"
        if (t.bpmState === "queued") return "BPM queued"
        return "BPM unknown"
    }
    function updateFastPoll() {
        let active = false
        if (lanes) {
            for (let i = 0; i < lanes.count; ++i) {
                const laneItem = lanes.itemAt(i)
                const tr = laneItem ? laneItem.track : null
                if (tr && (tr.playing || tr.scratching || tr.buffering || tr.waveProvisional || tr.bpmPending)) {
                    active = true
                    break
                }
            }
        }
        root.fastPoll = active
    }
    function refreshAllLanes(forceMedia = false) {
        if (!root.visible || !root.appForeground || !lanes) return
        root.pollCount++
        for (let i=0;i<lanes.count;i++) if (lanes.itemAt(i)) lanes.itemAt(i).refresh(forceMedia)
        updateFastPoll()
    }
    onVisibleChanged: {
        if (visible && appForeground) refreshAllLanes(true)
        else changedThrottle.stop()
    }
    onAppForegroundChanged: {
        if (visible && appForeground) refreshAllLanes(true)
        else changedThrottle.stop()
    }
    RowLayout {
        Layout.fillWidth: true
        Button { text: root.vertical ? "Vertical" : "Horizontal"; onClicked: root.vertical = !root.vertical }
        Button { text: root.zoom+"×"; onClicked: root.zoom = root.zoom >= 16 ? 1 : root.zoom*2 }
        Button { text: root.seekUnlocked ? "Seek enabled" : "Seek locked"; highlighted: root.seekUnlocked; onClicked: root.seekUnlocked = !root.seekUnlocked }
        Label {
            visible: studio.controlsLocked
            text: "Controls locked"
            color: root.tok("warning", "#F59E0B")
            font.bold: true
            elide: Text.ElideRight
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignRight
        }
    }
    GridLayout {
        Layout.fillWidth: true
        Layout.fillHeight: true
        columns: root.vertical ? 4 : 1
        rowSpacing: 4
        columnSpacing: 4
        Repeater {
            id: lanes
            model: 4
            Rectangle {
                id: lane
                required property int index
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.preferredWidth: 1
                Layout.preferredHeight: 1
                radius: 5
                color: root.tok("surface", "#12141E")
                border.color: track && track.playing ? root.deckColors[lane.index] : root.tok("border", "#272C40")
                property var track: ({mediaRev:0, waveProvisional:false, count:0, frame:0, rate:48000, speed:1, bpm:0, bpmState:"empty", playing:false, cues:[]})
                objectName: "phantomFourLane" + index
                property var media: ({mediaRev:0, name:"", key:"", wave:"", smallWave:"", waveFrameCount:0})
                property double lastProvisionalMs: 0
                property var profile: ({})
                function refreshMedia() {
                    if (!root.visible || !root.appForeground) return
                    const m = (typeof studio.deckMediaMeta === "function") ? studio.deckMediaMeta(index) : studio.state(index)
                    media = m || ({mediaRev:0, name:"", key:"", wave:"", smallWave:"", waveFrameCount:0})
                    lastProvisionalMs = Date.now()
                    root.mediaMetaFetchCount++
                }
                function refresh(forceMedia = false) {
                    if (!root.visible || !root.appForeground) return
                    const t = (typeof studio.deckTransportState === "function") ? studio.deckTransportState(index) : studio.state(index)
                    track = t || ({mediaRev:0, waveProvisional:false, count:0, frame:0, rate:48000, speed:1, bpm:0, bpmState:"empty", playing:false, cues:[]})
                    const revChanged = Number(track.mediaRev || 0) !== Number((media && media.mediaRev) || 0)
                    const needsProv = !!track.waveProvisional && (Date.now() - lastProvisionalMs) >= 500
                    if (forceMedia || revChanged || needsProv) refreshMedia()
                    if (forceMedia || revChanged) {
                        profile = studio.analysisProfile(index)
                        if (graph) graph.safeRequestPaint()
                    }
                }
                Component.onCompleted: if (root.visible && root.appForeground) refresh(true)
                Connections {
                    target: studio
                    function onAnalysisReady(deck) { if (root.visible && root.appForeground && deck === lane.index) lane.refresh(true) }
                    function onLoaded(deck) { if (root.visible && root.appForeground && deck === lane.index) lane.refresh(true) }
                }
                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: 5
                    spacing: 2
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 6
                        Label {
                            Layout.fillWidth: true
                            color: root.deckColors[lane.index]
                            font.bold: !!(lane.track && lane.track.playing)
                            elide: Text.ElideRight
                            text: "ABCD"[lane.index] + "   " + ((lane.media && lane.media.name) || "Empty")
                        }
                        Label {
                            readonly property string bpmLabel: root.deckBpmText(lane.track)
                            visible: bpmLabel.length > 0 && (!root.vertical || lane.width >= 120)
                            text: bpmLabel + (lane.media && lane.media.key ? (" · " + lane.media.key) : "")
                            color: root.tok("textSecondary", "#B5BDD0")
                            font.pixelSize: 11
                            font.family: "monospace"
                        }
                    }
                    Canvas {
                        id: graph
                        objectName: "phantomFourWave" + lane.index
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        property real span: Math.max(1,(lane.track.count || 1)/Math.max(1, root.zoom))
                        property real start: Math.max(0,Math.min((lane.track.count || 1)-span,(lane.track.frame || 0)-span/2))
                        readonly property string waveSamples: {
                            const m = lane.media || ({})
                            return String((root.zoom === 1 && m.smallWave) ? m.smallWave : (m.wave || ""))
                        }
                        readonly property real waveFrameCount: {
                            const axis = Number(lane.media && lane.media.waveFrameCount || 0)
                            return axis > 0 && isFinite(axis) ? axis : Math.max(1, Number(lane.track && lane.track.count || 1))
                        }
                        readonly property real logicalWaveBins: root.zoom === 1 && lane.media && lane.media.smallWave && lane.media.wave
                            ? String(lane.media.wave).length / 16 : waveSamples.length
                        function waveBinAtFrame(frame) { return Number(frame) * logicalWaveBins / waveFrameCount }
                        // Pixel-quantized key avoids sub-pixel repaints across all 4 deck lanes.
                        readonly property string renderKey: {
                            const t = lane.track || ({})
                            const lenPx = Math.max(1, Math.round(root.vertical ? height : width))
                            const framesPerPx = Math.max(1, span / lenPx)
                            const framePx = Math.round((t.frame || 0) / framesPerPx)
                            const p = lane.profile || ({})
                            return [t.count, framePx, t.rate, t.bpm, t.beatFrame, t.loop, t.start, t.end,
                                    String(t.cues || ""), p.drop, p.breakdown,
                                    root.zoom, root.vertical, waveFrameCount, logicalWaveBins, Number(lane.media && lane.media.mediaRev || 0), root.tok("activeId", "spectre")].join("|")
                        }
                        function safeRequestPaint() {
                            if (root.visible && visible && available && width >= 1 && height >= 1 && root.appForeground) requestPaint()
                        }
                        onRenderKeyChanged: safeRequestPaint()
                        onWaveSamplesChanged: safeRequestPaint()
                        onWidthChanged: safeRequestPaint()
                        onHeightChanged: safeRequestPaint()
                        onVisibleChanged: if (visible) safeRequestPaint()
                        onAvailableChanged: if (available) safeRequestPaint()
                        onPaint: {
                            if (!root.appForeground || !visible || width < 1 || height < 1) return
                            const ctx=getContext("2d")
                            if (!ctx) return
                            ctx.fillStyle=String(root.tok("waveBg", "#08090E"))
                            ctx.fillRect(0,0,width,height)
                            const track=lane.track
                            if (!track || !track.count || !(span>0)) return
                            const vertical=root.vertical
                            const length=vertical ? height : width
                            const depth=vertical ? width : height
                            const wave=waveSamples
                            const evenDeck = (lane.index % 2) === 0
                            const palR = evenDeck ? root.tok("waveAR", [139, 196, 243]) : root.tok("waveBR", [217, 231, 245])
                            const palG = evenDeck ? root.tok("waveAG", [92, 181, 232]) : root.tok("waveBG", [167, 202, 240])
                            const palB = evenDeck ? root.tok("waveAB", [246, 253, 210]) : root.tok("waveBB", [96, 155, 255])
                            function rect(at,cross,w,h) {
                                if (vertical) ctx.fillRect(cross,at,h,w)
                                else ctx.fillRect(at,cross,w,h)
                            }
                            function mark(frame,color,size) {
                                let at=(frame-start)*length/span
                                if (at<0 || at>length) return
                                ctx.fillStyle=color
                                rect(at,0,size,depth)
                            }
                            ctx.fillStyle="rgba(255,255,255,0.06)"
                            rect(0,Math.floor(depth/2),length,1)
                            if (track.loop) {
                                const lc=Qt.color(root.tok("loopActive", "#34D399"))
                                ctx.fillStyle=Qt.rgba(lc.r, lc.g, lc.b, 0.25)
                                rect((track.start-start)*length/span,0,(track.end-track.start)*length/span,depth)
                            }
                            const beat=track.bpm>0 && track.rate>0 ? 60*track.rate/track.bpm : 0
                            if (beat>=100 && isFinite(beat) && beat*length/span>6) {
                                let number=Math.ceil((start-(track.beatFrame || 0))/beat)
                                const dbCol=String(root.tok("beatGridDownbeat", "#4A526B"))
                                const bgCol=String(root.tok("beatGrid", "#1E2333"))
                                for (let frame=(track.beatFrame || 0)+number*beat, drawn=0;frame<start+span && drawn<512;frame+=beat,number++,drawn++)
                                    mark(frame,((number%4)+4)%4===0 ? dbCol : bgCol,1)
                            }
                            if (wave.length>0) {
                                const playPos=(track.frame-start)*length/span
                                const cols=Math.ceil(length)
                                for (let pos=0;pos<cols;pos++) {
                                    const sourceStart=start+span*pos/length
                                    const sourceEnd=sourceStart+span/length
                                    if (sourceStart>=track.count) break
                                    if (sourceEnd<=0) continue
                                    const f0=waveBinAtFrame(Math.max(0,sourceStart))
                                    const f1=waveBinAtFrame(Math.min(track.count,sourceEnd))
                                    const i0=Math.floor(f0)
                                    if (i0>=wave.length) break
                                    const i1=Math.min(wave.length,Math.max(i0+1,Math.ceil(f1)))
                                    if (i1<=0) continue
                                    const s0=Math.max(0,i0)
                                    const step=Math.max(1,Math.floor((i1-s0)/12))
                                    let maxAmp=0,e0=0,e1=0,e2=0
                                    for (let k=s0;k<i1;k+=step) {
                                        const code=wave.charCodeAt(k)
                                        if (code<48 || code>95) continue
                                        const value=code-48
                                        const a=(value&15)/15.0
                                        const b=Math.max(0,Math.min(2,value>>4))
                                        if (a>maxAmp) maxAmp=a
                                        if (b===0) { if (a>e0) e0=a }
                                        else if (b===1) { if (a>e1) e1=a }
                                        else { if (a>e2) e2=a }
                                    }
                                    if (maxAmp<=0) continue
                                    const eSum=e0+e1+e2
                                    let r=palR[0],g=palG[0],bl=palB[0]
                                    if (eSum>0.001) {
                                        r=Math.round((palR[0]*e0+palR[1]*e1+palR[2]*e2)/eSum)
                                        g=Math.round((palG[0]*e0+palG[1]*e1+palG[2]*e2)/eSum)
                                        bl=Math.round((palB[0]*e0+palB[1]*e1+palB[2]*e2)/eSum)
                                    }
                                    const amp=Math.max(1,maxAmp*(depth-2))
                                    ctx.globalAlpha=pos<playPos ? 0.55 : 0.96
                                    ctx.fillStyle="rgb("+r+","+g+","+bl+")"
                                    rect(pos,(depth-amp)/2,1,amp)
                                }
                                ctx.globalAlpha=1.0
                            }
                            const cueCol=String(root.tok("cueAccent", "#DFC08E"))
                            const accentCol=String(root.tok("accent", "#9B6DFF"))
                            for (let cue of (track.cues || [])) if (cue>=0) mark(cue,cueCol,2)
                            for (let key of ["drop","breakdown"])
                                if (lane.profile[key]!==undefined && track.rate>0) mark(lane.profile[key]*track.rate,accentCol,2)
                            mark(track.frame,String(root.tok("playheadLine", "#F8FAFC")),2)
                        }
                        TapHandler {
                            enabled: root.seekUnlocked && !studio.controlsLocked && lane.track.count>0
                            onTapped: (eventPoint) => {
                                const dim=root.vertical ? graph.height : graph.width
                                if (dim<=0 || !lane.track.count) return
                                const fraction=(root.vertical ? eventPoint.position.y : eventPoint.position.x)/dim
                                const target=Math.max(0,Math.min(1,(graph.start+fraction*graph.span)/lane.track.count))
                                studio.perform({id:lane.index,op:"seek",value:target})
                            }
                        }
                    }
                    Button {
                        text: lane.track.playing ? "Pause" : "Play"
                        highlighted: !!(lane.track && lane.track.playing)
                        enabled: lane.track.count>0 && !studio.controlsLocked
                        Layout.fillWidth: root.vertical
                        onClicked: studio.action(lane.index,1)
                    }
                }
            }
        }
    }
    Timer {
        id: changedThrottle
        interval: 60
        repeat: false
        onTriggered: root.refreshAllLanes()
    }
    Connections {
        target: studio
        function onChanged() {
            if (root.visible && root.appForeground && !changedThrottle.running) changedThrottle.start()
        }
    }
    Timer {
        interval: root.fastPoll ? 40 : 250
        running: root.visible && root.appForeground
        repeat: true
        onTriggered: root.refreshAllLanes()
    }
}
