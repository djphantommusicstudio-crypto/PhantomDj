import QtQuick

QtObject {
    id: root

    // Authoritative offline theme identifier: spectre | club_classic | ice | ember | mono
    property string themeId: "spectre"

    readonly property var availableThemes: [
        {
            id: "spectre",
            name: "Spectre",
            subtitle: "Default · Restrained obsidian, amethyst & champagne",
            previewBg: "#090A0F",
            previewSurface: "#141620",
            previewDeckA: "#9B6DFF",
            previewDeckB: "#DFC08E",
            previewAccent: "#9B6DFF"
        },
        {
            id: "club_classic",
            name: "Club Classic",
            subtitle: "High-contrast Serato-inspired booth palette",
            previewBg: "#08090D",
            previewSurface: "#12151E",
            previewDeckA: "#A45EFF",
            previewDeckB: "#E8B968",
            previewAccent: "#2380FF"
        },
        {
            id: "ice",
            name: "Ice",
            subtitle: "Cool slate, frosted titanium & glacier blue",
            previewBg: "#080B10",
            previewSurface: "#111620",
            previewDeckA: "#79B8FF",
            previewDeckB: "#DCE6F5",
            previewAccent: "#6BA8F5"
        },
        {
            id: "ember",
            name: "Ember",
            subtitle: "Smoked obsidian, warm rose & burnished copper",
            previewBg: "#0B090A",
            previewSurface: "#161214",
            previewDeckA: "#E47B86",
            previewDeckB: "#E6A26A",
            previewAccent: "#D69874"
        },
        {
            id: "mono",
            name: "Mono",
            subtitle: "Minimal obsidian & matte studio graphite",
            previewBg: "#08090B",
            previewSurface: "#13151A",
            previewDeckA: "#A45EFF",
            previewDeckB: "#DFC08E",
            previewAccent: "#B8C0CC"
        }
    ]

    function normalizeThemeId(candidate) {
        const key = String(candidate || "").trim().toLowerCase()
        if (key === "spectre" || key === "club_classic" || key === "ice" || key === "ember" || key === "mono")
            return key
        return "spectre"
    }

    readonly property string activeId: normalizeThemeId(themeId)
    readonly property bool isSpectre: activeId === "spectre"
    readonly property bool isClubClassic: activeId === "club_classic"
    readonly property bool isIce: activeId === "ice"
    readonly property bool isEmber: activeId === "ember"
    readonly property bool isMono: activeId === "mono"

    // ---- Surfaces & Borders ----
    readonly property color bg: isClubClassic ? "#08090D"
                              : isIce ? "#080B10"
                              : isEmber ? "#0B090A"
                              : isMono ? "#08090B"
                              : "#090A0F"
    readonly property color surface: isClubClassic ? "#12151E"
                                   : isIce ? "#111620"
                                   : isEmber ? "#161214"
                                   : isMono ? "#13151A"
                                   : "#12141E"
    readonly property color surfaceRaised: isClubClassic ? "#1A1E2A"
                                         : isIce ? "#192130"
                                         : isEmber ? "#211A1C"
                                         : isMono ? "#1C1F27"
                                         : "#191C2A"
    readonly property color controlBg: isClubClassic ? "#181C26"
                                     : isIce ? "#18202E"
                                     : isEmber ? "#221B1D"
                                     : isMono ? "#1B1E25"
                                     : "#1A1E2B"
    readonly property color controlPressed: isClubClassic ? "#262D3D"
                                          : isIce ? "#253247"
                                          : isEmber ? "#332629"
                                          : isMono ? "#2B303B"
                                          : "#282E42"
    readonly property color border: isClubClassic ? "#2A3042"
                                  : isIce ? "#27354A"
                                  : isEmber ? "#3A2B2E"
                                  : isMono ? "#2A2E38"
                                  : "#272C40"
    readonly property color borderStrong: isClubClassic ? "#3F4861"
                                        : isIce ? "#405675"
                                        : isEmber ? "#573F42"
                                        : isMono ? "#454B59"
                                        : "#3D4561"
    readonly property color shadow: "#05060A"

    // ---- Typography ----
    readonly property color textPrimary: isClubClassic ? "#F5F7FA"
                                       : isIce ? "#F0F5FC"
                                       : isEmber ? "#F6EFEA"
                                       : isMono ? "#F3F4F6"
                                       : "#F1F3F7"
    readonly property color textSecondary: isClubClassic ? "#B8C1D1"
                                         : isIce ? "#AFC2DA"
                                         : isEmber ? "#CBB8B2"
                                         : isMono ? "#B4BAC4"
                                         : "#B5BDD0"
    readonly property color textMuted: isClubClassic ? "#8893A8"
                                     : isIce ? "#7F94B0"
                                     : isEmber ? "#9A8580"
                                     : isMono ? "#838A96"
                                     : "#8793A8"

    // ---- Brand & Deck Identity (always distinct Deck A / B / C / D) ----
    readonly property color accent: isClubClassic ? "#A45EFF"
                                  : isIce ? "#79B8FF"
                                  : isEmber ? "#E47B86"
                                  : isMono ? "#A45EFF"
                                  : "#9B6DFF"
    readonly property color accentSecondary: isClubClassic ? "#E8B968"
                                           : isIce ? "#DCE6F5"
                                           : isEmber ? "#E6A26A"
                                           : isMono ? "#DFC08E"
                                           : "#DFC08E"
    readonly property color deckA: isClubClassic ? "#A45EFF"
                                 : isIce ? "#79B8FF"
                                 : isEmber ? "#E47B86"
                                 : isMono ? "#A45EFF"
                                 : "#9B6DFF"
    readonly property color deckB: isClubClassic ? "#E8B968"
                                 : isIce ? "#DCE6F5"
                                 : isEmber ? "#E6A26A"
                                 : isMono ? "#DFC08E"
                                 : "#DFC08E"
    readonly property color deckC: isClubClassic ? "#38BDF8"
                                 : isIce ? "#5EEAD4"
                                 : isEmber ? "#F4A261"
                                 : isMono ? "#94A3B8"
                                 : "#4CC9F0"
    readonly property color deckD: isClubClassic ? "#22C55E"
                                 : isIce ? "#A5B4FC"
                                 : isEmber ? "#F59E0B"
                                 : isMono ? "#CBD5E1"
                                 : "#34D399"
    readonly property var deckColors: [deckA, deckB, deckC, deckD]

    // ---- Transport & Controls ----
    readonly property color playDeckA: isClubClassic ? "#1769E0"
                                     : isIce ? "#6BA8F5"
                                     : isEmber ? "#C98C6B"
                                     : isMono ? "#9CA3AF"
                                     : "#8B5CF6"
    readonly property color playDeckB: isClubClassic ? "#1769E0"
                                     : isIce ? "#6BA8F5"
                                     : isEmber ? "#D69874"
                                     : isMono ? "#A45EFF"
                                     : "#C9A46B"
    readonly property color playText: isClubClassic ? "#FFFFFF"
                                    : isIce ? "#080B10"
                                    : isEmber ? "#0B090A"
                                    : isMono ? "#090A0F"
                                    : "#090A0F"
    readonly property color syncActive: isIce ? "#5EEAD4"
                                      : isEmber ? "#4ADE80"
                                      : "#34D399"
    readonly property color cueAccent: isClubClassic ? "#F59E0B"
                                     : isIce ? "#93C5FD"
                                     : isEmber ? "#E6A26A"
                                     : isMono ? "#D1D5DB"
                                     : "#DFC08E"
    readonly property color loopActive: isClubClassic ? "#22C55E"
                                      : isIce ? "#67E8F9"
                                      : isEmber ? "#F4A261"
                                      : isMono ? "#E2E8F0"
                                      : "#34D399"
    readonly property color keyLockActive: isClubClassic ? "#9333EA"
                                         : isIce ? "#79B8FF"
                                         : isEmber ? "#E6A26A"
                                         : isMono ? "#A45EFF"
                                         : "#9B6DFF"

    // ---- Smooth Black Touch-Vinyl Platter Tokens ----
    readonly property color vinylBase: isClubClassic ? "#0A0B0F"
                                     : isIce ? "#0B0F15"
                                     : isEmber ? "#120D0C"
                                     : isMono ? "#0B0C0F"
                                     : "#0C0D12"
    readonly property color vinylOuter: isClubClassic ? "#14161D"
                                      : isIce ? "#151D29"
                                      : isEmber ? "#1E1614"
                                      : isMono ? "#15171C"
                                      : "#161822"
    readonly property color vinylRim: isClubClassic ? "#323747"
                                    : isIce ? "#384B63"
                                    : isEmber ? "#4D3934"
                                    : isMono ? "#363A44"
                                    : "#32374B"
    readonly property color vinylSheen: isClubClassic ? "#352C44"
                                      : isIce ? "#334A66"
                                      : isEmber ? "#593E32"
                                      : isMono ? "#323640"
                                      : "#312B42"
    readonly property color vinylGroove: isClubClassic ? "#1D202B"
                                       : isIce ? "#1D2836"
                                       : isEmber ? "#2C211E"
                                       : isMono ? "#1F222A"
                                       : "#1D202C"
    readonly property color labelBg: isClubClassic ? "#F2F4F8"
                                   : isIce ? "#131A24"
                                   : isEmber ? "#1B1516"
                                   : isMono ? "#15171D"
                                   : "#141620"
    readonly property color labelText: isClubClassic ? "#0D1017"
                                     : isIce ? "#F0F5FC"
                                     : isEmber ? "#F6EFEA"
                                     : isMono ? "#F3F4F6"
                                     : "#F1F3F7"
    readonly property color labelMuted: isClubClassic ? "#4B5568"
                                      : isIce ? "#8EA4C0"
                                      : isEmber ? "#B39A92"
                                      : isMono ? "#949BA8"
                                      : "#949DB2"
    readonly property color labelBorder: isClubClassic ? "#CBD5E1"
                                       : isIce ? "#32445C"
                                       : isEmber ? "#4D3936"
                                       : isMono ? "#343842"
                                       : "#2E3347"

    // ---- Spectral Waveform Palettes (pre-split [low, mid, high] channels for fast Canvas paint) ----
    readonly property color waveBg: isClubClassic ? "#07080C"
                                  : isIce ? "#070A0F"
                                  : isEmber ? "#0A0809"
                                  : isMono ? "#07080A"
                                  : "#08090E"
    readonly property color waveOverviewBg: isClubClassic ? "#0B0D13"
                                          : isIce ? "#0A0F16"
                                          : isEmber ? "#110D0E"
                                          : isMono ? "#0C0E12"
                                          : "#0C0E16"
    // Deck A [low, mid, high]
    readonly property var waveAR: isClubClassic ? [184, 245, 56]
                                : isIce ? [74, 139, 226]
                                : isEmber ? [197, 230, 246]
                                : isMono ? [110, 180, 248]
                                : [139, 196, 243]
    readonly property var waveAG: isClubClassic ? [85, 166, 189]
                                : isIce ? [116, 198, 240]
                                : isEmber ? [108, 162, 210]
                                : isMono ? [117, 188, 250]
                                : [92, 181, 232]
    readonly property var waveAB: isClubClassic ? [247, 35, 248]
                                : isIce ? [184, 252, 255]
                                : isEmber ? [168, 106, 168]
                                : isMono ? [130, 200, 252]
                                : [246, 253, 210]
    // Deck B [low, mid, high]
    readonly property var waveBR: isClubClassic ? [192, 249, 56]
                                : isIce ? [63, 147, 239]
                                : isEmber ? [184, 229, 247]
                                : isMono ? [110, 180, 248]
                                : [217, 231, 245]
    readonly property var waveBG: isClubClassic ? [132, 115, 189]
                                : isIce ? [104, 197, 246]
                                : isEmber ? [93, 152, 215]
                                : isMono ? [117, 188, 250]
                                : [167, 202, 240]
    readonly property var waveBB: isClubClassic ? [252, 22, 248]
                                : isIce ? [168, 253, 255]
                                : isEmber ? [156, 102, 181]
                                : isMono ? [130, 200, 252]
                                : [96, 155, 255]
    readonly property color waveCoreA: isClubClassic ? "#FFFFFF"
                                     : isIce ? "#F0F9FF"
                                     : isEmber ? "#FFEAD5"
                                     : isMono ? "#FFFFFF"
                                     : "#EDE9FE"
    readonly property color waveCoreB: isClubClassic ? "#FEF3C7"
                                     : isIce ? "#FFFFFF"
                                     : isEmber ? "#FFE4E6"
                                     : isMono ? "#FFFFFF"
                                     : "#FEF3C7"
    readonly property color beatGridDownbeat: isClubClassic ? "#4B5568"
                                            : isIce ? "#3F5570"
                                            : isEmber ? "#573E40"
                                            : isMono ? "#4A4F5C"
                                            : "#4A526B"
    readonly property color beatGrid: isClubClassic ? "#1D2330"
                                    : isIce ? "#192434"
                                    : isEmber ? "#261A1C"
                                    : isMono ? "#1E2129"
                                    : "#1E2333"
    readonly property color playheadLine: isEmber ? "#FFF1E6"
                                        : isIce ? "#F0F9FF"
                                        : "#F8FAFC"

    // ---- Performance Pads ----
    readonly property bool padSolidCueFill: isClubClassic
    readonly property var cuePalette: isClubClassic
        ? ["#C82829", "#F59E0B", "#1D4ED8", "#EAB308", "#16A34A", "#0891B2", "#9333EA", "#DB2777"]
        : isIce
        ? ["#60A5FA", "#38BDF8", "#818CF8", "#2DD4BF", "#93C5FD", "#67E8F9", "#A5B4FC", "#CBD5E1"]
        : isEmber
        ? ["#E47B86", "#E6A26A", "#D97757", "#F2C088", "#C56CA8", "#E08E79", "#F4A261", "#D4A373"]
        : isMono
        ? ["#A45EFF", "#DFC08E", "#94A3B8", "#E2E8F0", "#A78BFA", "#CBD5E1", "#D6B57D", "#F8FAFC"]
        : ["#9B6DFF", "#DFC08E", "#4CC9F0", "#E47B86", "#34D399", "#C4B5FD", "#F59E0B", "#A78BFA"]

    // ---- Level Meters & Safety (Invariant Red Clipping Across All 5 Themes) ----
    readonly property color meterOff: isClubClassic ? "#171B24"
                                    : isIce ? "#151D29"
                                    : isEmber ? "#21191A"
                                    : isMono ? "#181A20"
                                    : "#171A24"
    readonly property color meterSafe: "#22C55E"
    readonly property color meterWarn: isClubClassic ? "#FACC15" : "#F59E0B"
    readonly property color meterClip: "#EF4444"
    readonly property color danger: "#EF4444"
    readonly property color warning: "#F59E0B"
    readonly property color ok: "#22C55E"
}
