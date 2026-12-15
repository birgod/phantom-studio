import QtQuick
import PhantomEditor
import QtQuick.Controls

// A navigation tool in the manner of Blender's viewport buttons: pressing it
// is entering the tool, so one plain left drag that starts here and carries on
// over the view moves the view, and letting go leaves the tool. Nothing about
// it needs a middle button, a wheel or a modifier key, which is what a remote
// desktop tends not to deliver.
Rectangle {
    id: root

    // What this button drives: anything with beginNavDrag(tool) /
    // navDrag(dx, dy) / endNavDrag() — a PhSceneView (tool is PhSceneView.Pan /
    // Zoom, reached through the concrete view type) or the graph panel.
    property var view: null
    property int tool: 0
    property string icon: ""
    property string toolTip: ""

    readonly property bool dragging: area.pressed

    implicitWidth: 26
    implicitHeight: 26
    // Flat and round, like ViewportToolButton: the group draws the base.
    radius: height / 2
    color: root.dragging ? theme.color.viewport.buttonChecked
         : area.containsMouse ? theme.color.viewport.buttonHover
                              : "transparent"
    border.color: theme.color.viewport.borderChecked
    border.width: root.dragging ? 1 : 0

    PhToolTip {
        hovered: area.containsMouse
        when: !root.dragging
        text: root.toolTip
    }

    Image {
        anchors.centerIn: parent
        sourceSize: Qt.size(16, 16)
        smooth: true
        source: "image://phicon/" + root.icon + "?color="
                + encodeURIComponent(root.dragging
                                     ? theme.color.viewport.textChecked
                                     : theme.color.viewport.text)
    }

    MouseArea {
        id: area
        anchors.fill: parent
        hoverEnabled: true
        acceptedButtons: Qt.LeftButton
        // The drag belongs to this button until release, wherever it goes.
        preventStealing: true

        property real pressX: 0
        property real pressY: 0

        onPressed: (mouse) => {
            pressX = mouse.x
            pressY = mouse.y
            if (root.view)
                root.view.beginNavDrag(root.tool)
        }
        onPositionChanged: (mouse) => {
            if (pressed && root.view)
                root.view.navDrag(mouse.x - pressX, mouse.y - pressY)
        }
        onReleased: if (root.view) root.view.endNavDrag()
        onCanceled: if (root.view) root.view.endNavDrag()
    }
}
