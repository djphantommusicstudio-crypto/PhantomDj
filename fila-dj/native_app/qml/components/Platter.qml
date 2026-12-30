import QtQuick

Item {
    id: root
    property var info: ({})
    property var prefs: ({})
    property color accent: "#20d8ff"
    property bool synced: false
    signal gesture(real frame, real bend, bool drag)

    readonly property real angleDeg: (info && info.rate > 0)
        ? ((info.frame / info.rate) * ((prefs && prefs.rpm) ? prefs.rpm : 33.33) * 6.0) % 360.0
        : 0.0
    readonly property string timeText: {
        if (!info || !info.rate || !info.count) return "0:00"
        const s = Math.max(0, Math.floor((info.frame || 0) / info.rate))
        return Math.floor(s / 60) + ":" + String(s % 60).padStart(2, "0")
    }
    readonly property string statusText: {
        if (info && info.scratching) return "SCRATCH"
        if (info && info.slipMode && info.playing) return "SLIP"
        return (info && info.playing) ? "PLAY" : "PAUSE"
    }

    Rectangle {
        anchors.fill: parent
        radius: width / 2
        color: "#090B13"
        border.width: Math.max(3, Math.round(width * 0.025))
        border.color: root.synced ? "#22C55E" : root.accent

        // Subtle concentric vinyl grooves
        Repeater {
            model: 3
            Rectangle {
                required property int index
                anchors.centerIn: parent
                width: parent.width * (0.86 - index * 0.13)
                height: width
                radius: width / 2
                color: "transparent"
                border.width: 1
                border.color: "#1B2033"
                opacity: (!root.prefs || root.prefs.grooves !== false) ? 0.75 : 0.0
            }
        }

        // Real playhead-driven rotating platter layer (marker + centered Phantom emblem)
        Item {
            anchors.fill: parent
            rotation: root.angleDeg

            // High-contrast Titanium White playhead needle indicator
            Rectangle {
                visible: !root.prefs || root.prefs.markers !== false
                anchors.horizontalCenter: parent.horizontalCenter
                y: parent.height * 0.045
                width: Math.max(3, parent.width * 0.032)
                height: parent.height * 0.20
                radius: width / 2
                color: "#F1F3F7"
            }

            // Center vinyl label carrying the Phantom Spectre emblem
            Rectangle {
                anchors.centerIn: parent
                width: parent.width * 0.44
                height: width
                radius: width / 2
                color: "#0E1220"
                border.width: 2
                border.color: root.accent

                Image {
                    anchors.centerIn: parent
                    width: parent.width * 0.76
                    height: width
                    source: "../assets/Phantom_Emblem.png"
                    fillMode: Image.PreserveAspectFit
                    smooth: true
                    mipmap: true
                    opacity: 0.92
                }

                // Minimalist center spindle pin
                Rectangle {
                    anchors.centerIn: parent
                    width: Math.max(5, parent.width * 0.12)
                    height: width
                    radius: width / 2
                    color: "#090B13"
                    border.width: 1
                    border.color: "#9B6DFF"
                }
            }
        }

        // Top BPM telemetry pill — positioned cleanly above the rotating emblem
        Rectangle {
            anchors.horizontalCenter: parent.horizontalCenter
            y: parent.height * 0.075
            width: Math.min(parent.width * 0.56, bpmRow.implicitWidth + 12)
            height: Math.max(18, parent.height * 0.165)
            radius: height / 2
            color: "#D9090B13"
            border.width: 1
            border.color: root.synced ? "#22C55E" : root.accent

            Row {
                id: bpmRow
                anchors.centerIn: parent
                spacing: 3
                Text {
                    text: (root.info && root.info.bpm > 0)
                        ? Number(root.info.bpm * (root.info.speed || 1.0)).toFixed(1)
                        : "—.—"
                    color: "#F1F3F7"
                    font.pixelSize: Math.max(10, root.width * 0.105)
                    font.bold: true
                }
                Text {
                    visible: root.width >= 110
                    anchors.verticalCenter: parent.verticalCenter
                    text: "BPM"
                    color: root.accent
                    font.pixelSize: Math.max(7, root.width * 0.058)
                    font.bold: true
                }
            }
        }

        // Bottom playback status + elapsed time pill — never obscured by the center emblem
        Rectangle {
            anchors.horizontalCenter: parent.horizontalCenter
            y: parent.height * 0.765
            width: Math.min(parent.width * 0.62, statusRow.implicitWidth + 12)
            height: Math.max(16, parent.height * 0.145)
            radius: height / 2
            color: "#D9090B13"
            border.width: 1
            border.color: "#2A3047"

            Row {
                id: statusRow
                anchors.centerIn: parent
                spacing: 4
                Text {
                    text: root.statusText
                    color: (root.info && root.info.playing) ? "#9B6DFF" : "#9099B0"
                    font.pixelSize: Math.max(7, root.width * 0.062)
                    font.bold: true
                }
                Text {
                    text: root.timeText
                    color: "#F1F3F7"
                    font.pixelSize: Math.max(8, root.width * 0.070)
                    font.bold: true
                }
            }
        }

        MouseArea {
            anchors.fill: parent
            property real lastX: 0
            onPressed: m => { lastX = m.x; root.gesture(0, 0, true) }
            onPositionChanged: m => {
                if (pressed) {
                    const vel = Math.max(-3.0, Math.min(3.0, (m.x - lastX) * 0.08))
                    lastX = m.x
                    root.gesture(0, vel, true)
                }
            }
            onReleased: root.gesture(0, 1.0, false)
        }
    }
}
