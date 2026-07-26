import QtQuick
import Phantom 1.0

Rectangle {
    color: theme.color.viewport.background

    PhScene2dView {
        id: scene2dView
        anchors.fill: parent
        focus: true

        Keys.onDeletePressed: (event) => {
            // Mask tool: Delete removes the selected outline points. Otherwise
            // deletion is handled via the hierarchy panel.
            if (scene2dView.toolMode === 2) {
                scene2dView.deleteMaskSelection()
                event.accepted = true
            }
        }

        // Arrow keys nudge the active tool's selected points; Shift = fine.
        Keys.onPressed: (event) => {
            if (scene2dView.toolMode !== 1 && scene2dView.toolMode !== 2)
                return
            var fine = (event.modifiers & Qt.ShiftModifier) !== 0
            var dx = 0, dy = 0
            if (event.key === Qt.Key_Left) dx = -1
            else if (event.key === Qt.Key_Right) dx = 1
            else if (event.key === Qt.Key_Up) dy = 1
            else if (event.key === Qt.Key_Down) dy = -1
            else return
            if (scene2dView.toolMode === 1)
                scene2dView.nudgeWarp(dx, dy, fine)
            else
                scene2dView.nudgeMask(dx, dy, fine)
            event.accepted = true
        }

        DropArea {
            anchors.fill: parent
            keys: [editor.dragKey]

            onDropped: (drop) => {
                var desc = drop.getDataAsString(editor.dragKey)
                if (desc !== "")
                    scene2dView.dropItem(desc, drop.x, drop.y)
            }

            Rectangle {
                anchors.fill: parent
                color: theme.color.viewport.canvasFill
                visible: parent.containsDrag
                border.color: theme.color.viewport.canvasBorder
                border.width: 2
                radius: 4

                Text {
                    anchors.centerIn: parent
                    text: "Drop to add sprite"
                    color: theme.color.viewport.canvasBorder
                    font.pixelSize: theme.font.size.huge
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
        color: theme.color.viewport.overlayText
        font.pixelSize: theme.font.size.normal
    }

    // FPS readout "scene (viewport)": scene = runtime update rate, viewport =
    // Qt present rate. Polled every frame so the latest values are shown.
    Text {
        id: fpsText
        anchors.left: parent.left
        anchors.bottom: parent.bottom
        anchors.margins: 6
        property real sceneFps: 0
        property real viewFps: 0
        text: sceneFps.toFixed(2) + " (" + viewFps.toFixed(2) + ") FPS"
        color: theme.color.viewport.overlayText
        font.pixelSize: theme.font.size.normal
    }
    FrameAnimation {
        running: true
        onTriggered: {
            fpsText.sceneFps = scene2dView.sceneFps
            fpsText.viewFps = scene2dView.renderFps
        }
    }

    // Reset view button
    Rectangle {
        anchors.top: parent.top
        anchors.right: parent.right
        anchors.margins: 6
        width: 24; height: 24
        radius: 3
        color: resetArea.containsMouse ? theme.color.viewport.buttonHover
                                        : theme.color.viewport.button
        border.color: theme.color.viewport.border
        border.width: 1

        Text {
            anchors.centerIn: parent
            text: "⌂"
            color: theme.color.viewport.text
            font.pixelSize: theme.font.size.large
        }

        MouseArea {
            id: resetArea
            anchors.fill: parent
            hoverEnabled: true
            onClicked: scene2dView.resetView()
        }
    }

    // Small toggle/momentary button used across the 2D viewport toolbar.
    component ToolBtn: Rectangle {
        id: btn
        property string label: ""
        property bool checked: false
        signal tapped()
        implicitWidth: btnText.implicitWidth + 16
        implicitHeight: 22
        radius: 3
        color: checked ? theme.color.viewport.buttonChecked
                        : (btnArea.containsMouse ? theme.color.viewport.buttonHover
                                                 : theme.color.viewport.button)
        border.color: checked ? theme.color.viewport.borderChecked
                               : theme.color.viewport.border
        border.width: 1
        Text {
            id: btnText
            anchors.centerIn: parent
            text: btn.label
            color: btn.checked ? theme.color.viewport.textChecked
                                     : theme.color.viewport.text
            font.pixelSize: theme.font.size.normal
        }
        MouseArea {
            id: btnArea
            anchors.fill: parent
            hoverEnabled: true
            onClicked: btn.tapped()
        }
    }

    // Tool mode + warp controls (top-left).
    Column {
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.margins: 6
        spacing: 6

        Row {
            spacing: 4
            ToolBtn {
                label: "Move"
                checked: scene2dView.toolMode === 0
                onTapped: scene2dView.toolMode = 0
            }
            ToolBtn {
                label: "Warp"
                checked: scene2dView.toolMode === 1
                onTapped: scene2dView.toolMode = 1
            }
            ToolBtn {
                label: "Mask"
                checked: scene2dView.toolMode === 2
                onTapped: scene2dView.toolMode = 2
            }
        }
        // Warp parameters (mode / interpolation / grid / tessellation) now live
        // on the component, edited via the Inspector. The viewport keeps only
        // the tool switch and the on-canvas control-point handles.
    }
}
