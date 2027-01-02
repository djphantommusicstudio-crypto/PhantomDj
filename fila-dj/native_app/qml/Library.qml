import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
Drawer {
    id: drawer
    property var theme: null
    function tok(name, fallback) { return (drawer.theme && drawer.theme[name] !== undefined) ? drawer.theme[name] : fallback }
    property var rows: []
    property var haystacks: []
    property string appliedQuery: ""
    property string appliedMinBpm: ""
    property string appliedMinEnergy: ""
    property var rules: []
    property var plays: []
    function closeTopOverlay() {
        if (confirmReplace.visible) { confirmReplace.reject(); return true }
        if (saveRule.visible) { saveRule.close(); return true }
        if (edit.visible) { edit.close(); return true }
        if (history.visible) { history.close(); return true }
        return false
    }
    function refreshRows() {
        const listRows = studio.libraryEntries() || []
        const hays = new Array(listRows.length)
        for (let i = 0; i < listRows.length; ++i) {
            const t = listRows[i]
            hays[i] = t ? [t.name, t.artist, t.album, t.genre, t.key, t.playlist, t.bpm, t.bpm ? Math.round(t.bpm) : ""].join(" ").toLowerCase() : ""
        }
        haystacks = hays
        rows = listRows
    }
    function requestLoadTrack(deckIdx, path, trackLabel, closeHistory) {
        if (!path || deckIdx < 0 || deckIdx >= deck.count) return false
        const st = (typeof studio.deckTransportState === "function")
            ? studio.deckTransportState(deckIdx)
            : studio.state(deckIdx)
        if (st && st.playing) {
            confirmReplace.targetDeck = deckIdx
            confirmReplace.targetPath = path
            confirmReplace.targetLabel = trackLabel || String(path)
            confirmReplace.closeHistoryOnAccept = !!closeHistory
            confirmReplace.open()
            return false
        }
        if (studio.openTrack(deckIdx, path)) {
            if (closeHistory && history.visible) history.close()
            drawer.close()
            return true
        }
        return false
    }
    Timer {
        id: catalogThrottle
        interval: 250
        repeat: false
        onTriggered: if (drawer.opened) drawer.refreshRows()
    }
    Timer {
        id: queryDebounce
        interval: 120
        repeat: false
        onTriggered: {
            drawer.appliedQuery = query.text
            drawer.appliedMinBpm = bpm.text
            drawer.appliedMinEnergy = energy.text
        }
    }
    onOpened: {
        appliedQuery = query.text
        appliedMinBpm = bpm.text
        appliedMinEnergy = energy.text
        refreshRows()
        rules=studio.smartPlaylists()
        mixButton.text=studio.automix() ? "Take over mix" : "Automix this list on A / B"
    }
    onClosed: {
        catalogThrottle.stop()
        queryDebounce.stop()
        if (confirmReplace.visible) confirmReplace.reject()
        if (history.visible) history.close()
        if (saveRule.visible) saveRule.close()
        if (edit.visible) edit.close()
    }
    Dialog {
        id: confirmReplace
        objectName: "phantomLibraryConfirmReplaceDialog"
        property int targetDeck: 0
        property string targetPath: ""
        property string targetLabel: ""
        property bool closeHistoryOnAccept: false
        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(380, Math.max(240, drawer.width - 24))
        modal: true
        title: "Deck " + ("ABCD"[targetDeck] || "A") + " is playing"
        background: Rectangle { radius: 10; color: drawer.tok("surface", "#12141E"); border.color: drawer.tok("warning", "#F59E0B") }
        contentItem: ColumnLayout {
            spacing: 10
            Label {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                color: drawer.tok("textPrimary", "#F1F3F7")
                text: "Replace the currently playing track on Deck " + ("ABCD"[confirmReplace.targetDeck] || "A")
                    + (confirmReplace.targetLabel ? (" with \"" + confirmReplace.targetLabel + "\"?") : "?")
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                Button { Layout.fillWidth: true; text: "Cancel"; onClicked: confirmReplace.reject() }
                Button { Layout.fillWidth: true; text: "Replace deck"; highlighted: true; onClicked: confirmReplace.accept() }
            }
        }
        onAccepted: {
            if (studio.openTrack(targetDeck, targetPath)) {
                if (closeHistoryOnAccept && history.visible) history.close()
                drawer.close()
            }
        }
    }
    Dialog {
        id: saveRule
        objectName: "phantomLibrarySaveRuleDialog"
        title: "Save current filters"
        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(360, Math.max(240, drawer.width - 24))
        modal: true
        standardButtons: Dialog.Save | Dialog.Cancel
        background: Rectangle { radius: 10; color: drawer.tok("surface", "#12141E"); border.color: drawer.tok("borderStrong", "#3D4561") }
        contentItem: ColumnLayout {
            TextField { id: ruleName; Layout.fillWidth: true; placeholderText: "New smart playlist name"; maximumLength: 100 }
        }
        onAccepted: {
            let ok=studio.saveSmartPlaylist(ruleName.text,{query:query.text,bpm:Number(bpm.text),energy:Number(energy.text),favorite:stars.checked,sort:sort.currentIndex})
            if (ok) { drawer.rules=studio.smartPlaylists(); ruleName.clear(); ruleNotice.text="" }
            else ruleNotice.text="Choose a new playlist name and valid filters."
        }
    }
    Drawer {
        id: history
        objectName: "phantomLibraryHistoryDrawer"
        parent: Overlay.overlay
        y: drawer.y
        width: drawer.width
        height: drawer.height
        leftPadding: drawer.leftPadding
        rightPadding: drawer.rightPadding
        onOpened: drawer.plays=studio.performanceHistory()
        background: Rectangle { color: drawer.tok("surface", "#12141E") }
        ColumnLayout {
            anchors.fill: parent
            RowLayout {
                Label { text: "Performance history"; color: drawer.tok("textPrimary", "#F1F3F7"); Layout.fillWidth: true }
                Button { text: "Close"; onClicked: history.close() }
            }
            ListView {
                Layout.fillWidth: true; Layout.fillHeight: true; clip: true; model: drawer.plays
                delegate: ItemDelegate {
                    required property var modelData
                    width: ListView.view ? ListView.view.width : 0
                    text: modelData ? (new Date(modelData.time || 0).toLocaleString()+"  ·  "+(modelData.name || "")) : ""
                    onClicked: if (modelData && modelData.path) drawer.requestLoadTrack(deck.currentIndex, modelData.path, modelData.name || modelData.path, true)
                }
            }
        }
    }
    Connections {
        target: studio
        function onCatalogChanged() {
            if (!drawer.opened) return
            if (studio.libraryScanning) {
                if (!catalogThrottle.running) catalogThrottle.start()
            } else {
                catalogThrottle.stop()
                drawer.refreshRows()
            }
        }
        function onLibraryScanChanged() {
            if (drawer.opened && !studio.libraryScanning) {
                catalogThrottle.stop()
                drawer.refreshRows()
            }
        }
    }
    Dialog {
        id: edit
        objectName: "phantomLibraryEditDialog"
        property string path
        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(360, Math.max(240, drawer.width - 24))
        modal: true
        title: "Track details"
        standardButtons: Dialog.Save | Dialog.Cancel
        background: Rectangle { radius: 10; color: drawer.tok("surface", "#12141E"); border.color: drawer.tok("borderStrong", "#3D4561") }
        contentItem: ColumnLayout {
            spacing: 8
            TextField { id: playlist; Layout.fillWidth: true; placeholderText: "Playlist name" }
            Label { text: "Rating (0 clears)"; color: drawer.tok("textSecondary", "#B5BDD0") }
            SpinBox { id: rating; Layout.fillWidth: true; from: 0; to: 5 }
        }
        onAccepted: {
            studio.updateTrack(path,"rating",rating.value)
            studio.updateTrack(path,"playlist",playlist.text)
        }
    }
    FileDialog {
        id: replacement
        property string oldPath
        title: "Locate the same track to restore its cues and grid"
        onAccepted: {
            studio.relinkTrack(oldPath,selectedFile)
            studio.setPlatformPickerActive(false)
        }
        onRejected: studio.setPlatformPickerActive(false)
    }
    FolderDialog {
        id: folder
        currentFolder: studio.musicFolder()
        onAccepted: { studio.scanFolder(selectedFolder); studio.setPlatformPickerActive(false) }
        onRejected: studio.setPlatformPickerActive(false)
    }
    background: Rectangle { color: drawer.tok("surface", "#12141E") }
    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 12
        RowLayout {
            Label { text: "Local library"; color: drawer.tok("accent", "#9B6DFF"); font.bold: true; Layout.fillWidth: true }
            Button {
                text: studio.libraryScanning ? "Cancel scan" : (Qt.platform.os === "android" ? "Find music" : "Scan folder")
                enabled: studio.libraryScanning || !studio.concertMode
                onClicked: {
                    if (studio.libraryScanning) studio.cancelLibraryScan()
                    else if (Qt.platform.os === "android") studio.discoverMusic()
                    else { studio.setPlatformPickerActive(true); folder.open() }
                }
            }
            Button {
                text: "Rescan"
                visible: Qt.platform.os !== "android" && studio.libraryHasRoots && !studio.libraryScanning
                enabled: !studio.concertMode
                onClicked: studio.rescanMusic()
            }
            Button { text: "Close"; onClicked: drawer.close() }
        }
        Label {
            Layout.fillWidth: true
            visible: studio.libraryScanStatus.length > 0
            text: studio.libraryScanStatus
            wrapMode: Text.Wrap
            color: drawer.tok("textSecondary", "#B5BDD0")
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: 4
            TextField {
                id: query
                Layout.fillWidth: true
                placeholderText: "Title, artist, album, genre, BPM or key"
                Accessible.name: "Search library"
                onTextChanged: {
                    if (text.length === 0) { queryDebounce.stop(); drawer.appliedQuery = "" }
                    else queryDebounce.restart()
                }
                Keys.onEscapePressed: if(text.length > 0) text = ""; else drawer.close()
            }
            Button {
                visible: query.text.length > 0
                text: "✕"
                Layout.preferredWidth: 34
                Accessible.name: "Clear search"
                onClicked: query.text = ""
            }
        }
        RowLayout {
            CheckBox { id: stars; text: "★"; palette.windowText: drawer.tok("accentSecondary", "#DFC08E") }
            TextField {
                id: bpm
                objectName: "phantomLibraryBpmFilter"
                placeholderText: "Min BPM"
                Layout.fillWidth: true
                validator: IntValidator { bottom: 0; top: 400 }
                onTextChanged: {
                    if (text.length === 0) { drawer.appliedMinBpm = "" }
                    else queryDebounce.restart()
                }
            }
            ComboBox { id: deck; model: ["Deck A","Deck B","Deck C","Deck D"] }
        }
        RowLayout {
            ComboBox { id: sort; model: ["All tracks","Recently played","Rated 4+"]; Layout.fillWidth: true }
            TextField {
                id: energy
                objectName: "phantomLibraryEnergyFilter"
                placeholderText: "Min energy"
                Layout.fillWidth: true
                validator: DoubleValidator { bottom: 0; top: 1 }
                onTextChanged: {
                    if (text.length === 0) { drawer.appliedMinEnergy = "" }
                    else queryDebounce.restart()
                }
            }
        }
        RowLayout {
            ComboBox {
                Layout.fillWidth: true
                model: drawer.rules
                textRole: "name"
                displayText: currentIndex < 0 ? "Smart playlists" : currentText
                currentIndex: -1
                onActivated: {
                    if (currentIndex < 0 || currentIndex >= drawer.rules.length || !drawer.rules[currentIndex].filters) return
                    let r=drawer.rules[currentIndex].filters
                    query.text=r.query || ""
                    bpm.text=r.bpm ? String(r.bpm) : ""
                    energy.text=r.energy ? String(r.energy) : ""
                    queryDebounce.stop()
                    drawer.appliedQuery=query.text
                    drawer.appliedMinBpm=bpm.text
                    drawer.appliedMinEnergy=energy.text
                    sort.currentIndex=r.sort || 0; stars.checked=!!r.favorite
                }
            }
            Button { text: "Save filters"; onClicked: saveRule.open() }
            Button { text: "History"; onClicked: history.open() }
        }
        Label { id: ruleNotice; visible: !!text; wrapMode: Text.Wrap; Layout.fillWidth: true; color: drawer.tok("warning", "#F59E0B") }
        Button {
            Layout.fillWidth: true
            id: mixButton
            text: studio.automix() ? "Take over mix" : "Automix this list on A / B"
            onClicked: {
                if (studio.automix()) studio.setAutomix(false)
                else if (studio.startPlaylistMix(tracks.model)) drawer.close()
            }
            Connections {
                target: studio
                function onChanged() { if (drawer.opened) mixButton.text=studio.automix() ? "Take over mix" : "Automix this list on A / B" }
            }
        }
        ListView {
            id: tracks
            objectName: "phantomLibraryTracksList"
            Layout.fillHeight: true
            Layout.fillWidth: true
            clip: true
            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
            model: {
                const tokens = drawer.appliedQuery.trim().toLowerCase().split(/\s+/).filter(Boolean)
                const minBpm = drawer.appliedMinBpm.trim().length > 0 ? Number(drawer.appliedMinBpm) : NaN
                const minEnergy = drawer.appliedMinEnergy.trim().length > 0 ? Number(drawer.appliedMinEnergy) : NaN
                const rows = drawer.rows || []
                const hays = drawer.haystacks || []
                const out = []
                for (let i = 0; i < rows.length; ++i) {
                    const t = rows[i]
                    if (!t) continue
                    if (stars.checked && !t.favorite) continue
                    if (Number.isFinite(minBpm) && Number(t.bpm || 0) < minBpm) continue
                    if (Number.isFinite(minEnergy) && Number(t.energy || 0) < minEnergy) continue
                    if (sort.currentIndex > 0 && (sort.currentIndex === 1 ? !t.lastPlayed : Number(t.rating || 0) < 4)) continue
                    if (tokens.length) {
                        const hay = hays[i] !== undefined ? hays[i] : ""
                        let ok = true
                        for (let k = 0; k < tokens.length; ++k) {
                            if (hay.indexOf(tokens[k]) < 0) { ok = false; break }
                        }
                        if (!ok) continue
                    }
                    out.push(t)
                }
                if (sort.currentIndex === 1)
                    out.sort((a,b) => (Number(b.lastPlayed) || 0) - (Number(a.lastPlayed) || 0))
                return out
            }
            delegate: RowLayout {
                required property var modelData
                width: ListView.view ? ListView.view.width : 0
                height: Qt.platform.os === "android" ? 58 : 54
                Button {
                    text: modelData && modelData.favorite ? "★" : "☆"
                    onClicked: if (modelData && modelData.path) { studio.toggleFavorite(modelData.path); drawer.refreshRows() }
                }
                Image {
                    source: (modelData && modelData.cover) || ""
                    visible: status === Image.Ready && drawer.width > 420
                    Layout.preferredWidth: 44; Layout.preferredHeight: 44
                    sourceSize.width: 96; sourceSize.height: 96
                    fillMode: Image.PreserveAspectCrop; asynchronous: true
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    Label { Layout.fillWidth: true; elide: Text.ElideRight; color: drawer.tok("textPrimary", "#F1F3F7"); text: (modelData && modelData.name) || "" }
                    Label {
                        Layout.fillWidth: true; elide: Text.ElideRight; color: drawer.tok("textMuted", "#8793A8")
                        text: modelData ? [modelData.playlist,modelData.artist,modelData.key,modelData.bpm > 0 ? Math.round(modelData.bpm)+" BPM" : modelData.bpm !== undefined ? "BPM unknown" : "BPM not analyzed",modelData.status].filter(Boolean).join(" · ") : ""
                    }
                }
                ToolButton {
                    text: "⋯"; palette.buttonText: drawer.tok("accent", "#9B6DFF")
                    onClicked: if (modelData && modelData.path) {
                        edit.path = modelData.path
                        playlist.text = modelData.playlist || ""
                        rating.value = modelData.rating || 0
                        edit.open()
                    }
                }
                Button {
                    text: modelData && modelData.exists ? "Load" :
                          (modelData && modelData.sourceKind === "mediastore" ? "Refresh" : "Locate")
                    onClicked: if (modelData && modelData.path) {
                        if (!modelData.exists && modelData.sourceKind === "mediastore") studio.discoverMusic()
                        else if (!modelData.exists) {
                            replacement.oldPath=modelData.path
                            studio.setPlatformPickerActive(true)
                            replacement.open()
                        } else drawer.requestLoadTrack(deck.currentIndex, modelData.path, modelData.name || modelData.path, false)
                    }
                }
            }
        }
    }
}
