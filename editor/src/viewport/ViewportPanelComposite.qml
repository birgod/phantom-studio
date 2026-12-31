import QtQuick
import QtQuick.Controls
import PhantomEditor
import Phantom 1.0

Rectangle {
    id: panel
    color: theme.color.viewport.background

    // What draws something new, with the keys of those that have one.
    readonly property var drawingTools: [
        { mode: PhSceneCompositeView.Rectangle, icon: "rectangle", key: Qt.Key_R,
          label: qsTr("Rectangle (R) — drag, Shift for a square, Alt from the middle") },
        { mode: PhSceneCompositeView.Ellipse, icon: "circle", key: Qt.Key_O,
          label: qsTr("Ellipse (O) — drag, Shift for a circle, Alt from the middle") },
        { mode: PhSceneCompositeView.Polygon, icon: "hexagon", key: 0,
          label: qsTr("Polygon — drag, Shift for as wide as high, Alt from the middle") },
        { mode: PhSceneCompositeView.Star, icon: "star", key: 0,
          label: qsTr("Star — drag, Shift for as wide as high, Alt from the middle") },
        { mode: PhSceneCompositeView.Pen, icon: "vector-spline", key: Qt.Key_P,
          label: qsTr("Pen (P) — click for corners, drag for curves, the first point closes, Enter is done") },
        { mode: PhSceneCompositeView.Text, icon: "typography", key: Qt.Key_T,
          label: qsTr("Text (T) — click and type, or drag for how wide it is") }
    ]

    PhSceneCompositeView {
        id: sceneCompositeView
        objectName: "sceneView"
        anchors.fill: parent
        focus: true

        ViewportEditKeys { id: editKeys; view: sceneCompositeView }

        onGradientColorRequested: (color) => editor.showColorDialog(
            color, (r, g, b, a) => sceneCompositeView.setGradientColor(Qt.rgba(r, g, b, a)),
            sceneCompositeView)

        Keys.onPressed: (event) => {
            // Taken by the scene: every key is its input, none an edit.
            if (sceneCompositeView.inputCaptured)
                return
            // Esc or Enter finishes cropping, as clicking off the picture does,
            // and puts the gradient's handles away.
            if ((sceneCompositeView.toolMode === PhSceneCompositeView.Crop
                 || sceneCompositeView.toolMode === PhSceneCompositeView.Gradient)
                    && (event.key === Qt.Key_Escape || event.key === Qt.Key_Return
                        || event.key === Qt.Key_Enter)) {
                sceneCompositeView.toolMode = PhSceneCompositeView.Select
                event.accepted = true
                return
            }
            // Drawing a path: Enter and Esc are done with it, and Backspace and
            // Ctrl+Z take its last point back. Without one Esc puts the pen
            // away.
            if (sceneCompositeView.toolMode === PhSceneCompositeView.Pen) {
                const drawing = sceneCompositeView.isDrawingPath()
                const enter = event.key === Qt.Key_Return || event.key === Qt.Key_Enter
                const undo = event.key === Qt.Key_Z
                             && event.modifiers === Qt.ControlModifier
                event.accepted = true
                if (drawing && (enter || event.key === Qt.Key_Escape))
                    sceneCompositeView.finishPath()
                else if (drawing && (undo || event.key === Qt.Key_Backspace
                                     || event.key === Qt.Key_Delete))
                    sceneCompositeView.takeBackPathPoint()
                else if (event.key === Qt.Key_Escape)
                    sceneCompositeView.toolMode = PhSceneCompositeView.Select
                else
                    event.accepted = false
                if (event.accepted)
                    return
            }
            // Dragging out a shape or a text: Esc lets go of it, and without
            // one it puts the tool away.
            if (sceneCompositeView.toolMode >= PhSceneCompositeView.Rectangle
                    && event.key === Qt.Key_Escape) {
                if (!sceneCompositeView.cancelDrawing())
                    sceneCompositeView.toolMode = PhSceneCompositeView.Select
                event.accepted = true
                return
            }
            // In Edit mode Delete and Ctrl+A are the shape's points'; the rest
            // of the edit keys act on the nodes in either mode.
            if (sceneCompositeView.toolMode === PhSceneCompositeView.Edit) {
                if (event.key === Qt.Key_Delete || event.key === Qt.Key_Backspace) {
                    sceneCompositeView.deleteEditSelection()
                    event.accepted = true
                    return
                }
                if (event.key === Qt.Key_A && (event.modifiers & Qt.ControlModifier)) {
                    sceneCompositeView.selectAllEditPoints()
                    event.accepted = true
                    return
                }
            }
            // With the gradient's handles there, Delete is its chosen colour's,
            // and never the layer's.
            if (sceneCompositeView.toolMode === PhSceneCompositeView.Gradient
                    && (event.key === Qt.Key_Delete || event.key === Qt.Key_Backspace)) {
                sceneCompositeView.deleteEditSelection()
                event.accepted = true
                return
            }
            if (editKeys.handle(event))
                return

            const drawn = panel.drawingTools.find(tool => tool.key !== 0 && tool.key === event.key)
            if (drawn && event.modifiers === Qt.NoModifier) {
                sceneCompositeView.toolMode = drawn.mode
                event.accepted = true
                return
            }

            if (event.key === Qt.Key_G && event.modifiers === Qt.NoModifier
                    && sceneCompositeView.selectionHasGradient) {
                sceneCompositeView.toolMode =
                    sceneCompositeView.toolMode === PhSceneCompositeView.Gradient
                    ? PhSceneCompositeView.Select : PhSceneCompositeView.Gradient
                event.accepted = true
                return
            }

            // Tab toggles Select <-> Edit (and leaves the others for Select).
            // Entering Edit needs something to edit; when there is nothing it
            // stays in Select rather than switching to an empty overlay.
            // Accepted either way, so Tab never walks the focus chain out of
            // the viewport.
            // Shift+Tab (Qt reports it as Backtab) toggles snapping, the way
            // Blender does. The modifier keys stay the per-drag escape hatch;
            // this is the switch you leave where you put it.
            if (event.key === Qt.Key_Backtab) {
                sceneCompositeView.snapEnabled = !sceneCompositeView.snapEnabled
                event.accepted = true
                return
            }

            if (event.key === Qt.Key_Tab) {
                if (sceneCompositeView.toolMode !== PhSceneCompositeView.Select)
                    sceneCompositeView.toolMode = PhSceneCompositeView.Select
                else if (sceneCompositeView.selectionEditable)
                    sceneCompositeView.toolMode = PhSceneCompositeView.Edit
                event.accepted = true
                return
            }

            // Arrow keys nudge the edited shape's selected points; Shift = fine.
            if (sceneCompositeView.toolMode !== PhSceneCompositeView.Edit)
                return
            var fine = (event.modifiers & Qt.ShiftModifier) !== 0
            var dx = 0, dy = 0
            if (event.key === Qt.Key_Left) dx = -1
            else if (event.key === Qt.Key_Right) dx = 1
            else if (event.key === Qt.Key_Up) dy = 1
            else if (event.key === Qt.Key_Down) dy = -1
            else return
            sceneCompositeView.nudgeEditSelection(dx, dy, fine)
            event.accepted = true
        }

        // Assets dropped here land where they are let go, in the canvas
        // under the cursor. While the drag is over the view the thing itself
        // is shown there (a drop preview), so the frame says "yes" and
        // nothing covers it.
        PhDropZone {
            anchors.fill: parent
            accepts: (descriptor) => sceneCompositeView.canDropItem(descriptor)
            acceptText: ""
            fillOnAccept: false
            rejectText: qsTr("Can't be added to a 2D scene")
            onHoverStarted: (descriptor, x, y) => sceneCompositeView.beginDropPreview(descriptor, x, y)
            onHoverMoved: (x, y) => sceneCompositeView.moveDropPreview(x, y)
            onHoverEnded: sceneCompositeView.endDropPreview()
            onItemDropped: (descriptor, drop) => {
                sceneCompositeView.dropItem(descriptor, drop.x, drop.y)
                sceneCompositeView.forceActiveFocus()
            }
        }
        // A drag that ends without reaching the view's own handlers (Esc
        // over another panel, a drop elsewhere) still takes the preview down.
        Connections {
            target: editor
            function onActiveDragChanged() {
                if (editor.activeDrag === "")
                    sceneCompositeView.endDropPreview()
            }
        }
    }
    PhMarqueeRect { area: sceneCompositeView.marqueeRect }
    ViewportTextBox { view: sceneCompositeView; z: 10 }

    // Zoom indicator
    Text {
        anchors.bottom: parent.bottom
        anchors.right: parent.right
        anchors.margins: 6
        text: Math.round(sceneCompositeView.viewZoom * 100) + "%"
        color: theme.color.viewport.overlayText
        font.pixelSize: theme.font.size.normal
    }

    // Playback of this panel's scene, at the foot between the readouts.
    ScenePlaybackBar {
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 6
        z: 5
        sceneId: sceneCompositeView.sceneId
    }

    // FPS readout: the scene's update rate, which is what drives every output.
    // The view's own redraw rate is not shown -- it renders on demand (nothing
    // for a still scene, 30 fps while an output is live), so it says nothing
    // about performance. Polled on a timer, not per frame: a FrameAnimation
    // keeps the window rendering every frame just to run, which made this panel
    // -- and with it the whole editor window -- redraw and present
    // continuously.
    Text {
        id: fpsText
        anchors.left: parent.left
        anchors.bottom: parent.bottom
        anchors.margins: 6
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
        onTriggered: fpsText.sceneFps = sceneCompositeView.sceneFps
    }

    // Tool mode (top-left). Select transforms the node; Edit edits whatever
    // shape it carries -- the viewport does not name warp or vector shape, the
    // node's own component decides which editor appears. Crop trims the
    // picture of an image or movie layer. Gradient has the handles of a
    // shape's gradients. Beside them, or below where there is no room, is what
    // draws something new.
    Flow {
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: viewControls.left
        anchors.margins: 6
        spacing: 6

        ViewportButtonGroup {
            ViewportToolButton {
                icon: "pointer"
                label: qsTr("Select (Tab)")
                checked: sceneCompositeView.toolMode === PhSceneCompositeView.Select
                onTapped: sceneCompositeView.toolMode = PhSceneCompositeView.Select
            }
            ViewportToolButton {
                icon: "edit"
                label: sceneCompositeView.selectionEditable
                       ? qsTr("Edit (Tab)")
                       : qsTr("This node has no editable shape")
                active: sceneCompositeView.selectionEditable
                checked: sceneCompositeView.toolMode === PhSceneCompositeView.Edit
                onTapped: sceneCompositeView.toolMode = PhSceneCompositeView.Edit
            }
            ViewportToolButton {
                icon: "crop"
                label: sceneCompositeView.selectionCroppable
                       ? qsTr("Crop (double-click the picture)")
                       : qsTr("Only an image or movie layer can be cropped")
                active: sceneCompositeView.selectionCroppable
                checked: sceneCompositeView.toolMode === PhSceneCompositeView.Crop
                // Pressed again, it is done -- the way the picture's own
                // double-click toggles it.
                onTapped: sceneCompositeView.toolMode =
                          sceneCompositeView.toolMode === PhSceneCompositeView.Crop
                          ? PhSceneCompositeView.Select : PhSceneCompositeView.Crop
            }
            ViewportToolButton {
                icon: "gradient"
                label: sceneCompositeView.selectionHasGradient
                       ? qsTr("Gradient (G) — drag its ends and colours, double-click its line for a new colour or a colour to change it, Delete takes one away")
                       : qsTr("Only a shape or a text with a gradient has one to move")
                active: sceneCompositeView.selectionHasGradient
                checked: sceneCompositeView.toolMode === PhSceneCompositeView.Gradient
                onTapped: sceneCompositeView.toolMode =
                          sceneCompositeView.toolMode === PhSceneCompositeView.Gradient
                          ? PhSceneCompositeView.Select : PhSceneCompositeView.Gradient
            }
        }

        ViewportButtonGroup {
            Repeater {
                model: panel.drawingTools
                delegate: ViewportToolButton {
                    required property var modelData
                    objectName: "draw-" + modelData.icon
                    icon: modelData.icon
                    label: modelData.label
                    checked: sceneCompositeView.toolMode === modelData.mode
                    onTapped: {
                        sceneCompositeView.toolMode = checked
                            ? PhSceneCompositeView.Select : modelData.mode
                        // Its keys work from the button on.
                        sceneCompositeView.forceActiveFocus()
                    }
                }
            }
        }
    }

    // View controls (top-right). Snapping sits next to the home button rather
    // than with Select/Edit: it is not a tool, it is how the viewport behaves
    // while you use whichever tool you picked.
    Row {
        id: viewControls
        anchors.top: parent.top
        anchors.right: parent.right
        anchors.margins: 6
        spacing: 6

        ViewportButtonGroup {
            ViewportCaptureButton { view: sceneCompositeView }
        }

        ViewportButtonGroup {
            // The scene holds the switch, so it means the same thing to a
            // move, a resize, a warp point and a shape point. Ctrl (Alt while
            // editing a shape) stays the way to skip it for one drag without
            // touching this.
            ViewportToolButton {
                icon: "magnet"
                label: qsTr("Snap to canvas, layer centres and guides (Shift+Tab)")
                checked: sceneCompositeView.snapEnabled
                onTapped: sceneCompositeView.snapEnabled = !sceneCompositeView.snapEnabled
            }

            ViewportToolButton {
                icon: "home"
                label: qsTr("Frame everything")
                onTapped: sceneCompositeView.resetView()
            }
        }
    }

    ViewportCaptureFrame { view: sceneCompositeView }

    // Navigation tools: a block of their own down the right edge, clear of
    // the view controls above. Press and drag off the button: up / down
    // zooms, any direction pans. They start where the 3D viewport has them
    // (under its 84 px axis gizmo), so the hand is in the same place whichever
    // kind of scene is open.
    ViewportButtonGroup {
        anchors.top: parent.top
        anchors.right: parent.right
        anchors.topMargin: 6 + 84 + 4
        anchors.rightMargin: 6
        vertical: true

        ViewportNavButton {
            view: sceneCompositeView
            tool: PhSceneCompositeView.Zoom
            icon: "zoom-in"
            toolTip: qsTr("Zoom — drag up or down")
        }
        ViewportNavButton {
            view: sceneCompositeView
            tool: PhSceneCompositeView.Pan
            icon: "hand-stop"
            toolTip: qsTr("Pan — drag")
        }
    }
}
