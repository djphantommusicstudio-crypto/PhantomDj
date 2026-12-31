import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ScrollView {
    id: root
    contentWidth: availableWidth
    property var theme: null
    function tok(name, fallback) { return (root.theme && root.theme[name] !== undefined) ? root.theme[name] : fallback }
    property var plan: studio.smartTransitionPlan(0, 1)
    property int mode: studio.smartMode()
    property var profile: studio.analysisProfile(targetDeck.currentIndex)
    readonly property bool appForeground: Qt.application.state !== Qt.ApplicationSuspended && Qt.application.state !== Qt.ApplicationHidden
    function refresh() {
        root.profile=studio.analysisProfile(Math.max(0, targetDeck.currentIndex))
        root.plan=studio.smartTransitionPlan(0,1)
        curve.safeRequestPaint()
    }
    property var recs: studio.smartRecommendations(0)
    onVisibleChanged: if (visible && appForeground) refresh()
    onAppForegroundChanged: if (visible && appForeground) refresh()

    Connections {
        target: studio
        function onLoaded(deck) { if (root.visible && root.appForeground) root.refresh() }
        function onAnalysisReady(deck) { if (root.visible && root.appForeground) root.refresh() }
    }
    ColumnLayout {
        width: root.availableWidth - 24
        x: 12; y: 12; spacing: 12

        Label { text: "PHANTOM QUANTUM DSP — SMART ENGINE (SQLite3 CACHE)"; color: root.tok("accent", "#9B6DFF"); font.bold: true; font.pixelSize: 18; Layout.fillWidth: true; wrapMode: Text.Wrap }
        GridLayout {
            columns: root.width < 580 ? 2 : 4
            Button { text: "1. Manual"; highlighted: root.mode === 0; onClicked: { studio.setSmartMode(0); root.mode=studio.smartMode() } }
            Button { text: "2. Assisted"; highlighted: root.mode === 1; onClicked: { studio.setSmartMode(1); root.mode=studio.smartMode() } }
            Button { text: "3. Automatic"; highlighted: root.mode === 2; onClicked: { studio.setSmartMode(2); root.mode=studio.smartMode() } }
            Button { text: "Refresh Plan"; onClicked: { root.plan = studio.smartTransitionPlan(0, 1); root.recs = studio.smartRecommendations(0) } }
        }
        Label {
            Layout.fillWidth: true; wrapMode: Text.Wrap
            color: root.plan.gridWarning ? root.tok("warning", "#F59E0B") : root.tok("ok", "#22C55E")
            text: "Opening estimate · weaker deck confidence   Grid " + Math.round(100*root.plan.gridConfidence) +
                  "%   Key " + Math.round(100*root.plan.keyConfidence) + "%" +
                  (root.plan.gridWarning ? "   Check beats before sync" : "")
        }
        RowLayout {
            ComboBox { id: targetDeck; model: ["A","B","C","D"]; onActivated: root.refresh() }
            TextField { id: bpm; placeholderText: "BPM"; Layout.fillWidth: true }
            TextField { id: offset; placeholderText: "Offset ms"; Layout.fillWidth: true }
            Button {
                text: "Set grid"
                onClicked: {
                    let ok = studio.correctGrid(targetDeck.currentIndex, Number(bpm.text), Number(offset.text))
                    feedback.text = ok ? "Grid saved" : "Pause a loaded track. Use 40–260 BPM and an offset within one beat."
                    root.plan = studio.smartTransitionPlan(0,1)
                }
            }
        }
        Canvas {
            id: curve
            Layout.fillWidth: true
            Layout.preferredHeight: 82
            visible: !!root.profile.curve
            readonly property string themeKey: root.tok("activeId", "spectre")
            function safeRequestPaint() {
                if (root.visible && visible && available && width >= 1 && height >= 1 && root.appForeground) requestPaint()
            }
            onThemeKeyChanged: safeRequestPaint()
            onWidthChanged: safeRequestPaint()
            onHeightChanged: safeRequestPaint()
            onVisibleChanged: if (visible) safeRequestPaint()
            onAvailableChanged: if (available) safeRequestPaint()
            onPaint: {
                if (!root.appForeground || !visible || width < 1 || height < 1) return
                let c=getContext("2d")
                if (!c) return
                c.clearRect(0,0,width,height)
                let data=root.profile.curve || []
                const hiCol = String(root.tok("accent", "#9B6DFF"))
                const baseCol = String(root.tok("accentSecondary", "#DFC08E"))
                for(let i=0;i<data.length;i++) {
                    let size=data[i]*height
                    c.fillStyle=data[i]>.8 ? hiCol : baseCol
                    c.fillRect(i*width/data.length,height-size,Math.max(1,width/data.length-1),size)
                }
            }
        }
        Label {
            visible: !!root.profile.curve
            Layout.fillWidth: true; wrapMode: Text.Wrap; color: root.tok("textSecondary", "#B5BDD0")
            text: "Estimated peak energy · " + ["entry","drop","breakdown","exit"]
                  .filter(k => root.profile[k] !== undefined)
                  .map(k => k + " " + Number(root.profile[k]).toFixed(1) + "s").join(" · ") +
                  ((root.profile.tempo || []).length ? "\nLocal BPM by 12 s window · " + root.profile.tempo.map(t => Math.round(t.seconds)+"s "+Math.round(t.bpm)).join("  ") : "")
        }
        Label { id: feedback; color: root.tok("textMuted", "#8793A8"); Layout.fillWidth: true; wrapMode: Text.Wrap }
        Label { text: "Stems disabled · no validated local model and runtime"; color: root.tok("textMuted", "#8793A8"); wrapMode: Text.Wrap; Layout.fillWidth: true }
        Rectangle {
            Layout.fillWidth: true
            color: root.tok("surface", "#12141E"); radius: 10; border.color: root.tok("border", "#272C40")
            implicitHeight: planLbl.implicitHeight + 20
            Label {
                id: planLbl
                anchors.fill: parent; anchors.margins: 10
                color: root.tok("textPrimary", "#F1F3F7"); wrapMode: Text.Wrap
                text: !root.plan.ready ? "Load decks A and B for a transition estimate" :
                      "A → B Transition (" + (root.plan.bars || 8) + " bars · " + Number(root.plan.durationSec || 0).toFixed(1) + "s · " + (root.plan.style || "fade") + ")" +
                      (root.plan.suggestedExit !== undefined ? "\nEstimated 8-bar boundary · " + root.plan.suggestedExit.toFixed(1) + "s" : "") +
                      "\nHarmonic: " + (root.plan.keyConfidence < 0.4 ? "UNKNOWN" : (root.plan.harmonic ? "MATCH ESTIMATE" : "NO MATCH ESTIMATE")) +
                      " · Vocal Collision: " + (root.plan.vocalCollision ? "POSSIBLE RISK" : "NOT VERIFIED") +
                      " · Bass Collision: " + (root.plan.bassCollision ? "POSSIBLE RISK" : "NOT VERIFIED") +
                      "\nGain Match: " + Number(root.plan.gainMatchDb || 0).toFixed(1) + " dB" +
                      "\nEQ Advice: " + (root.plan.eqAdvice || "Load tracks on Decks A & B")
            }
        }
    }
}
