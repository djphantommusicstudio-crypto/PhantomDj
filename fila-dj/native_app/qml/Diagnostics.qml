import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs

ScrollView {
    id: root
    contentWidth: availableWidth
    property var theme: null
    function tok(name, fallback) { return (root.theme && root.theme[name] !== undefined) ? root.theme[name] : fallback }
    property var diag: ({sampleRate:0, bufferSize:0, outputSampleRate:0, outputBufferFrames:0, outputBufferMs:0, lateRefills:0, maxRefillGapMicros:0, sinkUnderruns:0, estimatedLatencyMs:0, lastProcessMs:0, dspLoadPercent:0, peakProcessMs:0, callbackMisses:0, editConflicts:0, controlQueueRejected:0, inputStarved:0, inputDrops:0, indexPaused:false, decoderStalls:0, decoderErrors:0, underruns:0, overruns:0, clippingEvents:0, masterLufs:-96, masterTruePeak:0, activePlugins:0, safeMode:false})
    property var rec: ({active:false, framesWritten:0, lastError:"", queuedFrames:0, droppedFrames:0, bytesWritten:0, folder:""})
    property bool exporting: false
    readonly property bool android: Qt.platform.os === "android"
    property var recordingChoices: []
    property string pendingPrivateExport: ""
    property string deferredPrivateExport: ""

    function refreshRecordings() {
        if (!android || !recordingPicker) return
        var prior = root.deferredPrivateExport || recordingPicker.currentValue
        var choices = [{label: "Browse another WAV…", path: ""}]
        var paths = studio.privateRecordings()
        for (var i = 0; i < paths.length; ++i)
            choices.push({label: paths[i].split("/").pop(), path: paths[i]})
        recordingChoices = choices
        var match = choices.findIndex(function (item) { return item.path === prior })
        // Prefer the newest private stem if no prior valid record exists.
        recordingPicker.currentIndex = match > 0 ? match : (paths.length ? 1 : 0)
        if (match > 0 && root.deferredPrivateExport === prior) root.deferredPrivateExport = ""
    }
    function processRecording(normalize) {
        if (android && recordingPicker.currentValue) {
            exporting = true
            result.text = "Writing a separate copy…"
            studio.exportPrivateRecording(recordingPicker.currentValue, normalize)
        } else {
            source.normalize = normalize
            studio.setPlatformPickerActive(true)
            source.open()
        }
    }
    readonly property bool appForeground: Qt.application.state !== Qt.ApplicationSuspended && Qt.application.state !== Qt.ApplicationHidden
    Component.onCompleted: Qt.callLater(function() { if (root && root.visible && root.appForeground) root.refreshView() })
    function refreshView() {
        root.diag = studio.diagnosticsMap()
        root.rec = studio.recorderStatus()
        refreshRecordings()
        if (outputMatrix) outputMatrix.refreshDevices()
    }
    onVisibleChanged: {
        if (visible && appForeground) refreshView()
        else if (outputMatrix) outputMatrix.suspend()
    }
    onAppForegroundChanged: {
        if (appForeground && visible) refreshView()
        else if (outputMatrix) outputMatrix.suspend()
    }

    FileDialog {
        id: source
        property bool normalize: false
        nameFilters: ["PHANTOM / DjFila recordings (*.wav *.WAV)"]
        onAccepted: {
            studio.setPlatformPickerActive(false)
            root.exporting = true
            result.text = "Writing a separate copy…"
            studio.exportRecording(selectedFile,normalize)
        }
        onRejected: studio.setPlatformPickerActive(false)
    }
    FileDialog {
        id: destination
        title: "Save recording copy"
        fileMode: FileDialog.SaveFile
        nameFilters: ["WAV audio (*.wav)"]
        defaultSuffix: "wav"
        onAccepted: {
            studio.setPlatformPickerActive(false)
            result.text = "Saving recording copy…"
            studio.savePreparedRecording(root.pendingPrivateExport, selectedFile)
            root.pendingPrivateExport = ""
        }
        onRejected: {
            studio.setPlatformPickerActive(false)
            root.pendingPrivateExport = ""
            root.exporting = false
            result.text = "Cancelled. Private recording retained."
            root.refreshRecordings()
        }
    }
    Connections {
        target: studio
        function onExportResult(message) {
            root.exporting=false
            result.text=message
            if (root.visible && root.appForeground) root.refreshRecordings()
        }
        function onRecordingExportReady(path) {
            // A long export can finish after leaving Diagnostics/the app.
            // Keep the durable private result and select it on re-entry; never
            // surprise the user with an Android picker from the background.
            if (!root.visible || !root.appForeground) {
                root.deferredPrivateExport=path
                root.exporting=false
                result.text="Private recording retained. Select Save WAV copy to export."
                return
            }
            root.refreshRecordings()
            root.pendingPrivateExport=path
            root.exporting=true
            studio.setPlatformPickerActive(true)
            destination.open()
        }
    }

    Timer {
        interval: 250; running: root.visible && root.appForeground; repeat: true
        onTriggered: {
            root.diag = studio.diagnosticsMap()
            var wasRecording = root.rec.active
            root.rec = studio.recorderStatus()
            if (wasRecording && !root.rec.active) root.refreshRecordings()
        }
    }

    ColumnLayout {
        width: root.availableWidth - 24
        x: 12; y: 12; spacing: 12

        Label { text: "AUDIO ENGINE DIAGNOSTICS & MULTITRACK RECORDING"; color: root.tok("accent", "#9B6DFF"); font.bold: true; font.pixelSize: 18; Layout.fillWidth: true; wrapMode: Text.Wrap }
        OutputMatrix { id: outputMatrix; Layout.fillWidth: true; theme: root.theme; active: root.visible && root.appForeground }
        Rectangle {
            Layout.fillWidth: true
            color: root.tok("surface", "#12141E"); radius: 10; border.color: root.tok("border", "#272C40")
            implicitHeight: diagTxt.implicitHeight + 20
            Label {
                id: diagTxt
                anchors.fill: parent; anchors.margins: 10
                color: root.tok("textPrimary", "#F1F3F7"); font.family: "monospace"; wrapMode: Text.Wrap
                text: "Sample Rate: " + root.diag.sampleRate + " Hz  |  Buffer: " + root.diag.bufferSize + " frames" +
                      "\nDevice output: " + (root.diag.outputSampleRate || 0) + " Hz  |  " + (root.diag.outputBufferFrames || 0) + " frames (" + Number(root.diag.outputBufferMs || 0).toFixed(1) + " ms)" +
                      "\nRefill delays: " + (root.diag.lateRefills || 0) + "  |  Max gap: " + (Number(root.diag.maxRefillGapMicros || 0)/1000).toFixed(1) + " ms" +
                      "  |  Sink underruns: " + (root.diag.sinkUnderruns || 0) +
                      "\nBlock Budget: " + Number(root.diag.estimatedLatencyMs).toFixed(2) + " ms  |  Last Process: " + Number(root.diag.lastProcessMs).toFixed(3) + " ms" +
                      "\nDSP CPU Load: " + Number(root.diag.dspLoadPercent).toFixed(2) + "%  |  Peak Block: " + Number(root.diag.peakProcessMs).toFixed(3) + " ms" +
                      "\nLate callbacks: " + root.diag.callbackMisses + "  |  Skipped for edits: " + root.diag.editConflicts +
                      "  |  Rejected controls: " + (root.diag.controlQueueRejected || 0) +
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
            color: root.tok("textMuted", "#8793A8")
            Layout.fillWidth: true; wrapMode: Text.Wrap
            text: "Recorder: " + (root.rec.active ? "RECORDING" : "IDLE") +
                  " · Frames: " + root.rec.framesWritten +
                  (root.rec.lastError ? " · " + root.rec.lastError : "") +
                  " · Queued: " + root.rec.queuedFrames + " · Dropped: " + root.rec.droppedFrames +
                  " · Bytes: " + root.rec.bytesWritten + (root.rec.folder ? "\n" + root.rec.folder : "")
        }
        ComboBox {
            id: recordingPicker
            visible: root.android
            enabled: !root.rec.active && !root.exporting
            Layout.fillWidth: true
            model: root.recordingChoices
            textRole: "label"
            valueRole: "path"
        }
        GridLayout {
            columns: root.width < 520 ? 1 : 2
            enabled: !root.rec.active && !root.exporting
            Button { text: "Recover interrupted WAV"; onClicked: root.processRecording(false) }
            Button { text: "Normalize copy to −1 dBFS"; onClicked: root.processRecording(true) }
            Button {
                visible: root.android
                enabled: !!recordingPicker.currentValue
                text: "Save WAV copy"
                onClicked: studio.preparePrivateRecordingExport(recordingPicker.currentValue)
            }
        }
        Label { id: result; Layout.fillWidth: true; wrapMode: Text.Wrap; color: root.tok("textSecondary", "#B5BDD0") }
    }
}
