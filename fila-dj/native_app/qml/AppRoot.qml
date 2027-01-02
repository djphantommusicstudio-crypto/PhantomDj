import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import "components"
import "themes"

ApplicationWindow {
    id: appWindow
    visible: true
    width: 1200
    height: 780
    title: "PHANTOM " + studio.version() + " — Command the Sound"
    color: phantomTheme.bg

    PhantomTheme {
        id: phantomTheme
        themeId: normalizeThemeId(studio.screenValue("theme", "spectre"))
    }
    readonly property alias theme: phantomTheme
    readonly property string activeThemeId: phantomTheme.activeId
    function setTheme(id) {
        const next = phantomTheme.normalizeThemeId(id)
        if (phantomTheme.themeId === next) return
        phantomTheme.themeId = next
        studio.setScreenValue("theme", next)
    }

    // Set all roles used by Basic controls, including popups whose text uses
    // windowText rather than text/buttonText. No platform light-palette fallback.
    palette.window: phantomTheme.bg
    palette.windowText: phantomTheme.textPrimary
    palette.base: phantomTheme.surface
    palette.alternateBase: phantomTheme.surfaceRaised
    palette.button: phantomTheme.controlBg
    palette.buttonText: phantomTheme.textPrimary
    palette.text: phantomTheme.textPrimary
    palette.brightText: "#FFFFFF"
    palette.placeholderText: phantomTheme.textMuted
    palette.highlight: phantomTheme.accent
    palette.highlightedText: phantomTheme.bg
    palette.toolTipBase: phantomTheme.surfaceRaised
    palette.toolTipText: phantomTheme.textPrimary
    palette.light: phantomTheme.textSecondary
    palette.midlight: phantomTheme.textMuted
    palette.mid: phantomTheme.border
    palette.dark: phantomTheme.textSecondary
    palette.shadow: phantomTheme.shadow
    palette.link: phantomTheme.accent
    palette.linkVisited: phantomTheme.accentSecondary
    palette.disabled.windowText: phantomTheme.textMuted
    palette.disabled.buttonText: phantomTheme.textMuted
    palette.disabled.text: phantomTheme.textMuted

    // Mode: 0 = DJ Mode, 1 = Concert, 2 = Stage, 3 = Soundcheck, 4 = Smart, 5 = Diagnostics, 6 = Four decks, 7 = Phantom Link
    property int activeWorkspace: 0
    property var linkInfo: studio.linkState()
    property bool splashVisible: true
    property var recoveryState: studio.recoveryInfo()
    Connections {
        target: studio
        function onRecoveryChanged() { appWindow.recoveryState = studio.recoveryInfo() }
    }
    objectName: "phantomAppRoot"
    readonly property bool phone: Qt.platform.os === "android"
    readonly property bool appForeground: Qt.application.state !== Qt.ApplicationSuspended && Qt.application.state !== Qt.ApplicationHidden
    property var platformInsets: ({top:0, bottom:0, left:0, right:0})
    readonly property int mobileTopInset: Math.max(0, Number(platformInsets.top || 0))
    readonly property int mobileBottomInset: Math.max(0, Number(platformInsets.bottom || 0))
    readonly property int mobileLeftInset: Math.max(0, Number(platformInsets.left || 0))
    readonly property int mobileRightInset: Math.max(0, Number(platformInsets.right || 0))
    readonly property real safeWidth: Math.max(1, width - mobileLeftInset - mobileRightInset)
    readonly property real safeHeight: Math.max(1, height - mobileTopInset - mobileBottomInset)
    readonly property bool remoteController: appWindow.linkInfo.role === "client"
    readonly property bool compactWindowsDj: Qt.platform.os === "windows"
    property bool desktopLibraryOpen: compactWindowsDj
    // Same predicate for the entry point and the actual dock. Reserve space
    // for the split handle and the live deck controls on short desktops.
    readonly property bool canDockLibrary: !phone && !remoteController && ((safeWidth >= 760 && safeHeight >= 500) || (compactWindowsDj && safeWidth >= 860 && safeHeight >= 470))
    function toggleMusicLibrary() {
        if(remoteController) return
        selectWorkspace(0)
        if(canDockLibrary) {
            // The Windows mixer hub takes the full DJ area while open.
            // An explicit library request returns from the hub to the dock.
            if(compactWindowsDj && liveDesk.hubOpen) {
                liveDesk.hubOpen = false
                desktopLibraryOpen = true
            } else desktopLibraryOpen = !desktopLibraryOpen
        } else library.open()
    }

    function refreshInsets() {
        if(phone && appForeground) {
            const next = studio.androidInsets()
            if (next && (next.top !== platformInsets.top || next.bottom !== platformInsets.bottom ||
                         next.left !== platformInsets.left || next.right !== platformInsets.right))
                appWindow.platformInsets = next
        }
    }
    function scheduleInsetsRefresh() {
        refreshInsets()
        if (phone && visible && appForeground && insetsSettleTimer) insetsSettleTimer.restart()
    }
    function requestSafeTrackLoad(deckIdx, path, trackLabel, isUrlImport) {
        if (remoteController || deckIdx < 0 || deckIdx >= 2 || !path) return false
        const st = (typeof studio.deckTransportState === "function")
            ? studio.deckTransportState(deckIdx)
            : studio.state(deckIdx)
        if (st && st.playing) {
            confirmReplaceDeckDialog.targetDeck = deckIdx
            confirmReplaceDeckDialog.targetPath = path
            confirmReplaceDeckDialog.targetLabel = trackLabel || String(path)
            confirmReplaceDeckDialog.targetUrlImport = !!isUrlImport
            confirmReplaceDeckDialog.open()
            return false
        }
        return isUrlImport ? studio.load(deckIdx, path) : studio.openTrack(deckIdx, path)
    }
    function handleBackNavigation() {
        // Recovery is modal and may have pending asynchronous work. Only the
        // explicit recovery buttons can restore, keep or discard the checkpoint.
        if (recoveryDialog && recoveryDialog.visible) return true
        if (confirmReplaceDeckDialog && confirmReplaceDeckDialog.visible) { confirmReplaceDeckDialog.reject(); return true }
        if (settingsDialog.visible) { settingsDialog.close(); return true }
        if (aboutDialog.visible) { aboutDialog.close(); return true }
        if (studioMenu.visible) { studioMenu.close(); return true }
        if (library.visible) {
            if (library.closeTopOverlay && library.closeTopOverlay()) return true
            library.close(); return true
        }
        if (midiPanel.visible) { midiPanel.close(); return true }
        if (activeWorkspace === 0 && liveDesk && liveDesk.closeTopOverlay()) return true
        if (activeWorkspace !== 0) { selectWorkspace(0); return true }
        return false
    }
    function selectWorkspace(index) {
        if(remoteController && index !== 0 && index !== 7) return
        activeWorkspace = index
        studio.concertMode = index === 1 || index === 2
        studio.stageView = index === 2
    }
    Component.onCompleted: {
        scheduleInsetsRefresh()
        if (recoveryState.pending) Qt.callLater(function() { recoveryDialog.open() })
    }
    onWidthChanged: scheduleInsetsRefresh()
    onHeightChanged: scheduleInsetsRefresh()
    onAppForegroundChanged: if (appForeground) scheduleInsetsRefresh()
    onClosing: close => {
        if (phone && handleBackNavigation()) close.accepted = false
    }
    // Java insets are cached asynchronously; event-driven refresh handles resize,
    // while a low-frequency foreground poll catches changes without resize and
    // any native inset result posted after the one-shot settle read.
    Timer { id: insetsSettleTimer; interval: 250; repeat: false; onTriggered: appWindow.refreshInsets() }
    Timer { interval: 1000; running: appWindow.phone && appWindow.visible && appWindow.appForeground; repeat: true; onTriggered: appWindow.refreshInsets() }
    onActiveWorkspaceChanged: {
        if (studioMenu && studioMenu.visible) studioMenu.close()
        if (activeWorkspace !== 0 && liveDesk) liveDesk.closeAllPopups()
        studio.concertMode = activeWorkspace === 1 || activeWorkspace === 2
        studio.stageView = activeWorkspace === 2
    }

    Shortcut { sequence: "F11"; onActivated: appWindow.visibility === Window.FullScreen ? appWindow.showNormal() : appWindow.showFullScreen() }
    Shortcut { sequence: "Ctrl+4"; enabled: !appWindow.remoteController; onActivated: appWindow.selectWorkspace(6) }
    Shortcut { sequence: "Ctrl+K"; onActivated: appWindow.selectWorkspace(7) }
    Shortcut { sequence: "Ctrl+L"; enabled: !appWindow.remoteController; onActivated: appWindow.toggleMusicLibrary() }
    Shortcut { sequence: "Ctrl+M"; enabled: !appWindow.remoteController; onActivated: midiPanel.visible ? midiPanel.close() : midiPanel.open() }

    Timer {
        interval: 750
        running: appWindow.splashVisible
        repeat: false
        onTriggered: appWindow.splashVisible = false
    }

    Dialog {
        id: recoveryDialog
        objectName: "phantomRecoveryDialog"
        title: "Previous session recovery"
        property bool reportCopied: false
        parent: Overlay.overlay
        modal: true
        closePolicy: Popup.NoAutoClose
        width: Math.min(520, Math.max(1, appWindow.safeWidth - 16))
        height: Math.min(480, Math.max(1, appWindow.safeHeight - 16))
        x: appWindow.mobileLeftInset + (appWindow.safeWidth-width)/2
        y: appWindow.mobileTopInset + (appWindow.safeHeight-height)/2
        onOpened: reportCopied = false
        onClosed: reportCopied = false
        background: Rectangle { color: phantomTheme.surface; border.color: phantomTheme.borderStrong; radius: 10 }
        contentItem: ColumnLayout {
            spacing: 8
            Label {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                color: phantomTheme.textPrimary
                text: appWindow.recoveryState.status || "Last local recovery report. Nothing is sent automatically."
            }
            ScrollView {
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                TextArea {
                    readOnly: true
                    wrapMode: TextEdit.Wrap
                    color: phantomTheme.textPrimary
                    text: appWindow.recoveryState.report || "No report available."
                    background: Rectangle { color: phantomTheme.bg; border.color: phantomTheme.border; radius: 6 }
                }
            }
            GridLayout {
                Layout.fillWidth: true
                columns: recoveryDialog.width < 340 ? 1 : 2
                Button {
                    Layout.fillWidth: true
                    text: "Restore paused"
                    enabled: appWindow.recoveryState.canRestore && !appWindow.recoveryState.busy
                    onClicked: studio.restoreRecovery()
                }
                Button {
                    Layout.fillWidth: true
                    text: "Discard checkpoint"
                    enabled: appWindow.recoveryState.pending && !appWindow.recoveryState.busy
                    onClicked: studio.discardRecovery()
                }
                Button {
                    objectName: "phantomRecoveryCopyButton"
                    Layout.fillWidth: true
                    text: recoveryDialog.reportCopied ? "Report copied" : "Copy local report"
                    enabled: !!appWindow.recoveryState.report
                    onClicked: if (studio.copyRecoveryReport()) recoveryDialog.reportCopied = true
                }
                Button {
                    Layout.fillWidth: true
                    text: appWindow.recoveryState.busy ? "Cancel restore" : (appWindow.recoveryState.pending ? "Keep for later" : "Done")
                    onClicked: {
                        if (appWindow.recoveryState.busy) studio.cancelRecoveryRestore()
                        else recoveryDialog.close()
                    }
                }
            }
        }
    }

    Dialog {
        id: settingsDialog
        objectName: "phantomSettingsDialog"
        title: "PHANTOM Settings"
        parent: Overlay.overlay
        modal: true
        width: Math.min(540, Math.max(260, appWindow.safeWidth - 20))
        height: Math.min(560, Math.max(240, appWindow.safeHeight - 24))
        x: appWindow.mobileLeftInset + (appWindow.safeWidth - width) / 2
        y: appWindow.mobileTopInset + (appWindow.safeHeight - height) / 2
        standardButtons: Dialog.Close
        background: Rectangle {
            color: phantomTheme.surface
            radius: 12
            border.color: phantomTheme.borderStrong
        }
        property bool keepAwakeOn: !!studio.screenValue("awake", false)
        onOpened: keepAwakeOn = !!studio.screenValue("awake", false)

        ScrollView {
            id: settingsScroll
            anchors.fill: parent
            clip: true
            contentWidth: availableWidth
            contentHeight: settingsCol.implicitHeight + 12
            ColumnLayout {
                id: settingsCol
                width: Math.max(0, settingsScroll.availableWidth)
                spacing: 10

                Label {
                    text: "APPEARANCE · OFFLINE THEMES"
                    color: phantomTheme.accent
                    font.bold: true
                    font.pixelSize: 12
                    font.letterSpacing: 1.1
                }
                Label {
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    color: phantomTheme.textMuted
                    font.pixelSize: 11
                    text: "Switches immediately without interrupting audio, decks, tempo, MIDI or Phantom Link."
                }

                Repeater {
                    model: phantomTheme.availableThemes
                    Rectangle {
                        id: themeCard
                        required property var modelData
                        readonly property bool active: phantomTheme.activeId === modelData.id
                        objectName: "phantomThemeCard_" + modelData.id
                        Layout.fillWidth: true
                        implicitHeight: Math.max(54, cardRow.implicitHeight + 16)
                        radius: 8
                        color: active ? phantomTheme.surfaceRaised : phantomTheme.controlBg
                        border.width: active ? 2 : 1
                        border.color: active ? phantomTheme.accent : phantomTheme.border

                        RowLayout {
                            id: cardRow
                            anchors.fill: parent
                            anchors.margins: 8
                            spacing: 10

                            // Live swatch chip showing canvas + Deck A + Deck B + accent
                            Rectangle {
                                Layout.preferredWidth: 46
                                Layout.preferredHeight: 34
                                radius: 6
                                color: modelData.previewBg
                                border.color: themeCard.active ? phantomTheme.accent : phantomTheme.borderStrong
                                Row {
                                    anchors.centerIn: parent
                                    spacing: 3
                                    Rectangle { width: 10; height: 18; radius: 3; color: modelData.previewDeckA }
                                    Rectangle { width: 10; height: 18; radius: 3; color: modelData.previewDeckB }
                                    Rectangle { width: 10; height: 18; radius: 3; color: modelData.previewAccent }
                                }
                            }

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 2
                                Label {
                                    text: modelData.name
                                    color: phantomTheme.textPrimary
                                    font.bold: true
                                    font.pixelSize: 13
                                }
                                Label {
                                    Layout.fillWidth: true
                                    text: modelData.subtitle
                                    color: phantomTheme.textMuted
                                    font.pixelSize: 11
                                    elide: Text.ElideRight
                                }
                            }

                            Label {
                                visible: themeCard.active
                                text: "ACTIVE"
                                color: phantomTheme.accent
                                font.bold: true
                                font.pixelSize: 10
                            }
                        }

                        MouseArea {
                            anchors.fill: parent
                            onClicked: appWindow.setTheme(themeCard.modelData.id)
                        }
                    }
                }

                Rectangle { Layout.fillWidth: true; height: 1; color: phantomTheme.border }

                Label {
                    text: "DISPLAY"
                    color: phantomTheme.accent
                    font.bold: true
                    font.pixelSize: 12
                    font.letterSpacing: 1.1
                }
                CheckBox {
                    text: "Keep screen awake during live performance"
                    checked: settingsDialog.keepAwakeOn
                    onToggled: {
                        settingsDialog.keepAwakeOn = checked
                        studio.setKeepAwake(checked)
                    }
                }

                Rectangle { Layout.fillWidth: true; height: 1; color: phantomTheme.border }

                Label {
                    text: "FEATURE STATUS"
                    color: phantomTheme.textSecondary
                    font.bold: true
                    font.pixelSize: 11
                    font.letterSpacing: 1.0
                }
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: vocalsCol.implicitHeight + 14
                    radius: 7
                    color: phantomTheme.controlBg
                    border.color: phantomTheme.border
                    opacity: 0.78
                    ColumnLayout {
                        id: vocalsCol
                        anchors.fill: parent
                        anchors.margins: 7
                        spacing: 2
                        RowLayout {
                            Layout.fillWidth: true
                            Label { text: "Dedicated Vocals / Stems"; color: phantomTheme.textPrimary; font.bold: true; font.pixelSize: 12; Layout.fillWidth: true }
                            Label { text: "UNAVAILABLE"; color: phantomTheme.textMuted; font.bold: true; font.pixelSize: 10 }
                        }
                        Label {
                            Layout.fillWidth: true
                            wrapMode: Text.Wrap
                            color: phantomTheme.textMuted
                            font.pixelSize: 11
                            text: "No validated offline stem-separation model/runtime is installed. EQ is not substituted for stems."
                        }
                    }
                }
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: autoCol.implicitHeight + 14
                    radius: 7
                    color: phantomTheme.controlBg
                    border.color: phantomTheme.border
                    opacity: 0.78
                    ColumnLayout {
                        id: autoCol
                        anchors.fill: parent
                        anchors.margins: 7
                        spacing: 2
                        RowLayout {
                            Layout.fillWidth: true
                            Label { text: "One-Tap Automate"; color: phantomTheme.textPrimary; font.bold: true; font.pixelSize: 12; Layout.fillWidth: true }
                            Label { text: "AVAILABLE"; color: phantomTheme.syncActive; font.bold: true; font.pixelSize: 10 }
                        }
                        Label {
                            Layout.fillWidth: true
                            wrapMode: Text.Wrap
                            color: phantomTheme.textMuted
                            font.pixelSize: 11
                            text: "Load both decks and start one. Automate performs one transition; Take over returns to manual control. Confirmed compatible beat grids can align, otherwise it uses a smooth fade."
                        }
                    }
                }
            }
        }
    }

    Library {
        id: library
        objectName: "phantomLibraryDrawer"
        theme: phantomTheme
        y: appWindow.mobileTopInset
        width: Math.min(appWindow.width, 580 + appWindow.mobileLeftInset)
        height: appWindow.safeHeight
        leftPadding: 6 + appWindow.mobileLeftInset
        rightPadding: 6 + appWindow.mobileRightInset
    }
    MidiPanel {
        id: midiPanel
        objectName: "phantomMidiDrawer"
        theme: phantomTheme
        y: appWindow.mobileTopInset
        height: appWindow.safeHeight
        leftPadding: 6 + appWindow.mobileLeftInset
        rightPadding: 6 + appWindow.mobileRightInset
    }
    component StudioMenuItem: MenuItem {
        id: entry
        implicitHeight: Math.max(40, contentItem.implicitHeight + topPadding + bottomPadding)
        contentItem: Text {
            text: entry.text
            font: entry.font
            color: !entry.enabled ? phantomTheme.textMuted : entry.highlighted ? phantomTheme.accent : phantomTheme.textPrimary
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
        }
        background: Rectangle {
            color: entry.highlighted ? phantomTheme.controlPressed : "transparent"
            radius: 4
        }
    }
    // The original Live layout stays intact; its existing Studio button now
    // opens the actual workspaces and tools instead of selecting Live again.
    Menu {
        id: studioMenu
        objectName: "phantomStudioMenu"
        parent: Overlay.overlay
        width: Math.min(Math.max(implicitWidth, 230), Math.max(1, appWindow.safeWidth - 16))
        height: Math.min(implicitHeight, Math.max(1, appWindow.safeHeight - 16))
        x: appWindow.width - appWindow.mobileRightInset - width - 8
        y: appWindow.height - appWindow.mobileBottomInset - height - 8
        background: Rectangle { color: phantomTheme.surface; border.color: phantomTheme.borderStrong; radius: 6 }
        StudioMenuItem {
            objectName: "phantomStudioLibraryEntry"
            text: "Music library"
            enabled: !appWindow.remoteController
            onTriggered: appWindow.toggleMusicLibrary()
        }
        StudioMenuItem {
            objectName: "phantomStudioSettingsEntry"
            text: "Settings & Themes"
            onTriggered: settingsDialog.open()
        }
        StudioMenuItem { text: "Prepare"; enabled: !appWindow.remoteController; onTriggered: appWindow.selectWorkspace(8) }
        StudioMenuItem { text: "Concert"; enabled: !appWindow.remoteController; onTriggered: appWindow.selectWorkspace(1) }
        StudioMenuItem { text: "Stage"; enabled: !appWindow.remoteController; onTriggered: appWindow.selectWorkspace(2) }
        StudioMenuItem { text: "Soundcheck"; enabled: !appWindow.remoteController; onTriggered: appWindow.selectWorkspace(3) }
        StudioMenuItem { text: "Smart"; enabled: !appWindow.remoteController; onTriggered: appWindow.selectWorkspace(4) }
        StudioMenuItem { text: "Audio settings / Diagnostics"; enabled: !appWindow.remoteController; onTriggered: appWindow.selectWorkspace(5) }
        StudioMenuItem { text: "Four decks"; enabled: !appWindow.remoteController; onTriggered: appWindow.selectWorkspace(6) }
        StudioMenuItem { text: "MIDI"; enabled: !appWindow.remoteController; onTriggered: midiPanel.open() }
        MenuSeparator {}
        StudioMenuItem { text: studio.emergencyMicMute ? "MIC MUTED" : "MIC MUTE"; enabled: !appWindow.remoteController; onTriggered: studio.emergencyMicMute = !studio.emergencyMicMute }
        StudioMenuItem { text: studio.safeMode ? "SAFE: ON" : "SAFE MODE"; enabled: !appWindow.remoteController; onTriggered: studio.safeMode = !studio.safeMode }
        StudioMenuItem { text: "Session recovery"; enabled: appWindow.recoveryState.pending || !!appWindow.recoveryState.report; onTriggered: recoveryDialog.open() }
        StudioMenuItem { text: "About"; onTriggered: aboutDialog.open() }
    }

    Dialog {
        id: confirmReplaceDeckDialog
        objectName: "phantomPrepareConfirmReplaceDialog"
        property int targetDeck: 0
        property var targetPath: ""
        property string targetLabel: ""
        property bool targetUrlImport: false
        parent: Overlay.overlay
        modal: true
        width: Math.min(400, Math.max(240, appWindow.safeWidth - 28))
        x: appWindow.mobileLeftInset + (appWindow.safeWidth - width) / 2
        y: appWindow.mobileTopInset + (appWindow.safeHeight - height) / 2
        title: "Deck " + ("ABCD"[targetDeck] || "A") + " is playing"
        background: Rectangle { radius: 10; color: phantomTheme.surface; border.color: phantomTheme.warning }
        contentItem: ColumnLayout {
            spacing: 10
            Label {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                color: phantomTheme.textPrimary
                text: "Replace the currently playing track on Deck " + ("ABCD"[confirmReplaceDeckDialog.targetDeck] || "A")
                    + (confirmReplaceDeckDialog.targetLabel ? (" with \"" + confirmReplaceDeckDialog.targetLabel + "\"?") : "?")
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                Button { Layout.fillWidth: true; text: "Cancel"; onClicked: confirmReplaceDeckDialog.reject() }
                Button { Layout.fillWidth: true; text: "Replace deck"; highlighted: true; onClicked: confirmReplaceDeckDialog.accept() }
            }
        }
        onAccepted: {
            if (appWindow.remoteController || targetDeck < 0 || targetDeck >= 2 || !targetPath) return
            if (targetUrlImport) studio.load(targetDeck, targetPath)
            else studio.openTrack(targetDeck, targetPath)
        }
    }

    // Same local catalog and native playback entry point as the original drawer.
    // Reusable for the optional desktop dock and the full-window Prepare view.
    component PrepareLibrary: Rectangle {
        id: panel
        property bool docked: false
        readonly property bool compactDesktop: docked && appWindow.compactWindowsDj && width >= 860
        readonly property int desktopSidebarWidth: compactDesktop ? Math.min(144,Math.round(width*.12)) : 0
        property var rows: []
        property var haystacks: []
        property string appliedFilter: ""
        property int refreshCount: 0
        signal closeRequested()
        color: phantomTheme.surface
        border.color: phantomTheme.border
        radius: 6
        Timer {
            id: catalogThrottle
            interval: 250
            repeat: false
            onTriggered: if (panel.visible) panel.refresh()
        }
        Timer {
            id: filterDebounce
            interval: 120
            repeat: false
            onTriggered: panel.appliedFilter = filter.text
        }
        function refresh() {
            refreshCount++
            const listRows = studio.libraryEntries() || []
            const hays = new Array(listRows.length)
            for (let i = 0; i < listRows.length; ++i) {
                const t = listRows[i]
                hays[i] = t ? [t.name, t.artist, t.album, t.genre, t.key, t.playlist, t.path, t.bpm, t.bpm ? Math.round(t.bpm) : ""].join(" ").toLowerCase() : ""
            }
            haystacks = hays
            rows = listRows
        }
        Component.onCompleted: {
            appliedFilter = filter.text
            if (visible) refresh()
        }
        onVisibleChanged: {
            if (visible) { appliedFilter = filter.text; refresh() }
            else { catalogThrottle.stop(); filterDebounce.stop() }
        }
        Connections {
            target: studio
            function onCatalogChanged() {
                if (!panel.visible) return
                if (studio.libraryScanning) {
                    if (!catalogThrottle.running) catalogThrottle.start()
                } else {
                    catalogThrottle.stop()
                    panel.refresh()
                }
            }
            function onLibraryScanChanged() {
                if (panel.visible && !studio.libraryScanning) {
                    catalogThrottle.stop()
                    panel.refresh()
                }
            }
        }
        FileDialog {
            id: importFile
            nameFilters: ["Audio files (*.wav *.WAV *.mp3 *.MP3 *.flac *.aac *.m4a *.ogg *.opus *.aiff *.aif)"]
            onAccepted: {
                if(!appWindow.remoteController && deckSelect.currentIndex >= 0)
                    appWindow.requestSafeTrackLoad(deckSelect.currentIndex, selectedFile, String(selectedFile), true)
                studio.setPlatformPickerActive(false)
            }
            onRejected: studio.setPlatformPickerActive(false)
        }
        FolderDialog {
            id: importFolder
            currentFolder: studio.musicFolder()
            onAccepted: { studio.scanFolder(selectedFolder); studio.setPlatformPickerActive(false) }
            onRejected: studio.setPlatformPickerActive(false)
        }
        Rectangle {
            objectName: "phantomDesktopLibrarySidebar"
            visible: panel.compactDesktop
            x: 5; y: 5; width: panel.desktopSidebarWidth-8; height: parent.height-10
            radius: 5; color: phantomTheme.bg; border.color: phantomTheme.border
            Column {
                anchors.fill: parent; anchors.margins: 5; spacing: 4
                Repeater {
                    model: ["All music","Favorites","Playlists","Prepare"]
                    Button {
                        required property int index
                        required property string modelData
                        width: parent.width; height: panel.height < 170 ? 24 : 28
                        text: modelData
                        highlighted: index===0 ? !favorite.checked : (index===1 && favorite.checked)
                        contentItem: Text { text: parent.text; color: phantomTheme.textPrimary; font.pixelSize: 12; verticalAlignment: Text.AlignVCenter; elide: Text.ElideRight; leftPadding: 5 }
                        background: Rectangle { radius: 4; color: parent.highlighted ? Qt.darker(phantomTheme.accent,2.5) : phantomTheme.surface; border.color: parent.highlighted ? phantomTheme.accent : phantomTheme.border }
                        onClicked: {
                            if (index===0) favorite.checked=false
                            else if (index===1) favorite.checked=true
                            else if (index===2) library.open()
                            else appWindow.selectWorkspace(8)
                        }
                    }
                }
                Label { text: tracks.count + " tracks"; color: phantomTheme.textMuted; font.pixelSize: 11; width: parent.width; horizontalAlignment: Text.AlignHCenter }
            }
        }
        ColumnLayout {
            anchors.fill: parent; anchors.margins: 6
            anchors.leftMargin: panel.compactDesktop ? panel.desktopSidebarWidth+4 : 6
            spacing: panel.compactDesktop ? 2 : 4
            RowLayout {
                Layout.fillWidth: true
                Label { text: panel.docked ? "LIBRARY" : "PREPARE"; color: phantomTheme.accent; font.bold: true }
                Item { Layout.fillWidth: true }
                ComboBox { id: deckSelect; model:["Deck A","Deck B"]; Layout.preferredWidth: 88; Layout.preferredHeight: panel.compactDesktop ? 27 : implicitHeight }
                Button { text:"Import"; Layout.preferredHeight: panel.compactDesktop ? 27 : implicitHeight; onClicked:{ studio.setPlatformPickerActive(true); importFile.open() } }
                Button {
                    text: studio.libraryScanning ? "Cancel scan" : "Scan folder"
                    visible: !appWindow.phone && panel.width >= 680
                    Layout.preferredHeight: panel.compactDesktop ? 27 : implicitHeight
                    enabled: studio.libraryScanning || !studio.concertMode
                    onClicked: {
                        if (studio.libraryScanning) studio.cancelLibraryScan()
                        else { studio.setPlatformPickerActive(true); importFolder.open() }
                    }
                }
                Button { text:"Close"; Layout.preferredHeight: panel.compactDesktop ? 27 : implicitHeight; onClicked:panel.closeRequested() }
            }
            RowLayout {
                id: searchBar
                Layout.fillWidth: true
                spacing: 4
                TextField {
                    id: filter
                    objectName: "phantomPrepareSearch"
                    Layout.fillWidth: true
                    Layout.preferredHeight: panel.compactDesktop ? 29 : implicitHeight
                    placeholderText: panel.compactDesktop ? "Search library…" : "Search tracks, artists, folders, playlists, BPM, key"
                    Accessible.name: "Search music library"
                    onTextChanged: {
                        if (text.length === 0) { filterDebounce.stop(); panel.appliedFilter = "" }
                        else filterDebounce.restart()
                    }
                    Keys.onDownPressed: if(tracks.count > 0) tracks.forceActiveFocus()
                    Keys.onEscapePressed: if(text.length > 0) text = ""; else panel.closeRequested()
                    Keys.onReturnPressed: if(deckSelect.currentIndex >= 0 && tracks.currentItem && tracks.currentItem.modelData && tracks.currentItem.modelData.path && tracks.currentItem.modelData.exists !== false)
                        appWindow.requestSafeTrackLoad(deckSelect.currentIndex, tracks.currentItem.modelData.path, tracks.currentItem.modelData.name || tracks.currentItem.modelData.path, false)
                }
                Button {
                    visible: Qt.platform.os === "android" || (!appWindow.phone && panel.width < 680)
                    text: studio.libraryScanning ? "Cancel scan" : (Qt.platform.os === "android" ? "Find music" : "Scan folder")
                    enabled: studio.libraryScanning || !studio.concertMode
                    onClicked: {
                        if (studio.libraryScanning) studio.cancelLibraryScan()
                        else if (Qt.platform.os === "android") studio.discoverMusic()
                        else { studio.setPlatformPickerActive(true); importFolder.open() }
                    }
                }
                Button {
                    objectName: "phantomPrepareRescanButton"
                    Layout.preferredHeight: panel.compactDesktop ? 27 : implicitHeight
                    text: "Rescan"
                    visible: Qt.platform.os !== "android" && studio.libraryHasRoots && !studio.libraryScanning
                    enabled: !studio.concertMode
                    onClicked: studio.rescanMusic()
                }
                Button {
                    visible: filter.text.length > 0
                    text: "✕"
                    Layout.preferredWidth: 34
                    Accessible.name: "Clear search"
                    onClicked: filter.text = ""
                }
            }
            Label {
                Layout.fillWidth: true
                visible: studio.libraryScanStatus.length > 0 && (!panel.docked || panel.height > 130) && (!panel.compactDesktop || studio.libraryScanning)
                text: studio.libraryScanStatus
                wrapMode: Text.Wrap
                color: phantomTheme.textSecondary
            }
            RowLayout {
                id: optionsBar
                visible: !panel.compactDesktop && (!panel.docked || panel.height > 150)
                Layout.fillWidth: true
                CheckBox { id: favorite; text:"★"; visible: !panel.compactDesktop }
                ComboBox { id: sortBy; parent: panel.compactDesktop ? searchBar : optionsBar; model:["Title","Artist","BPM","Key","Playlist"]; Layout.preferredWidth: panel.compactDesktop ? 105 : 115; Layout.preferredHeight: panel.compactDesktop ? 27 : implicitHeight }
                Label { text: tracks.count + " tracks"; color: phantomTheme.textSecondary; Layout.fillWidth:true; visible: !panel.compactDesktop }
                Button { parent: panel.compactDesktop ? searchBar : optionsBar; text: panel.compactDesktop ? "Filters" : "Filters / playlists"; Layout.preferredHeight: panel.compactDesktop ? 27 : implicitHeight; onClicked:library.open() }
            }
            Rectangle {
                objectName: "phantomDesktopLibraryColumns"
                visible: panel.compactDesktop
                Layout.fillWidth: true; Layout.preferredHeight: 21
                color: phantomTheme.bg; border.color: phantomTheme.border
                RowLayout {
                    anchors.fill: parent; anchors.leftMargin: 6; anchors.rightMargin: 6+(prepareScroll.visible ? prepareScroll.width : 0); spacing: 6
                    Label { text: "#"; Layout.preferredWidth: 30; color: phantomTheme.textMuted; font.pixelSize: 11 }
                    Label { text: "TITLE"; Layout.fillWidth: true; color: phantomTheme.textMuted; font.pixelSize: 11 }
                    Label { text: "ARTIST"; Layout.preferredWidth: tracks.width*.17; color: phantomTheme.textMuted; font.pixelSize: 11 }
                    Label { text: "TIME"; Layout.preferredWidth: 50; color: phantomTheme.textMuted; font.pixelSize: 11 }
                    Label { text: "BPM"; Layout.preferredWidth: 78; color: phantomTheme.textMuted; font.pixelSize: 11 }
                    Label { text: "KEY"; Layout.preferredWidth: 42; color: phantomTheme.textMuted; font.pixelSize: 11 }
                    Label { text: "PLAYLIST"; visible: panel.width >= 900; Layout.preferredWidth: 92; color: phantomTheme.textMuted; font.pixelSize: 11 }
                    Label { text: "A"; Layout.preferredWidth: 30; color: phantomTheme.deckA; font.pixelSize: 11 }
                    Label { text: "B"; Layout.preferredWidth: 30; color: phantomTheme.deckB; font.pixelSize: 11 }
                }
            }
            ListView {
                id: tracks
                objectName: "phantomPrepareTracks"
                Layout.fillWidth:true; Layout.fillHeight:true; clip:true
                ScrollBar.vertical: ScrollBar { id: prepareScroll; policy: ScrollBar.AsNeeded }
                model: {
                    if (!panel.visible) return []
                    const tokens = panel.appliedFilter.trim().toLowerCase().split(/\s+/).filter(Boolean)
                    const sortIdx = Math.max(0, Math.min(4, sortBy.currentIndex))
                    const sortField = ["name","artist","bpm","key","playlist"][sortIdx]
                    const rows = panel.rows || []
                    const hays = panel.haystacks || []
                    const out = []
                    for (let i = 0; i < rows.length; ++i) {
                        const t = rows[i]
                        if (!t) continue
                        if (favorite.checked && !t.favorite) continue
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
                    return out.sort((a,b) => sortIdx === 2 ? Number(a.bpm||0)-Number(b.bpm||0) :
                        String(a[sortField]||"").localeCompare(String(b[sortField]||"")))
                }
                keyNavigationEnabled: true
                focus: true
                currentIndex: count>0 ? 0 : -1
                Label {
                    anchors.centerIn: parent
                    visible: tracks.count === 0
                    width: Math.min(parent.width - 24, 360)
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                    color: phantomTheme.textMuted
                    text: panel.rows.length === 0 ? (Qt.platform.os === "android" ?
                          "Find music on your phone or import an audio file." :
                          "No tracks in library — click Import or Scan folder.") : "No tracks match your search."
                }
                delegate: ItemDelegate {
                    id: trackRow
                    required property var modelData
                    required property int index
                    width: Math.max(1,tracks.width - (panel.compactDesktop && prepareScroll.visible ? prepareScroll.width : 0))
                    height: panel.compactDesktop ? 26 : (appWindow.phone ? 48 : 34)
                    highlighted: ListView.isCurrentItem
                    onClicked: tracks.currentIndex = index
                    onDoubleClicked: if(deckSelect.currentIndex >= 0 && modelData && modelData.path && modelData.exists !== false)
                        appWindow.requestSafeTrackLoad(deckSelect.currentIndex, modelData.path, modelData.name || modelData.path, false)
                    Rectangle {
                        anchors.fill: parent; visible: panel.compactDesktop
                        color: trackRow.highlighted ? Qt.darker(phantomTheme.accent, 2.65) : (trackRow.index % 2 ? phantomTheme.surfaceRaised : phantomTheme.surface)
                        border.color: trackRow.highlighted ? phantomTheme.accent : color
                    }
                    RowLayout {
                        anchors.fill:parent; anchors.leftMargin: 6; anchors.rightMargin: 6; spacing: 6
                        Label { visible: panel.compactDesktop; text: String(trackRow.index+1); color: phantomTheme.textMuted; Layout.preferredWidth: 30; font.pixelSize: 11 }
                        Label { text:modelData ? ((modelData.favorite ? "★ " : "") + (modelData.name||"")) : ""; color: phantomTheme.textPrimary; elide:Text.ElideRight; Layout.fillWidth:true }
                        Label { text:(modelData && modelData.artist)||""; color: phantomTheme.textSecondary; elide:Text.ElideRight; visible: panel.width >= 580; Layout.preferredWidth:panel.compactDesktop ? tracks.width*.17 : panel.width*.17 }
                        Label {
                            visible: panel.compactDesktop; Layout.preferredWidth: 50; color: phantomTheme.textSecondary; font.pixelSize: 11
                            text: { const t=Number(modelData && modelData.duration || 0); if (!(t>0)) return "—"; const n=Math.floor(t); return Math.floor(n/60)+":"+String(n%60).padStart(2,"0") }
                        }
                        Label {
                            text: modelData && Number(modelData.bpm) > 0
                                ? Number(modelData.bpm).toFixed(1) + (panel.compactDesktop ? "" : " BPM")
                                : (modelData && modelData.bpm !== undefined ? (panel.compactDesktop ? "Unknown" : "BPM unknown") : "Not analyzed")
                            color: phantomTheme.textSecondary; visible: panel.width >= 580; Layout.preferredWidth: panel.compactDesktop ? 78 : 96; elide: Text.ElideRight
                        }
                        Label { text:(modelData && modelData.key)||"—"; color: phantomTheme.textSecondary; visible:panel.width>=700; Layout.preferredWidth:42 }
                        Label { text:(modelData && modelData.playlist)||""; color: phantomTheme.textSecondary; visible:panel.width>=900; elide:Text.ElideRight; Layout.preferredWidth: panel.compactDesktop ? 92 : 110 }
                        Button { text: "A"; Layout.preferredWidth: panel.compactDesktop ? 30 : (appWindow.phone ? 42 : 34); Layout.preferredHeight: panel.compactDesktop ? 24 : implicitHeight; enabled:!!modelData && modelData.exists!==false; onClicked:if(modelData && modelData.path) appWindow.requestSafeTrackLoad(0, modelData.path, modelData.name || modelData.path, false); Accessible.name:"Load Deck A" }
                        Button { text: "B"; Layout.preferredWidth: panel.compactDesktop ? 30 : (appWindow.phone ? 42 : 34); Layout.preferredHeight: panel.compactDesktop ? 24 : implicitHeight; enabled:!!modelData && modelData.exists!==false; onClicked:if(modelData && modelData.path) appWindow.requestSafeTrackLoad(1, modelData.path, modelData.name || modelData.path, false); Accessible.name:"Load Deck B" }
                    }
                }
                Keys.onReturnPressed: if(deckSelect.currentIndex >= 0 && currentItem && currentItem.modelData && currentItem.modelData.path && currentItem.modelData.exists!==false)
                    appWindow.requestSafeTrackLoad(deckSelect.currentIndex, currentItem.modelData.path, currentItem.modelData.name || currentItem.modelData.path, false)
            }
        }
    }

    Dialog {
        id: aboutDialog
        objectName: "phantomAboutDialog"
        parent: Overlay.overlay
        modal: true
        width: Math.min(440, Math.max(240, appWindow.safeWidth - 32))
        height: Math.min(420, Math.max(180, appWindow.safeHeight - 24))
        x: appWindow.mobileLeftInset + (appWindow.safeWidth - width) / 2
        y: appWindow.mobileTopInset + (appWindow.safeHeight - height) / 2
        title: "About PHANTOM"
        standardButtons: Dialog.Close
        background: Rectangle {
            color: phantomTheme.surface
            radius: 12
            border.color: phantomTheme.accent
        }

        ScrollView {
            id: aboutScroll
            anchors.fill: parent
            clip: true
            contentWidth: availableWidth
            contentHeight: aboutCol.implicitHeight + 8
            ColumnLayout {
                id: aboutCol
                width: Math.max(0, aboutScroll.availableWidth)
                spacing: 8
                Image {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: Math.min(148, Math.max(64, appWindow.safeHeight * 0.28))
                    Layout.preferredHeight: Layout.preferredWidth
                    source: "assets/Phantom_Logo.png"
                    fillMode: Image.PreserveAspectFit
                    smooth: true
                }
                Label {
                    Layout.alignment: Qt.AlignHCenter
                    objectName: "phantomAboutBuildIdentity"
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                    text: "PHANTOM " + studio.version() + " · Build " + studio.buildNumber() + "\n" + studio.buildIdentity()
                    color: phantomTheme.textPrimary
                    font.bold: true
                    font.pixelSize: 15
                }
                Label {
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                    text: "Phantom Core (C++20 Audio Engine) · Quantum DSP · Phantom FX · Phantom Link\n100% offline-first native DJ & live concert workstation."
                    color: phantomTheme.accent
                }
                Label {
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                    text: "Preserves existing DjFila libraries, cues, playlists, Concert Scenes, and preferences."
                    color: phantomTheme.textMuted
                    font.pixelSize: 12
                }
            }
        }
    }

    Connections {
        target: studio
        function onProblem(message) { notice.text = message; notice.open() }
        function onLinkUpdated() {
            appWindow.linkInfo = studio.linkState()
            if(appWindow.remoteController) {
                if(appWindow.activeWorkspace !== 0 && appWindow.activeWorkspace !== 7)
                    appWindow.selectWorkspace(0)
                if(library.visible) library.close()
                if(midiPanel.visible) midiPanel.close()
            }
        }
    }
    ToolTip {
        id: notice
        objectName: "phantomStatusNotice"
        parent: Overlay.overlay
        timeout: 5000
        width: Math.min(420, Math.max(1, appWindow.safeWidth - 16))
        x: appWindow.mobileLeftInset + 8
        y: Math.max(appWindow.mobileTopInset + 8,
                    Math.min(appWindow.mobileTopInset + 48, appWindow.height - appWindow.mobileBottomInset - height - 8))
        contentItem: Text {
            text: notice.text; font: notice.font; color: phantomTheme.textPrimary
            wrapMode: Text.Wrap
        }
        background: Rectangle { color: phantomTheme.surfaceRaised; border.color: phantomTheme.borderStrong; radius: 6 }
    }

    header: ToolBar {
        objectName: "phantomWorkspaceHeader"
        visible: appWindow.activeWorkspace !== 0
        width: parent ? parent.width : appWindow.width
        implicitHeight: visible ? 54 + appWindow.mobileTopInset : 0
        background: Rectangle { color: phantomTheme.surface; border.color: phantomTheme.border }
        RowLayout {
            anchors.fill: parent
            anchors.topMargin: appWindow.mobileTopInset
            anchors.leftMargin: 8 + appWindow.mobileLeftInset
            anchors.rightMargin: 8 + appWindow.mobileRightInset
            spacing: 6

            Button { text: appWindow.remoteController ? "DJ" : "Library"; onClicked: appWindow.remoteController ? appWindow.selectWorkspace(0) : library.open() }
            ComboBox {
                objectName: "phantomWorkspaceChooser"
                popup.topMargin: appWindow.mobileTopInset + 6
                popup.bottomMargin: appWindow.mobileBottomInset + 6
                popup.leftMargin: appWindow.mobileLeftInset + 6
                popup.rightMargin: appWindow.mobileRightInset + 6
                visible: appWindow.safeWidth < 1140 && !appWindow.remoteController
                Layout.fillWidth: true
                model: ["DJ","Concert","Stage","Soundcheck","Smart","Diagnostics","Four decks","Phantom Link","Prepare"]
                currentIndex: appWindow.activeWorkspace
                onActivated: {
                    appWindow.selectWorkspace(currentIndex)
                    currentIndex = appWindow.activeWorkspace
                }
            }
            ToolButton {
                visible: appWindow.safeWidth < 1140
                implicitWidth: 42
                text: appWindow.linkInfo.state === 4 ? "●" : "↗"
                highlighted: appWindow.linkInfo.state === 4
                ToolTip.visible: hovered
                ToolTip.text: appWindow.linkInfo.state === 4 ? "Phantom Link connected" : "Open Phantom Link"
                onClicked: appWindow.activeWorkspace = 7
            }
            RowLayout {
                visible: appWindow.safeWidth >= 1140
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
                    color: phantomTheme.textPrimary
                    font.bold: true
                    font.letterSpacing: 1.8
                }
            }
            Button { visible: appWindow.safeWidth >= 1140 && !appWindow.remoteController; text: "DJ"; highlighted: appWindow.activeWorkspace === 0; onClicked: { appWindow.activeWorkspace = 0; studio.concertMode = false; studio.stageView = false } }
            Button { visible: appWindow.safeWidth >= 1140 && !appWindow.remoteController; text: "Concert"; highlighted: appWindow.activeWorkspace === 1; onClicked: { appWindow.activeWorkspace = 1; studio.concertMode = true; studio.stageView = false } }
            Button { visible: appWindow.safeWidth >= 1140 && !appWindow.remoteController; text: "Stage"; highlighted: appWindow.activeWorkspace === 2; onClicked: { appWindow.activeWorkspace = 2; studio.concertMode = true; studio.stageView = true } }
            Button { visible: appWindow.safeWidth >= 1140 && !appWindow.remoteController; text: "Soundcheck"; highlighted: appWindow.activeWorkspace === 3; onClicked: appWindow.activeWorkspace = 3 }
            Button { visible: appWindow.safeWidth >= 1140 && !appWindow.remoteController; text: "Smart"; highlighted: appWindow.activeWorkspace === 4; onClicked: appWindow.activeWorkspace = 4 }
            Button { visible: appWindow.safeWidth >= 1140 && !appWindow.remoteController; text: "Diag"; highlighted: appWindow.activeWorkspace === 5; onClicked: appWindow.activeWorkspace = 5 }
            Button { visible: appWindow.safeWidth >= 1140 && !appWindow.remoteController; text: "4 Decks"; highlighted: appWindow.activeWorkspace === 6; onClicked: appWindow.activeWorkspace = 6 }
            Button {
                visible: appWindow.safeWidth >= 1140
                text: appWindow.linkInfo.state === 4 ? "Link ●" : "Phantom Link"
                highlighted: appWindow.activeWorkspace === 7 || appWindow.linkInfo.state === 4
                onClicked: appWindow.activeWorkspace = 7
            }
            Item { Layout.fillWidth: true }

            Button {
                visible: appWindow.safeWidth >= 680 && !appWindow.remoteController
                text: "MIDI"
                highlighted: midiPanel.visible
                onClicked: midiPanel.visible ? midiPanel.close() : midiPanel.open()
            }
            Button {
                visible: appWindow.safeWidth >= 680
                text: "Themes"
                highlighted: settingsDialog.visible
                onClicked: settingsDialog.open()
            }
            Button {
                visible: appWindow.safeWidth >= 760
                text: "About"
                onClicked: aboutDialog.open()
            }
            Button {
                visible: !appWindow.remoteController
                text: studio.emergencyMicMute ? "MIC MUTED" : "MIC MUTE"
                highlighted: studio.emergencyMicMute
                onClicked: studio.emergencyMicMute = !studio.emergencyMicMute
            }
            Button {
                visible: appWindow.safeWidth >= 550 && !appWindow.remoteController
                text: studio.safeMode ? "SAFE: ON" : "SAFE MODE"
                highlighted: studio.safeMode
                onClicked: studio.safeMode = !studio.safeMode
            }
        }
    }

    Item {
        objectName: "phantomSafeContent"
        anchors.fill: parent
        anchors.topMargin: appWindow.activeWorkspace === 0 ? appWindow.mobileTopInset : 0
        anchors.bottomMargin: appWindow.mobileBottomInset
        anchors.leftMargin: appWindow.mobileLeftInset
        anchors.rightMargin: appWindow.mobileRightInset
        focus: true
        Keys.onReleased: event => {
            if (event.key === Qt.Key_Back && appWindow.handleBackNavigation()) {
                event.accepted = true
            }
        }

        StackLayout {
            anchors.fill: parent
            currentIndex: appWindow.activeWorkspace

            // 0: Original Native Responsive DJ Mode (Portrait + Landscape + Phantom Sense)
            Item {
                id: djHost
                // Preserve room for all existing deck controls, even on a short laptop.
                readonly property int liveMinimumHeight: Math.min(height, appWindow.compactWindowsDj && appWindow.canDockLibrary && appWindow.desktopLibraryOpen && !liveDesk.hubOpen && width >= 860 && height >= 470 ? (width >= 1000 && height >= 540 ? 322 : 285) : 340)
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
                    // Shared theme-driven Deck A/B/C/D identities
                    property var colors: phantomTheme.deckColors
                }
                // Use the original Phantom Live interface shown in the approved reference screenshots.
                // It owns the mirrored A/B layout, portrait behavior, waveform arena, platters,
                // transport controls, hot-cue pads, and bottom mixer tray.
                SplitView {
                    anchors.fill: parent
                    orientation: Qt.Vertical
                    Live {
                        id: liveDesk
                        SplitView.fillHeight: true
                        SplitView.minimumHeight: djHost.liveMinimumHeight
                        prefs: djPrefs
                        theme: phantomTheme
                        desktopLayoutAllowed: true
                        desktopBrandSource: Qt.resolvedUrl("assets/Phantom_Emblem.png")
                        onWorkspaceRequested: workspace => appWindow.selectWorkspace(workspace)
                        onLibraryRequested: {
                            if (appWindow.canDockLibrary) {
                                liveDesk.hubOpen=false
                                appWindow.desktopLibraryOpen=true
                            } else library.open()
                        }
                        onSettingsRequested: settingsDialog.open()
                        externalModalOpen: settingsDialog.visible || aboutDialog.visible || recoveryDialog.visible || library.visible || midiPanel.visible || confirmReplaceDeckDialog.visible
                        onDesk: studioMenu.open()
                        onLink: appWindow.selectWorkspace(7)
                    }
                    PrepareLibrary {
                        objectName: "phantomDesktopLibraryDock"
                        // Preserve the user's dock preference, but expand Live for full-size
                        // mixer gestures. The dock returns when the hub closes.
                        visible: appWindow.desktopLibraryOpen && appWindow.canDockLibrary && (!appWindow.compactWindowsDj || !liveDesk.hubOpen)
                        docked: true
                        SplitView.preferredHeight: appWindow.compactWindowsDj ? Math.min(Math.max(145, djHost.height - djHost.liveMinimumHeight - 10), Math.max(145, djHost.height * 0.49)) : Math.max(145, djHost.height * 0.30)
                        SplitView.minimumHeight: Math.min(145, Math.max(0, djHost.height * 0.25))
                        SplitView.maximumHeight: appWindow.compactWindowsDj ? Math.max(145, djHost.height - djHost.liveMinimumHeight - 10) : Math.max(145, djHost.height - 350)
                        onCloseRequested: appWindow.desktopLibraryOpen = false
                    }
                }
            }

            // 1: Native Concert Mode Dashboard
            ConcertMode { theme: phantomTheme; workspaceActive: appWindow.activeWorkspace === 1 }

            // 2: Simplified Stage View
            StageView { theme: phantomTheme; workspaceActive: appWindow.activeWorkspace === 2 }

            // 3: Soundcheck Workflow
            Soundcheck { theme: phantomTheme; workspaceActive: appWindow.activeWorkspace === 3 }

            // 4: Native Quantum DSP Smart Engine Panel
            SmartPanel {
                theme: phantomTheme
                onRequestLoadTrack: (deckIdx, path, label) => appWindow.requestSafeTrackLoad(deckIdx, path, label, false)
            }

            // 5: Real Measured Audio Diagnostics & Multitrack Recording
            Diagnostics { theme: phantomTheme; workspaceActive: appWindow.activeWorkspace === 5 }

            // 6: Four-Deck Overview
            FourDeckView { theme: phantomTheme }

            // 7: Native Offline Phantom Link
            PhantomLink { theme: phantomTheme }
            // 8: Full-window local library / track preparation without changing playback
            PrepareLibrary { objectName: "phantomPrepareWorkspace"; onCloseRequested: appWindow.selectWorkspace(0) }
        }

        // Minimal non-blocking startup splash (below header toolbar so emergency controls stay accessible)
        Rectangle {
            id: startupSplash
            anchors.fill: parent
            color: phantomTheme.bg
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
                    color: phantomTheme.accent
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
