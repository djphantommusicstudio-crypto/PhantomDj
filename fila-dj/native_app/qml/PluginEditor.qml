import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
Dialog {
    id: panel
    modal: true
    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.min(440,parent ? parent.width - 24 : 320)
    height: Math.min(470,parent ? parent.height - 24 : 360)
    standardButtons: Dialog.Close
    property int slot
    property int channel
    property var controls: []
    function show(ch, index, name) {
        channel = ch
        slot = index
        title = name
        controls = studio.pluginControls(ch,index)
        open()
    }
    ScrollView {
        anchors.fill: parent
        clip: true
        contentWidth: availableWidth
        ColumnLayout {
            width: parent.width
            Label { visible: !panel.controls.length; text: "Fixed processing · use rack bypass" }
            Repeater {
                model: panel.controls
                ColumnLayout {
                    required property var modelData
                    Layout.fillWidth: true
                    Label { text: modelData.label + "   " + Number(fader.value).toFixed(2) }
                    Slider {
                        id: fader
                        Layout.fillWidth: true
                        from: modelData.lo
                        to: modelData.hi
                        value: modelData.current
                        stepSize: modelData.step
                        onMoved: studio.editPlugin(panel.channel,panel.slot,modelData.key,value)
                    }
                }
            }
        }
    }
}
