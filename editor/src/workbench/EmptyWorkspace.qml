import QtQuick

// What the generic workbench shows with nothing docked: a surface shaped like
// the panes around it (which keep a pixel around themselves for their
// outline).
Rectangle {
    color: theme.color.background

    Rectangle {
        anchors.fill: parent
        anchors.margins: 1
        radius: theme.metric.panel.radius
        color: theme.color.surfaceAlt
    }
}
