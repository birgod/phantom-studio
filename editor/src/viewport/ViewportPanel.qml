import QtQuick
import Phantom 1.0

Rectangle {
    color: "#1a1a2e"

    PhScene3dView { id: scene3dView; anchors.fill: parent }

    // FPS readout "scene (viewport)": scene = runtime update rate, viewport =
    // Qt present rate. Polled every frame so the latest values are shown.
    Text {
        id: fpsText
        anchors.left: parent.left
        anchors.bottom: parent.bottom
        anchors.margins: 6
        z: 1
        property real sceneFps: 0
        property real viewFps: 0
        text: sceneFps.toFixed(2) + " (" + viewFps.toFixed(2) + ") FPS"
        color: "#888899"
        font.pixelSize: 11
    }
    FrameAnimation {
        running: true
        onTriggered: {
            fpsText.sceneFps = scene3dView.sceneFps
            fpsText.viewFps = scene3dView.renderFps
        }
    }

    // Gizmo mode toolbar (T / R / S)
    Row {
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.margins: 6
        spacing: 3
        z: 1

        Repeater {
            model: [{ label: "T", mode: 0 }, { label: "R", mode: 1 }, { label: "S", mode: 2 }]
            delegate: Rectangle {
                width: 22; height: 22
                radius: 3
                color: scene3dView.gizmoMode === modelData.mode ? "#4a4aaa" : "#2a2a50"
                border.color: scene3dView.gizmoMode === modelData.mode ? "#8888ff" : "#444466"
                border.width: 1

                Text {
                    anchors.centerIn: parent
                    text: modelData.label
                    color: scene3dView.gizmoMode === modelData.mode ? "#ffffff" : "#aaaacc"
                    font.pixelSize: 11
                    font.bold: true
                }

                MouseArea {
                    anchors.fill: parent
                    onClicked: scene3dView.gizmoMode = modelData.mode
                }
            }
        }
    }
}
