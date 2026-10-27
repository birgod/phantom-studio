import QtQuick
import QtQuick.Controls
import "../common/controls"
import Phantom 1.0

Rectangle {
    id: viewportPanel
    color: theme.color.viewport.background

    // objectName, not declaration order: C++ finds the panel's main view with
    // findChild, and this panel now holds two PhSceneView items.
    PhScene3dView { id: scene3dView; objectName: "sceneView"; anchors.fill: parent }
    PhMarqueeRect { area: scene3dView.marqueeRect }
    ViewportCaptureFrame { view: scene3dView }

    // Assets dropped here land where the cursor points into the scene: on the
    // surface under it, else on the ground. While the drag is over the view
    // the thing itself is shown there (a drop preview), so the frame says
    // "yes" and nothing covers it. A material goes onto the mesh under the
    // cursor instead, shown there while it is dragged over (Alt: every slot).
    PhDropZone {
        anchors.fill: parent
        accepts: (descriptor) => scene3dView.canDropItem(descriptor)
        acceptText: ""
        fillOnAccept: false
        rejectText: qsTr("Can't be added to a 3D scene")
        onHoverStarted: (descriptor, x, y) => scene3dView.beginDropPreview(descriptor, x, y)
        onHoverMoved: (x, y) => scene3dView.moveDropPreview(x, y)
        onHoverEnded: scene3dView.endDropPreview()
        onItemDropped: (descriptor, drop) => {
            scene3dView.dropItem(descriptor, drop.x, drop.y)
            viewportPanel.forceActiveFocus()
        }
    }
    // A drag that ends without reaching the view's own handlers (Esc over
    // another panel, a drop elsewhere) still takes the preview down.
    Connections {
        target: editor
        function onActiveDragChanged() {
            if (editor.activeDrag === "")
                scene3dView.endDropPreview()
        }
    }

    // View shortcuts. The scene view takes focus on click and does not consume
    // key events, so they arrive here. Numpad and top-row digits both work:
    // KeypadModifier is simply not part of the match.
    focus: true
    ViewportEditKeys { id: editKeys; view: scene3dView }
    Keys.onPressed: (event) => {
        if (editKeys.handle(event))
            return
        // Blender-style numpad navigation. Ctrl reverses each action: presets
        // snap to the opposite vantage, orbit steps rotate the other way.
        var ctrl = (event.modifiers & Qt.ControlModifier) !== 0
        var sign = ctrl ? -1 : 1
        var step = 15
        switch (event.key) {
        case Qt.Key_1: // Front / Back — look toward +Z
            scene3dView.setViewPreset(ctrl ? PhScene3dView.Back : PhScene3dView.Front)
            break
        case Qt.Key_3: // Right / Left — look toward -X
            scene3dView.setViewPreset(ctrl ? PhScene3dView.Left : PhScene3dView.Right)
            break
        case Qt.Key_7: // Top / Bottom — look toward -Y
            scene3dView.setViewPreset(ctrl ? PhScene3dView.Bottom : PhScene3dView.Top)
            break
        case Qt.Key_5: // Toggle projection
            scene3dView.orthographic = !scene3dView.orthographic
            break
        case Qt.Key_2: // Orbit vertically +15
            scene3dView.orbitStep(0, step * sign)
            break
        case Qt.Key_8: // Orbit vertically -15
            scene3dView.orbitStep(0, -step * sign)
            break
        case Qt.Key_4: // Orbit horizontally +15
            scene3dView.orbitStep(step * sign, 0)
            break
        case Qt.Key_6: // Orbit horizontally -15
            scene3dView.orbitStep(-step * sign, 0)
            break
        case Qt.Key_9: // Flip 180 around Y
            scene3dView.orbitStep(180 * sign, 0)
            break
        default:
            return
        }
        event.accepted = true
    }

    // What the selected camera sees, bottom right. Appears only while a camera
    // is selected -- it answers "what will this one produce", so there is
    // nothing to show when the selection is anything else.
    //
    // Sized by the camera's aspect, never the other way round: the camera
    // belongs to the scene, and what it frames must not change because a
    // preview was opened at some width.
    Rectangle {
        id: cameraPreviewFrame
        visible: cameraPreview.active
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.margins: 6
        z: 1

        width: Math.min(320, viewportPanel.width * 0.32)
        // The column drives the height, so the frame is exactly as tall as the
        // picture plus its label whatever aspect the camera turns out to have.
        height: previewColumn.implicitHeight + 2
        radius: 3
        color: theme.color.viewport.button
        border.color: theme.color.viewport.border
        border.width: 1

        Column {
            id: previewColumn
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: 1

            PhCameraPreview {
                id: cameraPreview
                objectName: "cameraPreview"
                width: previewColumn.width
                height: cameraPreview.width
                        / Math.max(cameraPreview.cameraAspect, 0.01)
            }

            Text {
                id: previewLabel
                width: previewColumn.width
                leftPadding: 4
                rightPadding: 4
                text: cameraPreview.cameraName
                elide: Text.ElideMiddle
                color: theme.color.viewport.overlayText
                font.pixelSize: theme.font.size.small
            }
        }
    }

    // FPS readout: the scene's update rate, which is what drives every output.
    // The view's own redraw rate is not shown -- it renders on demand (nothing
    // for a still scene), so it says nothing about performance. Polled on a
    // timer, not per frame: a FrameAnimation keeps the window rendering every
    // frame just to run, which made this panel -- and with it the whole editor
    // window -- redraw and present continuously.
    Text {
        id: fpsText
        anchors.left: parent.left
        anchors.bottom: parent.bottom
        anchors.margins: 6
        z: 1
        property real sceneFps: 0
        text: sceneFps.toFixed(2) + " FPS"
        color: theme.color.viewport.overlayText
        font.pixelSize: theme.font.size.normal
    }
    Timer {
        interval: 250
        repeat: true
        running: true
        triggeredOnStart: true
        onTriggered: fpsText.sceneFps = scene3dView.sceneFps
    }

    // Gizmo mode toolbar (T / R / S)
    Row {
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.margins: 6
        spacing: 4
        z: 1

        Repeater {
            model: [
                { icon: "arrows-move", mode: 0 },
                { icon: "rotate-clockwise", mode: 1 },
                { icon: "arrows-diagonal", mode: 2 }
            ]
            delegate: Rectangle {
                id: modeBtn
                required property var modelData
                readonly property bool active: scene3dView.gizmoMode === modelData.mode
                width: 26; height: 26
                radius: 3
                color: modeBtn.active ? theme.color.viewport.buttonChecked
                                    : theme.color.viewport.button
                border.color: modeBtn.active ? theme.color.viewport.borderChecked
                                           : theme.color.viewport.border
                border.width: 1

                Image {
                    anchors.centerIn: parent
                    source: "image://phicon/" + modeBtn.modelData.icon
                            + "?color=%23" + (modeBtn.active ? "ffffff" : "aaaacc")
                    sourceSize.width: 16
                    sourceSize.height: 16
                    width: 16
                    height: 16
                    smooth: true
                }

                MouseArea {
                    anchors.fill: parent
                    onClicked: scene3dView.gizmoMode = modelData.mode
                }
            }
        }
    }

    // Viewport controls (top right): the shading buttons, then the navigation
    // gizmo with the projection toggle under it. One Row, so the two groups are
    // siblings -- QML anchors reach a parent or a sibling, not into another
    // item's children.
    Row {
        anchors.top: parent.top
        anchors.right: parent.right
        anchors.margins: 6
        spacing: 6
        z: 1

        ViewportCaptureButton { view: scene3dView }

        // Shading mode: one button per mode, exclusive. The current one stays
        // lit, so the view's state is readable without hovering for a tooltip.
        // Ordered least to most shaded, as Blender's viewport does it, so the
        // row reads as a progression rather than as the enum's order.
        Row {
            spacing: 4

            Repeater {
                model: [
                    { icon: "vector-triangle", name: "Wireframe", mode: 2 },
                    { icon: "square",          name: "Simple",    mode: 1 },
                    { icon: "sphere",          name: "Full",      mode: 0 }
                ]

                delegate: Rectangle {
                    required property var modelData
                    readonly property bool current:
                        scene3dView.shadingMode === modelData.mode

                    width: 26; height: 26
                    radius: 3
                    color: current ? theme.color.viewport.buttonChecked
                         : shadingArea.containsMouse ? theme.color.viewport.buttonHover
                                                     : theme.color.viewport.button
                    border.color: current ? theme.color.viewport.borderChecked
                                          : theme.color.viewport.border
                    border.width: 1

                    Image {
                        anchors.centerIn: parent
                        source: "image://phicon/" + modelData.icon
                                + "?color=%23cccccc"
                        sourceSize.width: 16
                        sourceSize.height: 16
                        width: 16
                        height: 16
                        smooth: true
                    }

                    MouseArea {
                        id: shadingArea
                        anchors.fill: parent
                        hoverEnabled: true
                        onClicked: scene3dView.shadingMode = modelData.mode
                    }
                    PhToolTip {
                        hovered: shadingArea.containsMouse
                        text: modelData.name + " shading"
                    }
                }
            }
        }

        Column {
            spacing: 4

            NavigationGizmo {
                view: scene3dView
                anchors.right: parent.right
            }

            // Zoom and hand, in the order Blender stacks them under its
            // gizmo. Press and drag off the button: up / down zooms, any
            // direction pans.
            ViewportNavButton {
                anchors.right: parent.right
                view: scene3dView
                tool: PhScene3dView.Zoom
                icon: "zoom-in"
                toolTip: "Zoom — drag up or down"
            }
            ViewportNavButton {
                anchors.right: parent.right
                view: scene3dView
                tool: PhScene3dView.Pan
                icon: "hand-stop"
                toolTip: "Pan — drag"
            }

            // Projection toggle: reads the view's current mode, so a change
            // from anywhere (shortcut, gizmo) shows up here. "5" mirrors it.
            Rectangle {
                anchors.right: parent.right
                width: 26; height: 26
                radius: 3
                color: projectionArea.containsMouse ? theme.color.viewport.buttonHover
                                                    : theme.color.viewport.button
                border.color: theme.color.viewport.border
                border.width: 1

                Image {
                    anchors.centerIn: parent
                    source: "image://phicon/"
                            + (scene3dView.orthographic ? "cube" : "frustum")
                            + "?color=%23cccccc"
                    sourceSize.width: 16
                    sourceSize.height: 16
                    width: 16
                    height: 16
                    smooth: true
                }

                MouseArea {
                    id: projectionArea
                    anchors.fill: parent
                    hoverEnabled: true
                    onClicked: scene3dView.orthographic = !scene3dView.orthographic
                }
                PhToolTip {
                    hovered: projectionArea.containsMouse
                    text: scene3dView.orthographic
                          ? "Orthographic — click for Perspective (5)"
                          : "Perspective — click for Orthographic (5)"
                }
            }
        }
    }
}
