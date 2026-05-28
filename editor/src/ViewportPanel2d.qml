import QtQuick
import Phantom 1.0

Rectangle {
    color: "#1a1a2e"

    PhScene2dView {
        id: scene2dView
        anchors.fill: parent
        focus: true

        Keys.onDeletePressed: {
            // Deletion handled via hierarchy panel; viewport just needs focus
        }

        DropArea {
            anchors.fill: parent
            keys: ["application/x-phantom-asset-path"]

            onDropped: (drop) => {
                var assetPath = drop.getDataAsString("application/x-phantom-asset-path")
                if (assetPath !== "")
                    scene2dView.dropAsset(assetPath, drop.x, drop.y)
            }

            Rectangle {
                anchors.fill: parent
                color: "#334ec9b0"
                visible: parent.containsDrag
                border.color: "#4ec9b0"
                border.width: 2
                radius: 4

                Text {
                    anchors.centerIn: parent
                    text: "Drop to add sprite"
                    color: "#4ec9b0"
                    font.pixelSize: 14
                }
            }
        }
    }

    // Zoom indicator
    Text {
        anchors.bottom: parent.bottom
        anchors.right: parent.right
        anchors.margins: 6
        text: Math.round(scene2dView.viewZoom * 100) + "%"
        color: "#888899"
        font.pixelSize: 11
    }

    // Reset view button
    Rectangle {
        anchors.top: parent.top
        anchors.right: parent.right
        anchors.margins: 6
        width: 24; height: 24
        radius: 3
        color: resetArea.containsMouse ? "#3a3a60" : "#2a2a50"
        border.color: "#444466"
        border.width: 1

        Text {
            anchors.centerIn: parent
            text: "⌂"
            color: "#aaaacc"
            font.pixelSize: 13
        }

        MouseArea {
            id: resetArea
            anchors.fill: parent
            hoverEnabled: true
            onClicked: scene2dView.resetView()
        }
    }

    // Interaction hint
    Text {
        anchors.bottom: parent.bottom
        anchors.left: parent.left
        anchors.margins: 6
        text: "Move: drag  |  Resize: handles  |  Rotate: ○ handle  |  Pan: Mid/Alt+drag  |  Zoom: wheel"
        color: "#55556677"
        font.pixelSize: 10
    }
}
