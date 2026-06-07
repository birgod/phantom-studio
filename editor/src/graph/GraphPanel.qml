import QtQuick
import QtQuick.Controls
import QtQuick.Shapes

// Node graph editor canvas. Reads snapshots from graphModel (context property)
// and routes every edit back through it (engine commands → undo/redo).
Rectangle {
    id: root
    color: "#1e1e1e"
    focus: true

    // Layout constants (world coordinates).
    readonly property int nodeWidth: 168
    readonly property int headerH: 28
    readonly property int portRowH: 24
    readonly property int portRadius: 6
    readonly property int paramRowH: 26

    // Snapshots + derived lookup tables, rebuilt on graphChanged.
    property var nodeData: []
    property var connData: []
    property var nodeById: ({})
    property var portMap: ({})

    // Live drag overrides (id -> {x,y}) and a revision counter that geometry
    // bindings depend on so they re-evaluate without rebuilding delegates.
    property var live: ({})
    property int rev: 0

    property string selectedNodeId: ""

    // In-progress connection drag.
    property bool linking: false
    property string linkFromPort: ""
    property real linkX: 0
    property real linkY: 0

    function rebuild() {
        nodeData = graphModel ? graphModel.nodes() : []
        connData = graphModel ? graphModel.connections() : []
        var byId = {}
        var pm = {}
        for (var i = 0; i < nodeData.length; ++i) {
            var n = nodeData[i]
            byId[n.id] = n
            for (var a = 0; a < n.inputs.length; ++a)
                pm[n.inputs[a].id] = { nodeId: n.id, side: "in", index: a }
            for (var b = 0; b < n.outputs.length; ++b)
                pm[n.outputs[b].id] = { nodeId: n.id, side: "out", index: b }
        }
        nodeById = byId
        portMap = pm
        live = ({})
        rev++
    }

    function nodeX(id, fallback) { return (id in live) ? live[id].x : fallback }
    function nodeY(id, fallback) { return (id in live) ? live[id].y : fallback }

    function paramsHeight(n) {
        return (n.params ? n.params.length : 0) * paramRowH
    }

    function nodeHeight(n) {
        var rows = Math.max(n.inputs.length, n.outputs.length, 1)
        return headerH + paramsHeight(n) + rows * portRowH + 8
    }

    function portCenter(portId) {
        var pm = portMap[portId]
        if (!pm) return null
        var n = nodeById[pm.nodeId]
        if (!n) return null
        var bx = nodeX(n.id, n.x)
        var by = nodeY(n.id, n.y)
        var px = pm.side === "in" ? bx : bx + nodeWidth
        var py = by + headerH + paramsHeight(n)
                 + pm.index * portRowH + portRowH / 2
        return { x: px, y: py }
    }

    // Released a link drag at world point (wx,wy): connect to the nearest port.
    function finishLinkAt(wx, wy) {
        if (!linking) return
        var best = null, bestD = 18 * 18
        for (var key in portMap) {
            if (key === linkFromPort) continue
            var c = portCenter(key)
            if (!c) continue
            var dx = c.x - wx, dy = c.y - wy
            var d = dx * dx + dy * dy
            if (d < bestD) { bestD = d; best = key }
        }
        if (best)
            graphModel.connectPorts(linkFromPort, best)
        linking = false
        linkFromPort = ""
    }

    Connections {
        target: graphModel
        function onGraphChanged() { root.rebuild() }
    }
    Component.onCompleted: rebuild()

    Keys.onPressed: (e) => {
        if ((e.key === Qt.Key_Delete || e.key === Qt.Key_Backspace)
                && selectedNodeId !== "") {
            graphModel.removeNode(selectedNodeId)
            selectedNodeId = ""
            e.accepted = true
        }
    }

    // ── Background: pan, zoom, context menu ───────────────────────────────────
    MouseArea {
        id: bg
        anchors.fill: parent
        acceptedButtons: Qt.LeftButton | Qt.MiddleButton | Qt.RightButton
        property real lastX
        property real lastY
        property bool panning: false

        onPressed: (m) => {
            root.forceActiveFocus()
            if (m.button === Qt.RightButton) {
                var w = world.mapFromItem(bg, m.x, m.y)
                addMenu.worldX = w.x
                addMenu.worldY = w.y
                addMenu.popup()
                return
            }
            root.selectedNodeId = ""
            graphModel.selectNode("")
            lastX = m.x; lastY = m.y; panning = true
        }
        onPositionChanged: (m) => {
            if (root.linking) {
                var w = world.mapFromItem(bg, m.x, m.y)
                root.linkX = w.x; root.linkY = w.y
                return
            }
            if (panning) {
                world.x += m.x - lastX
                world.y += m.y - lastY
                lastX = m.x; lastY = m.y
            }
        }
        onReleased: (m) => {
            if (root.linking) {
                var w = world.mapFromItem(bg, m.x, m.y)
                root.finishLinkAt(w.x, w.y)
            }
            panning = false
        }
    }

    WheelHandler {
        target: null
        onWheel: (e) => {
            var factor = e.angleDelta.y > 0 ? 1.1 : 1 / 1.1
            var ns = Math.max(0.2, Math.min(3.0, world.scale * factor))
            // Zoom about the cursor.
            var p = world.mapFromItem(root, e.x, e.y)
            world.scale = ns
            var p2 = world.mapToItem(root, p.x, p.y)
            world.x += e.x - p2.x
            world.y += e.y - p2.y
        }
    }

    // ── World layer (panned + zoomed) ─────────────────────────────────────────
    Item {
        id: world
        transformOrigin: Item.TopLeft

        // Connections.
        Repeater {
            model: root.connData
            delegate: Shape {
                id: conn
                required property var modelData
                property var a: { root.rev; root.portCenter(modelData.from) }
                property var b: { root.rev; root.portCenter(modelData.to) }
                visible: a !== null && b !== null
                preferredRendererType: Shape.CurveRenderer

                ShapePath {
                    strokeColor: "#9cdcfe"
                    strokeWidth: 2
                    fillColor: "transparent"
                    startX: conn.a ? conn.a.x : 0
                    startY: conn.a ? conn.a.y : 0
                    PathLine {
                        x: conn.b ? conn.b.x : 0
                        y: conn.b ? conn.b.y : 0
                    }
                }

                // Delete handle at the curve midpoint.
                Rectangle {
                    width: 12; height: 12; radius: 6
                    color: del.containsMouse ? "#f44747" : "#3a3d41"
                    border.color: "#f44747"; border.width: 1
                    x: (conn.a && conn.b ? (conn.a.x + conn.b.x) / 2 : 0) - 6
                    y: (conn.a && conn.b ? (conn.a.y + conn.b.y) / 2 : 0) - 6
                    visible: conn.visible
                    MouseArea {
                        id: del
                        anchors.fill: parent; hoverEnabled: true
                        onClicked: graphModel.removeConnection(conn.modelData.id)
                    }
                    Text {
                        anchors.centerIn: parent; text: "×"
                        color: "#cccccc"; font.pixelSize: 11
                    }
                }
            }
        }

        // In-progress link.
        Shape {
            id: linkShape
            visible: root.linking
            preferredRendererType: Shape.CurveRenderer
            property var a: { root.rev; root.linking ? root.portCenter(root.linkFromPort) : null }
            ShapePath {
                strokeColor: "#dcdcaa"; strokeWidth: 2; fillColor: "transparent"
                startX: linkShape.a ? linkShape.a.x : 0
                startY: linkShape.a ? linkShape.a.y : 0
                PathLine { x: root.linkX; y: root.linkY }
            }
        }

        // Nodes.
        Repeater {
            id: nodeRepeater
            model: root.nodeData
            delegate: Rectangle {
                id: nodeRect
                required property var modelData
                property string nodeId: modelData.id
                // Position is a single source of truth: live override (during a
                // drag) else the committed model value. rev forces re-eval.
                x: { root.rev; root.nodeX(nodeId, modelData.x) }
                y: { root.rev; root.nodeY(nodeId, modelData.y) }
                // Ports begin below the header and the parameter editors.
                property real bodyTop: root.headerH + root.paramsHeight(modelData)
                width: root.nodeWidth
                height: root.nodeHeight(modelData)
                radius: 6
                color: "#2d2d30"
                border.color: root.selectedNodeId === nodeId ? "#007acc" : "#3f3f46"
                border.width: root.selectedNodeId === nodeId ? 2 : 1

                // Header (drag to move, right-click to delete).
                Rectangle {
                    id: header
                    width: parent.width; height: root.headerH
                    radius: 6
                    color: "#3c3c40"
                    Text {
                        anchors.left: parent.left; anchors.leftMargin: 8
                        anchors.verticalCenter: parent.verticalCenter
                        text: modelData.name
                        color: "#dcdcdc"; font.pixelSize: 12; font.bold: true
                        elide: Text.ElideRight
                        width: parent.width - 16
                    }
                    MouseArea {
                        id: headerDrag
                        anchors.fill: parent
                        acceptedButtons: Qt.LeftButton | Qt.RightButton
                        // Grab offset from the node origin to the press point,
                        // in world coords (zoom-aware via mapFromItem).
                        property real grabDX: 0
                        property real grabDY: 0
                        property bool moving: false
                        onPressed: (m) => {
                            root.selectedNodeId = nodeRect.nodeId
                            graphModel.selectNode(nodeRect.nodeId)
                            root.forceActiveFocus()
                            if (m.button === Qt.RightButton) {
                                nodeMenu.popup()
                                return
                            }
                            var w = world.mapFromItem(headerDrag, m.x, m.y)
                            grabDX = w.x - root.nodeX(nodeRect.nodeId, modelData.x)
                            grabDY = w.y - root.nodeY(nodeRect.nodeId, modelData.y)
                            moving = true
                        }
                        onPositionChanged: (m) => {
                            if (!moving)
                                return
                            var w = world.mapFromItem(headerDrag, m.x, m.y)
                            root.live[nodeRect.nodeId] =
                                { x: w.x - grabDX, y: w.y - grabDY }
                            root.rev++
                        }
                        onReleased: {
                            if (!moving)
                                return
                            moving = false
                            var p = root.live[nodeRect.nodeId]
                            if (p)
                                graphModel.setNodePosition(
                                    nodeRect.nodeId, p.x, p.y)
                        }
                    }
                    Menu {
                        id: nodeMenu
                        MenuItem {
                            text: "Delete Node"
                            onTriggered: {
                                graphModel.removeNode(nodeRect.nodeId)
                                root.selectedNodeId = ""
                            }
                        }
                    }
                }

                // Parameter editors (reflection-driven: number/enum/bool).
                Column {
                    id: paramCol
                    x: 8
                    y: root.headerH
                    width: parent.width - 16
                    spacing: 0
                    Repeater {
                        model: nodeRect.modelData.params || []
                        delegate: Row {
                            required property var modelData
                            width: paramCol.width
                            height: root.paramRowH
                            spacing: 4
                            Text {
                                text: modelData.name
                                color: "#bdbdbd"; font.pixelSize: 10
                                width: 46; elide: Text.ElideRight
                                anchors.verticalCenter: parent.verticalCenter
                            }
                            TextField {
                                visible: modelData.kind === "number"
                                width: parent.width - 50
                                height: root.paramRowH - 6
                                text: modelData.value
                                color: "#dcdcdc"; font.pixelSize: 11
                                selectByMouse: true
                                anchors.verticalCenter: parent.verticalCenter
                                background: Rectangle {
                                    color: "#1e1e1e"; radius: 3
                                    border.color: "#3f3f46"
                                }
                                onEditingFinished: graphModel.setNodeProperty(
                                    nodeRect.nodeId, modelData.name,
                                    parseFloat(text))
                            }
                            ComboBox {
                                visible: modelData.kind === "enum"
                                width: parent.width - 50
                                height: root.paramRowH - 4
                                model: modelData.options
                                // Bindings evaluate for every kind (the control
                                // is created regardless of visibility), so guard
                                // against non-enum params whose value is a string.
                                currentIndex: modelData.kind === "enum" ? modelData.value : 0
                                font.pixelSize: 11
                                anchors.verticalCenter: parent.verticalCenter
                                onActivated: (idx) => graphModel.setNodeProperty(
                                    nodeRect.nodeId, modelData.name, idx)
                            }
                            CheckBox {
                                visible: modelData.kind === "bool"
                                checked: modelData.value
                                anchors.verticalCenter: parent.verticalCenter
                                onToggled: graphModel.setNodeProperty(
                                    nodeRect.nodeId, modelData.name, checked)
                            }
                            // Target object picker (id stored, label shown).
                            ComboBox {
                                visible: modelData.kind === "objectRef"
                                width: parent.width - 50
                                height: root.paramRowH - 4
                                model: modelData.options
                                textRole: "label"
                                valueRole: "id"
                                // Reference `count` so the binding re-evaluates
                                // once the model is populated (indexOfValue does
                                // not itself establish a model dependency).
                                currentIndex: modelData.kind === "objectRef" && count >= 0
                                    ? indexOfValue(modelData.value) : -1
                                font.pixelSize: 10
                                anchors.verticalCenter: parent.verticalCenter
                                onActivated: graphModel.setNodeProperty(
                                    nodeRect.nodeId, modelData.name, currentValue)
                            }
                            // Property-of-target picker.
                            ComboBox {
                                visible: modelData.kind === "propertyRef"
                                width: parent.width - 50
                                height: root.paramRowH - 4
                                model: modelData.options
                                currentIndex: modelData.options
                                    ? modelData.options.indexOf(modelData.value) : -1
                                font.pixelSize: 10
                                anchors.verticalCenter: parent.verticalCenter
                                onActivated: graphModel.setNodeProperty(
                                    nodeRect.nodeId, modelData.name, currentText)
                            }
                        }
                    }
                }

                // Input ports (left edge).
                Repeater {
                    model: modelData.inputs
                    delegate: Item {
                        required property var modelData
                        required property int index
                        width: 1; height: 1
                        x: 0
                        y: nodeRect.bodyTop + index * root.portRowH + root.portRowH / 2
                        Rectangle {
                            anchors.centerIn: parent
                            width: root.portRadius * 2; height: root.portRadius * 2
                            radius: root.portRadius
                            color: "#4ec9b0"; border.color: "#1e1e1e"
                            MouseArea {
                                anchors.fill: parent; anchors.margins: -4
                                onPressed: {
                                    root.linkFromPort = parent.parent.modelData.id
                                    var c = root.portCenter(root.linkFromPort)
                                    root.linkX = c ? c.x : 0
                                    root.linkY = c ? c.y : 0
                                    root.linking = true
                                }
                                onPositionChanged: (m) => {
                                    var w = world.mapFromItem(this, m.x, m.y)
                                    root.linkX = w.x; root.linkY = w.y
                                }
                                onReleased: (m) => {
                                    var w = world.mapFromItem(this, m.x, m.y)
                                    root.finishLinkAt(w.x, w.y)
                                }
                            }
                        }
                        Text {
                            anchors.left: parent.left; anchors.leftMargin: 10
                            anchors.verticalCenter: parent.verticalCenter
                            text: parent.modelData.name
                            color: "#bdbdbd"; font.pixelSize: 11
                        }
                    }
                }

                // Output ports (right edge).
                Repeater {
                    model: modelData.outputs
                    delegate: Item {
                        required property var modelData
                        required property int index
                        width: 1; height: 1
                        x: root.nodeWidth
                        y: nodeRect.bodyTop + index * root.portRowH + root.portRowH / 2
                        Rectangle {
                            anchors.centerIn: parent
                            width: root.portRadius * 2; height: root.portRadius * 2
                            radius: root.portRadius
                            color: "#ce9178"; border.color: "#1e1e1e"
                            MouseArea {
                                anchors.fill: parent; anchors.margins: -4
                                onPressed: {
                                    root.linkFromPort = parent.parent.modelData.id
                                    var c = root.portCenter(root.linkFromPort)
                                    root.linkX = c ? c.x : 0
                                    root.linkY = c ? c.y : 0
                                    root.linking = true
                                }
                                onPositionChanged: (m) => {
                                    var w = world.mapFromItem(this, m.x, m.y)
                                    root.linkX = w.x; root.linkY = w.y
                                }
                                onReleased: (m) => {
                                    var w = world.mapFromItem(this, m.x, m.y)
                                    root.finishLinkAt(w.x, w.y)
                                }
                            }
                        }
                        Text {
                            anchors.right: parent.right; anchors.rightMargin: 10
                            anchors.verticalCenter: parent.verticalCenter
                            text: parent.modelData.value
                                  ? parent.modelData.name + " = " + parent.modelData.value
                                  : parent.modelData.name
                            color: "#bdbdbd"; font.pixelSize: 11
                        }
                    }
                }
            }
        }
    }

    // ── Add-node context menu ─────────────────────────────────────────────────
    Menu {
        id: addMenu
        property real worldX: 0
        property real worldY: 0
        Instantiator {
            model: graphModel ? graphModel.nodeCatalog() : []
            delegate: MenuItem {
                text: "Add " + modelData
                onTriggered: graphModel.addNode(modelData, addMenu.worldX, addMenu.worldY)
            }
            onObjectAdded: (i, obj) => addMenu.insertItem(i, obj)
            onObjectRemoved: (i, obj) => addMenu.removeItem(obj)
        }
    }

    // Hint when empty.
    Text {
        anchors.centerIn: parent
        visible: root.nodeData.length === 0
        text: "Right-click to add a node"
        color: "#5a5a5a"; font.pixelSize: 14
    }
}
