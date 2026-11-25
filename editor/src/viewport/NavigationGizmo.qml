pragma ComponentBehavior: Bound

import QtQuick
import Phantom 1.0

// Blender-style navigation gizmo. Shows the six world axes as colored balls
// oriented by the current camera; clicking a ball snaps to that vantage and
// dragging anywhere orbits the view. All 3D projection is done in C++
// (view.navGizmoAxes()); this item only places balls at the returned
// screen-space directions.
Item {
    id: root

    // The PhScene3dView this gizmo drives.
    property var view: null

    implicitWidth: 84
    implicitHeight: 84

    readonly property real cx: width / 2
    readonly property real cy: height / 2
    readonly property real posBallR: 9
    readonly property real negBallR: 6
    readonly property real ringR: width / 2 - posBallR - 2

    property var axes: []
    property int hoveredIndex: -1

    function refresh() {
        axes = view ? view.navGizmoAxes() : []
        lines.requestPaint()
        // A gesture turns the view under a cursor that stays where it is.
        if (mouse.containsMouse && !mouse.pressed)
            hoveredIndex = hitTest(mouse.mouseX, mouse.mouseY)
    }

    // Screen position of an axis entry.
    function axisX(a) { return cx + a.nx * ringR }
    function axisY(a) { return cy - a.ny * ringR }

    // Nearest ball under a point (front-most wins), or -1.
    function hitTest(mx, my) {
        var best = -1
        var bestDepth = 2
        for (var i = 0; i < axes.length; i++) {
            var a = axes[i]
            var r = a.positive ? posBallR : negBallR
            var dx = mx - axisX(a)
            var dy = my - axisY(a)
            if (dx * dx + dy * dy <= (r + 2) * (r + 2) && a.depth < bestDepth) {
                best = i
                bestDepth = a.depth
            }
        }
        return best
    }

    Component.onCompleted: refresh()
    onViewChanged: refresh()

    // Blender-style hover backdrop: a translucent white disc shown while the
    // gizmo is hovered and kept up for the whole duration of an orbit drag.
    Rectangle {
        anchors.fill: parent
        radius: width / 2
        z: -200
        color: theme.color.viewport.gizmoLabel
        opacity: (mouse.containsMouse || mouse.dragging) ? 0.12 : 0.0
        Behavior on opacity { NumberAnimation { duration: 120 } }
    }

    Connections {
        target: root.view
        function onCameraStateChanged() { root.refresh() }
    }

    // Axis lines (behind the balls).
    Canvas {
        id: lines
        anchors.fill: parent
        z: -100
        onPaint: {
            var ctx = getContext("2d")
            ctx.reset()
            ctx.lineWidth = 2
            for (var i = 0; i < root.axes.length; i++) {
                var a = root.axes[i]
                if (!a.positive)
                    continue
                ctx.strokeStyle = a.color
                ctx.globalAlpha = 0.35 + 0.65 * (1 - (a.depth + 1) / 2)
                ctx.beginPath()
                ctx.moveTo(root.cx, root.cy)
                ctx.lineTo(root.axisX(a), root.axisY(a))
                ctx.stroke()
            }
        }
    }

    Repeater {
        model: root.axes
        delegate: Rectangle {
            id: ball
            required property var modelData
            required property int index

            readonly property real r: modelData.positive ? root.posBallR : root.negBallR
            readonly property bool hovered: root.hoveredIndex === index

            width: r * 2
            height: r * 2
            radius: r
            x: root.axisX(modelData) - r
            y: root.axisY(modelData) - r
            // Front balls draw on top of back ones.
            z: -modelData.depth
            opacity: 0.4 + 0.6 * (1 - (modelData.depth + 1) / 2)

            color: modelData.positive || hovered ? modelData.color : "transparent"
            border.color: modelData.color
            border.width: modelData.positive ? 0 : 2

            Text {
                anchors.centerIn: parent
                visible: ball.modelData.positive
                text: ball.modelData.label
                color: theme.color.viewport.gizmoBackground
                font.pixelSize: theme.font.size.small
                font.bold: true
            }
        }
    }

    MouseArea {
        id: mouse
        anchors.fill: parent
        hoverEnabled: true

        property real pressX: 0
        property real pressY: 0
        property bool dragging: false
        property int pressedIndex: -1

        onPositionChanged: (mouse) => {
            if (!pressed) {
                root.hoveredIndex = root.hitTest(mouse.x, mouse.y)
                return
            }
            if (!dragging &&
                Math.abs(mouse.x - pressX) + Math.abs(mouse.y - pressY) > 4) {
                dragging = true
                if (root.view)
                    root.view.beginNavOrbit()
            }
            if (dragging && root.view)
                root.view.navOrbit(mouse.x - pressX, mouse.y - pressY)
        }

        onPressed: (mouse) => {
            pressX = mouse.x
            pressY = mouse.y
            dragging = false
            pressedIndex = root.hitTest(mouse.x, mouse.y)
        }

        onReleased: (mouse) => {
            if (!dragging && pressedIndex >= 0 && root.view)
                root.view.setViewPreset(root.axes[pressedIndex].preset)
            dragging = false
        }

        onExited: root.hoveredIndex = -1
    }
}
