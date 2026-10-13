import QtQuick

// PhMarqueeRect: the rectangle dragged out to select (graph canvas, 2D and 3D
// views). Shown while `area` has a size; `area` is in the parent's coordinates.
Rectangle {
    property rect area: Qt.rect(0, 0, 0, 0)

    visible: area.width > 0 || area.height > 0
    x: area.x
    y: area.y
    width: area.width
    height: area.height
    color: theme.color.marqueeFill
    border.color: theme.color.marqueeBorder
    border.width: 1
}
