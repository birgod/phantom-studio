import QtQuick
import Phantom 1.0

Rectangle {
    color: "#1a1a2e"

    PhScene3dView { id: scene3dView; anchors.fill: parent }

    Text {
        anchors.top: parent.top; anchors.left: parent.left; anchors.margins: 6
        text: "3D Viewport"; color: "#444444"; font.pixelSize: 11
    }
}
