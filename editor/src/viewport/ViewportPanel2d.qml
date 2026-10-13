import QtQuick
import QtQuick.Controls
import "../common/controls"
import Phantom 1.0

Rectangle {
    color: theme.color.viewport.background

    PhScene2dView {
        id: scene2dView
        objectName: "sceneView"
        anchors.fill: parent
        focus: true

        ViewportEditKeys { id: editKeys; view: scene2dView }

        Keys.onPressed: (event) => {
            // In Edit mode Delete and Ctrl+A are the shape's points'; the rest
            // of the edit keys act on the nodes in either mode.
            if (scene2dView.toolMode === PhScene2dView.Edit) {
                if (event.key === Qt.Key_Delete || event.key === Qt.Key_Backspace) {
                    scene2dView.deleteEditSelection()
                    event.accepted = true
                    return
                }
                if (event.key === Qt.Key_A && (event.modifiers & Qt.ControlModifier)) {
                    scene2dView.selectAllEditPoints()
                    event.accepted = true
                    return
                }
            }
            if (editKeys.handle(event))
                return

            // Tab toggles Select <-> Edit. Entering Edit needs something to
            // edit; when there is nothing it stays in Select rather than
            // switching to an empty overlay. Accepted either way, so Tab never
            // walks the focus chain out of the viewport.
            // Shift+Tab (Qt reports it as Backtab) toggles snapping, the way
            // Blender does. The modifier keys stay the per-drag escape hatch;
            // this is the switch you leave where you put it.
            if (event.key === Qt.Key_Backtab) {
                scene2dView.snapEnabled = !scene2dView.snapEnabled
                event.accepted = true
                return
            }

            if (event.key === Qt.Key_Tab) {
                if (scene2dView.toolMode === PhScene2dView.Edit)
                    scene2dView.toolMode = PhScene2dView.Select
                else if (scene2dView.selectionEditable)
                    scene2dView.toolMode = PhScene2dView.Edit
                event.accepted = true
                return
            }

            // Arrow keys nudge the edited shape's selected points; Shift = fine.
            if (scene2dView.toolMode !== PhScene2dView.Edit)
                return
            var fine = (event.modifiers & Qt.ShiftModifier) !== 0
            var dx = 0, dy = 0
            if (event.key === Qt.Key_Left) dx = -1
            else if (event.key === Qt.Key_Right) dx = 1
            else if (event.key === Qt.Key_Up) dy = 1
            else if (event.key === Qt.Key_Down) dy = -1
            else return
            scene2dView.nudgeEditSelection(dx, dy, fine)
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
    PhMarqueeRect { area: scene2dView.marqueeRect }

    // Zoom indicator
    Text {
        anchors.bottom: parent.bottom
        anchors.right: parent.right
        anchors.margins: 6
        text: Math.round(scene2dView.viewZoom * 100) + "%"
        color: theme.color.viewport.overlayText
        font.pixelSize: theme.font.size.normal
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
        onTriggered: fpsText.sceneFps = scene2dView.sceneFps
    }

    // Small toggle/momentary button used across the 2D viewport toolbar. Shows
    // `icon` when set (a bundled Tabler name, tools/icon/add.py), else `label`.
    component ToolBtn: Rectangle {
        id: btn
        property string label: ""
        property string icon: ""
        property bool checked: false
        // Shown dimmed and ignoring taps, rather than Item.enabled: false --
        // a disabled item gets no hover, and the tooltip is where an icon
        // button says why it is unavailable.
        property bool active: true
        signal tapped()
        // The icon tints with the same tokens as the label, so checked and
        // disabled states stay in step with the text buttons.
        readonly property color contentColor: btn.checked
                ? theme.color.viewport.textChecked
                : theme.color.viewport.text
        // The 3D viewport's buttons are this size; the two panels sit side by
        // side, so their controls read as one set.
        implicitWidth: btn.icon !== "" ? 26 : Math.max(26, btnText.implicitWidth + 16)
        implicitHeight: 26
        radius: 3
        opacity: btn.active ? 1.0 : 0.4
        color: checked ? theme.color.viewport.buttonChecked
                        : (btnArea.containsMouse ? theme.color.viewport.buttonHover
                                                 : theme.color.viewport.button)
        border.color: checked ? theme.color.viewport.borderChecked
                               : theme.color.viewport.border
        border.width: 1
        // An icon button keeps its label as the tooltip, so the mode and its
        // shortcut stay discoverable without widening the toolbar.
        PhToolTip {
            hovered: btnArea.containsMouse
            text: btn.icon !== "" ? btn.label : ""
        }
        Text {
            id: btnText
            visible: btn.icon === ""
            anchors.centerIn: parent
            text: btn.label
            color: btn.contentColor
            font.pixelSize: theme.font.size.normal
        }
        Image {
            visible: btn.icon !== ""
            anchors.centerIn: parent
            sourceSize: Qt.size(16, 16)
            smooth: true
            source: btn.icon === "" ? "" : "image://phicon/" + btn.icon
                    + "?color=" + encodeURIComponent(btn.contentColor)
        }
        MouseArea {
            id: btnArea
            anchors.fill: parent
            hoverEnabled: true
            onClicked: if (btn.active) btn.tapped()
        }
    }

    // Tool mode (top-left). Select transforms the node; Edit edits whatever
    // shape it carries -- the viewport does not name warp or vector shape, the
    // node's own component decides which editor appears.
    Row {
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.margins: 6
        spacing: 4

        ToolBtn {
            icon: "pointer"
            label: qsTr("Select (Tab)")
            checked: scene2dView.toolMode === PhScene2dView.Select
            onTapped: scene2dView.toolMode = PhScene2dView.Select
        }
        ToolBtn {
            icon: "edit"
            label: scene2dView.selectionEditable
                   ? qsTr("Edit (Tab)")
                   : qsTr("This node has no editable shape")
            active: scene2dView.selectionEditable
            checked: scene2dView.toolMode === PhScene2dView.Edit
            onTapped: scene2dView.toolMode = PhScene2dView.Edit
        }
    }

    // View controls (top-right). Snapping sits next to the home button rather
    // than with Select/Edit: it is not a tool, it is how the viewport behaves
    // while you use whichever tool you picked.
    Row {
        anchors.top: parent.top
        anchors.right: parent.right
        anchors.margins: 6
        spacing: 4

        // The scene holds the switch, so it means the same thing to a move, a
        // resize, a warp point and a shape point. Ctrl (Alt while editing a
        // shape) stays the way to skip it for one drag without touching this.
        ToolBtn {
            icon: "magnet"
            label: qsTr("Snap to canvas, layer centres and guides (Shift+Tab)")
            checked: scene2dView.snapEnabled
            onTapped: scene2dView.snapEnabled = !scene2dView.snapEnabled
        }

        ToolBtn {
            label: "⌂"
            onTapped: scene2dView.resetView()
        }
    }

    // Navigation tools: a block of their own down the right edge, clear of
    // the view controls above. Press and drag off the button: up / down
    // zooms, any direction pans. They start where the 3D viewport has them
    // (under its 84 px axis gizmo), so the hand is in the same place whichever
    // kind of scene is open.
    Column {
        anchors.top: parent.top
        anchors.right: parent.right
        anchors.topMargin: 6 + 84 + 4
        anchors.rightMargin: 6
        spacing: 4

        ViewportNavButton {
            view: scene2dView
            tool: PhScene2dView.Zoom
            icon: "zoom-in"
            toolTip: qsTr("Zoom — drag up or down")
        }
        ViewportNavButton {
            view: scene2dView
            tool: PhScene2dView.Pan
            icon: "hand-stop"
            toolTip: qsTr("Pan — drag")
        }
    }
}
