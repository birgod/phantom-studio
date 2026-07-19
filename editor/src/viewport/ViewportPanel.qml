import QtQuick
import QtQuick.Controls
import Phantom 1.0

Rectangle {
    id: viewportPanel
    color: "#1a1a2e"

    PhScene3dView { id: scene3dView; anchors.fill: parent }

    // View shortcuts. The scene view takes focus on click and does not consume
    // key events, so they arrive here. Numpad and top-row digits both work:
    // KeypadModifier is simply not part of the match.
    focus: true
    Keys.onPressed: (event) => {
        var opposite = (event.modifiers & Qt.ControlModifier) !== 0
        switch (event.key) {
        case Qt.Key_1:
            scene3dView.setViewPreset(opposite ? PhScene3dView.Back : PhScene3dView.Front)
            break
        case Qt.Key_3:
            scene3dView.setViewPreset(opposite ? PhScene3dView.Left : PhScene3dView.Right)
            break
        case Qt.Key_7:
            scene3dView.setViewPreset(opposite ? PhScene3dView.Bottom : PhScene3dView.Top)
            break
        case Qt.Key_5:
            scene3dView.orthographic = !scene3dView.orthographic
            break
        default:
            return
        }
        event.accepted = true
    }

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

    // Navigation gizmo + projection toggle (top right).
    Column {
        anchors.top: parent.top
        anchors.right: parent.right
        anchors.margins: 6
        spacing: 4
        z: 1

        NavigationGizmo {
            view: scene3dView
            anchors.right: parent.right
        }

        // Projection toggle: reads the view's current mode, so a change from
        // anywhere (shortcut, gizmo) shows up here. The "5" key mirrors it.
        Rectangle {
            anchors.right: parent.right
            width: 44; height: 22
            radius: 3
            color: scene3dView.orthographic ? "#4a4aaa" : "#2a2a50"
            border.color: scene3dView.orthographic ? "#8888ff" : "#444466"
            border.width: 1

            Text {
                anchors.centerIn: parent
                text: scene3dView.orthographic ? "Ortho" : "Persp"
                color: scene3dView.orthographic ? "#ffffff" : "#aaaacc"
                font.pixelSize: 10
                font.bold: true
            }

            MouseArea {
                id: projectionArea
                anchors.fill: parent
                hoverEnabled: true
                onClicked: scene3dView.orthographic = !scene3dView.orthographic
            }
            ToolTip.visible: projectionArea.containsMouse
            ToolTip.text: "Toggle projection (5)"
        }
    }
}
