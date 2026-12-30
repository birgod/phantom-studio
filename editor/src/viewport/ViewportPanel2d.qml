import QtQuick
import QtQuick.Controls
import PhantomEditor
import Phantom 1.0

// The editor's view of a 2D scene: select, move / turn / stretch with the
// gizmo, pan and zoom, and drop textures in as sprites where they are let go.
Rectangle {
    color: theme.color.viewport.background

    PhScene2dView {
        id: scene2dView
        objectName: "sceneView"
        anchors.fill: parent
        backgroundColor: theme.color.viewport.background
        focus: true

        ViewportEditKeys { id: editKeys; view: scene2dView }

        Keys.onPressed: (event) => {
            // Taken by the scene: every key is its input, none an edit.
            if (scene2dView.inputCaptured)
                return
            editKeys.handle(event)
        }

        PhDropZone {
            anchors.fill: parent
            accepts: (descriptor) => scene2dView.canDropItem(descriptor)
            rejectText: qsTr("Can't be added to a 2D scene")
            onItemDropped: (descriptor, drop) => {
                scene2dView.dropItem(descriptor, drop.x, drop.y)
                scene2dView.forceActiveFocus()
            }
        }
    }
    PhMarqueeRect { area: scene2dView.marqueeRect }

    ViewportGizmoModes {
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.margins: 6
        view: scene2dView
    }

    // How many pixels one world unit is drawn as.
    Text {
        anchors.bottom: parent.bottom
        anchors.right: parent.right
        anchors.margins: 6
        text: scene2dView.viewScale.toFixed(scene2dView.viewScale < 10 ? 2 : 0)
              + " px / unit"
        color: theme.color.viewport.overlayText
        font.pixelSize: theme.font.size.normal
    }

    // Playback of this panel's scene, at the foot between the readouts.
    ScenePlaybackBar {
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 6
        z: 5
        sceneId: scene2dView.sceneId
    }

    // The scene's update rate, polled rather than read per frame (see the
    // Composite viewport).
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

    Row {
        anchors.top: parent.top
        anchors.right: parent.right
        anchors.margins: 6
        spacing: 6

        ViewportButtonGroup {
            ViewportCaptureButton { view: scene2dView }
        }
        ViewportButtonGroup {
            ViewportToolButton {
                icon: "home"
                label: qsTr("Frame everything")
                onTapped: scene2dView.resetView()
            }
        }
    }

    ViewportCaptureFrame { view: scene2dView }

    // Where the other viewports have them (under the 3D view's axis gizmo).
    ViewportButtonGroup {
        anchors.top: parent.top
        anchors.right: parent.right
        anchors.topMargin: 6 + 84 + 4
        anchors.rightMargin: 6
        vertical: true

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
