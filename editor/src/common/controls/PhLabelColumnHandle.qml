import QtQuick

// The edge of a label, where the panel's label column is dragged. Placed in the
// label so it sits on the edge of every row; whichever row is dragged moves
// them all. Double-click returns the column to fitting the labels.
MouseArea {
    id: handle

    property PhLabelColumn column: null

    visible: column !== null && column.resizable
    anchors.top: parent.top
    anchors.bottom: parent.bottom
    anchors.right: parent.right
    // Straddles the gap between the label and the value.
    anchors.rightMargin: -width / 2 - 2
    width: 8
    hoverEnabled: true
    preventStealing: true
    cursorShape: Qt.SplitHCursor

    property real _pressX: 0
    property real _pressWidth: 0

    onPressed: mouse => {
        _pressX = mapToItem(null, mouse.x, 0).x
        _pressWidth = column.width
    }
    onPositionChanged: mouse => {
        if (pressed)
            column.resizeTo(_pressWidth + mapToItem(null, mouse.x, 0).x - _pressX)
    }
    onDoubleClicked: column.fitLabels()

    Rectangle {
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        width: 2
        visible: handle.containsMouse || handle.pressed
        color: theme.color.focusRing
    }
}
