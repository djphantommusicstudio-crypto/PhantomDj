import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
Drawer {
    id: drawer
    property var theme: null
    function tok(name, fallback) { return (drawer.theme && drawer.theme[name] !== undefined) ? drawer.theme[name] : fallback }
    property var rows: []
    property var rules: []
    property var plays: []
    onOpened: { rows=studio.libraryEntries(); rules=studio.smartPlaylists(); mixButton.text=studio.automix() ? "Take over mix" : "Automix this list on A / B" }
    onClosed: {
        if (history.visible) history.close()
        if (saveRule.visible) saveRule.close()
        if (edit.visible) edit.close()
    }
    Dialog {
        id: saveRule
        title: "Save current filters"
        anchors.centerIn: Overlay.overlay
        modal: true
        standardButtons: Dialog.Save | Dialog.Cancel
        TextField { id: ruleName; placeholderText: "New smart playlist name"; maximumLength: 100 }
        onAccepted: {
            let ok=studio.saveSmartPlaylist(ruleName.text,{query:query.text,bpm:Number(bpm.text),energy:Number(energy.text),favorite:stars.checked,sort:sort.currentIndex})
            if (ok) { drawer.rules=studio.smartPlaylists(); ruleName.clear(); ruleNotice.text="" }
            else ruleNotice.text="Choose a new playlist name and valid filters."
        }
    }
    Drawer {
        id: history
        width: drawer.width
        height: drawer.height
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
                    onClicked: if (modelData && modelData.path && deck.currentIndex >= 0 && deck.currentIndex < deck.count && studio.openTrack(deck.currentIndex,modelData.path)) { history.close(); drawer.close() }
                }
            }
        }
    }
    Connections {
        target: studio
        function onCatalogChanged() { if (drawer.opened) drawer.rows = studio.libraryEntries() }
    }
    Dialog {
        id: edit
        property string path
        anchors.centerIn: Overlay.overlay
        modal: true
        title: "Track details"
        standardButtons: Dialog.Save | Dialog.Cancel
        ColumnLayout {
            TextField { id: playlist; placeholderText: "Playlist name" }
            Label { text: "Rating (0 clears)" }
            SpinBox { id: rating; from: 0; to: 5 }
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
            TextField { id: bpm; placeholderText: "Min BPM"; Layout.fillWidth: true; validator: IntValidator { bottom: 0; top: 400 } }
            ComboBox { id: deck; model: ["Deck A","Deck B","Deck C","Deck D"] }
        }
        RowLayout {
            ComboBox { id: sort; model: ["All tracks","Recently played","Rated 4+"]; Layout.fillWidth: true }
            TextField { id: energy; placeholderText: "Min energy"; Layout.fillWidth: true; validator: DoubleValidator { bottom: 0; top: 1 } }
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
                    query.text=r.query || ""; bpm.text=r.bpm ? String(r.bpm) : ""; energy.text=r.energy ? String(r.energy) : ""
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
            Layout.fillHeight: true
            Layout.fillWidth: true
            clip: true
            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
            model: {
                const tokens = query.text.trim().toLowerCase().split(/\s+/).filter(Boolean)
                const minBpm = bpm.text.trim().length > 0 ? Number(bpm.text) : NaN
                const minEnergy = energy.text.trim().length > 0 ? Number(energy.text) : NaN
                return (drawer.rows || []).filter(t => t && (!stars.checked || t.favorite) &&
                    (!Number.isFinite(minBpm) || Number(t.bpm || 0) >= minBpm) &&
                    (!Number.isFinite(minEnergy) || Number(t.energy || 0) >= minEnergy) &&
                    (sort.currentIndex <= 0 || (sort.currentIndex === 1 ? !!t.lastPlayed : Number(t.rating || 0) >= 4)) &&
                    (!tokens.length || tokens.every(tok => [t.name,t.artist,t.album,t.genre,t.key,t.playlist,t.bpm,t.bpm ? Math.round(t.bpm) : ""].join(" ").toLowerCase().includes(tok))))
                    .sort((a,b) => sort.currentIndex === 1 ? ((Number(b.lastPlayed) || 0) - (Number(a.lastPlayed) || 0)) : 0)
            }
            delegate: RowLayout {
                required property var modelData
                width: ListView.view ? ListView.view.width : 0
                height: Qt.platform.os === "android" ? 58 : 54
                Button {
                    text: modelData && modelData.favorite ? "★" : "☆"
                    onClicked: if (modelData && modelData.path) { studio.toggleFavorite(modelData.path); drawer.rows = studio.libraryEntries() }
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
                        text: modelData ? [modelData.playlist,modelData.artist,modelData.key,modelData.bpm > 0 ? Math.round(modelData.bpm)+" BPM" : "— BPM",modelData.status].filter(Boolean).join(" · ") : ""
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
                        } else if (deck.currentIndex >= 0 && deck.currentIndex < deck.count && studio.openTrack(deck.currentIndex,modelData.path)) drawer.close()
                    }
                }
            }
        }
    }
}
