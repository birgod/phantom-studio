import QtQuick

// A bundled icon by its name, which may put two together ("keyframe+plus",
// "keyframe.filled": see PhIconProvider.hpp).
Image {
    id: icon
    property string name: ""
    property color color: theme.color.icon
    property int size: 16

    width: size
    height: size
    sourceSize: Qt.size(size, size)
    source: name === "" ? "" : "image://phicon/" + name + "?color=" + encodeURIComponent(color)
}
