import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import "components"
import "themes"

ApplicationWindow {
    id: root
    ElectricBlue { id: theme; mode: String(studio.screenValue("theme", "electric")) }
    visible: true
    width: Math.max(360, Number(studio.screenValue("width", 1120)))
    height: Math.max(480, Number(studio.screenValue("height", 860)))
    title: "DjFila — Performance Studio"
    color: theme.background
    palette.window: theme.background
    palette.windowText: theme.text
    palette.base: theme.surface
    palette.button: theme.button
    palette.buttonText: theme.text
    palette.highlight: theme.highlight
    palette.highlightedText: "#04101f"

    QtObject {
        id: signature
        property int material: Number(studio.screenValue("material",0))
        property real rpm: Number(studio.screenValue("rpm",100/3))
        property real drag: Number(studio.screenValue("drag",.018))
        property real sensitivity: Number(studio.screenValue("sensitivity",1))
        property real led: Number(studio.screenValue("led",.85))
        property bool pulse: Number(studio.screenValue("pulse",1))===1
        property bool markers: Number(studio.screenValue("markers",1))===1
        property bool grooves: Number(studio.screenValue("grooves",1))===1
        property string art: String(studio.screenValue("art",""))
        property var colors: JSON.parse(String(studio.screenValue("discColors",'["#20d8ff","#ff982e","#b08aff","#32e2a0"]')))
    }
    FileDialog {
        id: artwork;nameFilters:["Local image (*.jpg *.jpeg *.png *.webp)"]
        onAccepted:{signature.art=selectedFile.toString();studio.setScreenValue("art",signature.art)}
    }
    property bool four: studio.screenValue("four", false) === true || studio.screenValue("four", false) === "true"
    property string layoutMode: {
        let m = String(studio.screenValue("layout", "auto"))
        return (m === "auto" || m === "split" || m === "focus") ? m : "auto"
    }
    property int focusDeck: Math.min(four ? 3 : 1, Math.max(0, Number(studio.screenValue("focusDeck", 0))))
    readonly property bool narrow: width < 660
    readonly property bool singleDeck: layoutMode === "focus" || (narrow && layoutMode === "auto")
    property bool compact: studio.screenValue("compact", false) === true || studio.screenValue("compact", false) === "true"
    property bool showLibrary: studio.screenValue("library", true) !== false && studio.screenValue("library", true) !== "false"
    property bool keepAwake: studio.screenValue("awake", false) === true || studio.screenValue("awake", false) === "true"
    property bool isFullScreen: root.visibility === Window.FullScreen
    property bool autoMixState: studio.automix()
    property bool splitCueState: studio.splitCue()
    property var entries: studio.libraryEntries()

    function deckVisible(i) {
        if (!root.four && i > 1) return false
        if (root.singleDeck) return i === root.focusDeck
        return true
    }

    function cycleLayout() {
        const order = ["auto", "split", "focus"]
        root.layoutMode = order[(order.indexOf(root.layoutMode) + 1) % order.length]
        studio.setScreenValue("layout", root.layoutMode)
    }

    function toggleFullScreen() {
        if (root.visibility === Window.FullScreen) root.showNormal()
        else root.showFullScreen()
    }

    Component.onCompleted: {
        if (root.keepAwake) studio.setKeepAwake(true)
    }

    onWidthChanged: if (!isFullScreen) geometrySave.restart()
    onHeightChanged: if (!isFullScreen) geometrySave.restart()

    Timer {
        id: geometrySave
        interval: 350
        onTriggered: {
            if (!root.isFullScreen) {
                studio.setScreenValue("width", root.width)
                studio.setScreenValue("height", root.height)
            }
        }
    }

    Shortcut { sequence: "F11"; onActivated: root.toggleFullScreen() }
    Shortcut { sequence: "Escape"; enabled: root.isFullScreen; onActivated: root.showNormal() }

    Connections {
        target: studio
        function onProblem(message){errorLabel.text=message;errorPopup.open()}
        function onChanged(){recordButton.text=studio.recording()?"Finish WAV":"Record WAV";outputs.model=studio.devices();details.text=studio.info()}
        function onLoaded(deck){root.entries=studio.libraryEntries()}
    }
    Dialog {
        id: errorPopup; anchors.centerIn: parent; width: Math.min(350,root.width-24)
        modal: true; standardButtons: Dialog.Ok
        contentItem: Label { id: errorLabel; wrapMode: Text.Wrap; color: theme.text }
    }
    property bool manualDesk:false
    property bool live: !manualDesk && !four && ((width >= 580 && width > height && (height <= 560 || Qt.platform.os === "android")) || (width >= 320 && width <= 550 && height >= 580 && height > width))
    Live {anchors.fill:parent;visible:root.live;prefs:signature;onDesk:root.manualDesk=true;onLink:linkPanel.open()}
    footer: Rectangle {
        visible:!root.live
        color: theme.surfaceAlt
        implicitHeight: dock.implicitHeight + 10
        GridLayout {
            id: dock
            anchors.fill: parent; anchors.margins: 5
            columns: root.narrow && root.height > 500 ? 1 : 2
            rowSpacing: 0
            Fader { Layout.fillWidth: true; channel: 0; label: root.four ? "AC ↔ BD" : "A ↔ B"; accent: theme.highlight; ink: theme.text }
            Fader { Layout.fillWidth: true; channel: 1; label: "Master"; accent: theme.cyan; ink: theme.text }
        }
    }
    LinkPanel { id: linkPanel; prefs: signature; width:root.width; height:root.height }
    ScrollView {
        id: view; visible:!root.live; anchors.fill: parent; contentWidth: availableWidth
        ColumnLayout {
            width: view.availableWidth-24; x: 12; spacing: root.compact ? 6 : 10
            RowLayout {
                Button {visible:root.manualDesk;text:"Live";onClicked:root.manualDesk=false}
                Label { text: "Dj"; font.bold: true; font.italic: true; font.pixelSize: root.compact ? 22 : 28; color: theme.text }
                Label { text: "Fila"; font.bold: true; font.italic: true; font.pixelSize: root.compact ? 22 : 28; color: theme.highlight }
                Label { visible: !root.compact && !root.narrow; text: "PERFORMANCE STUDIO"; font.letterSpacing: 1; color: theme.muted; Layout.fillWidth: true; elide: Text.ElideRight }
                Item { visible: root.compact || root.narrow; Layout.fillWidth: true }
                Button {
                    text: root.four ? "2 decks" : "4 decks"
                    highlighted: root.four
                    onClicked: {
                        if(root.four){studio.action(2,-2);studio.action(3,-2);if(root.focusDeck>1)root.focusDeck=0}
                        root.four=!root.four
                        studio.setScreenValue("four", root.four)
                        studio.setScreenValue("focusDeck", root.focusDeck)
                    }
                }
                Button { visible: !root.narrow; text: root.isFullScreen ? "Exit full" : "Full screen"; highlighted: root.isFullScreen; onClicked: root.toggleFullScreen() }
                Button { text: "Settings"; highlighted: options.visible; onClicked: options.visible=!options.visible }
            }
            RowLayout {
                Button { text:"Signature Decks"; onClicked: customization.visible=!customization.visible }
                Button { text:"DjFila Link"; onClicked:linkPanel.open() }
            }
            ColumnLayout {
                id:customization; visible:false; Layout.fillWidth:true
                ComboBox { model:["DjFila Signature","Classic Vinyl","Carbon Fiber","Neon Performance","Studio Minimal"];currentIndex:signature.material
                    onActivated:{signature.material=currentIndex;studio.setScreenValue("material",currentIndex)} }
                RowLayout {
                    ComboBox { model:["33⅓ RPM","45 RPM"];currentIndex:signature.rpm===45?1:0
                        onActivated:{signature.rpm=currentIndex?45:100/3;studio.setScreenValue("rpm",signature.rpm)} }
                    Button { text:"Artwork";onClicked:artwork.open() }
                    Button { text:"Reset";onClicked:{signature.art="";studio.setScreenValue("art","")} }
                }
                Repeater {
                    model:["sensitivity","drag","led"]
                    RowLayout {
                        Layout.fillWidth:true
                        Label { text:["Sensitivity","Inertia","Light"][index]; color:theme.text }
                        Slider { Layout.fillWidth:true;from:[.4,.003,0][index];to:[2.5,.09,1][index];value:signature[modelData]
                            onMoved:{signature[modelData]=value;studio.setScreenValue(modelData,value)} }
                    }
                }
                RowLayout {
                    Repeater { model:["pulse","markers","grooves"]
                        CheckBox { text:modelData;checked:signature[modelData];onClicked:{signature[modelData]=checked;studio.setScreenValue(modelData,Number(checked))} }
                    }
                }
                RowLayout {
                    Label {text:"Deck color";color:theme.text}
                    Repeater {model:4
                        Button {
                            Layout.preferredWidth:46;text:"ABCD"[index]; palette.buttonText:signature.colors[index]
                            onClicked:{
                                let colors=signature.colors.slice(),set=["#20d8ff","#ff982e","#b08aff","#32e2a0","#ff638a","#f6cd52"]
                                colors[index]=set[(set.indexOf(colors[index])+1)%set.length]
                                signature.colors=colors;studio.setScreenValue("discColors",JSON.stringify(colors))
                            }
                        }
                    }
                }
            }
            Rectangle {
                Layout.fillWidth: true
                color: theme.surface; radius: 10; border.color: theme.border; border.width: 1
                implicitHeight: screenFlow.implicitHeight + 14
                Flow {
                    id: screenFlow
                    anchors.fill: parent; anchors.margins: 7; spacing: 6
                    Button {
                        text: root.layoutMode === "auto" ? "Layout: Auto" : (root.layoutMode === "split" ? "Layout: Split" : "Layout: Focus")
                        highlighted: root.layoutMode !== "auto"
                        onClicked: root.cycleLayout()
                    }
                    Button {
                        text: "Compact"
                        highlighted: root.compact
                        onClicked: { root.compact = !root.compact; studio.setScreenValue("compact", root.compact) }
                    }
                    Button {
                        text: "Library"
                        highlighted: root.showLibrary
                        onClicked: { root.showLibrary = !root.showLibrary; studio.setScreenValue("library", root.showLibrary) }
                    }
                    Button {
                        text: root.keepAwake ? "Awake: On" : "Keep awake"
                        highlighted: root.keepAwake
                        onClicked: { root.keepAwake = !root.keepAwake; studio.setKeepAwake(root.keepAwake) }
                    }
                    Button {
                        text: root.autoMixState ? "AutoMix: On" : "AutoMix"
                        highlighted: root.autoMixState
                        onClicked: { studio.setAutomix(!root.autoMixState); root.autoMixState = studio.automix() }
                    }
                    Button {
                        text: root.splitCueState ? "Split Cue: L/R" : "Split Cue"
                        highlighted: root.splitCueState
                        onClicked: { root.splitCueState = !root.splitCueState; studio.setSplitCue(root.splitCueState) }
                    }
                    Rectangle {
                        height: 32; radius: 16; color: "#102446"; border.color: theme.borderHi; border.width: 1
                        implicitWidth: vpLabel.implicitWidth + 18
                        Label {
                            id: vpLabel; anchors.centerIn: parent
                            text: Math.round(root.width) + "×" + Math.round(root.height) + " · " + (root.width >= root.height ? "Landscape" : "Portrait")
                            color: theme.cyan; font.pixelSize: 11; font.bold: true
                        }
                    }
                }
            }
            RowLayout {
                visible: root.singleDeck
                Layout.fillWidth: true
                Repeater {
                    model: root.four ? 4 : 2
                    Button {
                        Layout.fillWidth: true
                        text: root.narrow ? "ABCD"[index] : "Deck " + "ABCD"[index]; Layout.preferredWidth: 50
                        highlighted: root.focusDeck === index
                        onClicked: { root.focusDeck = index; studio.setScreenValue("focusDeck", index) }
                    }
                }
            }
            ColumnLayout {
                id: options; visible: false; Layout.fillWidth: true
                Button { text:"DjFila Link";onClicked:linkPanel.open() }
                Button { visible: root.narrow; text: root.isFullScreen ? "Exit full screen" : "Full screen"; onClicked: root.toggleFullScreen() }
                ComboBox { id: outputs; Layout.fillWidth: true; model: studio.devices(); onActivated: studio.configure(currentIndex,Number(buffers.currentText)) }
                ComboBox { id: buffers; model: ["128","256","512","1024","2048"]; currentIndex: 2; onActivated: studio.configure(outputs.currentIndex,Number(currentText)) }
                ComboBox { id: xfadeCurve; model: ["Linear curve", "Smooth curve", "Sharp cut"]; currentIndex: studio.curve(); onActivated: studio.setCurve(currentIndex) }
                RowLayout {
                    visible: root.splitCueState
                    Layout.fillWidth: true
                    Label { text: "Headphone Cue / Master"; color: theme.text }
                    Slider { Layout.fillWidth: true; from: 0; to: 1; value: studio.cueMix(); onMoved: studio.setCueMix(value) }
                }
                ComboBox {
                    id: themePicker
                    model: ["Electric AC", "Acid Club", "Daylight Festival"]
                    currentIndex: theme.mode === "acid" ? 1 : (theme.mode === "daylight" ? 2 : 0)
                    onActivated: {
                        const m = ["electric", "acid", "daylight"][currentIndex]
                        theme.mode = m
                        studio.setScreenValue("theme", m)
                    }
                }
                
                Button { text: "About DjFila"; onClicked: about.visible=!about.visible }
                ColumnLayout {
                    id: about; visible: false; Layout.fillWidth: true
                    Button { visible: Qt.platform.os==="android"; text: "Application Updates"; highlighted: true; onClicked: studio.updates(false) }
                    Label { text: "DjFila "+studio.version()+" · Qt Multimedia · Professional Studio"; wrapMode: Text.Wrap; Layout.fillWidth: true; color: theme.text }
                }
            }
            RowLayout {
                Button { id: recordButton; text: "Record WAV"; onClicked: studio.record() }
                Label { id: details; text: studio.info(); color: theme.muted; Layout.fillWidth: true; wrapMode: Text.Wrap }
                Label { id: grLabel; text: "GR " + Math.round(studio.limiterGr()*100) + "%"; color: theme.cueAmber; font.bold: true }
            }
            Timer {
                interval: 100; running: true; repeat: true
                onTriggered: {
                    grLabel.text = (studio.clipped() ? "CLIP · " : "") + "GR " + Math.round(studio.limiterGr()*100) + "%"
                    root.autoMixState = studio.automix()
                    root.splitCueState = studio.splitCue()
                }
            }
            GridLayout {
                Layout.fillWidth: true
                columns: root.singleDeck || root.width < 640 ? 1 : 2
                uniformCellWidths: true
                Deck { deck: 0; visible: root.deckVisible(0); compact: root.compact; themeMode: theme.mode; prefs:signature; Layout.fillWidth: true }
                Deck { deck: 1; visible: root.deckVisible(1); compact: root.compact; themeMode: theme.mode; prefs:signature; Layout.fillWidth: true }
                Deck { deck: 2; visible: root.deckVisible(2); compact: root.compact; themeMode: theme.mode; prefs:signature; Layout.fillWidth: true }
                Deck { deck: 3; visible: root.deckVisible(3); compact: root.compact; themeMode: theme.mode; prefs:signature; Layout.fillWidth: true }
            }

            TextField {
                id: search
                visible: root.showLibrary; Layout.fillWidth: true
                placeholderText: "Search local tracks"; color: theme.text
            }
            Label { visible: root.showLibrary; text: "LOCAL LIBRARY   /   "+trackList.count; color: theme.text; font.bold: true }
            ListView {
                visible: root.showLibrary
                Layout.fillWidth: true; implicitHeight: root.compact ? 140 : 200; clip: true; id: trackList
                model: root.entries.filter(item => String(item.name || "").toLowerCase().includes(search.text.trim().toLowerCase()) || String(item.key || "").toLowerCase().includes(search.text.trim().toLowerCase()))
                delegate: RowLayout {
                    required property var modelData
                    width: ListView.view.width
                    Button {
                        text: modelData.favorite ? "★" : "☆"
                        Layout.preferredWidth: 38
                        highlighted: !!modelData.favorite
                        onClicked: { studio.toggleFavorite(modelData.path); root.entries = studio.libraryEntries() }
                    }
                    Label { Layout.fillWidth: true; text: modelData.name; color: modelData.exists ? theme.text : theme.muted; elide: Text.ElideMiddle }
                    Label {
                        visible: modelData.bpm > 0
                        text: Number(modelData.bpm).toFixed(1) + (modelData.key ? " · " + modelData.key : "")
                        color: theme.cyan; font.bold: true; font.pixelSize: 12
                    }
                    Button { text: "A"; Layout.preferredWidth: 44; onClicked: studio.openTrack(0,modelData.path) }
                    Button { text: "B"; Layout.preferredWidth: 44; onClicked: studio.openTrack(1,modelData.path) }
                    Button { visible: root.four; text: "C"; Layout.preferredWidth: 44; onClicked: studio.openTrack(2,modelData.path) }
                    Button { visible: root.four; text: "D"; Layout.preferredWidth: 44; onClicked: studio.openTrack(3,modelData.path) }
                }
            }
        }
    }
}
