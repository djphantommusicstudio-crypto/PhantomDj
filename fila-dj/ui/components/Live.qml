import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs

Rectangle {
    id: live
    required property var prefs
    signal desk()
    signal link()
    color: "#070a0f"

    property var session: studio.linkState()
    property bool remote: !!session.assignment
    property bool ready: !remote || (session.assignment===19 && !!session.remote.decks)
    property int zoom: 1
    property int big: -1
    property int selected: 0
    property bool hubOpen: false

    // Keep both decks visible on phones; reserve explicit regions for every control.
    readonly property bool portrait: height > width
    readonly property int head: portrait ? 84 : Math.round(Math.max(50, Math.min(70, height * 0.165)))
    readonly property int bar: portrait ? 52 : Math.round(Math.max(32, Math.min(44, height * 0.098)))
    readonly property int foot: portrait ? Math.round(Math.max(180, Math.min(212, height * 0.25))) : Math.round(Math.max(94, Math.min(132, height * 0.315)))
    readonly property int midY: head + 3
    readonly property int midH: Math.max(80, height - head - foot - bar - 7)
    readonly property int meterW: portrait ? 12 : Math.max(14, Math.min(20, Math.round(width * 0.022)))
    readonly property int platterSize: portrait ? Math.round(Math.min(width * 0.42, midH * 0.55))
        : Math.round(Math.min(midH - 4, width * 0.232))
    readonly property int waveX: portrait ? 6 : meterW + platterSize + 14
    readonly property int waveW: portrait ? width - 12 : Math.max(80, width - 2 * waveX)
    readonly property int waveH: portrait ? Math.max(44, midH - platterSize - 8) : midH
    readonly property int wheelY: portrait ? midY + waveH + 5 : midY
    readonly property int wheelH: portrait ? platterSize : midH

    readonly property var cuePalette: ["#e53945","#fb8c00","#2962ff","#d81b60","#2eb85c","#00acc1","#ffb300","#8e24aa"]
    readonly property var padFxNames: ["Echo 1/2","Echo 1","Dub 3/4","LP Sweep","HP Sweep","Half Spd","Back 2b","FX Off"]
    readonly property var samplerNames: ["Air Horn","Sub Drop","Siren","Riser","Scratch","Clap","Kick","Hi-Hat"]
    readonly property var primaryTrack: strips.count > 0 && strips.itemAt(0) ? strips.itemAt(0).track : studio.state(0)
    readonly property bool splitCueOn: remote ? !!(session.remote && session.remote.splitCue) : !!(primaryTrack && primaryTrack.splitCue)
    readonly property real cueMixVal: remote ? ((session.remote && session.remote.cueMix !== undefined) ? session.remote.cueMix : 0.25) : ((primaryTrack && primaryTrack.cueMix !== undefined) ? primaryTrack.cueMix : 0.25)
    readonly property bool autoMixOn: remote ? !!(session.remote && session.remote.automix) : !!(primaryTrack && primaryTrack.automix)

    function value(k){ return remote ? (ready ? session.remote.values[k] : 0) : studio.value(k) }
    function send(i,op,k=0,v=0){ if(ready) studio.perform({id:i,op:op,k:k,value:v}) }
    function deckTrack(i){ return strips.itemAt(i) ? strips.itemAt(i).track : studio.state(i) }
    function isSynced(i){
        let a = deckTrack(0), b = deckTrack(1)
        if(!a || !b || !a.bpm || !b.bpm) return false
        return Math.abs(a.bpm * a.speed - b.bpm * b.speed) <= 0.15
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

    Timer {
        interval: 30; running: live.visible; repeat: true
        onTriggered: {
            live.session = studio.linkState()
            if(!live.ready) return
            for(let i=0;i<2;i++) strips.itemAt(i).track = live.remote ? live.session.remote.decks[i] : studio.state(i)
            if(!cross.pressed) cross.value = live.value(0)
        }
    }

    component Key: Button {
        property color tint: "#d5deeb"
        property color fill: "#171d27"
        property color activeFill: Qt.darker(tint, 1.85)
        property color activeBorder: tint
        property int rad: 6
        font.pixelSize: Math.max(9, Math.min(12, height * 0.38))
        font.bold: true
        padding: 2
        contentItem: Text {
            text: parent.text
            color: parent.down ? "#070a0f" : (parent.highlighted ? "#ffffff" : parent.tint)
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
            border.color: parent.highlighted ? parent.activeBorder : "#2b3442"
            opacity: parent.enabled ? 1.0 : 0.42
        }
    }

    component Scope: Canvas {
        required property var dataNow
        required property int deckId
        property bool overview: false
        onDataNowChanged: requestPaint()
        onWidthChanged: requestPaint()
        onHeightChanged: requestPaint()
        onPaint: {
            let c = getContext("2d"), t = dataNow
            c.fillStyle = overview ? "#0b1018" : "#090d14"
            c.fillRect(0, 0, width, height)
            if(!t || !t.count || !t.wave) {
                c.fillStyle = "#1c2533"
                c.fillRect(0, height/2, width, 1)
                return
            }
            let span = overview ? t.count : (10 * t.rate * t.speed / live.zoom)
            let start = overview ? 0 : (t.frame - span / 2)
            function px(v){ return (v - start) * width / span }

            if(t.loop){
                c.fillStyle = "rgba(32, 216, 255, 0.18)"
                let lx = px(t.start), lw = Math.max(2, px(t.end) - lx)
                c.fillRect(lx, 0, lw, height)
                c.fillStyle = "#20d8ff"
                c.fillRect(lx, 0, 1.5, height)
                c.fillRect(lx + lw - 1.5, 0, 1.5, height)
            }

            if(!overview && t.bpm > 0){
                let beat = t.rate * 60 / t.bpm
                let bf = t.beatFrame || 0
                let first = Math.ceil((start - bf) / beat)
                c.font = "bold 9px monospace"
                for(let n = first; bf + n * beat < start + span; n++){
                    let pos = bf + n * beat
                    if(pos < 0) continue
                    let x = px(pos)
                    let downbeat = ((n % 4) + 4) % 4 === 0
                    c.fillStyle = downbeat ? "#4b5d75" : "#1f2937"
                    c.fillRect(x, 0, downbeat ? 1.5 : 1, height)
                    if(downbeat && height >= 48){
                        c.fillStyle = "#8ca0ba"
                        c.fillText(String(Math.floor(n/4) + 1), x + 3, 10)
                    }
                }
            }

            // Real audio-derived 3-band spectral waveform (Electric Blue low, Cyan/Teal mid, Violet/Coral high)
            let colors = deckId === 0 ? ["#2878ff","#20e3d2","#e4a8ff"] : ["#ff7730","#ffc247","#ff85b3"]
            for(let x = 0; x < width; x++){
                let idx = Math.floor((start + x * span / width) * t.wave.length / t.count)
                if(idx < 0 || idx >= t.wave.length) continue
                let v = t.wave.charCodeAt(idx) - 48
                let amp = (v % 16) / 15.0
                let band = Math.min(2, Math.max(0, v >> 4))
                let h = Math.max(1.5, amp * (height - 4))
                c.globalAlpha = (overview && x < px(t.frame)) ? 0.38 : 0.95
                c.fillStyle = colors[band]
                c.fillRect(x, (height - h) / 2, 1, h)
            }
            c.globalAlpha = 1.0

            if(t.cues){
                for(let q = 0; q < 8; q++){
                    let cf = t.cues[q]
                    if(cf >= 0){
                        let cx = px(cf)
                        if(cx >= -2 && cx <= width + 2){
                            c.fillStyle = live.cuePalette[q]
                            c.fillRect(cx, 0, 2, height * (overview ? 0.85 : 0.65))
                            c.fillRect(cx - 2, 0, 6, 4)
                        }
                    }
                }
            }

            if(overview){
                c.fillStyle = "#ffffff"
                c.fillRect(px(t.frame), 0, 2, height)
            }
        }
    }

    // ==================== TOP SECTION: Center DjFila Emblem ====================
    Rectangle {
        z: 3
        x: (live.width - width) / 2
        y: 3
        width: live.portrait ? 104 : Math.min(72, live.width * 0.10)
        height: live.portrait ? 22 : Math.round(live.head * 0.56)
        radius: 6
        color: "#111722"
        border.color: live.remote ? (live.ready ? "#4ae176" : "#ffb52e") : "#2a3546"
        Row {
            anchors.centerIn: parent; spacing: 1
            Text { text: "Dj"; color: "#ffffff"; font.bold: true; font.italic: true; font.pixelSize: Math.max(11, parent.parent.height * 0.46) }
            Text { text: "Fila"; color: "#20d8ff"; font.bold: true; font.italic: true; font.pixelSize: Math.max(11, parent.parent.height * 0.46) }
        }
        MouseArea { anchors.fill: parent; onClicked: live.link() }
    }

    // ==================== CENTRAL STACKED WAVEFORMS (MIDDLE SECTION) ====================
    Rectangle {
        id: waveArena
        x: live.waveX
        y: live.midY
        width: live.waveW
        height: live.waveH
        radius: 6
        color: "#090d14"
        border.color: "#1e2736"
        clip: true

        Scope {
            id: waveA
            x: 0; y: 0; width: parent.width; height: (parent.height - 8) / 2
            deckId: 0
            dataNow: strips.count > 0 ? strips.itemAt(0).track : ({})
            MouseArea {
                anchors.fill: parent
                property real startX: 0
                property real startFrac: 0
                onPressed: m => { startX = m.x; let t = waveA.dataNow; startFrac = t.count ? t.frame / t.count : 0 }
                onPositionChanged: m => {
                    let t = waveA.dataNow
                    if(pressed && t.count > 0){
                        let spanFrac = (10 * t.rate * t.speed / live.zoom) / t.count
                        live.send(0, "seek", 0, Math.max(0, Math.min(1, startFrac - ((m.x - startX) / width) * spanFrac)))
                    }
                }
            }
        }

        // Beat-phase visual comparison seam between Deck A and Deck B
        Rectangle {
            x: 0; y: (parent.height - 8) / 2; width: parent.width; height: 8
            color: "#111824"
            Canvas {
                id: phaseSeam
                anchors.fill: parent
                property int tickTrigger: (strips.count > 1 && strips.itemAt(0) && strips.itemAt(1))
                    ? ((strips.itemAt(0).track.frame >> 8) ^ (strips.itemAt(1).track.frame >> 8) ^ live.zoom) : 0
                onTickTriggerChanged: requestPaint()
                onPaint: {
                    let c = getContext("2d")
                    c.clearRect(0, 0, width, height)
                    for(let dIdx = 0; dIdx < 2; dIdx++){
                        let item = strips.itemAt(dIdx)
                        if(!item) continue
                        let t = item.track
                        if(!t || !t.count || !t.bpm) continue
                        let span = 10 * t.rate * t.speed / live.zoom
                        let start = t.frame - span / 2
                        let beat = t.rate * 60 / t.bpm
                        let bf = t.beatFrame || 0
                        c.fillStyle = live.prefs.colors[dIdx]
                        for(let n = Math.ceil((start - bf) / beat); bf + n * beat < start + span; n++){
                            let pos = bf + n * beat
                            if(pos < 0) continue
                            let x = (pos - start) * width / span
                            c.fillRect(x, dIdx === 0 ? 0 : 4, 2, 4)
                        }
                    }
                }
            }
        }

        Scope {
            id: waveB
            x: 0; y: (parent.height + 8) / 2; width: parent.width; height: (parent.height - 8) / 2
            deckId: 1
            dataNow: strips.count > 1 ? strips.itemAt(1).track : ({})
            MouseArea {
                anchors.fill: parent
                property real startX: 0
                property real startFrac: 0
                onPressed: m => { startX = m.x; let t = waveB.dataNow; startFrac = t.count ? t.frame / t.count : 0 }
                onPositionChanged: m => {
                    let t = waveB.dataNow
                    if(pressed && t.count > 0){
                        let spanFrac = (10 * t.rate * t.speed / live.zoom) / t.count
                        live.send(1, "seek", 0, Math.max(0, Math.min(1, startFrac - ((m.x - startX) / width) * spanFrac)))
                    }
                }
            }
        }

        // Common fixed central playback marker across both stacked waveforms
        Rectangle {
            x: parent.width / 2 - 1; y: 0; width: 2; height: parent.height
            color: "#ffffff"
        }

        // Compact floating waveform zoom controls
        Row {
            anchors.right: parent.right; anchors.top: parent.top; anchors.margins: 3; spacing: 2
            Key { width: 24; height: 20; rad: 4; text: "−"; onClicked: live.zoom = Math.max(1, live.zoom / 2) }
            Rectangle {
                width: 26; height: 20; radius: 4; color: "#131b26"; border.color: "#2b3442"
                Text { anchors.centerIn: parent; text: live.zoom + "×"; color: "#9fb2c9"; font.pixelSize: 9; font.bold: true }
            }
            Key { width: 24; height: 20; rad: 4; text: "+"; onClicked: live.zoom = Math.min(8, live.zoom * 2) }
        }
    }

    // ==================== DECK A & DECK B MIRRORED WINGS ====================
    Repeater {
        id: strips; model: 2
        Item {
            id: d
            required property int index
            property var track: studio.state(index)
            property color ink: live.prefs.colors[index]
            property int mode: 0 // 0=Hot Cues, 1=Loops, 2=Jump, 3=Pad FX, 4=Sampler
            property var labels: studio.screenValue("liveLabels"+index, ["Intro","Build","Drop","Break","Outro","Cue 6","Cue 7","Cue 8"])
            property var jumps: [-16,-8,-4,-1,1,4,8,16]
            property var loops: [1,2,4,8,16,32,3,6]
            readonly property bool rightSide: index === 1
            readonly property real halfW: live.width / 2

            x: 0; y: 0; width: live.width; height: live.height
            enabled: live.ready

            function cmd(op,k=0,v=0){ live.send(index,op,k,v) }

            // ---------- TOP SECTION: Mirrored Track Info, Artwork Tile, Camelot Key & Overview ----------
            Item {
                x: live.portrait ? (d.rightSide ? d.halfW + 3 : 5) : (d.rightSide ? d.halfW + 38 : 4)
                y: live.portrait ? 27 : 2
                width: live.portrait ? d.halfW - 8 : d.halfW - 42
                height: live.portrait ? 32 : Math.round(live.head * 0.58)

                // Outer Album Art / Load Tile
                Rectangle {
                    id: artTile
                    x: d.rightSide ? parent.width - width : 0
                    y: 1
                    width: parent.height + 4
                    height: parent.height - 2
                    radius: 5
                    color: "#161e2b"
                    border.color: d.ink
                    Image {
                        anchors.fill: parent; anchors.margins: 2
                        fillMode: Image.PreserveAspectCrop
                        opacity: 0.45
                        source: live.prefs.art || "qrc:/web/assets/djfila-logo.png"
                        sourceSize.width: 96; asynchronous: true
                    }
                    Text {
                        anchors.centerIn: parent
                        text: d.rightSide ? "B" : "A"
                        color: "#ffffff"
                        font.bold: true; font.pixelSize: Math.max(11, parent.height * 0.46)
                    }
                    MouseArea { anchors.fill: parent; onClicked: { live.selected = d.index; library.open() } }
                }

                // Inner Camelot + Key + Duration Badge
                Column {
                    id: keyBox
                    x: d.rightSide ? 0 : parent.width - width
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 1
                    Row {
                        spacing: 3
                        layoutDirection: d.rightSide ? Qt.LeftToRight : Qt.RightToLeft
                        Rectangle {
                            visible: d.track.key !== ""
                            width: camTxt.implicitWidth + 8; height: Math.max(13, artTile.height * 0.46); radius: 3
                            color: d.rightSide ? "#5a3214" : "#17375e"
                            border.color: d.ink
                            Text {
                                id: camTxt; anchors.centerIn: parent
                                text: live.camelotCode(d.track.key)
                                color: "#ffffff"; font.bold: true; font.pixelSize: 9
                            }
                        }
                        Text {
                            text: live.shortClock(d.track.count, d.track.rate)
                            color: "#9fb0c4"; font.pixelSize: 10; font.family: "monospace"
                            anchors.verticalCenter: parent.verticalCenter
                        }
                    }
                    Text {
                        anchors.right: d.rightSide ? undefined : parent.right
                        text: d.track.bpm ? ((d.track.bpm * d.track.speed).toFixed(1) + " BPM") : "— BPM"
                        color: d.ink; font.bold: true; font.pixelSize: 10; font.family: "monospace"
                    }
                }

                // Track Name & Original BPM
                Column {
                    x: d.rightSide ? keyBox.width + 6 : artTile.width + 6
                    width: Math.max(40, parent.width - artTile.width - keyBox.width - 12)
                    anchors.verticalCenter: parent.verticalCenter
                    Text {
                        width: parent.width
                        horizontalAlignment: d.rightSide ? Text.AlignRight : Text.AlignLeft
                        color: "#f2f6fc"; font.bold: true
                        font.pixelSize: Math.max(11, artTile.height * 0.38)
                        elide: Text.ElideRight
                        text: d.track.name || (d.rightSide ? "Tap B to load track" : "Tap A to load track")
                    }
                    Text {
                        width: parent.width
                        horizontalAlignment: d.rightSide ? Text.AlignRight : Text.AlignLeft
                        color: "#8899ad"; font.pixelSize: 9
                        elide: Text.ElideRight
                        text: (d.track.key ? (d.track.key + (d.track.bpm ? " · orig " + d.track.bpm.toFixed(1) : "")) : (d.track.count ? "Local audio ready" : "WAV / MP3"))
                            + (d.track.keyLock ? " · MT" : "") + (d.track.pfl ? " · PFL" : "")
                    }
                }
            }

            // Full-Track Overview Waveform
            Scope {
                x: d.rightSide ? d.halfW + 2 : 4
                y: live.portrait ? 62 : Math.round(live.head * 0.62)
                width: d.halfW - 6
                height: Math.max(16, live.head - y - 1)
                deckId: d.index
                dataNow: d.track
                overview: true
                MouseArea {
                    anchors.fill: parent
                    onPressed: m => d.cmd("seek", 0, Math.max(0, Math.min(1, m.x / width)))
                    onPositionChanged: m => { if(pressed) d.cmd("seek", 0, Math.max(0, Math.min(1, m.x / width))) }
                }
            }

            // ---------- MIDDLE SECTION: Outer Segmented LED Level Meter + Crate Button + 3D Platter ----------
            Item {
                x: d.rightSide ? live.width - live.meterW - 3 : 3
                y: live.wheelY
                width: live.meterW
                height: live.wheelH

                Column {
                    x: 2; y: 2
                    width: parent.width - 4
                    height: parent.height - parent.width - 6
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
                            color: !lit ? "#18202c" : (index < 2 ? "#ef4444" : (index < 5 ? "#ffb52e" : "#29c76f"))
                        }
                    }
                }

                Key {
                    anchors.bottom: parent.bottom
                    width: parent.width; height: parent.width
                    rad: 4; text: "♫"; tint: d.ink; fill: "#132235"
                    onClicked: { live.selected = d.index; library.open() }
                }
            }

            Platter {
                id: wheel
                info: d.track
                prefs: live.prefs
                accent: d.ink
                synced: live.isSynced(d.index)
                width: live.platterSize; height: width
                x: d.rightSide ? (live.width - live.meterW - width - 8) : (live.meterW + 8)
                y: live.wheelY + (live.wheelH - height) / 2
                onGesture: (frame,bend,drag) => studio.perform({op:"wheel",id:d.index,value:frame,bend:bend,drag:drag})
            }

            // ---------- BOTTOM SECTION: Transport Row + Mode Tile + 2x4 Dynamic Pads ----------
            Item {
                x: d.rightSide ? d.halfW + 2 : 4
                y: live.height - live.bar - live.foot
                width: d.halfW - 6
                height: live.foot

                readonly property int transH: live.portrait ? 42 : Math.round(height * 0.32)
                readonly property int utilH: live.portrait ? 37 : 0
                readonly property int padsY: transH + utilH + (live.portrait ? 8 : 3)
                readonly property int padsH: height - padsY - 2
                readonly property int modeW: Math.max(44, Math.min(60, Math.round(width * 0.145)))
                readonly property int gridW: live.portrait ? width : width - modeW - 4

                // Mirrored Transport Strip (outer Mix + rounded Play pill + Cue + Sync + Loop 4 + Expand)
                Row {
                    x: 0; y: 0; width: parent.width; height: parent.transH
                    spacing: 3
                    layoutDirection: d.rightSide && !live.portrait ? Qt.RightToLeft : Qt.LeftToRight

                    Key {
                        visible: !live.portrait
                        width: Math.round((parent.width - 15) * 0.13); height: parent.height; rad: height/2
                        text: "Mix"; tint: d.ink; highlighted: live.hubOpen
                        onClicked: live.hubOpen = !live.hubOpen
                    }
                    Key {
                        width: live.portrait ? (parent.width - 9) / 4 : Math.round((parent.width - 15) * 0.21); height: parent.height; rad: height/2
                        text: d.track.playing ? "II" : "PLAY"
                        tint: d.ink; fill: "#1a2636"; activeFill: Qt.darker(d.ink, 1.45)
                        highlighted: d.track.playing
                        enabled: d.track.count > 0
                        onClicked: d.cmd("play", 0, d.track.playing ? 0 : 1)
                    }
                    Key {
                        width: live.portrait ? (parent.width - 9) / 4 : Math.round((parent.width - 15) * 0.16); height: parent.height; rad: height/2
                        text: "CUE"; tint: "#ffb52e"
                        enabled: d.track.count > 0
                        onClicked: d.cmd("pad", 0)
                    }
                    Key {
                        width: live.portrait ? (parent.width - 9) / 4 : Math.round((parent.width - 15) * 0.20); height: parent.height; rad: height/2
                        text: live.width < 720 ? "SYNC" : "SYNC BPM"
                        tint: live.isSynced(d.index) ? "#4ae176" : d.ink
                        highlighted: live.isSynced(d.index)
                        enabled: d.track.count > 0 && d.track.bpm > 0 && !!live.deckTrack(1 - d.index).bpm
                        onClicked: d.cmd("match")
                    }
                    Key {
                        width: live.portrait ? (parent.width - 9) / 4 : Math.round((parent.width - 15) * 0.17); height: parent.height; rad: height/2
                        text: d.track.loop ? "EXIT" : "LOOP 4"
                        tint: "#4ae176"; highlighted: d.track.loop
                        enabled: d.track.count > 0 && (d.track.loop || d.track.bpm > 0)
                        onClicked: d.cmd("loop", 4)
                    }
                    Key {
                        visible: !live.portrait
                        width: Math.max(28, parent.width - 15 - Math.round((parent.width-15)*0.13) - Math.round((parent.width-15)*0.21) - Math.round((parent.width-15)*0.16) - Math.round((parent.width-15)*0.20) - Math.round((parent.width-15)*0.17))
                        height: parent.height; rad: height/2
                        text: "BIG"; tint: d.ink
                        onClicked: { live.big = d.index; expanded.open() }
                    }
                }

                // Outer Vertical Pad Mode Tile (cycles Hot Cues, Loops, Jump, Pad FX, Sampler)
                Key {
                    x: live.portrait ? 0 : (d.rightSide ? parent.width - parent.modeW : 0)
                    y: live.portrait ? parent.transH + 4 : parent.padsY
                    width: live.portrait ? (parent.width - 8) * 0.52 : parent.modeW
                    height: live.portrait ? parent.utilH : parent.padsH
                    rad: 6
                    tint: d.ink
                    fill: "#141a24"
                    text: (live.portrait ? "" : "PADS\n") + ["CUES","LOOPS","JUMP","FX","SMPL"][d.mode]
                    onClicked: d.mode = (d.mode + 1) % 5
                }

                Row {
                    visible: live.portrait
                    x: (parent.width - 8) * 0.52 + 4; y: parent.transH + 4
                    width: parent.width - x; height: parent.utilH; spacing: 3
                    Key {
                        width: (parent.width - 3) / 2; height: parent.height
                        text: "MT"; tint: "#20d8ff"; highlighted: !!d.track.keyLock
                        onClicked: d.cmd("keyLock", 0, d.track.keyLock ? 0 : 1)
                    }
                    Key {
                        width: (parent.width - 3) / 2; height: parent.height
                        text: "PFL"; tint: "#ffb52e"; highlighted: !!d.track.pfl
                        onClicked: d.cmd("pfl", 0, d.track.pfl ? 0 : 1)
                    }
                }

                // 2x4 Dynamic Performance Pad Grid
                Grid {
                    x: live.portrait ? 0 : (d.rightSide ? 0 : parent.modeW + 4)
                    y: parent.padsY
                    width: parent.gridW
                    height: parent.padsH
                    columns: 4; rows: 2; spacing: 3

                    Repeater {
                        model: 8
                        Key {
                            required property int index
                            width: (parent.width - 9) / 4
                            height: (parent.height - 3) / 2
                            rad: 5
                            readonly property bool hasCue: !!(d.track.cueMask & (1 << index))
                            readonly property color cueCol: live.cuePalette[index]
                            readonly property bool fxLit: d.mode === 3 && d.track.fxSlot === index
                            enabled: d.mode === 4 || (d.track.count > 0 && (d.mode === 0 || d.mode === 3 || d.track.bpm > 0))
                            tint: d.mode === 0 ? (hasCue ? "#ffffff" : "#8e9cb0") : d.ink
                            fill: "#141922"
                            activeFill: d.mode === 0 ? Qt.darker(cueCol, 1.18) : Qt.darker(d.ink, 1.55)
                            activeBorder: d.mode === 0 ? Qt.lighter(cueCol, 1.25) : d.ink
                            highlighted: (d.mode === 0 && hasCue) || fxLit
                            text: d.mode === 0 ? d.labels[index].toUpperCase()
                                : d.mode === 1 ? ("L " + d.loops[index])
                                : d.mode === 2 ? ((d.jumps[index] > 0 ? "+" : "") + d.jumps[index])
                                : d.mode === 3 ? live.padFxNames[index]
                                : live.samplerNames[index]
                            onPressAndHold: {
                                if(d.mode === 0){
                                    rename.strip = d; rename.pad = index
                                    labelEdit.text = d.labels[index]
                                    rename.open()
                                }
                            }
                            onClicked: {
                                if(d.mode === 0) d.cmd("pad", index)
                                else if(d.mode === 1) d.cmd("loop", d.loops[index])
                                else if(d.mode === 2) d.cmd("jump", d.jumps[index])
                                else if(d.mode === 3) d.cmd("padfx", index)
                                else d.cmd("sampler", index)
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
        visible: live.hubOpen
        z: 10
        x: 4; y: live.head + 2
        width: live.width - 8
        height: live.height - live.head - live.bar - 4
        radius: 8
        color: "#f20d131c"
        border.color: "#2e3b4e"

        Flickable {
            id: hubScroll
            anchors.fill: parent; anchors.margins: 6
            contentWidth: width; contentHeight: hubContent.height
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            Column {
            id: hubContent
            width: hubScroll.width
            height: live.portrait ? implicitHeight : hubScroll.height
            spacing: 4

            Repeater {
                model: 2
                Flow {
                    id: chRow
                    required property int index
                    width: parent.width
                    height: live.portrait ? 204 : (parent.height - 38) / 2
                    spacing: 4
                    readonly property var trk: live.deckTrack(index)
                    readonly property color col: live.prefs.colors[index]

                    Rectangle {
                        width: live.portrait ? 38 : 26; height: live.portrait ? 34 : parent.height; radius: 5
                        color: Qt.darker(chRow.col, 2.8); border.color: chRow.col
                        Text { anchors.centerIn: parent; text: "ABCD"[chRow.index]; color: "#fff"; font.bold: true; font.pixelSize: 13 }
                    }

                    Grid {
                        columns: live.portrait ? 2 : 1
                        width: live.portrait ? chRow.width - 42 : 40
                        height: live.portrait ? 34 : parent.height; spacing: 2
                        Key {
                            width: live.portrait ? (parent.width - 2) / 2 : parent.width; height: live.portrait ? parent.height : (parent.height - 2) / 2; rad: 4
                            text: "MT"; tint: "#20d8ff"
                            highlighted: !!chRow.trk.keyLock
                            onClicked: live.send(chRow.index, "keyLock", 0, chRow.trk.keyLock ? 0 : 1)
                        }
                        Key {
                            width: live.portrait ? (parent.width - 2) / 2 : parent.width; height: live.portrait ? parent.height : (parent.height - 2) / 2; rad: 4
                            text: "PFL"; tint: "#ffb52e"
                            highlighted: !!chRow.trk.pfl
                            onClicked: live.send(chRow.index, "pfl", 0, chRow.trk.pfl ? 0 : 1)
                        }
                    }

                    Repeater {
                        model: ["Gain","Low","Mid","High","Filter","Echo","Vol","Tempo"]
                        Column {
                            required property int index
                            required property string modelData
                            width: Math.floor(live.portrait ? (chRow.width - 12) / 4 : (chRow.width - 102) / 8)
                            height: live.portrait ? 80 : chRow.height
                            Text {
                                anchors.horizontalCenter: parent.horizontalCenter
                                text: modelData; color: chRow.col; font.pixelSize: 9; font.bold: true
                            }
                            Dial {
                                width: Math.min(parent.width, parent.height - 14); height: width
                                anchors.horizontalCenter: parent.horizontalCenter
                                property int kKnob: 2 + chRow.index * 4 + (index === 6 ? 0 : (index - 1))
                                from: index === 4 ? -1 : (index === 7 ? 0.5 : 0)
                                to: (index === 5 || index === 6 || index === 4) ? 1 : 2
                                value: !live.ready ? 0
                                    : index === 0 ? (chRow.trk.trim ?? 1)
                                    : (index >= 1 && index <= 3) ? live.value(2 + chRow.index * 4 + index)
                                    : index === 4 ? (chRow.trk.filter ?? 0)
                                    : index === 5 ? (chRow.trk.echo ?? 0)
                                    : index === 6 ? live.value(2 + chRow.index * 4)
                                    : (chRow.trk.speed ?? 1)
                                onMoved: {
                                    if(index === 0) live.send(chRow.index, "trim", 0, value)
                                    else if(index >= 1 && index <= 3) live.send(chRow.index, "level", 2 + chRow.index * 4 + index, value)
                                    else if(index === 4) live.send(chRow.index, "filter", 0, value)
                                    else if(index === 5) live.send(chRow.index, "echo", 0, value)
                                    else if(index === 6) live.send(chRow.index, "level", 2 + chRow.index * 4, value)
                                    else live.send(chRow.index, "tempo", 0, value)
                                }
                            }
                        }
                    }
                }
            }

            Flow {
                width: parent.width; height: live.portrait ? implicitHeight : 30; spacing: 4
                Key { width: 54; height: 30; text: "▼ Hub"; tint: "#20d8ff"; onClicked: live.hubOpen = false }
                Text { text: "Mst"; color: "#cbd5e1"; font.pixelSize: 10; height: 26; verticalAlignment: Text.AlignVCenter }
                Slider {
                    width: parent.width * 0.18; height: 26
                    value: live.ready ? live.value(1) : 0.45
                    onMoved: live.send(4, "level", 1, value)
                }
                Key {
                    width: 48; height: 26; text: "Split"; tint: "#ffb52e"
                    highlighted: live.splitCueOn
                    onClicked: live.send(4, "splitCue", 0, live.splitCueOn ? 0 : 1)
                }
                Slider {
                    width: parent.width * 0.14; height: 26
                    enabled: live.splitCueOn
                    from: 0; to: 1; value: live.cueMixVal
                    onMoved: live.send(4, "cueMix", 0, value)
                }
                Key {
                    width: 46; height: 26; text: "Auto"; tint: "#4ae176"
                    highlighted: live.autoMixOn
                    onClicked: live.send(4, "automix", 0, live.autoMixOn ? 0 : 1)
                }
                Repeater {
                    model: ["Lin","Smth","Cut"]
                    Key {
                        required property int index
                        required property string modelData
                        width: 42; height: 26
                        text: modelData; highlighted: studio.curve() === index
                        onClicked: live.send(4, "curve", index, index)
                    }
                }
            }
            }
        }
    }

    // ==================== PINNED BOTTOM BAR: Link + Smart Hub + Permanent Crossfader + Studio ====================
    Rectangle {
        y: live.height - live.bar
        width: live.width; height: live.bar
        color: "#0d121a"
        border.color: "#1e2736"

        Row {
            anchors.fill: parent; anchors.leftMargin: 4; anchors.rightMargin: 4; spacing: 4

            Key {
                width: live.portrait ? 48 : 66; height: parent.height - 4; anchors.verticalCenter: parent.verticalCenter
                text: live.remote ? (live.ready ? "PC Link" : "Offline") : "Link"
                tint: live.remote ? "#4ae176" : "#9fb2c9"
                highlighted: live.remote && live.ready
                onClicked: live.link()
            }
            Key {
                width: live.portrait ? 50 : 56; height: parent.height - 4; anchors.verticalCenter: parent.verticalCenter
                text: live.hubOpen ? "▼ Hub" : "▲ Hub"
                tint: "#20d8ff"; highlighted: live.hubOpen
                onClicked: live.hubOpen = !live.hubOpen
            }
            Text { text: "A"; color: live.prefs.colors[0]; font.bold: true; font.pixelSize: 11; anchors.verticalCenter: parent.verticalCenter }
            Slider {
                id: cross
                width: Math.max(70, parent.width - (live.portrait ? 190 : 238))
                height: parent.height
                enabled: live.ready
                onMoved: live.send(4, "level", 0, value)
            }
            Text { text: "B"; color: live.prefs.colors[1]; font.bold: true; font.pixelSize: 11; anchors.verticalCenter: parent.verticalCenter }
            Key {
                width: live.portrait ? 52 : 64; height: parent.height - 4; anchors.verticalCenter: parent.verticalCenter
                text: live.remote ? "Mixer" : "Studio"
                onClicked: { if(live.remote) live.hubOpen = !live.hubOpen; else live.desk() }
            }
        }
    }

    // ==================== EXPANDED PRECISION SCRATCH PLATTER MODAL ====================
    Popup {
        id: expanded; anchors.centerIn: parent
        width: Math.min(live.width * 0.9, live.height * 0.94); height: width
        modal: true; padding: 6
        background: Rectangle { radius: 14; color: "#f2080b11"; border.color: "#2b3648" }
        Platter {
            anchors.fill: parent
            info: live.big >= 0 ? live.deckTrack(live.big) : studio.state(0)
            prefs: live.prefs
            accent: live.prefs.colors[Math.max(0, live.big)]
            synced: live.isSynced(Math.max(0, live.big))
            onGesture: (frame,bend,drag) => studio.perform({op:"wheel",id:live.big,value:frame,bend:bend,drag:drag})
        }
        Key { anchors.top: parent.top; anchors.right: parent.right; width: 64; height: 30; text: "Close"; onClicked: expanded.close() }
    }

    // ==================== RENAME OR CLEAR HOT CUE DIALOG ====================
    Dialog {
        id: rename; property var strip; property int pad
        anchors.centerIn: parent; modal: true; title: "Hot Cue " + (pad + 1)
        standardButtons: Dialog.Save | Dialog.Reset | Dialog.Cancel
        TextField { id: labelEdit; maximumLength: 12; placeholderText: "Intro, Drop, Break…" }
        onAccepted: {
            let copy = strip.labels.slice()
            copy[pad] = labelEdit.text.trim() || ("Cue " + (pad + 1))
            strip.labels = copy
            studio.setScreenValue("liveLabels" + strip.index, copy)
        }
        onReset: {
            strip.cmd("clearCue", pad)
            rename.close()
        }
    }

    FileDialog {
        id: picker
        nameFilters: ["Audio files (*.wav *.WAV *.mp3 *.MP3)", "MP3 (*.mp3 *.MP3)", "PCM WAV (*.wav *.WAV)"]
        onAccepted: studio.load(live.selected, selectedFile)
    }
    Popup {
        id: library; anchors.centerIn: parent; width: live.width * 0.82; height: live.height * 0.82; modal: true
        background: Rectangle { radius: 8; color: "#101620"; border.color: "#2b3648" }
        onOpened: list.model = live.remote
            ? ((live.session.remote.entries && live.session.remote.entries.length) ? live.session.remote.entries : live.session.remote.library)
            : studio.libraryEntries()
        Row {
            spacing: 6
            Key { width: 96; height: 32; text: "＋ Import"; tint: "#20d8ff"; visible: !live.remote; onClicked: { library.close(); picker.open() } }
            Key { width: 72; height: 32; text: "Close"; onClicked: library.close() }
        }
        ListView {
            id: list; y: 38; width: parent.width; height: parent.height - 38; clip: true; spacing: 3
            delegate: Key {
                required property int index
                required property var modelData
                readonly property bool isObj: typeof modelData === "object"
                readonly property string itemName: isObj ? modelData.name : String(modelData).split("/").pop()
                readonly property string itemMeta: (isObj && modelData.bpm > 0)
                    ? ("  ·  " + Number(modelData.bpm).toFixed(1) + " BPM" + (modelData.key ? " · " + live.camelotCode(modelData.key) : ""))
                    : ""
                width: list.width; height: 38
                text: ((isObj && modelData.favorite) ? "★ " : "") + itemName + itemMeta
                onClicked: {
                    if(live.remote) live.send(live.selected, "library", index)
                    else studio.openTrack(live.selected, isObj ? modelData.path : String(modelData))
                    library.close()
                }
            }
        }
    }
}
