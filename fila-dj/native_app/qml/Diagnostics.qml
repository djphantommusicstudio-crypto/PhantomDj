import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs

ScrollView {
    id: root
    contentWidth: availableWidth
    property var diag: studio.diagnosticsMap()
    property var rec: studio.recorderStatus()
    property bool exporting: false
    FileDialog {
        id: source
        property bool normalize: false
        nameFilters: ["PHANTOM / DjFila recordings (*.wav *.WAV)"]
        onAccepted: {
            root.exporting = true
            result.text = "Writing a separate copy…"
            studio.exportRecording(selectedFile,normalize)
        }
    }
    Connections {
        target: studio
        function onExportResult(message) { root.exporting=false; result.text=message }
    }

    Timer {
        interval: 250; running: root.visible; repeat: true
        onTriggered: {
            root.diag = studio.diagnosticsMap()
            root.rec = studio.recorderStatus()
        }
    }

    ColumnLayout {
        width: root.availableWidth - 24
        x: 12; y: 12; spacing: 12

        Label { text: "AUDIO ENGINE DIAGNOSTICS & MULTITRACK RECORDING"; color: "#20d8ff"; font.bold: true; font.pixelSize: 18 }
        OutputMatrix { Layout.fillWidth: true }
        Rectangle {
            Layout.fillWidth: true
            color: "#111620"; radius: 10; border.color: "#253044"
            implicitHeight: diagTxt.implicitHeight + 20
            Label {
                id: diagTxt
                anchors.fill: parent; anchors.margins: 10
                color: "#e2e8f0"; font.family: "monospace"; wrapMode: Text.Wrap
                text: "Sample Rate: " + root.diag.sampleRate + " Hz  |  Buffer: " + root.diag.bufferSize + " frames" +
                      "\nBlock Budget: " + Number(root.diag.estimatedLatencyMs).toFixed(2) + " ms  |  Last Process: " + Number(root.diag.lastProcessMs).toFixed(3) + " ms" +
                      "\nDSP CPU Load: " + Number(root.diag.dspLoadPercent).toFixed(2) + "%  |  Peak Block: " + Number(root.diag.peakProcessMs).toFixed(3) + " ms" +
                      "\nLate callbacks: " + root.diag.callbackMisses + "  |  Skipped for edits: " + root.diag.editConflicts +
                      "\nMic samples missing: " + root.diag.inputStarved + "  |  Dropped: " + root.diag.inputDrops +
                      (root.diag.indexPaused ? "\nBackground indexing paused to protect playback" : "") +
                      "\nDecoder stalls: " + root.diag.decoderStalls + "  |  Read failures: " + root.diag.decoderErrors +
                      "\nUnderruns: " + root.diag.underruns + "  |  Overruns: " + root.diag.overruns + "  |  Clipping: " + root.diag.clippingEvents +
                      "\nMaster LUFS: " + Number(root.diag.masterLufs).toFixed(1) + " LUFS  |  True Peak: " + Number(root.diag.masterTruePeak).toFixed(3) +
                      "\nActive Plugins: " + root.diag.activePlugins + "  |  Safe Mode: " + (root.diag.safeMode ? "ON" : "OFF")
            }
        }

        GridLayout {
            columns: root.width < 610 ? 1 : 2
            Button {
                text: root.rec.active ? "Stop Multitrack Recording" : "Start Multitrack WAV (PCM16)"
                highlighted: root.rec.active
                onClicked: root.rec.active ? studio.stopMultitrackRecording() : studio.startMultitrackRecording("", false)
            }
            Button {
                enabled: !root.rec.active
                text: "Start Multitrack WAV (32-bit Float)"
                onClicked: studio.startMultitrackRecording("", true)
            }
        }
        Label {
            color: "#94a3b8"
            Layout.fillWidth: true; wrapMode: Text.Wrap
            text: "Recorder: " + (root.rec.active ? "RECORDING" : "IDLE") +
                  " · Frames: " + root.rec.framesWritten +
                  (root.rec.lastError ? " · " + root.rec.lastError : "") +
                  " · Queued: " + root.rec.queuedFrames + " · Dropped: " + root.rec.droppedFrames +
                  " · Bytes: " + root.rec.bytesWritten + (root.rec.folder ? "\n" + root.rec.folder : "")
        }
        GridLayout {
            columns: root.width < 520 ? 1 : 2
            enabled: !root.rec.active && !root.exporting
            Button { text: "Recover interrupted WAV"; onClicked: { source.normalize=false; source.open() } }
            Button { text: "Normalize copy to −1 dBFS"; onClicked: { source.normalize=true; source.open() } }
        }
        Label { id: result; Layout.fillWidth: true; wrapMode: Text.Wrap; color: "#99acc4" }
    }
}
