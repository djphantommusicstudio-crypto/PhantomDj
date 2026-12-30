import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

RowLayout {
    id: root
    property int channel: 0
    property string label: "Fader"
    property color accent: "#00a8e8"
    property color ink: "#e8edf6"

    spacing: 6
    Label {
        text: root.label
        color: root.ink
        font.bold: true
    }
    Slider {
        Layout.fillWidth: true
        from: 0; to: 1
        value: studio.value(root.channel)
        onMoved: studio.perform({ id: 4, op: "level", k: root.channel, value: value })
    }
}
