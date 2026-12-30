import QtQuick

QtObject {
    property string mode: "phantom"
    readonly property color background: mode === "daylight" ? "#f4f7ff" : (mode === "acid" ? "#0c0d11" : (mode === "electric" ? "#0b0e14" : "#090B13"))
    readonly property color surface: mode === "daylight" ? "#e8effe" : (mode === "acid" ? "#17181d" : (mode === "electric" ? "#141820" : "#111422"))
    readonly property color surfaceAlt: mode === "daylight" ? "#dbe6fc" : (mode === "acid" ? "#111217" : (mode === "electric" ? "#10141c" : "#0D101B"))
    readonly property color button: mode === "daylight" ? "#d5e4ff" : (mode === "acid" ? "#21232b" : (mode === "electric" ? "#1e2430" : "#191E30"))
    readonly property color border: mode === "daylight" ? "#b8c7e0" : (mode === "acid" ? "#2b2d36" : (mode === "electric" ? "#273040" : "#252B42"))
    readonly property color borderHi: mode === "daylight" ? "#8298bd" : (mode === "acid" ? "#4b4e5a" : (mode === "electric" ? "#3a485e" : "#9B6DFF"))
    readonly property color text: mode === "daylight" ? "#0b1c30" : "#F1F3F7"
    readonly property color muted: mode === "daylight" ? "#475569" : "#9099B0"
    readonly property color highlight: mode === "daylight" ? "#1d4ed8" : (mode === "acid" ? "#aff751" : (mode === "electric" ? "#00a8e8" : "#9B6DFF"))
    readonly property color cyan: mode === "daylight" ? "#0284c7" : (mode === "acid" ? "#aff751" : "#20D8FF")
    readonly property color violet: "#9B6DFF"
    readonly property color cueAmber: mode === "daylight" ? "#ea580c" : (mode === "acid" ? "#ff67ad" : "#FF982E")
    readonly property color danger: "#EF4444"
    readonly property color ok: "#22C55E"
}
