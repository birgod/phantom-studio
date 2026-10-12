import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../common/controls"

// The open scenes, laid out the way pictures flow between them, and what each
// output receives. A scene sits one column right of the scenes it draws with;
// an arrow is solid where the downstream scene waits for its source's step and
// dashed where it takes the latest picture (the reason is on hover).
Rectangle {
    id: root
    color: theme.color.background
    enabled: editorState.projectOpen

    readonly property int nodeWidth: 168
    readonly property int nodeHeight: 52
    readonly property int columnGap: 120
    readonly property int rowGap: 24
    readonly property int margin: 16

    function nodeX(column) { return margin + column * (nodeWidth + columnGap) }
    function nodeY(row) { return margin + row * (nodeHeight + rowGap) }
    function sceneById(id) {
        const scenes = sceneFlowModel.scenes
        for (let i = 0; i < scenes.length; ++i)
            if (scenes[i].id === id)
                return scenes[i]
        return null
    }
    function ms(value) { return value.toFixed(1) + " ms" }

    Rectangle {
        anchors.fill: parent
        z: 100
        visible: !editorState.projectOpen
        color: theme.color.background
        Text { anchors.centerIn: parent; text: "No project open"
               color: theme.color.textDisabled; font.pixelSize: theme.font.size.normal }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 4
        spacing: 4

        RowLayout {
            Layout.fillWidth: true
            Text {
                text: "Scene Flow"
                color: theme.color.text
                font.pixelSize: theme.font.size.medium
                font.bold: true
            }
            Text {
                text: "solid: waits for its source · dashed: takes the latest picture"
                color: theme.color.textMuted
                font.pixelSize: theme.font.size.small
                Layout.leftMargin: 8
            }
            Item { Layout.fillWidth: true }
            PhToolButton {
                text: "Reset Stats"
                implicitWidth: 84; implicitHeight: 22
                onClicked: sceneFlowModel.resetStats()
            }
        }

        // ── The graph ────────────────────────────────────────────────────────
        Flickable {
            id: graph
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 120
            clip: true
            contentWidth: Math.max(width, root.nodeX(Math.max(1, sceneFlowModel.columns)) + root.margin)
            contentHeight: {
                let rows = 1
                for (const scene of sceneFlowModel.scenes)
                    rows = Math.max(rows, scene.row + 1)
                return Math.max(height, root.nodeY(rows) + root.margin)
            }
            ScrollBar.vertical: PhScrollBar {}
            ScrollBar.horizontal: PhScrollBar {}

            Text {
                visible: sceneFlowModel.scenes.length === 0
                anchors.centerIn: parent
                text: "No scenes are open"
                color: theme.color.textDisabled
                font.pixelSize: theme.font.size.normal
            }

            Canvas {
                id: arrows
                width: graph.contentWidth
                height: graph.contentHeight
                onPaint: {
                    const ctx = getContext("2d")
                    ctx.reset()
                    ctx.lineWidth = 1.5
                    ctx.font = theme.font.size.small + "px sans-serif"
                    for (const edge of sceneFlowModel.edges) {
                        const from = root.sceneById(edge.from)
                        const to = root.sceneById(edge.to)
                        if (!from || !to)
                            continue
                        const x1 = root.nodeX(from.column) + root.nodeWidth
                        const y1 = root.nodeY(from.row) + root.nodeHeight / 2
                        const x2 = root.nodeX(to.column)
                        const y2 = root.nodeY(to.row) + root.nodeHeight / 2
                        // A loop runs right to left; bow it below the nodes
                        // so it does not lie across them.
                        const bend = x2 > x1 ? (x2 - x1) / 2 : -root.nodeHeight
                        ctx.strokeStyle = edge.wait ? theme.color.accent : theme.color.textMuted
                        ctx.fillStyle = ctx.strokeStyle
                        ctx.setLineDash(edge.wait ? [] : [5, 4])
                        ctx.beginPath()
                        ctx.moveTo(x1, y1)
                        if (x2 > x1)
                            ctx.bezierCurveTo(x1 + bend, y1, x2 - bend, y2, x2, y2)
                        else
                            ctx.bezierCurveTo(x1 + root.columnGap / 2, y1 + root.nodeHeight * 1.5,
                                              x2 - root.columnGap / 2, y2 + root.nodeHeight * 1.5,
                                              x2, y2)
                        ctx.stroke()
                        ctx.setLineDash([])
                        // Arrowhead into the downstream scene.
                        ctx.beginPath()
                        ctx.moveTo(x2, y2)
                        ctx.lineTo(x2 - 8, y2 - 4)
                        ctx.lineTo(x2 - 8, y2 + 4)
                        ctx.closePath()
                        ctx.fill()
                        // What carries it, halfway along.
                        ctx.fillStyle = theme.color.textMuted
                        ctx.fillText(edge.kind + ": " + edge.via,
                                     (x1 + x2) / 2 - 40, (y1 + y2) / 2 - 6)
                    }
                }
                Connections {
                    target: sceneFlowModel
                    function onChanged() { arrows.requestPaint() }
                }
                Connections {
                    target: theme
                    function onChanged() { arrows.requestPaint() }
                }
                Component.onCompleted: requestPaint()
            }

            // Hover targets for the reason a dashed arrow takes the latest
            // picture: the label position, where the eye already is.
            Repeater {
                model: sceneFlowModel.edges
                delegate: Item {
                    readonly property var from: root.sceneById(modelData.from)
                    readonly property var to: root.sceneById(modelData.to)
                    visible: from !== null && to !== null && !modelData.wait
                    x: visible ? (root.nodeX(from.column) + root.nodeWidth + root.nodeX(to.column)) / 2 - 44 : 0
                    y: visible ? (root.nodeY(from.row) + root.nodeY(to.row) + root.nodeHeight) / 2 - 20 : 0
                    width: 120; height: 20
                    MouseArea { id: reasonHover; anchors.fill: parent; hoverEnabled: true }
                    PhToolTip {
                        hovered: reasonHover.containsMouse
                        text: "Takes the latest picture: " + modelData.reason
                    }
                }
            }

            Repeater {
                model: sceneFlowModel.scenes
                delegate: Rectangle {
                    x: root.nodeX(modelData.column)
                    y: root.nodeY(modelData.row)
                    width: root.nodeWidth
                    height: root.nodeHeight
                    radius: 4
                    color: theme.color.surface
                    border.color: theme.color.border
                    border.width: 1

                    ColumnLayout {
                        anchors.fill: parent
                        anchors.margins: 6
                        spacing: 2
                        Text {
                            text: modelData.name
                            color: theme.color.text
                            font.pixelSize: theme.font.size.normal
                            font.bold: true
                            elide: Text.ElideRight
                            Layout.fillWidth: true
                        }
                        Text {
                            text: modelData.type + " · " + modelData.fps.toFixed(2) + " fps"
                                  + (modelData.waitForSources ? "" : " · never waits")
                            color: theme.color.textMuted
                            font.pixelSize: theme.font.size.small
                            elide: Text.ElideRight
                            Layout.fillWidth: true
                        }
                    }
                }
            }
        }

        // ── Outputs ──────────────────────────────────────────────────────────
        Text {
            text: "Outputs"
            color: theme.color.text
            font.pixelSize: theme.font.size.normal
            font.bold: true
        }
        Text {
            visible: sceneFlowModel.outputs.length > 0
            text: "Times run to the frame being handed to the device; the display's own refresh wait and scan-out come on top."
            color: theme.color.textMuted
            font.pixelSize: theme.font.size.small
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        }
        Text {
            visible: sceneFlowModel.outputs.length === 0
            text: "No outputs are running"
            color: theme.color.textDisabled
            font.pixelSize: theme.font.size.normal
        }

        ListView {
            id: outputList
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(contentHeight, 200)
            model: sceneFlowModel.outputs
            clip: true
            spacing: 1
            ScrollBar.vertical: PhScrollBar {}

            delegate: Rectangle {
                width: outputList.width
                height: 44
                radius: 2
                color: index % 2 === 0 ? theme.color.surface : theme.color.rowStripe

                ColumnLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 8
                    anchors.rightMargin: 8
                    spacing: 2
                    Text {
                        text: modelData.label
                              + (modelData.origin.length > 0 ? "   from " + modelData.origin : "")
                              + "   " + modelData.framesShown + " frames"
                        color: theme.color.text
                        font.pixelSize: theme.font.size.normal
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                    }
                    Text {
                        // Repeats and skips are the stutter; the warning
                        // colour only when there are any.
                        text: "latency " + root.ms(modelData.latencyAvg) + " (max " + root.ms(modelData.latencyMax) + ")"
                              + " · handover " + root.ms(modelData.handoverAvg)
                              + " · repeated " + modelData.repeated + " · skipped " + modelData.skipped
                              + " · interval " + root.ms(modelData.intervalAvg) + " ±" + modelData.jitter.toFixed(1)
                              + " (max " + root.ms(modelData.intervalMax) + ")"
                              + (modelData.retried > 0 ? " · retried " + modelData.retried : "")
                        color: (modelData.repeated + modelData.skipped) > 0 ? theme.color.log.warn
                                                                            : theme.color.textMuted
                        font.pixelSize: theme.font.size.small
                        font.family: theme.font.mono
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                    }
                }
            }
        }
    }
}
