import QtQuick

// Frosted glass: what lies behind the panel (backdrop, an Image) blurred, inside rounded corners, under a dark tint.
// GlassBlur (src/effects.cpp) reaches blurMax past the panel on every side, where the blur's faint spill shows.
Item {
    id: glass
    property Item backdrop: null
    property real radius: 16
    property color tint: "#8c101014"
    property real blurAmount: 1.0

    GlassBlur {
        anchors.fill: parent
        anchors.margins: -blurMax
        visible: !!glass.backdrop
        backdrop: glass.backdrop
        blurMax: 48
        blur: glass.blurAmount
        radius: glass.radius
    }
    Rectangle {
        anchors.fill: parent
        radius: glass.radius
        color: glass.tint
    }
}
