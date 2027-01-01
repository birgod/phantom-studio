import QtQuick
import QtQuick.Controls
import PhantomEditor
import Phantom 1.0

Rectangle {
    id: viewportPanel
    color: theme.color.viewport.background

    // objectName, not declaration order: C++ finds the panel's main view with
    // findChild, and this panel holds two PhSceneView items.
    PhScene3dView {
        id: scene3dView
        objectName: "sceneView"
        anchors.fill: parent
        backgroundColor: theme.color.viewport.background
    }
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

    // Playback of this panel's scene, at the foot between the readouts.
    ScenePlaybackBar {
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 6
        z: 5
        sceneId: scene3dView.sceneId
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

    ViewportGizmoModes {
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.margins: 6
        z: 1
        view: scene3dView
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

        ViewportButtonGroup {
            ViewportCaptureButton { view: scene3dView }
        }

        // How much may be left out of this view to keep up: one button that goes
        // round, as the row has to fit a narrow panel. Lit when it is not what
        // it is by itself.
        ViewportButtonGroup {
            ViewportToolButton {
                objectName: "quality"
                readonly property var modes: [
                    { icon: "gauge",    tip: qsTr("Quality: Auto — coarser while moving if it is slow. Click for High") },
                    { icon: "sparkles", tip: qsTr("Quality: High — always in full. Click for Fast") },
                    { icon: "bolt",     tip: qsTr("Quality: Fast — always coarser, in this view only. Click for Auto") }
                ]
                icon: modes[scene3dView.quality].icon
                label: modes[scene3dView.quality].tip
                checked: scene3dView.quality !== PhScene3dView.Auto
                onTapped: scene3dView.quality = (scene3dView.quality + 1) % modes.length
            }
        }

        // Shading mode: one button per mode, exclusive. The current one stays
        // lit, so the view's state is readable without hovering for a tooltip.
        // Ordered least to most shaded, as Blender's viewport does it, so the
        // row reads as a progression rather than as the enum's order.
        ViewportButtonGroup {
            Repeater {
                model: [
                    { icon: "vector-triangle", mode: PhScene3dView.Wireframe,
                      tip: qsTr("Wireframe — edges only") },
                    { icon: "cube",            mode: PhScene3dView.Solid,
                      tip: qsTr("Solid — shapes only, all in one grey") },
                    { icon: "palette",         mode: PhScene3dView.Simple,
                      tip: qsTr("Simple — materials, without the scene's lights, shadows and sky") },
                    { icon: "sphere",          mode: PhScene3dView.Full,
                      tip: qsTr("Full — as it will be seen") }
                ]

                delegate: ViewportToolButton {
                    required property var modelData
                    icon: modelData.icon
                    label: modelData.tip
                    objectName: "shading" + modelData.mode
                    checked: scene3dView.shadingMode === modelData.mode
                    onTapped: scene3dView.shadingMode = modelData.mode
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
            // gizmo, then the projection. Press and drag off zoom or hand: up
            // / down zooms, any direction pans.
            ViewportButtonGroup {
                anchors.right: parent.right
                vertical: true

                ViewportNavButton {
                    view: scene3dView
                    tool: PhScene3dView.Zoom
                    icon: "zoom-in"
                    toolTip: "Zoom — drag up or down"
                }
                ViewportNavButton {
                    view: scene3dView
                    tool: PhScene3dView.Pan
                    icon: "hand-stop"
                    toolTip: "Pan — drag"
                }
                // Reads the view's current mode, so a change from anywhere
                // (shortcut, gizmo) shows up here. "5" mirrors it.
                ViewportToolButton {
                    icon: scene3dView.orthographic ? "cube" : "frustum"
                    label: scene3dView.orthographic
                           ? "Orthographic — click for Perspective (5)"
                           : "Perspective — click for Orthographic (5)"
                    onTapped: scene3dView.orthographic = !scene3dView.orthographic
                }
            }
        }
    }
}
