import QtQuick

// The base under one group of viewport buttons: a plate rounded at both ends,
// the buttons flat on it, so what belongs together reads as one control and
// one group stands apart from the next. Holds ViewportToolButton /
// ViewportNavButton (or a Repeater of them).
Rectangle {
    id: group

    // A column (the navigation tools down the right edge) rather than a row.
    property bool vertical: false
    default property alias content: layout.data

    readonly property int inset: 2

    implicitWidth: layout.implicitWidth + inset * 2
    implicitHeight: layout.implicitHeight + inset * 2
    radius: Math.min(width, height) / 2
    color: theme.color.viewport.button
    border.color: theme.color.viewport.border
    border.width: 1

    Grid {
        id: layout
        anchors.centerIn: parent
        // One of the two set, the other follows from the count.
        rows: group.vertical ? -1 : 1
        columns: group.vertical ? 1 : -1
        spacing: 2
    }
}
