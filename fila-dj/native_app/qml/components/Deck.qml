import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Rectangle {
    id: root
    required property int deck
    property bool compact: false
    property string themeMode: "electric"
    property var prefs
    property var track: studio.state(deck)

    color: "#141820"
    radius: 10
    border.color: (prefs && prefs.colors) ? prefs.colors[deck] : "#00a8e8"
    border.width: 1
    implicitHeight: compact ? 150 : 196

    Timer {
        interval: 60; running: root.visible; repeat: true
        onTriggered: root.track = studio.state(root.deck)
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 8
        spacing: 6

        RowLayout {
            Layout.fillWidth: true
            Label {
                text: "DECK " + "ABCD"[root.deck]
                color: root.border.color
                font.bold: true
            }
            Label {
                Layout.fillWidth: true
                text: (root.track && root.track.name) ? root.track.name : "No track loaded"
                color: "#e8edf6"
                elide: Text.ElideRight
            }
            Label {
                text: (root.track && root.track.bpm > 0) ? (Number(root.track.bpm * root.track.speed).toFixed(1) + " BPM") : "— BPM"
                color: root.border.color
                font.bold: true
            }
            Button {
                text: "Demo"
                onClicked: studio.loadDemoTracks()
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Button {
                text: (root.track && root.track.playing) ? "PAUSE" : "PLAY"
                highlighted: !!(root.track && root.track.playing)
                onClicked: studio.perform({ id: root.deck, op: "play", value: (root.track && root.track.playing) ? 0 : 1 })
            }
            Button {
                text: "CUE"
                onClicked: studio.perform({ id: root.deck, op: "pad", k: 0 })
            }
            Button {
                text: "SYNC"
                onClicked: studio.perform({ id: root.deck, op: "match" })
            }
            Button {
                text: "MT"
                highlighted: !!(root.track && root.track.keyLock)
                onClicked: studio.perform({ id: root.deck, op: "keyLock", value: (root.track && root.track.keyLock) ? 0 : 1 })
            }
            Button {
                text: "PFL"
                highlighted: !!(root.track && root.track.pfl)
                onClicked: studio.perform({ id: root.deck, op: "pfl", value: (root.track && root.track.pfl) ? 0 : 1 })
            }
            Button {
                text: (root.track && root.track.loop) ? "EXIT LOOP" : "LOOP 4"
                highlighted: !!(root.track && root.track.loop)
                onClicked: studio.perform({ id: root.deck, op: "loop", k: 4 })
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Label { text: "Tempo"; color: "#8b98ab" }
            Slider {
                Layout.fillWidth: true
                from: 0.5; to: 1.5
                value: (root.track && root.track.speed) ? root.track.speed : 1.0
                onMoved: studio.perform({ id: root.deck, op: "tempo", value: value })
            }
            Label { text: "Vol"; color: "#8b98ab" }
            Slider {
                Layout.preferredWidth: 90
                from: 0; to: 1
                value: studio.value(2 + root.deck * 4)
                onMoved: studio.perform({ id: 4, op: "level", k: 2 + root.deck * 4, value: value })
            }
        }
    }
}
