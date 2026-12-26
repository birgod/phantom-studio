import QtQuick

// PhLicenseBadge: the licence of what a picture shows, in the picture's lower
// right corner. It gets smaller rather than out of a small picture.
Rectangle {
    id: badge

    property string license: ""
    // It asks for more than to name the author.
    property bool isRestricted: false
    property real margin: 3

    anchors { right: parent.right; bottom: parent.bottom; margins: margin }
    width: label.implicitWidth + 6
    height: label.implicitHeight + 2
    transformOrigin: Item.BottomRight
    scale: Math.min(1, Math.max(0, (parent ? parent.width : 0) - 2 * margin) / width)
    radius: 2
    visible: license !== ""
    // Of its own, whatever the theme: it is read on any picture.
    color: isRestricted ? "#e0b050" : "#c0202020"

    PhLabel {
        id: label
        anchors.centerIn: parent
        color: badge.isRestricted ? "#202020" : "#f0f0f0"
        font.pixelSize: theme.font.size.tiny
        text: badge.license
    }
}
