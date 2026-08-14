import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../common/controls"

// Where each output lands on its target, drawn instead of typed.
//
// The numbers are the same eight the Output panel edits; what this adds is the
// one thing a list cannot show -- how the rectangles sit next to each other. A
// video wall is a statement about adjacency, and adjacency is invisible in a
// column of sliders.
Rectangle {
    id: panel
    color: theme.color.background
    enabled: editorState.projectOpen

    property int targetIndex: 0
    property string selected: ""
    // Snap to the target's edges, its middle, and to other rects' edges: the
    // arrangements people actually want are the aligned ones.
    property bool snap: true
    readonly property real snapDistance: 0.012

    readonly property var currentTarget:
        targetIndex >= 0 && targetIndex < outputModel.targets.length
            ? outputModel.targets[targetIndex] : null

    Rectangle {
        anchors.fill: parent
        z: 100
        visible: !editorState.projectOpen
        color: theme.color.background
        Text { anchors.centerIn: parent; text: "No project open"
               color: theme.color.textDisabled; font.pixelSize: theme.font.size.normal }
    }

    // Nearest snap candidate to `value`, or the value itself when nothing is
    // near. Candidates are the target's own guides plus every edge of the other
    // rectangles, which is what makes two tiles meet exactly.
    function snapped(value, skipName, useX) {
        if (!snap || !currentTarget)
            return value
        var best = value
        var bestDistance = snapDistance
        var candidates = [0.0, 0.5, 1.0]
        var rects = currentTarget.rects
        for (var i = 0; i < rects.length; ++i) {
            if (rects[i].name === skipName)
                continue
            if (useX) {
                candidates.push(rects[i].dstX)
                candidates.push(rects[i].dstX + rects[i].dstW)
            } else {
                candidates.push(rects[i].dstY)
                candidates.push(rects[i].dstY + rects[i].dstH)
            }
        }
        for (var c = 0; c < candidates.length; ++c) {
            var distance = Math.abs(candidates[c] - value)
            if (distance < bestDistance) {
                bestDistance = distance
                best = candidates[c]
            }
        }
        return best
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 4
        spacing: 4

        RowLayout {
            Layout.fillWidth: true

            Text {
                text: "Mapping"
                color: theme.color.text
                font.pixelSize: theme.font.size.medium
                font.bold: true
            }

            PhComboBox {
                id: targetPicker
                Layout.preferredWidth: 220
                model: {
                    var names = []
                    for (var i = 0; i < outputModel.targets.length; ++i)
                        names.push(outputModel.targets[i].label)
                    return names
                }
                currentIndex: panel.targetIndex
                onActivated: (index) => { panel.targetIndex = index; panel.selected = "" }
            }

            Item { Layout.fillWidth: true }

            PhToolButton {
                text: panel.snap ? "Snap ✓" : "Snap"
                implicitWidth: 56; implicitHeight: 22
                onClicked: panel.snap = !panel.snap
            }
        }

        // The target surface. Kept at the screen's aspect so a rectangle here
        // has the shape it will have there.
        Item {
            id: stage
            Layout.fillWidth: true
            Layout.fillHeight: true

            readonly property real aspect: panel.currentTarget
                ? panel.currentTarget.aspect : 16 / 9
            readonly property real surfaceWidth:
                Math.min(width - 16, (height - 16) * aspect)
            readonly property real surfaceHeight: surfaceWidth / aspect

            Text {
                anchors.centerIn: parent
                visible: !panel.currentTarget
                text: "No outputs defined"
                color: theme.color.textDisabled
                font.pixelSize: theme.font.size.normal
            }

            Rectangle {
                id: surface
                anchors.centerIn: parent
                width: stage.surfaceWidth
                height: stage.surfaceHeight
                visible: panel.currentTarget !== null
                color: theme.color.surfaceAlt
                border.color: theme.color.border
                border.width: 1

                // Middle guides, so centring something is visible rather than
                // arithmetic.
                Rectangle {
                    x: parent.width / 2; y: 0; width: 1; height: parent.height
                    color: theme.color.border; opacity: 0.5
                }
                Rectangle {
                    x: 0; y: parent.height / 2; width: parent.width; height: 1
                    color: theme.color.border; opacity: 0.5
                }

                Repeater {
                    model: panel.currentTarget ? panel.currentTarget.rects : []

                    delegate: Item {
                        id: cell
                        required property var modelData
                        readonly property bool isSelected:
                            panel.selected === modelData.name

                        x: modelData.dstX * surface.width
                        y: modelData.dstY * surface.height
                        width: Math.max(4, modelData.dstW * surface.width)
                        height: Math.max(4, modelData.dstH * surface.height)

                        // Push the rect back in normalized terms. Everything
                        // below moves this item and then calls here, so the
                        // engine and the drawing never disagree about units.
                        function commitRect(nx, ny, nw, nh) {
                            outputModel.setDstRect(modelData.name,
                                                   Math.max(0, Math.min(1, nx)),
                                                   Math.max(0, Math.min(1, ny)),
                                                   Math.max(0.01, Math.min(1, nw)),
                                                   Math.max(0.01, Math.min(1, nh)))
                        }
                        function commitFromGeometry() {
                            commitRect(x / surface.width, y / surface.height,
                                       width / surface.width,
                                       height / surface.height)
                        }

                        Rectangle {
                            anchors.fill: parent
                            color: cell.isSelected ? theme.color.accent
                                                   : theme.color.surface
                            opacity: cell.isSelected ? 0.35 : 0.25
                            border.color: modelData.live ? theme.color.accent
                                                         : theme.color.textDisabled
                            border.width: cell.isSelected ? 2 : 1
                        }

                        Text {
                            anchors.centerIn: parent
                            width: parent.width - 8
                            horizontalAlignment: Text.AlignHCenter
                            elide: Text.ElideRight
                            text: cell.modelData.name
                            color: theme.color.text
                            font.pixelSize: theme.font.size.small
                        }

                        MouseArea {
                            anchors.fill: parent
                            drag.target: cell
                            drag.minimumX: 0
                            drag.minimumY: 0
                            drag.maximumX: surface.width - cell.width
                            drag.maximumY: surface.height - cell.height
                            cursorShape: Qt.SizeAllCursor

                            onPressed: {
                                panel.selected = cell.modelData.name
                                outputModel.beginEdit()
                            }
                            onPositionChanged: {
                                if (!drag.active)
                                    return
                                // Snapping is applied to the leading edges, then
                                // the size is kept -- dragging must never resize.
                                var nx = panel.snapped(cell.x / surface.width,
                                                       cell.modelData.name, true)
                                var ny = panel.snapped(cell.y / surface.height,
                                                       cell.modelData.name, false)
                                cell.commitRect(nx, ny,
                                                cell.width / surface.width,
                                                cell.height / surface.height)
                            }
                            onReleased: outputModel.endEdit()
                        }

                        // Bottom-right handle: the one corner that resizes
                        // without also moving the rect, so a drag reads as one
                        // gesture rather than two.
                        Rectangle {
                            width: 10; height: 10
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            color: theme.color.accent
                            visible: cell.isSelected

                            MouseArea {
                                anchors.fill: parent
                                anchors.margins: -4
                                cursorShape: Qt.SizeFDiagCursor
                                property real startW: 0
                                property real startH: 0
                                property point origin

                                onPressed: (mouse) => {
                                    startW = cell.width
                                    startH = cell.height
                                    origin = mapToItem(surface, mouse.x, mouse.y)
                                    outputModel.beginEdit()
                                }
                                onPositionChanged: (mouse) => {
                                    if (!pressed)
                                        return
                                    var here = mapToItem(surface, mouse.x, mouse.y)
                                    var w = startW + (here.x - origin.x)
                                    var h = startH + (here.y - origin.y)
                                    var right = panel.snapped(
                                        (cell.x + w) / surface.width,
                                        cell.modelData.name, true)
                                    var bottom = panel.snapped(
                                        (cell.y + h) / surface.height,
                                        cell.modelData.name, false)
                                    cell.commitRect(cell.x / surface.width,
                                                    cell.y / surface.height,
                                                    right - cell.x / surface.width,
                                                    bottom - cell.y / surface.height)
                                }
                                onReleased: outputModel.endEdit()
                            }
                        }
                    }
                }
            }
        }

        // Numbers for the selected rect. The picture is for arranging; exact
        // values still have to be typeable.
        RowLayout {
            Layout.fillWidth: true
            visible: panel.selected !== ""
            spacing: 8

            Text {
                text: panel.selected
                color: theme.color.text
                font.pixelSize: theme.font.size.small
            }
            Item { Layout.fillWidth: true }
            PhToolButton {
                text: "Fill target"
                implicitWidth: 74; implicitHeight: 22
                onClicked: {
                    outputModel.setDstRect(panel.selected, 0, 0, 1, 1)
                    outputModel.endEdit()
                }
            }
            PhToolButton {
                text: "Left half"
                implicitWidth: 68; implicitHeight: 22
                onClicked: {
                    outputModel.setDstRect(panel.selected, 0, 0, 0.5, 1)
                    outputModel.endEdit()
                }
            }
            PhToolButton {
                text: "Right half"
                implicitWidth: 72; implicitHeight: 22
                onClicked: {
                    outputModel.setDstRect(panel.selected, 0.5, 0, 0.5, 1)
                    outputModel.endEdit()
                }
            }
        }
    }
}
