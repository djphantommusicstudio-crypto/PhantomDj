import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ColumnLayout {
    id: root
    spacing: 6
    property bool vertical: false
    property bool seekUnlocked: false
    property real zoom: 1
    property var deckColors: ["#20d8ff","#ff982e","#b08aff","#32e2a0"]
    RowLayout {
        Layout.fillWidth: true
        Button { text: root.vertical ? "Vertical" : "Horizontal"; onClicked: root.vertical = !root.vertical }
        Button { text: root.zoom+"×"; onClicked: root.zoom = root.zoom >= 16 ? 1 : root.zoom*2 }
        Button { text: root.seekUnlocked ? "Seek enabled" : "Seek locked"; highlighted: root.seekUnlocked; onClicked: root.seekUnlocked = !root.seekUnlocked }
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
                color: "#101820"
                border.color: "#263648"
                property var track: studio.state(index)
                property var profile: ({})
                function updateProfile() { profile=studio.analysisProfile(index) }
                Component.onCompleted: updateProfile()
                Connections {
                    target: studio
                    function onAnalysisReady(deck) { if (deck===lane.index) lane.updateProfile() }
                    function onLoaded(deck) { if (deck===lane.index) lane.updateProfile() }
                }
                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: 5
                    spacing: 2
                    Label {
                        Layout.fillWidth: true
                        color: root.deckColors[lane.index]
                        elide: Text.ElideRight
                        text: "ABCD"[lane.index]+"   "+(lane.track.name || "Empty")
                    }
                    Canvas {
                        id: graph
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        property real span: Math.max(1,(lane.track.count || 1)/root.zoom)
                        property real start: Math.max(0,Math.min((lane.track.count || 1)-span,(lane.track.frame || 0)-span/2))
                        onPaint: {
                            const ctx=getContext("2d")
                            ctx.clearRect(0,0,width,height)
                            const track=lane.track
                            if (!track.count || width<1 || height<1) return
                            const vertical=root.vertical
                            const length=vertical ? height : width
                            const depth=vertical ? width : height
                            const wave=root.zoom===1 && track.smallWave ? track.smallWave : track.wave
                            const colors=["#2589be","#24d1c1","#a788f0"]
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
                            if (track.loop) {
                                ctx.fillStyle="#24453b"
                                rect((track.start-start)*length/span,0,(track.end-track.start)*length/span,depth)
                            }
                            for (let pos=0;wave && pos<length;pos++) {
                                const bin=Math.min(wave.length-1,Math.floor((start+span*pos/length)*wave.length/track.count))
                                const value=wave.charCodeAt(bin)-48
                                const amp=(value&15)*depth/15
                                ctx.fillStyle=colors[Math.max(0,Math.min(2,value>>4))]
                                rect(pos,(depth-amp)/2,1,Math.max(1,amp))
                            }
                            const beat=track.bpm>0 ? 60*track.rate/track.bpm : 0
                            if (beat && beat*length/span>6) {
                                let number=Math.ceil((start-track.beatFrame)/beat)
                                for (let frame=track.beatFrame+number*beat;frame<start+span;frame+=beat,number++)
                                    mark(frame,number%4===0 ? "#91a0b3" : "#354455",1)
                            }
                            for (let cue of (track.cues || [])) if (cue>=0) mark(cue,"#ffc96b",2)
                            for (let key of ["drop","breakdown"])
                                if (lane.profile[key]!==undefined) mark(lane.profile[key]*track.rate,"#d980da",2)
                            mark(track.frame,"white",2)
                        }
                        TapHandler {
                            enabled: root.seekUnlocked && !studio.controlsLocked && lane.track.count>0
                            onTapped: (eventPoint) => {
                                const fraction=root.vertical ? eventPoint.position.y/graph.height : eventPoint.position.x/graph.width
                                studio.perform({id:lane.index,op:"seek",value:(graph.start+fraction*graph.span)/lane.track.count})
                            }
                        }
                    }
                    Button {
                        text: lane.track.playing ? "Pause" : "Play"
                        enabled: lane.track.count>0 && !studio.controlsLocked
                        Layout.fillWidth: root.vertical
                        onClicked: studio.action(lane.index,1)
                    }
                }
                function refresh() { track=studio.state(index); graph.requestPaint() }
            }
        }
    }
    Timer {
        interval: 40; running: root.visible; repeat: true
        onTriggered: { for (let i=0;i<lanes.count;i++) if (lanes.itemAt(i)) lanes.itemAt(i).refresh() }
    }
}
