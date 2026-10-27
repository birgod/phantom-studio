import QtQuick

// Outlines the view while its scene has the keyboard and mouse, so it is
// plain why the editing tools and shortcuts are not answering.
Rectangle {
    property var view

    anchors.fill: parent
    color: "transparent"
    border.color: theme.color.accent
    border.width: 2
    visible: view ? view.inputCaptured : false
}
