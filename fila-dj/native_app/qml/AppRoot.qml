import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "components"

ApplicationWindow {
    id: appWindow
    visible: true
    width: 1200
    height: 780
    title: "PHANTOM 0.7.0 — Command the Sound"
    color: "#090B13"

    // Keep disabled controls readable on dark hardware screens; no white-on-white Qt fallback.
    palette.button: "#1A2030"
    palette.buttonText: "#E8F0FA"
    palette.highlight: "#20D8FF"
    palette.highlightedText: "#090B13"
    palette.base: "#10151E"
    palette.text: "#F1F3F7"
    palette.window: "#090B13"

    // Mode: 0 = DJ Mode, 1 = Concert, 2 = Stage, 3 = Soundcheck, 4 = Smart, 5 = Diagnostics, 6 = Four decks, 7 = Phantom Link
    property int activeWorkspace: 0
    property var linkInfo: studio.linkState()
    property bool splashVisible: true
    // Android 15 draws app content edge-to-edge; reserve the status-bar band.
    readonly property int mobileTopInset: Qt.platform.os === "android" ? 28 : 0

    Shortcut { sequence: "F11"; onActivated: appWindow.visibility === Window.FullScreen ? appWindow.showNormal() : appWindow.showFullScreen() }
    Shortcut { sequence: "Ctrl+4"; onActivated: appWindow.activeWorkspace = 6 }
    Shortcut { sequence: "Ctrl+K"; onActivated: appWindow.activeWorkspace = 7 }
    Shortcut { sequence: "Ctrl+L"; onActivated: library.open() }
    Shortcut { sequence: "Ctrl+M"; onActivated: midiPanel.visible ? midiPanel.close() : midiPanel.open() }

    Timer {
        interval: 750
        running: appWindow.splashVisible
        repeat: false
        onTriggered: appWindow.splashVisible = false
    }

    Library { id: library; width: Math.min(appWindow.width, 580); height: appWindow.height }
    MidiPanel { id: midiPanel; height: appWindow.height }

    Dialog {
        id: aboutDialog
        modal: true
        anchors.centerIn: Overlay.overlay
        width: Math.min(440, appWindow.width - 32)
        title: "About PHANTOM"
        standardButtons: Dialog.Close
        background: Rectangle {
            color: "#111422"
            radius: 12
            border.color: "#9B6DFF"
        }

        ColumnLayout {
            width: parent.width
            spacing: 10
            Image {
                Layout.alignment: Qt.AlignHCenter
                Layout.preferredWidth: 168
                Layout.preferredHeight: 168
                source: "assets/Phantom_Logo.png"
                fillMode: Image.PreserveAspectFit
                smooth: true
            }
            Label {
                Layout.alignment: Qt.AlignHCenter
                text: "PHANTOM " + studio.version() + " · Command the Sound."
                color: "#F1F3F7"
                font.bold: true
                font.pixelSize: 15
            }
            Label {
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.Wrap
                text: "Phantom Core (C++20 Audio Engine) · Quantum DSP · Phantom FX · Phantom Link\n100% offline-first native DJ & live concert workstation."
                color: "#9B6DFF"
            }
            Label {
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.Wrap
                text: "Preserves existing DjFila libraries, cues, playlists, Concert Scenes, and preferences."
                color: "#9099B0"
                font.pixelSize: 12
            }
        }
    }

    Connections {
        target: studio
        function onProblem(message) { notice.text = message; notice.open() }
        function onLinkUpdated() { appWindow.linkInfo = studio.linkState() }
    }
    ToolTip { id: notice; timeout: 5000; width: Math.min(420, appWindow.width); x: 8; y: 48 }

    header: ToolBar {
        visible: appWindow.activeWorkspace !== 0
        y: appWindow.mobileTopInset
        width: parent ? parent.width : appWindow.width
        implicitHeight: visible ? 54 : 0
        background: Rectangle { color: "#111422"; border.color: "#252B42" }
        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 8
            anchors.rightMargin: 8
            spacing: 6

            Button { text: "Library"; onClicked: library.open() }
            ComboBox {
                visible: appWindow.width < 1140
                Layout.fillWidth: true
                model: ["DJ","Concert","Stage","Soundcheck","Smart","Diagnostics","Four decks","Phantom Link"]
                currentIndex: appWindow.activeWorkspace
                onActivated: {
                    appWindow.activeWorkspace = currentIndex
                    studio.concertMode = currentIndex === 1 || currentIndex === 2
                    studio.stageView = currentIndex === 2
                }
            }
            ToolButton {
                visible: appWindow.width < 1140
                implicitWidth: 42
                text: appWindow.linkInfo.state === 4 ? "●" : "↗"
                highlighted: appWindow.linkInfo.state === 4
                ToolTip.visible: hovered
                ToolTip.text: appWindow.linkInfo.state === 4 ? "Phantom Link connected" : "Open Phantom Link"
                onClicked: appWindow.activeWorkspace = 7
            }
            RowLayout {
                visible: appWindow.width >= 1140
                spacing: 6
                Image {
                    source: "assets/Phantom_Emblem.png"
                    Layout.preferredWidth: 22
                    Layout.preferredHeight: 22
                    fillMode: Image.PreserveAspectFit
                    smooth: true
                }
                Label {
                    text: "PHANTOM"
                    color: "#F1F3F7"
                    font.bold: true
                    font.letterSpacing: 1.8
                }
            }
            Button { visible: appWindow.width >= 1140; text: "DJ"; highlighted: appWindow.activeWorkspace === 0; onClicked: { appWindow.activeWorkspace = 0; studio.concertMode = false; studio.stageView = false } }
            Button { visible: appWindow.width >= 1140; text: "Concert"; highlighted: appWindow.activeWorkspace === 1; onClicked: { appWindow.activeWorkspace = 1; studio.concertMode = true; studio.stageView = false } }
            Button { visible: appWindow.width >= 1140; text: "Stage"; highlighted: appWindow.activeWorkspace === 2; onClicked: { appWindow.activeWorkspace = 2; studio.concertMode = true; studio.stageView = true } }
            Button { visible: appWindow.width >= 1140; text: "Soundcheck"; highlighted: appWindow.activeWorkspace === 3; onClicked: appWindow.activeWorkspace = 3 }
            Button { visible: appWindow.width >= 1140; text: "Smart"; highlighted: appWindow.activeWorkspace === 4; onClicked: appWindow.activeWorkspace = 4 }
            Button { visible: appWindow.width >= 1140; text: "Diag"; highlighted: appWindow.activeWorkspace === 5; onClicked: appWindow.activeWorkspace = 5 }
            Button { visible: appWindow.width >= 1140; text: "4 Decks"; highlighted: appWindow.activeWorkspace === 6; onClicked: appWindow.activeWorkspace = 6 }
            Button {
                visible: appWindow.width >= 1140
                text: appWindow.linkInfo.state === 4 ? "Link ●" : "Phantom Link"
                highlighted: appWindow.activeWorkspace === 7 || appWindow.linkInfo.state === 4
                onClicked: appWindow.activeWorkspace = 7
            }
            Item { Layout.fillWidth: true }

            Button {
                visible: appWindow.width >= 680
                text: "MIDI"
                highlighted: midiPanel.visible
                onClicked: midiPanel.visible ? midiPanel.close() : midiPanel.open()
            }
            Button {
                visible: appWindow.width >= 680
                text: "About"
                onClicked: aboutDialog.open()
            }
            Button {
                text: studio.emergencyMicMute ? "MIC MUTED" : "MIC MUTE"
                highlighted: studio.emergencyMicMute
                onClicked: studio.emergencyMicMute = !studio.emergencyMicMute
            }
            Button {
                visible: appWindow.width >= 550
                text: studio.safeMode ? "SAFE: ON" : "SAFE MODE"
                highlighted: studio.safeMode
                onClicked: studio.safeMode = !studio.safeMode
            }
        }
    }

    Item {
        anchors.fill: parent
        anchors.topMargin: appWindow.mobileTopInset

        StackLayout {
            anchors.fill: parent
            currentIndex: appWindow.activeWorkspace

            // 0: Authoritative Native Responsive DJ Mode (Portrait + Landscape + Phantom Sense)
            Item {
                id: djHost
                QtObject {
                    id: djPrefs
                    property real rpm: 33.33
                    property real sensitivity: 1.0
                    property real drag: 0.018
                    property real led: 0.85
                    property bool pulse: true
                    property bool markers: true
                    property bool grooves: true
                    property string art: ""
                    // Distinct Deck A cyan & Deck B amber identities, Deck C violet, Deck D emerald
                    property var colors: ["#20D8FF", "#FF982E", "#9B6DFF", "#32E2A0"]
                }
                // Use the original Phantom Live interface shown in the approved reference screenshots.
                // It owns the mirrored A/B layout, portrait behavior, waveform arena, platters,
                // transport controls, hot-cue pads, and bottom mixer tray.
                Live {
                    anchors.fill: parent
                    prefs: djPrefs
                    onDesk: appWindow.activeWorkspace = 0
                    onLink: appWindow.activeWorkspace = 7
                }
            }

            // 1: Native Concert Mode Dashboard
            ConcertMode {}

            // 2: Simplified Stage View
            StageView {}

            // 3: Soundcheck Workflow
            Soundcheck {}

            // 4: Native Quantum DSP Smart Engine Panel
            SmartPanel {}

            // 5: Real Measured Audio Diagnostics & Multitrack Recording
            Diagnostics {}

            // 6: Four-Deck Overview
            FourDeckView {}

            // 7: Native Offline Phantom Link
            PhantomLink {}
        }

        // Minimal non-blocking startup splash (below header toolbar so emergency controls stay accessible)
        Rectangle {
            id: startupSplash
            anchors.fill: parent
            color: "#090B13"
            opacity: appWindow.splashVisible ? 1.0 : 0.0
            visible: opacity > 0.01
            Behavior on opacity { NumberAnimation { duration: 260 } }

            ColumnLayout {
                anchors.centerIn: parent
                spacing: 10
                Image {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: Math.min(220, appWindow.width * 0.45)
                    Layout.preferredHeight: Layout.preferredWidth
                    source: "assets/Phantom_Logo.png"
                    fillMode: Image.PreserveAspectFit
                    smooth: true
                }
                Label {
                    Layout.alignment: Qt.AlignHCenter
                    text: "Command the Sound."
                    color: "#9B6DFF"
                    font.pixelSize: 14
                    font.letterSpacing: 1.2
                }
            }

            MouseArea {
                anchors.fill: parent
                enabled: appWindow.splashVisible
                onClicked: appWindow.splashVisible = false
            }
        }
    }
}
