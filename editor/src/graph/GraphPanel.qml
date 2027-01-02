import QtQuick
import QtQuick.Controls
import PhantomEditor
import "../property"
import "../viewport"
import QtQuick.Shapes

// Node graph editor canvas. Reads snapshots from graphModel (context property)
// and routes every edit back through it (engine commands → undo/redo).
Rectangle {
    id: root
    color: theme.color.graph.canvas
    focus: true

    // Layout constants (world coordinates).
    readonly property int nodeWidth: 168
    readonly property int headerH: 28
    readonly property int portRowH: 24
    readonly property int portRadius: 6
    readonly property int paramRowH: 26
    readonly property int paramTopPad: 6
    readonly property int previewH: 108

    // View toggle: every node shows its pins only and leaves its properties
    // to the property panel. Like the zoom, never saved and never undone; a
    // node's own choice (paramsVisible) is what goes in the file.
    property bool paramsHiddenAll: false

    // Snapshots + derived lookup tables, rebuilt on graphChanged.
    property var nodeData: []
    property var connData: []
    property var nodeById: ({})
    property var portMap: ({})
    property var portById: ({})
    // Live port values ({portId: text}), refreshed per tick while the scene
    // runs — overrides the snapshot value without rebuilding delegates.
    property var portVals: ({})
    // Live node previews ({nodeId: {kind, port, info, ...}}, see
    // PhGraphModel::nodePreviews), for the nodes requested by
    // updatePreviewRequests().
    property var nodePreviews: ({})
    // What each node did in the run looked at, by its id (PhGraphRunView).
    readonly property var runSteps: graphModel ? graphModel.runView.steps : ({})
    readonly property bool showsRun: Object.keys(runSteps).length > 0
    // What a Scene Flow is doing (PhSceneFlowView).
    readonly property var flow: graphModel ? graphModel.flowView : null
    // The ids last handed to graphModel.setPreviewNodes, joined.
    property string previewRequestKey: ""
    property var previousPortVals: ({})
    property var pulsePorts: ({})
    property var dataPulseConnections: ({})
    property int pulseSerial: 0

    // Live drag overrides (id -> {x,y}) and a revision counter that geometry
    // bindings depend on so they re-evaluate without rebuilding delegates.
    property var live: ({})
    // The same of the wires' points (id -> [{x,y}]).
    property var livePoints: ({})
    property int rev: 0

    // The shared selection as this canvas draws it: the active node and the
    // whole set (id -> true) used for group/delete/drag.
    property string selectedNodeId: ""
    property var selectedIds: ({})

    // Marquee (rubber-band) selection state, in screen coordinates.
    property bool marqueeActive: false
    property real marqueeX0: 0
    property real marqueeY0: 0
    property real marqueeX1: 0
    property real marqueeY1: 0
    // Per-node start positions captured at the start of a (multi) drag.
    property var dragStart: ({})
    // Of the wires between them (id -> [{x,y}]).
    property var dragStartPoints: ({})
    // True while a node drag is in progress. A snapshot rebuild during a drag
    // destroys the grabbing delegate and cancels the move, so rebuilds are
    // deferred until the drag ends.
    property bool dragging: false
    property bool pendingRebuild: false
    // Number of node property fields currently being edited (focused). A
    // rebuild while a field is focused destroys it and steals focus — e.g. when
    // switching focus from one field to another — so defer rebuilds until no
    // field is being edited.
    property int editingFields: 0

    // Breadcrumb path (root -> current group) as [{id,name}].
    property var breadcrumbData: []
    // The file of the graph being looked at inside a node that is it; nothing
    // is edited there.
    readonly property string viewedPart: breadcrumbData ? graphModel.viewedPart() : ""

    // Per-container view transform (pan/zoom). Each group (and the root) keeps
    // its own view so entering/leaving a group restores where you last were
    // instead of carrying over the parent's transform.
    property var viewTransforms: ({})
    property string currentContainerKey: ""
    // A node the canvas should center on once it appears in the current
    // container (set by an outliner double-click focus request).
    property string pendingFocusId: ""

    // In-progress connection drag. From a pin, or from a collapsed node's
    // single IN / OUT (linkFromNode + linkFromSide), where the pin is chosen
    // on release from what it is dropped on.
    property bool linking: false
    property string linkFromPort: ""
    property string linkFromNode: ""
    property string linkFromSide: ""
    property real linkX: 0
    property real linkY: 0

    function rebuild() {
        nodeData = graphModel ? graphModel.nodes() : []
        connData = graphModel ? graphModel.connections() : []
        var byId = {}
        var pm = {}
        var ports = {}
        for (var i = 0; i < nodeData.length; ++i) {
            var n = nodeData[i]
            byId[n.id] = n
            for (var a = 0; a < n.inputs.length; ++a) {
                pm[n.inputs[a].id] = { nodeId: n.id, side: "in", index: a }
                ports[n.inputs[a].id] = n.inputs[a]
            }
            for (var b = 0; b < n.outputs.length; ++b) {
                pm[n.outputs[b].id] = { nodeId: n.id, side: "out", index: b }
                ports[n.outputs[b].id] = n.outputs[b]
            }
        }
        nodeById = byId
        portMap = pm
        portById = ports
        live = ({})
        livePoints = ({})
        // After a rebuild no delegate (hence no field) is focused; reset the
        // guard so a lost focus-out signal can't leave it stuck.
        editingFields = 0
        syncPortValues(graphModel ? graphModel.portValues() : ({}))
        pulsePorts = ({})
        dataPulseConnections = ({})
        rev++ // also asks for the previews again
        frameOnOpen()
    }

    // The view opens on the nodes, not on the origin: a graph laid out away
    // from it would open out of sight. Once, when there are both nodes and
    // room to show them; later visits keep where the view was left, and what
    // someone adds to an empty graph stays where they put it.
    property bool framedOnOpen: false
    function frameOnOpen() {
        if (framedOnOpen || width <= 0 || height <= 0 || nodeData.length === 0)
            return
        framedOnOpen = true
        Qt.callLater(frameAll)
    }

    // Tell the model which previews to read: the open ones on screen. Asked
    // again whenever the view moves, a node moves or the graph changes.
    function updatePreviewRequests() {
        var ids = []
        var a = world.mapFromItem(root, 0, 0)
        var b = world.mapFromItem(root, width, height)
        for (var i = 0; i < nodeData.length; ++i) {
            var n = nodeData[i]
            if (n.previewVisible !== true)
                continue
            var nx = nodeX(n.id, n.x), ny = nodeY(n.id, n.y)
            if (nx < b.x && nx + nodeWidthOf(n) > a.x
                    && ny < b.y && ny + nodeHeight(n) > a.y)
                ids.push(n.id)
        }
        var key = ids.join("\n")
        if (key === previewRequestKey)
            return
        previewRequestKey = key
        if (graphModel)
            graphModel.setPreviewNodes(ids)
    }
    function schedulePreviewRequests() { Qt.callLater(updatePreviewRequests) }
    onWidthChanged: { schedulePreviewRequests(); frameOnOpen() }
    onHeightChanged: { schedulePreviewRequests(); frameOnOpen() }
    onRevChanged: schedulePreviewRequests()

    // Friendly display name, by the one rule every panel uses.
    readonly property PhNaming naming: PhNaming {}
    function humanizeName(s) { return naming.humanize(s) }
    // A value on one row: a reply from a model is paragraphs.
    function oneLine(v) { return String(v).replace(/\s*\n\s*/g, " ") }

    // A pin as the engine names it: the name a connection or a script uses,
    // and what flows through it.
    function portToolTip(port) {
        return port.name + " : " + (port.kind === "exec" ? "exec" : port.dataType)
    }

    function executionPolicyTooltip(policy) {
        if (policy === "onInputChanged")
            return "On input changed"
        if (policy === "onExecute")
            return "On execute"
        if (policy === "manual")
            return "Manual"
        return "Every frame"
    }

    function executionPolicyIcon(policy) {
        if (policy === "onInputChanged")
            return "delta"
        if (policy === "onExecute")
            return "bolt"
        if (policy === "manual")
            return "hand-click"
        return "refresh"
    }

    function executionPolicyColor(policy) {
        if (policy === "onInputChanged")
            return theme.color.graph.policyReactive
        if (policy === "onExecute")
            return theme.color.graph.policyExec
        if (policy === "manual")
            return theme.color.graph.policyManual
        return theme.color.graph.policyDefault
    }

    // What a node did in a run, for its tooltip.
    function stepText(step) {
        var lines = []
        if (step.error)
            lines.push(step.error)
        lines.push(runs.stateText(step.state) + " \u00b7 " + step.duration)
        if (step.runs > 1)
            lines.push(qsTr("Ran %1 times").arg(step.runs))
        if (step.attempts > 1)
            lines.push(qsTr("Asked %1 times").arg(step.attempts))
        // A State Machine's way through its states, the latest last.
        const moves = step.transitions || []
        const shown = moves.slice(Math.max(0, moves.length - 12))
        if (shown.length < moves.length)
            lines.push(qsTr("… %1 earlier").arg(moves.length - shown.length))
        for (let i = 0; i < shown.length; ++i) {
            const move = shown[i]
            lines.push(move.at + "  " + (move.from !== "" ? move.from + " \u2192 " : "\u2192 ")
                       + move.to + (move.via !== "" ? "  (" + move.via + ")" : ""))
        }
        return lines.join("\n")
    }

    function asyncStatusTooltip(n) {
        var policy = n.asyncTriggerPolicy === "ignoreWhileRunning"
                ? "Ignore while running" : "Run after finish"
        if (n.asyncDeferredTriggerPending)
            return "Async: queued trigger (" + policy + ")"
        if (n.asyncRunning)
            return "Async: running (" + policy + ")"
        return "Async: idle (" + policy + ")"
    }

    function asyncStatusIcon(n) {
        if (n.asyncDeferredTriggerPending)
            return "repeat"
        if (n.asyncRunning)
            return "loader-2"
        return "history"
    }

    function asyncStatusColor(n) {
        if (n.asyncDeferredTriggerPending)
            return theme.color.graph.statusPending
        if (n.asyncRunning)
            return theme.color.graph.statusRunning
        return theme.color.graph.statusIdle
    }

    // ── Selection helpers ─────────────────────────────────────────────────────
    function isSelected(id) { return id in selectedIds }
    function selectionList() { return Object.keys(selectedIds) }
    // A pick is drawn at once (a drag may start on the same press) and
    // reported to the shared hub, whose answer comes back as the same set.
    function report(active) {
        selectedNodeId = active
        graphModel.setSelection(selectionList(), active)
    }
    function selectOnly(id) {
        var m = {}; m[id] = true; selectedIds = m
        report(id)
    }
    function toggleSelect(id) {
        var m = Object.assign({}, selectedIds)
        if (id in m) {
            delete m[id]; selectedIds = m
            var keys = Object.keys(m)
            report(selectedNodeId in m ? selectedNodeId
                   : keys.length ? keys[keys.length - 1] : "")
        } else {
            m[id] = true; selectedIds = m
            report(id)
        }
    }
    function clearSelection() {
        selectedIds = ({})
        report("")
    }

    // Stacking: selecting a node brings it forward, and it stays there after
    // it is deselected (the active node on top). View state, like the zoom:
    // not saved, not undone, never dirties the document.
    property var stackOrder: ({})
    property int stackTop: 0
    function bringSelectionForward() {
        var order = stackOrder
        // Keep the selection's own stacking among itself (Ctrl+A changes
        // nothing but the active node), then the active node above it.
        var ids = selectionList().sort(function(a, b) {
            return (order[a] || 0) - (order[b] || 0)
        })
        var a = ids.indexOf(selectedNodeId)
        if (a >= 0)
            ids.push(ids.splice(a, 1)[0])
        var base = stackTop - ids.length + 1
        var already = true
        for (var i = 0; i < ids.length && already; ++i)
            already = order[ids[i]] === base + i
        if (already)
            return
        var m = Object.assign({}, order)
        for (var k = 0; k < ids.length; ++k)
            m[ids[k]] = ++stackTop
        stackOrder = m
    }
    onSelectedIdsChanged: Qt.callLater(bringSelectionForward)
    onSelectedNodeIdChanged: Qt.callLater(bringSelectionForward)
    // Run a rebuild that was deferred during a drag or field edit, once neither
    // is in progress.
    function maybeFlushRebuild() {
        if (!dragging && editingFields <= 0 && pendingRebuild) {
            pendingRebuild = false
            rebuild()
        }
    }
    // Called when a drag ends: flush any rebuild that arrived mid-drag.
    function endDrag() {
        dragging = false
        maybeFlushRebuild()
    }
    // Track focus on a property field so rebuilds defer while editing.
    function fieldEditBegin() { editingFields++ }
    function fieldEditEnd() {
        editingFields = Math.max(0, editingFields - 1)
        // Defer the flush: when switching between fields, the next field's
        // focus-in (editingFields++) runs right after this focus-out. Flushing
        // synchronously here would rebuild and destroy the incoming field's
        // delegate before it can take focus. callLater lets the focus settle
        // first, so the pending rebuild is skipped while a field stays focused.
        Qt.callLater(maybeFlushRebuild)
    }
    // Add every node whose box intersects the current marquee to the selection.
    function applyMarquee() {
        if (Math.abs(marqueeX1 - marqueeX0) < 3 && Math.abs(marqueeY1 - marqueeY0) < 3)
            return // treat a tiny drag as a click (selection already cleared)
        var a = world.mapFromItem(bg, Math.min(marqueeX0, marqueeX1),
                                  Math.min(marqueeY0, marqueeY1))
        var b = world.mapFromItem(bg, Math.max(marqueeX0, marqueeX1),
                                  Math.max(marqueeY0, marqueeY1))
        var m = Object.assign({}, selectedIds)
        for (var i = 0; i < nodeData.length; ++i) {
            var n = nodeData[i]
            var nx = nodeX(n.id, n.x), ny = nodeY(n.id, n.y)
            var nw = nodeWidthOf(n), nh = nodeHeight(n)
            if (nx < b.x && nx + nw > a.x && ny < b.y && ny + nh > a.y)
                m[n.id] = true
        }
        selectedIds = m
        var keys = Object.keys(m)
        report(selectedNodeId in m ? selectedNodeId
               : keys.length ? keys[keys.length - 1] : "")
    }

    function nodeX(id, fallback) { return (id in live && live[id].x !== undefined) ? live[id].x : fallback }
    function nodeY(id, fallback) { return (id in live && live[id].y !== undefined) ? live[id].y : fallback }
    function nodeW(id, fallback) { return (id in live && live[id].w !== undefined) ? live[id].w : fallback }
    function nodeWidthOf(n) { return nodeW(n.id, n.width > 0 ? n.width : nodeWidth) }

    // What a node draws below its header: collapsed, nothing but its preview;
    // otherwise its pins, and its property rows unless it (or the view) hands
    // them to the property panel.
    function isCollapsed(n) { return n.collapsed === true }
    // A comment shows its text there, at all times and in full.
    function commentHeight(n) {
        var text = n.comment !== "" ? n.comment : commentHint
        return Math.ceil(graphModel.textHeight(text, nodeWidthOf(n) - 24,
                                               theme.font.size.medium)) + 12
    }
    readonly property string commentHint: qsTr("Double-click to write")
    function showsParams(n) {
        return n.isComment !== true && !isCollapsed(n) && n.paramsVisible !== false && !paramsHiddenAll
    }

    function paramsHeight(n) {
        if (isCollapsed(n))
            return 0
        var count = showsParams(n) && n.params ? n.params.length : 0
        if (n.manualTrigger === true)
            count += 1
        return count > 0 ? paramTopPad + count * paramRowH : 0
    }

    function previewHeight(n) {
        return n.previewVisible === true ? previewH : 0
    }

    function nodeHeight(n) {
        if (isCollapsed(n))
            return headerH + previewHeight(n)
        if (n.isComment === true)
            return headerH + commentHeight(n)
        var rows = Math.max(n.inputs.length, n.outputs.length, 1)
        return headerH + paramsHeight(n) + rows * portRowH + 8
               + previewHeight(n)
    }

    // A collapsed node's pins all meet at its header's edges.
    function portCenter(portId) {
        var pm = portMap[portId]
        if (!pm) return null
        var n = nodeById[pm.nodeId]
        if (!n) return null
        var bx = nodeX(n.id, n.x)
        var by = nodeY(n.id, n.y)
        var px = pm.side === "in" ? bx : bx + nodeWidthOf(n)
        if (isCollapsed(n))
            return { x: px, y: by + headerH / 2 }
        var py = by + headerH + paramsHeight(n)
                 + pm.index * portRowH + portRowH / 2
        return { x: px, y: py }
    }

    // Wires: a cubic either way, whose handles say how far it goes level out of
    // a pin before it turns. Outputs are on a node's right, inputs on its left.
    readonly property bool curvedWires: graphModel.curvedWires
    function wireHandle(dx, dy) {
        if (!curvedWires)
            return dx / 3
        // Room to turn round in for one that goes back, or straight down.
        return Math.max(Math.min(Math.abs(dx) / 2, dx < 0 ? 160 : Infinity),
                        Math.min(Math.hypot(dx, dy) / 2, 80))
    }
    function wireHandleY(dy) { return curvedWires ? 0 : dy / 3 }

    // Where a wire goes on its way, as it is being dragged or as it is.
    function wirePoints(wire) { return livePoints[wire.id] || wire.points }
    function isWireLocked(wire) {
        return [wire.from, wire.to].some(function(port) {
            var node = portMap[port] ? nodeById[portMap[port].nodeId] : null
            return !node || node.locked === true
        })
    }

    // A wire from a to b through its points, as cubics that go smoothly into
    // one another: [{x0, y0, x1, y1, x2, y2, x3, y3, from, to}], the last two
    // being which part of it, of 1, each is.
    function wireLegs(a, points, b) {
        if (!a || !b)
            return []
        var stops = [a, ...points, b]
        // Which way it goes through a point: as from the one before it to the
        // one after it.
        function way(i) {
            var dx = stops[i + 1].x - stops[i - 1].x
            var dy = stops[i + 1].y - stops[i - 1].y
            var length = Math.max(Math.hypot(dx, dy), 1e-6)
            return { x: dx / length, y: dy / length }
        }
        var legs = [], whole = 0
        for (var i = 0; i + 1 < stops.length; ++i) {
            var p = stops[i], q = stops[i + 1]
            var dx = q.x - p.x, dy = q.y - p.y
            var length = Math.hypot(dx, dy)
            var out = { x: wireHandle(dx, dy), y: wireHandleY(dy) }
            var into = { x: out.x, y: out.y }
            if (curvedWires && i > 0) {
                var w = way(i)
                out = { x: w.x * length / 3, y: w.y * length / 3 }
            }
            if (curvedWires && i + 2 < stops.length) {
                var v = way(i + 1)
                into = { x: v.x * length / 3, y: v.y * length / 3 }
            }
            legs.push({ x0: p.x, y0: p.y, x1: p.x + out.x, y1: p.y + out.y,
                        x2: q.x - into.x, y2: q.y - into.y, x3: q.x, y3: q.y,
                        from: whole, to: whole + length })
            whole += length
        }
        for (var leg of legs) {
            leg.from = whole > 0 ? leg.from / whole : 0
            leg.to = whole > 0 ? leg.to / whole : 1
        }
        return legs
    }
    function legAt(leg, t) {
        var u = 1 - t
        var a = u * u * u, b = 3 * u * u * t, c = 3 * u * t * t, d = t * t * t
        return Qt.point(a * leg.x0 + b * leg.x1 + c * leg.x2 + d * leg.x3,
                        a * leg.y0 + b * leg.y1 + c * leg.y2 + d * leg.y3)
    }
    function legWay(leg, t) {
        var u = 1 - t
        var a = 3 * u * u, b = 6 * u * t, c = 3 * t * t
        return Qt.point(a * (leg.x1 - leg.x0) + b * (leg.x2 - leg.x1)
                        + c * (leg.x3 - leg.x2),
                        a * (leg.y1 - leg.y0) + b * (leg.y2 - leg.y1)
                        + c * (leg.y3 - leg.y2))
    }

    // A small icon button in a node header. Takes its own press, so a click
    // on it neither selects nor drags the node.
    component HeaderToggle: Item {
        id: toggle
        property string icon: ""
        property bool checked: false
        property string toolTip: ""
        signal toggled()
        width: 16; height: 18
        anchors.verticalCenter: parent ? parent.verticalCenter : undefined
        PhIcon {
            anchors.centerIn: parent
            name: toggle.icon
            color: toggleArea.containsMouse ? theme.color.textStrong
                 : toggle.checked ? theme.color.graph.portLabel
                 : theme.color.textFaint
            size: 12
        }
        PhToolTip {
            hovered: toggleArea.containsMouse
            text: toggle.toolTip
        }
        MouseArea {
            id: toggleArea
            anchors.fill: parent
            hoverEnabled: true
            onClicked: toggle.toggled()
        }
    }

    // The pin a node's preview shows, from its snapshot key: an output's
    // name, or "in:<name>" for an input.
    function previewPortOf(n) {
        var key = n.previewPort || ""
        var input = key.startsWith("in:")
        var name = input ? key.substring(3) : key
        var ports = input ? n.inputs : n.outputs
        for (var i = 0; i < ports.length; ++i)
            if (ports[i].name === name && ports[i].kind !== "exec")
                return ports[i]
        return undefined
    }

    // Port tints and the type -> role mapping live in PhPortPalette, shared
    // with the other panel that draws these ports.
    property PhPortPalette ports: PhPortPalette {}
    function normalizedDataType(port) { return ports.normalizedType(port) }
    function portColor(port) { return ports.colorFor(port) }

    function portIdColor(portId) {
        return portColor(portById[portId])
    }

    function syncPortValues(values) {
        var next = values || ({})
        previousPortVals = next
        portVals = next
    }

    function updatePortValues(values) {
        var next = values || ({})
        var pulses = {}
        var changed = false
        for (var key in next) {
            var port = portById[key]
            var portMeta = portMap[key]
            if (!port || !portMeta || portMeta.side !== "out")
                continue
            if (previousPortVals[key] !== next[key]) {
                if (port.kind === "exec") {
                    pulses[key] = ++pulseSerial
                    changed = true
                }
            }
        }
        var dataPulses = {}
        var dataChanged = false
        for (var i = 0; i < connData.length; ++i) {
            var c = connData[i]
            var from = portById[c.from]
            if (!from || from.kind === "exec")
                continue
            if (previousPortVals[c.from] !== next[c.from]
                    || previousPortVals[c.to] !== next[c.to]) {
                dataPulses[c.id] = ++pulseSerial
                dataChanged = true
            }
        }
        previousPortVals = next
        portVals = next
        if (changed)
            pulsePorts = pulses
        if (dataChanged)
            dataPulseConnections = dataPulses
    }

    function portsCompatible(fromId, toId) {
        if (!fromId || !toId || fromId === toId)
            return false
        var a = portById[fromId]
        var b = portById[toId]
        var ap = portMap[fromId]
        var bp = portMap[toId]
        if (!a || !b || !ap || !bp)
            return false
        if (ap.nodeId === bp.nodeId || ap.side === bp.side)
            return false
        if (a.kind !== b.kind)
            return false
        if (a.kind === "exec")
            return true
        var at = normalizedDataType(a)
        var bt = normalizedDataType(b)
        return at === "any" || bt === "any" || at === bt
    }

    // The pins the drag in progress may start from: the one pressed, or every
    // pin on that side of a collapsed node.
    function linkSources() {
        if (linkFromNode === "")
            return linkFromPort !== "" ? [linkFromPort] : []
        var n = nodeById[linkFromNode]
        if (!n)
            return []
        var ports = linkFromSide === "in" ? n.inputs : n.outputs
        var ids = []
        for (var i = 0; i < ports.length; ++i)
            ids.push(ports[i].id)
        return ids
    }

    function beginLinkFromPort(portId) {
        linkFromPort = portId
        linkFromNode = ""
        linkFromSide = ""
        var c = portCenter(portId)
        linkX = c ? c.x : 0
        linkY = c ? c.y : 0
        linking = true
    }

    function beginLinkFromNode(nodeId, side) {
        linkFromNode = nodeId
        linkFromSide = side
        var sources = linkSources()
        linkFromPort = sources.length ? sources[0] : ""
        var c = portCenter(linkFromPort)
        linkX = c ? c.x : 0
        linkY = c ? c.y : 0
        linking = linkFromPort !== ""
    }

    // The first of `sources` that can be wired to `target`, or "".
    function compatibleSource(sources, target) {
        for (var i = 0; i < sources.length; ++i)
            if (portsCompatible(sources[i], target))
                return sources[i]
        return ""
    }

    function linkPortState(portId) {
        if (!linking)
            return "idle"
        var sources = linkSources()
        if (sources.indexOf(portId) >= 0)
            return "source"
        return compatibleSource(sources, portId) !== "" ? "compatible" : "disabled"
    }

    // Inputs that something is already wired into: a collapsed node gives a
    // drop its first free compatible input, not one already taken.
    function wiredInputs() {
        var m = {}
        for (var i = 0; i < connData.length; ++i)
            m[connData[i].to] = true
        return m
    }

    // Released a link drag at world point (wx,wy): connect to the nearest port.
    // A collapsed node's pins share one point; among those the first free one
    // wins, and a collapsed source gives the first of its pins that fits.
    function finishLinkAt(wx, wy) {
        if (!linking) return
        var sources = linkSources()
        var wired = wiredInputs()
        var best = null, bestSource = "", bestD = 18 * 18, bestWired = true
        for (var key in portMap) {
            if (sources.indexOf(key) >= 0) continue
            var source = compatibleSource(sources, key)
            if (source === "") continue
            var c = portCenter(key)
            if (!c) continue
            var dx = c.x - wx, dy = c.y - wy
            var d = dx * dx + dy * dy
            var isWired = wired[key] === true
            if (d < bestD - 0.5 || (d < bestD + 0.5 && bestWired && !isWired)) {
                bestD = d; best = key; bestSource = source; bestWired = isWired
            }
        }
        if (best) {
            // From a collapsed node's IN, prefer a free input of its own too.
            if (linkFromNode !== "" && linkFromSide === "in") {
                for (var i = 0; i < sources.length; ++i)
                    if (!wired[sources[i]] && portsCompatible(sources[i], best)) {
                        bestSource = sources[i]
                        break
                    }
            }
            graphModel.connectPorts(bestSource, best)
        }
        linking = false
        linkFromPort = ""
        linkFromNode = ""
        linkFromSide = ""
    }

    Connections {
        target: graphModel
        function onGraphChanged() {
            // Never rebuild delegates mid-drag (it cancels the grab) or while a
            // property field is focused (it steals focus); defer instead.
            if (root.dragging || root.editingFields > 0)
                root.pendingRebuild = true
            else
                root.rebuild()
        }
        function onPortValuesChanged() {
            root.updatePortValues(graphModel.portValues())
        }
        function onNodePreviewsChanged() {
            root.nodePreviews = graphModel.nodePreviews()
        }
        // The shared selection changed (here, in the outliner, anywhere):
        // draw it.
        function onSelectionChanged(ids, active) {
            var m = {}
            for (var i = 0; i < ids.length; ++i)
                m[ids[i]] = true
            root.selectedIds = m
            root.selectedNodeId = active
        }
        function onBreadcrumbChanged() {
            root.breadcrumbData = graphModel ? graphModel.breadcrumb() : []
            root.syncViewForContainer()
            // After the container view is (re)established, center on a pending
            // focus target so it isn't overwritten by the default view.
            root.tryFocusPending()
        }
        // Outliner double-click: navigate + center on this node.
        function onNodeFocusRequested(id) {
            root.pendingFocusId = id
            root.tryFocusPending()
        }
    }
    Component.onCompleted: {
        rebuild()
        breadcrumbData = graphModel ? graphModel.breadcrumb() : []
    }

    // When the open container changes (enter/exit a group), stash the current
    // view under the old container and restore the new one's — or frame the
    // nodes of a container visited for the first time.
    function syncViewForContainer() {
        var key = graphModel ? graphModel.currentGroupId() : ""
        if (key === currentContainerKey)
            return
        var saved = viewTransforms
        saved[currentContainerKey] = { x: world.x, y: world.y, scale: world.scale }
        var t = saved[key]
        if (t) {
            world.scale = t.scale; world.x = t.x; world.y = t.y
        } else {
            // First visit: what is in it.
            frameAll()
        }
        viewTransforms = saved
        currentContainerKey = key
    }

    // Center the view on a node (keeping the current zoom).
    function centerOnNode(id) {
        var n = nodeById[id]
        if (!n)
            return false
        var cx = nodeX(id, n.x) + nodeWidthOf(n) / 2
        var cy = nodeY(id, n.y) + nodeHeight(n) / 2
        world.x = width / 2 - cx * world.scale
        world.y = height / 2 - cy * world.scale
        return true
    }
    // Fit every node of the open group in the view, clear of the overlays.
    // Never past 1:1: a lone node blown up to fill the panel is not "home".
    // An empty group comes back to the origin at 1:1.
    function frameAll() {
        if (nodeData.length === 0) {
            world.scale = 1; world.x = width / 2; world.y = height / 2
            return
        }
        var x0 = Infinity, y0 = Infinity, x1 = -Infinity, y1 = -Infinity
        for (var i = 0; i < nodeData.length; ++i) {
            var n = nodeData[i]
            var nx = nodeX(n.id, n.x), ny = nodeY(n.id, n.y)
            x0 = Math.min(x0, nx); y0 = Math.min(y0, ny)
            x1 = Math.max(x1, nx + nodeWidthOf(n))
            y1 = Math.max(y1, ny + nodeHeight(n))
        }
        var margin = 40
        var s = Math.min((width - 2 * margin) / Math.max(1, x1 - x0),
                         (height - 2 * margin) / Math.max(1, y1 - y0))
        s = Math.max(minScale, Math.min(1.0, s))
        world.scale = s
        world.x = width / 2 - (x0 + x1) / 2 * s
        world.y = height / 2 - (y0 + y1) / 2 * s
    }
    // Center on the pending focus target once it exists in the current view.
    function tryFocusPending() {
        if (!pendingFocusId)
            return
        if (nodeById[pendingFocusId] && centerOnNode(pendingFocusId)) {
            selectOnly(pendingFocusId)
            pendingFocusId = ""
        }
    }

    // How far the view zooms out and in (5% shows a graph of a few hundred
    // nodes whole).
    readonly property real minScale: 0.05
    readonly property real maxScale: 3.0

    // Zoom about the view point (vx,vy), clamping the scale.
    function zoomAt(vx, vy, factor) {
        var ns = Math.max(minScale, Math.min(maxScale, world.scale * factor))
        var p = world.mapFromItem(root, vx, vy)
        world.scale = ns
        var p2 = world.mapToItem(root, p.x, p.y)
        world.x += vx - p2.x
        world.y += vy - p2.y
    }

    // Called by the QQuickWidget native-gesture filter. Qt reports pinch as a
    // signed incremental scale delta, so retain its magnitude for smooth zoom.
    function pinchZoom(scaleDelta) {
        if (!isFinite(scaleDelta) || scaleDelta === 0)
            return
        zoomAt(width / 2, height / 2, Math.exp(scaleDelta))
    }

    // Navigation from the overlay buttons (ViewportNavButton), the same three
    // calls a PhSceneView takes. The drag is the whole movement since the
    // press applied to the view as it was then, so going back to where the
    // press began gives the view back.
    readonly property int navPan: 0
    readonly property int navZoom: 1
    property bool navDragging: false
    property int navTool: navPan
    property var navBase: ({ x: 0, y: 0, scale: 1 })

    function beginNavDrag(tool) {
        if (navDragging)
            endNavDrag()
        navDragging = true
        navTool = tool
        navBase = { x: world.x, y: world.y, scale: world.scale }
        // For the whole application: the drag leaves the button and the panel.
        editor.setOverrideCursor(tool === navPan ? Qt.ClosedHandCursor
                                                 : Qt.SizeVerCursor)
    }
    function navDrag(dx, dy) {
        if (!navDragging)
            return
        world.scale = navBase.scale
        world.x = navBase.x
        world.y = navBase.y
        if (navTool === navPan) {
            world.x += dx
            world.y += dy
        } else {
            // Exponential (equal drags are equal ratios), up zooms in: the 2D
            // view's rate, so the button feels the same in either panel.
            zoomAt(width / 2, height / 2, Math.exp(-dy * 0.005))
        }
    }
    function endNavDrag() {
        if (!navDragging)
            return
        navDragging = false
        editor.restoreOverrideCursor()
    }
    Component.onDestruction: endNavDrag()

    function isTouchpadScroll(e) {
        return e.phase !== Qt.NoScrollPhase
                || e.pixelDelta.x !== 0 || e.pixelDelta.y !== 0
    }

    function wheelAxisDelta(e, horizontal) {
        var pixel = horizontal ? e.pixelDelta.x : e.pixelDelta.y
        if (pixel !== 0)
            return pixel
        return (horizontal ? e.angleDelta.x : e.angleDelta.y) / 8
    }

    Keys.onPressed: (e) => {
        // Keyboard zoom about the view center (Ctrl +/-, Ctrl+0 resets).
        if (e.modifiers & Qt.ControlModifier) {
            if (e.key === Qt.Key_Plus || e.key === Qt.Key_Equal) {
                zoomAt(width / 2, height / 2, 1.2)
                e.accepted = true; return
            }
            if (e.key === Qt.Key_Minus) {
                zoomAt(width / 2, height / 2, 1 / 1.2)
                e.accepted = true; return
            }
            if (e.key === Qt.Key_0) {
                zoomAt(width / 2, height / 2, 1 / world.scale)
                e.accepted = true; return
            }
            // Ctrl+G groups the current selection into a new sub-graph.
            if (e.key === Qt.Key_G && selectionList().length > 0) {
                graphModel.groupNodes(selectionList())
                clearSelection()
                e.accepted = true; return
            }
            // The edit keys every scene panel shares (ViewportEditKeys).
            if (e.key === Qt.Key_D || e.key === Qt.Key_C || e.key === Qt.Key_X) {
                if (selectionList().length > 0) {
                    if (e.key === Qt.Key_D) graphModel.duplicateNodes(selectionList())
                    else if (e.key === Qt.Key_C) graphModel.copyNodes(selectionList())
                    else graphModel.cutNodes(selectionList())
                }
                e.accepted = true; return
            }
            if (e.key === Qt.Key_V) {
                graphModel.pasteNodes()
                e.accepted = true; return
            }
            // Every node of the group shown.
            if (e.key === Qt.Key_A) {
                var all = {}
                for (var i = 0; i < nodeData.length; ++i)
                    all[nodeData[i].id] = true
                selectedIds = all
                report(selectedNodeId in all ? selectedNodeId
                       : nodeData.length ? nodeData[nodeData.length - 1].id : "")
                e.accepted = true; return
            }
        }
        if ((e.key === Qt.Key_Delete || e.key === Qt.Key_Backspace)
                && selectionList().length > 0) {
            graphModel.removeNodes(selectionList())
            e.accepted = true
            return
        }
        // How the selection is drawn: H collapses / expands it, Shift+H
        // hides / shows its properties, P opens / closes its previews.
        if (!(e.modifiers & (Qt.ControlModifier | Qt.AltModifier))
                && selectionList().length > 0) {
            if (e.key === Qt.Key_H) {
                if (e.modifiers & Qt.ShiftModifier)
                    toggleSelectionFlag("paramsVisible", true, null)
                else
                    toggleSelectionFlag("collapsed", false, null)
                e.accepted = true
            } else if (e.key === Qt.Key_P) {
                toggleSelectionFlag("previewVisible", false,
                                    n => n.previewPorts && n.previewPorts.length > 0)
                e.accepted = true
            }
        }
    }

    // Flip a node flag on the selection (those `applies` accepts) as one
    // undo step: if any of them is off, all go on, else all go off.
    function toggleSelectionFlag(name, fallback, applies) {
        var ids = []
        var anyOff = false
        var sel = selectionList()
        for (var i = 0; i < sel.length; ++i) {
            var n = nodeById[sel[i]]
            if (!n || (applies && !applies(n)))
                continue
            ids.push(n.id)
            var v = n[name] === undefined ? fallback : n[name] === true
            if (!v)
                anyOff = true
        }
        if (ids.length > 0)
            graphModel.setNodesProperty(ids, name, anyOff)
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
                root.framedOnOpen = true
                graphModel.showAddMenu(w.x, w.y)
                return
            }
            // Middle button, or Shift+left, pans the view; plain/Ctrl left
            // starts a marquee selection.
            if (m.button === Qt.MiddleButton
                    || (m.modifiers & Qt.ShiftModifier)) {
                lastX = m.x; lastY = m.y; panning = true
                return
            }
            if (!(m.modifiers & Qt.ControlModifier))
                root.clearSelection()
            root.marqueeActive = true
            root.marqueeX0 = m.x; root.marqueeY0 = m.y
            root.marqueeX1 = m.x; root.marqueeY1 = m.y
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
                return
            }
            if (root.marqueeActive) {
                root.marqueeX1 = m.x; root.marqueeY1 = m.y
            }
        }
        onReleased: (m) => {
            if (root.linking) {
                var w = world.mapFromItem(bg, m.x, m.y)
                root.finishLinkAt(w.x, w.y)
            }
            if (root.marqueeActive) {
                root.applyMarquee()
                root.marqueeActive = false
            }
            panning = false
        }
    }

    // A graph dropped here is a node of this one.
    PhDropZone {
        anchors.fill: parent
        accepts: (descriptor) => graphModel.canDropItem(descriptor)
        acceptText: qsTr("Add as a node")
        rejectText: root.viewedPart !== "" ? qsTr("Open the graph to change it")
                                           : qsTr("Can't be added to a node graph")
        onItemDropped: (descriptor, drop) => {
            var w = world.mapFromItem(root, drop.x, drop.y)
            root.framedOnOpen = true
            graphModel.dropItem(descriptor, w.x, w.y)
            root.forceActiveFocus()
        }
    }

    // WheelHandler ignores a horizontal-only first event while inactive when
    // its orientation is vertical. Keep one handler per axis so either axis
    // can begin a two-finger gesture; each handler applies only its own delta.
    WheelHandler {
        target: null
        orientation: Qt.Horizontal
        acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
        blocking: false
        onWheel: (e) => {
            if (root.isTouchpadScroll(e))
                world.x += root.wheelAxisDelta(e, true)
        }
    }

    WheelHandler {
        target: null
        orientation: Qt.Vertical
        acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
        blocking: false
        onWheel: (e) => {
            if (root.isTouchpadScroll(e)) {
                world.y += root.wheelAxisDelta(e, false)
                return
            }
            if (e.angleDelta.y !== 0)
                root.zoomAt(root.width / 2, root.height / 2,
                            e.angleDelta.y > 0 ? 1.1 : 1 / 1.1)
        }
    }

    // ── World layer (panned + zoomed) ─────────────────────────────────────────
    Item {
        id: world
        objectName: "world"
        transformOrigin: Item.TopLeft
        onXChanged: root.schedulePreviewRequests()
        onYChanged: root.schedulePreviewRequests()
        onScaleChanged: root.schedulePreviewRequests()

        // Connections.
        Repeater {
            model: root.connData
            delegate: Shape {
                id: conn
                required property var modelData
                property var a: { root.rev; root.portCenter(modelData.from) }
                property var b: { root.rev; root.portCenter(modelData.to) }
                readonly property var points: { root.rev; root.wirePoints(modelData) }
                readonly property bool locked: root.isWireLocked(modelData)
                readonly property var legs: root.wireLegs(a, points, b)
                readonly property var fromPort: root.portById[modelData.from]
                readonly property bool execLine:
                    !!fromPort && fromPort.kind === "exec"
                // A branch the run looked at did not take.
                readonly property bool untaken: {
                    if (!execLine || !root.showsRun || !root.portMap[modelData.from])
                        return false
                    var step = root.runSteps[root.portMap[modelData.from].nodeId]
                    return !step || step.fired.indexOf(fromPort.name) < 0
                }
                opacity: untaken ? 0.3 : 1.0
                property int pulseToken:
                    execLine ? (root.pulsePorts[modelData.from] || 0) : 0
                property int dataPulseToken:
                    execLine ? 0 : (root.dataPulseConnections[modelData.id] || 0)
                property real pulseAlpha: 0
                property real pulseProgress: 0
                property bool pulseActive: false
                property real dataPulseAlpha: 0
                property real dataPulseProgress: 0
                property bool dataPulseActive: false
                readonly property color dataFlowColor:
                    Qt.lighter(root.portIdColor(modelData.from), 1.55)
                readonly property real lineDx:
                    (b ? b.x : 0) - (a ? a.x : 0)
                readonly property real lineDy:
                    (b ? b.y : 0) - (a ? a.y : 0)
                readonly property real lineLength:
                    Math.hypot(lineDx, lineDy)
                // From stop to stop on its way.
                readonly property real wireLength: legs.reduce(
                    (sum, leg) => sum + Math.hypot(leg.x3 - leg.x0,
                                                   leg.y3 - leg.y0), 0)
                readonly property real lineAngle:
                    Math.atan2(lineDy, lineDx) * 180 / Math.PI
                readonly property bool hovered: wireHover.hovered

                // Where it is at t, 0 to 1, from its start, and which way and
                // how fast it goes there.
                function legOf(t) {
                    for (var i = 0; i + 1 < legs.length; ++i)
                        if (t < legs[i].to)
                            return legs[i]
                    return legs[legs.length - 1]
                }
                function curveAt(t) {
                    var leg = legOf(t)
                    return root.legAt(leg, (t - leg.from)
                                           / Math.max(leg.to - leg.from, 1e-6))
                }
                function curveWay(t) {
                    var leg = legOf(t)
                    var part = Math.max(leg.to - leg.from, 1e-6)
                    var way = root.legWay(leg, (t - leg.from) / part)
                    return Qt.point(way.x / part, way.y / part)
                }
                // The place on it nearest to one, how far that is, and on
                // which of its legs.
                function nearest(x, y) {
                    var best = { away: Infinity, x: 0, y: 0, leg: 0 }
                    var steps = 24
                    for (var l = 0; l < legs.length; ++l) {
                        var from = Qt.point(legs[l].x0, legs[l].y0)
                        for (var i = 1; i <= steps; ++i) {
                            var to = root.legAt(legs[l], i / steps)
                            var dx = to.x - from.x, dy = to.y - from.y
                            var along = ((x - from.x) * dx + (y - from.y) * dy)
                                        / Math.max(dx * dx + dy * dy, 1e-6)
                            along = Math.max(0, Math.min(1, along))
                            var px = from.x + along * dx, py = from.y + along * dy
                            var away = Math.hypot(px - x, py - y)
                            if (away < best.away)
                                best = { away: away, x: px, y: py, leg: l }
                            from = to
                        }
                    }
                    return best
                }
                // Another point where it is now, so that it stays there.
                function addPoint(x, y) {
                    var on = nearest(x, y)
                    var next = points.slice()
                    next.splice(on.leg, 0, { x: on.x, y: on.y })
                    graphModel.setConnectionPoints(modelData.id, next)
                }
                function removePoint(index) {
                    var next = points.slice()
                    next.splice(index, 1)
                    graphModel.setConnectionPoints(modelData.id, next)
                }
                visible: a !== null && b !== null
                // A wire whose picture is not waited for is dashed.
                readonly property var atWork:
                    root.flow ? root.flow.wires[modelData.id] : undefined
                readonly property bool latest: atWork ? atWork.latest
                                                      : modelData.sync === 2
                preferredRendererType: latest ? Shape.GeometryRenderer
                                              : Shape.CurveRenderer
                onPulseTokenChanged: {
                    if (pulseToken <= 0)
                        return
                    pulseFade.stop()
                    if (!pulseActive)
                        pulseProgress = 0.0
                    pulseAlpha = 1.0
                    pulseActive = true
                    pulseHold.restart()
                }
                onDataPulseTokenChanged: {
                    if (dataPulseToken <= 0)
                        return
                    dataPulseFade.stop()
                    if (!dataPulseActive)
                        dataPulseProgress = 0.0
                    dataPulseAlpha = 0.52
                    dataPulseActive = true
                    dataPulseHold.restart()
                }

                NumberAnimation {
                    id: pulse
                    target: conn
                    property: "pulseProgress"
                    from: 0.0
                    to: 1.0
                    duration: 560
                    loops: Animation.Infinite
                    running: conn.pulseActive
                    easing.type: Easing.Linear
                }
                NumberAnimation {
                    id: pulseFade
                    target: conn
                    property: "pulseAlpha"
                    to: 0.0
                    duration: 260
                    easing.type: Easing.OutQuad
                    onFinished: conn.pulseActive = false
                }
                Timer {
                    id: pulseHold
                    interval: 130
                    repeat: false
                    onTriggered: pulseFade.restart()
                }
                NumberAnimation {
                    id: dataPulse
                    target: conn
                    property: "dataPulseProgress"
                    from: 0.0
                    to: 1.0
                    duration: 620
                    loops: Animation.Infinite
                    running: conn.dataPulseActive
                    easing.type: Easing.Linear
                }
                NumberAnimation {
                    id: dataPulseFade
                    target: conn
                    property: "dataPulseAlpha"
                    to: 0.0
                    duration: 240
                    easing.type: Easing.OutQuad
                    onFinished: conn.dataPulseActive = false
                }
                Timer {
                    id: dataPulseHold
                    interval: 150
                    repeat: false
                    onTriggered: dataPulseFade.restart()
                }

                ShapePath {
                    strokeColor: conn.hovered
                                 ? Qt.lighter(root.portIdColor(modelData.from),
                                              1.3)
                                 : root.portIdColor(modelData.from)
                    strokeWidth: conn.hovered ? 3 : 2
                    strokeStyle: conn.latest ? ShapePath.DashLine
                                             : ShapePath.SolidLine
                    dashPattern: [4, 3]
                    fillColor: "transparent"
                    PathSvg {
                        path: conn.legs.map(function(leg, i) {
                            return (i > 0 ? "" : "M " + leg.x0 + " " + leg.y0)
                                   + " C " + [leg.x1, leg.y1, leg.x2, leg.y2,
                                              leg.x3, leg.y3].join(" ")
                        }).join("")
                    }
                }
                Item {
                    id: pulseFlow
                    visible: conn.visible && !curveFlow.follows
                             && (conn.execLine ? conn.pulseAlpha
                                               : conn.dataPulseAlpha) > 0
                             && conn.lineLength > 1
                    opacity: conn.execLine ? conn.pulseAlpha
                                           : conn.dataPulseAlpha
                    x: conn.a ? conn.a.x : 0
                    y: conn.a ? conn.a.y : 0
                    width: conn.lineLength
                    height: 2
                    rotation: conn.lineAngle
                    transformOrigin: Item.Left

                    Rectangle {
                        readonly property real segmentWidth:
                            conn.execLine
                            ? Math.max(28, Math.min(72,
                                                    conn.lineLength * 0.38))
                            : Math.max(22, Math.min(58,
                                                    conn.lineLength * 0.30))
                        x: conn.lineLength * (conn.execLine
                                               ? conn.pulseProgress
                                               : conn.dataPulseProgress)
                           - segmentWidth * 0.5
                        y: -height / 2
                        width: segmentWidth
                        height: 2
                        radius: height / 2
                        gradient: Gradient {
                            orientation: Gradient.Horizontal
                            GradientStop {
                                position: 0.0
                                color: conn.execLine
                                       ? Qt.rgba(1.0, 0.95, 0.45, 0.0)
                                       : Qt.rgba(conn.dataFlowColor.r,
                                                 conn.dataFlowColor.g,
                                                 conn.dataFlowColor.b, 0.0)
                            }
                            GradientStop {
                                position: 0.5
                                color: conn.execLine
                                       ? Qt.rgba(1.0, 0.98, 0.75, 1.0)
                                       : conn.dataFlowColor
                            }
                            GradientStop {
                                position: 1.0
                                color: conn.execLine
                                       ? Qt.rgba(1.0, 0.95, 0.45, 0.0)
                                       : Qt.rgba(conn.dataFlowColor.r,
                                                 conn.dataFlowColor.g,
                                                 conn.dataFlowColor.b, 0.0)
                            }
                        }
                    }
                }

                // The same where it is not one line, in pieces short enough to
                // follow it.
                Loader {
                    id: curveFlow
                    readonly property bool follows:
                        root.curvedWires || conn.points.length > 0
                    readonly property bool flowing:
                        conn.execLine ? conn.pulseActive : conn.dataPulseActive
                    readonly property real progress:
                        conn.execLine ? conn.pulseProgress
                                      : conn.dataPulseProgress
                    active: conn.visible && follows && flowing
                            && conn.wireLength > 1
                    opacity: conn.execLine ? conn.pulseAlpha
                                           : conn.dataPulseAlpha
                    sourceComponent: Item {
                        id: pieces
                        readonly property int count: 12
                        // How much of the wire is lit, of 1.
                        readonly property real lit:
                            Math.min(0.38, 72 / conn.wireLength)
                        Repeater {
                            model: pieces.count
                            Rectangle {
                                required property int index
                                readonly property real along:
                                    (index + 0.5) / pieces.count
                                readonly property real t:
                                    curveFlow.progress
                                    + (along - 0.5) * pieces.lit
                                readonly property point at: conn.curveAt(t)
                                readonly property point way: conn.curveWay(t)
                                visible: t >= 0 && t <= 1
                                width: Math.hypot(way.x, way.y) * pieces.lit
                                       / pieces.count + 0.5
                                height: 2
                                x: at.x - width / 2
                                y: at.y - height / 2
                                rotation: Math.atan2(way.y, way.x)
                                          * 180 / Math.PI
                                opacity: 1 - Math.abs(2 * along - 1)
                                color: conn.execLine
                                       ? Qt.rgba(1.0, 0.98, 0.75, 1.0)
                                       : conn.dataFlowColor
                            }
                        }
                    }
                }

                // Invisible, around all of the wire and asked of the wire
                // itself, so the delete handle only shows while the pointer is
                // near it.
                Item {
                    id: wireStrip
                    readonly property real reach: 7
                    // A cubic never leaves what is around its four points.
                    readonly property var bounds: {
                        var xs = [], ys = []
                        for (var leg of conn.legs) {
                            xs.push(leg.x0, leg.x1, leg.x2, leg.x3)
                            ys.push(leg.y0, leg.y1, leg.y2, leg.y3)
                        }
                        if (xs.length === 0)
                            return Qt.rect(0, 0, 0, 0)
                        var left = Math.min(...xs) - reach
                        var top = Math.min(...ys) - reach
                        return Qt.rect(left, top, Math.max(...xs) + reach - left,
                                       Math.max(...ys) + reach - top)
                    }
                    visible: conn.visible
                    x: bounds.x; y: bounds.y
                    width: bounds.width; height: bounds.height
                    containmentMask: QtObject {
                        function contains(p: point): bool {
                            return p.x >= 0 && p.y >= 0 && p.x <= wireStrip.width
                                   && p.y <= wireStrip.height
                                   && conn.nearest(p.x + wireStrip.x,
                                                   p.y + wireStrip.y).away
                                      <= wireStrip.reach
                        }
                    }
                    HoverHandler { id: wireHover }
                    PhToolTip {
                        hovered: wireHover.hovered && text !== ""
                        text: conn.atWork ? conn.atWork.text : ""
                        textFormat: Text.PlainText
                    }
                    // Of a wire from scene to scene: whether it is waited for.
                    MouseArea {
                        anchors.fill: parent
                        enabled: conn.modelData.sync !== undefined && !conn.locked
                        acceptedButtons: Qt.RightButton
                        containmentMask: wireStrip.containmentMask
                        onPressed: graphModel.showWireMenu(conn.modelData.id)
                    }
                    // Double-clicked, it is given a point to be led by.
                    TapHandler {
                        enabled: !conn.locked
                        onDoubleTapped: (at) => conn.addPoint(
                            at.position.x + wireStrip.x,
                            at.position.y + wireStrip.y)
                    }
                }

                // The points it goes through: dragged, or double-clicked away.
                Repeater {
                    model: conn.points.length
                    Rectangle {
                        id: knot
                        required property int index
                        readonly property var at:
                            conn.points[index] || Qt.point(0, 0)
                        objectName: "wirePoint"
                        width: 10; height: 10; radius: 5
                        x: at.x - width / 2
                        y: at.y - height / 2
                        visible: conn.visible
                        color: knotArea.containsMouse || knotArea.pressed
                               ? Qt.lighter(root.portIdColor(conn.modelData.from), 1.3)
                               : root.portIdColor(conn.modelData.from)
                        MouseArea {
                            id: knotArea
                            anchors.fill: parent; anchors.margins: -3
                            hoverEnabled: true
                            enabled: !conn.locked
                            cursorShape: Qt.SizeAllCursor
                            property real pressX: 0
                            property real pressY: 0
                            property bool moving: false
                            function finish(keep) {
                                if (!moving)
                                    return
                                moving = false
                                var id = conn.modelData.id
                                var moved = root.livePoints[id]
                                if (keep && moved) {
                                    graphModel.setConnectionPoints(id, moved)
                                } else {
                                    root.livePoints = ({})
                                    root.rev++
                                }
                                root.endDrag()
                            }
                            onPressed: (m) => {
                                root.forceActiveFocus()
                                // Shift pans, as over a node.
                                if (m.modifiers & Qt.ShiftModifier) {
                                    m.accepted = false
                                    return
                                }
                                pressX = m.x; pressY = m.y
                            }
                            onPositionChanged: (m) => {
                                if (!pressed)
                                    return
                                if (!moving) {
                                    if (Math.abs(m.x - pressX)
                                        + Math.abs(m.y - pressY) < 4)
                                        return
                                    moving = true
                                    root.dragging = true
                                }
                                var to = world.mapFromItem(knotArea, m.x, m.y)
                                var next = conn.points.slice()
                                next[knot.index] = { x: to.x, y: to.y }
                                root.livePoints[conn.modelData.id] = next
                                root.rev++
                            }
                            onReleased: finish(true)
                            onCanceled: finish(false)
                            onDoubleClicked: conn.removePoint(knot.index)
                        }
                    }
                }

                // Delete handle in the middle of the wire, or of the leg that
                // is there: its points are left free.
                Rectangle {
                    readonly property var leg:
                        conn.legs[Math.floor(conn.legs.length / 2)]
                    readonly property point at: leg ? root.legAt(leg, 0.5)
                                                    : Qt.point(0, 0)
                    width: 12; height: 12; radius: 6
                    color: del.containsMouse ? theme.color.error
                                             : theme.color.graph.deleteHandle
                    border.color: theme.color.error; border.width: 1
                    x: at.x - 6
                    y: at.y - 6
                    visible: conn.visible && (conn.hovered || del.containsMouse)
                    MouseArea {
                        id: del
                        anchors.fill: parent; hoverEnabled: true
                        onClicked: graphModel.removeConnection(conn.modelData.id)
                    }
                    PhIcon {
                        anchors.centerIn: parent
                        name: "x"
                        color: theme.color.iconActive
                        size: 8
                    }
                }
            }
        }

        // What a scene shows of another of its own accord, where no wire
        // gives it that: to the node as a whole, for it has no pin.
        Repeater {
            model: root.flow ? root.flow.found : []
            delegate: Shape {
                id: foundWire
                required property var modelData
                objectName: "foundWire"
                readonly property var taker: root.nodeById[modelData.toNode]
                readonly property var a: {
                    root.rev
                    return modelData.fromPort ? root.portCenter(modelData.fromPort)
                                              : null
                }
                readonly property var b: {
                    root.rev
                    return taker ? Qt.point(root.nodeX(taker.id, taker.x),
                                            root.nodeY(taker.id, taker.y)
                                            + root.headerH / 2) : null
                }
                readonly property real dx: a && b ? b.x - a.x : 0
                readonly property real dy: a && b ? b.y - a.y : 0
                visible: a !== null && b !== null
                opacity: 0.6
                ShapePath {
                    strokeColor: theme.color.textMuted
                    strokeWidth: 1.5
                    strokeStyle: ShapePath.DashLine
                    dashPattern: [2, 4]
                    fillColor: "transparent"
                    startX: foundWire.a ? foundWire.a.x : 0
                    startY: foundWire.a ? foundWire.a.y : 0
                    PathCubic {
                        x: foundWire.b ? foundWire.b.x : 0
                        y: foundWire.b ? foundWire.b.y : 0
                        relativeControl1X: root.wireHandle(foundWire.dx, foundWire.dy)
                        relativeControl1Y: root.wireHandleY(foundWire.dy)
                        relativeControl2X: foundWire.dx
                            - root.wireHandle(foundWire.dx, foundWire.dy)
                        relativeControl2Y: foundWire.dy
                            - root.wireHandleY(foundWire.dy)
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
            readonly property real dx: a ? root.linkX - a.x : 0
            readonly property real dy: a ? root.linkY - a.y : 0
            // Drawn back from an input, it leaves that on the left.
            readonly property bool fromInput:
                !!root.portMap[root.linkFromPort]
                && root.portMap[root.linkFromPort].side === "in"
            readonly property real handle: fromInput ? -root.wireHandle(-dx, dy)
                                                     : root.wireHandle(dx, dy)
            ShapePath {
                strokeColor: root.portIdColor(root.linkFromPort); strokeWidth: 2; fillColor: "transparent"
                startX: linkShape.a ? linkShape.a.x : 0
                startY: linkShape.a ? linkShape.a.y : 0
                PathCubic {
                    x: root.linkX; y: root.linkY
                    relativeControl1X: linkShape.handle
                    relativeControl1Y: root.wireHandleY(linkShape.dy)
                    relativeControl2X: linkShape.dx - linkShape.handle
                    relativeControl2Y: linkShape.dy - root.wireHandleY(linkShape.dy)
                }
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
                // The node's rows share a label column, as a panel's do.
                readonly property PhLabelColumn labels: PhLabelColumn {
                    availableWidth: paramCol.width
                    minimumWidth: 46
                    maximumRatio: 0.45
                }
                readonly property bool locked: modelData.locked === true
                // Its class is gone -- the script asset was deleted, or the
                // file stopped compiling. The node keeps its place and its
                // wires so that undoing that brings it back whole; saying so
                // here is what stops it reading as an ordinary empty node.
                readonly property bool scriptMissing: modelData.scriptMissing === true
                // What is wrong with a node that is another graph.
                readonly property string problem: modelData.problem || ""
                readonly property bool broken: scriptMissing || problem !== ""
                // A node that is started, or a For Each: whether it goes on now.
                readonly property bool going: root.portVals[nodeId] !== undefined
                // What it did in the run looked at.
                readonly property var step: root.runSteps[nodeId]
                readonly property string stepState: step ? step.state : ""
                readonly property bool collapsed: root.isCollapsed(modelData)

                // Make this node the current selection. Called from nodeBody and
                // from each param editor (whose controls consume the press, so
                // nodeBody never sees it).
                function selectSelf() {
                    root.selectOnly(nodeId)
                }

                // Position is a single source of truth: live override (during a
                // drag) else the committed model value. rev forces re-eval.
                x: { root.rev; root.nodeX(nodeId, modelData.x) }
                y: { root.rev; root.nodeY(nodeId, modelData.y) }
                // Ports begin below the header and the parameter editors.
                property real bodyTop: root.headerH + root.paramsHeight(modelData)
                width: { root.rev; root.nodeWidthOf(modelData) }
                height: { root.rev; Math.max(root.nodeHeight(modelData),
                                             commentEditor.active ? root.headerH + commentEditor.height + 12 : 0) }
                // Brought forward by selecting it (root.stackOrder).
                z: root.stackOrder[nodeId] || 0
                radius: 6
                color: theme.color.graph.node
                // A state at work, live or in the run looked at, is framed.
                readonly property bool atWork: nodeRect.stepState === "running"
                                               || (nodeRect.going && !root.showsRun)
                                               || isStateOn
                // Of a Scene Flow that plays.
                readonly property bool isStateOn:
                    !!root.flow && root.flow.now.stateId === nodeId
                readonly property bool isStateNext:
                    !!root.flow && root.flow.now.nextId === nodeId
                border.width: stepState === "failed" || nodeRect.atWork
                              || isStateNext ? 2
                              : ((locked && root.viewedPart === "") || broken) ? 1 : 0
                border.color: stepState === "failed" ? theme.color.error
                              : nodeRect.atWork ? theme.color.accent
                              : isStateNext ? theme.color.warning
                              : broken ? theme.color.graph.nodeMissing
                                       : theme.color.graph.nodeLocked

                // Bottom layer covering the whole node: press anywhere to
                // select, drag empty areas to move. Param editors, ports and the
                // resize handle sit above it and consume their own presses, so
                // they keep working; only the gaps fall through to here.
                MouseArea {
                    id: nodeBody
                    anchors.fill: parent
                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                    // Grab offset from the node origin to the press point, in
                    // world coords (zoom-aware via mapFromItem).
                    property real grabDX: 0
                    property real grabDY: 0
                    // "armed" = pressed and eligible to drag; "moving" = an edit
                    // session is actually open. The gap between them is the drag
                    // threshold, so a plain click never opens (and commits) a
                    // no-op property edit — whose async refresh would otherwise
                    // rebuild the delegates and cancel the next interaction.
                    property bool armed: false
                    property bool moving: false
                    property real pressX: 0
                    property real pressY: 0
                    function beginDrag() {
                        var start = {}
                        var ids = root.selectionList()
                        for (var i = 0; i < ids.length; ++i) {
                            var n = root.nodeById[ids[i]]
                            if (!n || n.locked === true)
                                continue
                            start[ids[i]] = { x: root.nodeX(ids[i], n.x),
                                              y: root.nodeY(ids[i], n.y) }
                        }
                        if (!(nodeRect.nodeId in start))
                            start[nodeRect.nodeId] = { x: root.nodeX(nodeRect.nodeId, modelData.x),
                                                       y: root.nodeY(nodeRect.nodeId, modelData.y) }
                        root.dragStart = start
                        // A wire between two of them goes along with them.
                        var ways = {}
                        for (var wire of root.connData)
                            if (wire.points.length > 0
                                    && [wire.from, wire.to].every(
                                        (port) => root.portMap[port]
                                            && root.portMap[port].nodeId in start))
                                ways[wire.id] = root.wirePoints(wire)
                        root.dragStartPoints = ways
                        moving = true
                        root.dragging = true
                        graphModel.beginEdit()
                        graphModel.beginNodeDrag()
                    }
                    function commitMove() {
                        if (!moving)
                            return
                        var ids = Object.keys(root.dragStart)
                        for (var i = 0; i < ids.length; ++i) {
                            var p = root.live[ids[i]]
                            if (p)
                                graphModel.setNodePosition(ids[i], p.x, p.y)
                        }
                        for (var wire in root.dragStartPoints)
                            if (root.livePoints[wire])
                                graphModel.setConnectionPoints(
                                    wire, root.livePoints[wire])
                        moving = false
                        root.dragStart = ({})
                        root.dragStartPoints = ({})
                        root.endDrag()
                        graphModel.endEdit()
                        graphModel.endNodeDrag()
                    }
                    // Double-clicking a group descends into its sub-graph.
                    onDoubleClicked: (m) => {
                        if (m.button === Qt.LeftButton
                                && nodeRect.modelData.isGroup === true)
                            graphModel.enterGroup(nodeRect.nodeId)
                        // And a comment is written where it is read.
                        if (m.button === Qt.LeftButton && !nodeRect.locked
                                && nodeRect.modelData.isComment === true
                                && !nodeRect.collapsed)
                            commentEditor.active = true
                    }
                    onPressed: (m) => {
                        root.forceActiveFocus()
                        if (m.button === Qt.RightButton) {
                            if (!root.isSelected(nodeRect.nodeId))
                                root.selectOnly(nodeRect.nodeId)
                            graphModel.showNodeMenu(nodeRect.nodeId)
                            return
                        }
                        // Shift is the pan modifier: reject the press so it
                        // falls through to the background pan (no selection).
                        if (m.modifiers & Qt.ShiftModifier) {
                            m.accepted = false
                            return
                        }
                        // Ctrl toggles this node in the selection (no drag).
                        if (m.modifiers & Qt.ControlModifier) {
                            root.toggleSelect(nodeRect.nodeId)
                            return
                        }
                        // Plain click on an unselected node selects only it;
                        // clicking one already in the set keeps the set so the
                        // whole selection can be dragged together.
                        if (!root.isSelected(nodeRect.nodeId))
                            root.selectOnly(nodeRect.nodeId)
                        if (nodeRect.locked)
                            return
                        // Arm a drag; it starts on the first move past the
                        // threshold (see onPositionChanged).
                        var w = world.mapFromItem(nodeBody, m.x, m.y)
                        grabDX = w.x - root.nodeX(nodeRect.nodeId, modelData.x)
                        grabDY = w.y - root.nodeY(nodeRect.nodeId, modelData.y)
                        pressX = m.x; pressY = m.y
                        armed = true
                    }
                    onPositionChanged: (m) => {
                        if (!armed)
                            return
                        if (!moving) {
                            if (Math.abs(m.x - pressX) + Math.abs(m.y - pressY) < 4)
                                return
                            beginDrag()
                        }
                        var w = world.mapFromItem(nodeBody, m.x, m.y)
                        var self = root.dragStart[nodeRect.nodeId]
                        var nx = w.x - grabDX, ny = w.y - grabDY
                        var dx = self ? nx - self.x : 0
                        var dy = self ? ny - self.y : 0
                        // Only update the local live overrides while dragging;
                        // the engine positions are committed once on release
                        // (setNodePosition per node per move is a cross-thread
                        // post and gets expensive with a large selection).
                        var ids = Object.keys(root.dragStart)
                        for (var i = 0; i < ids.length; ++i) {
                            var st = root.dragStart[ids[i]]
                            root.live[ids[i]] = { x: st.x + dx, y: st.y + dy }
                        }
                        for (var wire in root.dragStartPoints)
                            root.livePoints[wire] = root.dragStartPoints[wire].map(
                                (at) => ({ x: at.x + dx, y: at.y + dy }))
                        root.rev++
                    }
                    onReleased: { armed = false; commitMove() }
                    onCanceled: {
                        armed = false
                        if (!moving)
                            return
                        moving = false
                        root.dragStart = ({})
                        root.dragStartPoints = ({})
                        root.endDrag()
                        graphModel.endEdit()
                        graphModel.endNodeDrag()
                    }
                }

                // Header (visual only; dragging/selection handled by nodeBody).
                Rectangle {
                    id: header
                    width: parent.width; height: root.headerH
                    radius: nodeRect.radius
                    color: theme.color.graph.nodeHeader
                    // Square off the bottom corners (only the top follows the
                    // node radius).
                    Rectangle {
                        anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
                        height: parent.radius; color: parent.color
                    }
                    // One started and at work, and how far it is when it says.
                    Rectangle {
                        visible: nodeRect.going
                        anchors { left: parent.left; bottom: parent.bottom }
                        height: 2
                        width: parent.width * (nodeRect.going ? root.portVals[nodeRect.nodeId] : 0)
                        color: theme.color.accent
                    }
                    Row {
                        id: headerTools
                        anchors.right: parent.right; anchors.rightMargin: 6
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 4
                        // How it went in the run looked at.
                        PhIcon {
                            visible: nodeRect.stepState !== ""
                            anchors.verticalCenter: parent.verticalCenter
                            name: nodeRect.stepState === "" ? ""
                                : runs.stateIcon(nodeRect.stepState)
                            color: runs.stateColor(nodeRect.stepState)
                            size: 13
                            PhToolTip {
                                text: nodeRect.step ? root.stepText(nodeRect.step) : ""
                                textFormat: Text.PlainText
                            }
                        }
                        HeaderToggle {
                            visible: nodeRect.modelData.startable === true
                                     // What it is given comes from a run.
                                     && !(nodeRect.modelData.isEach === true && runs.visible)
                            icon: nodeRect.going ? "player-stop" : "player-play"
                            checked: nodeRect.going
                            toolTip: nodeRect.going ? qsTr("Cancel") : qsTr("Start")
                            onToggled: nodeRect.going ? graphModel.endSession(nodeRect.nodeId)
                                                      : graphModel.executeNode(nodeRect.nodeId)
                        }
                        // Opens / closes the live preview. Only on a node
                        // with a pin worth previewing.
                        HeaderToggle {
                            visible: (nodeRect.modelData.previewPorts || []).length > 0
                            icon: nodeRect.modelData.previewVisible === true ? "eye" : "eye-off"
                            checked: nodeRect.modelData.previewVisible === true
                            toolTip: (checked ? qsTr("Hide preview") : qsTr("Show preview")) + " (P)"
                            onToggled: graphModel.setNodeProperty(nodeRect.nodeId,
                                           "previewVisible", !checked)
                        }
                        // Edit-lock indicator (toggled from the Outliner / Inspector).
                        PhIcon {
                            visible: nodeRect.locked && root.viewedPart === ""
                            anchors.verticalCenter: parent.verticalCenter
                            name: "lock"
                            color: theme.color.warning
                            size: 13
                        }
                    }
                    Row {
                        anchors.left: parent.left; anchors.leftMargin: 4
                        anchors.right: parent.right
                        anchors.rightMargin: headerTools.width > 0 ? headerTools.width + 10 : 8
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 5
                        // Collapses the node to this header (H).
                        HeaderToggle {
                            id: collapseToggle
                            icon: nodeRect.collapsed ? "chevron-right" : "chevron-down"
                            checked: !nodeRect.collapsed
                            toolTip: (nodeRect.collapsed ? qsTr("Expand") : qsTr("Collapse")) + " (H)"
                            onToggled: graphModel.setNodeProperty(nodeRect.nodeId,
                                           "collapsed", !nodeRect.collapsed)
                        }
                        Rectangle {
                            id: policyBadge
                            visible: modelData.isComment !== true
                            readonly property color policyColor:
                                root.executionPolicyColor(modelData.executionPolicy)
                            width: 20
                            height: 18
                            radius: 3
                            color: Qt.rgba(policyColor.r, policyColor.g,
                                           policyColor.b, 0.14)
                            border.color: policyColor
                            border.width: 1
                            anchors.verticalCenter: parent.verticalCenter
                            PhToolTip {
                                hovered: policyHover.containsMouse
                                text: root.executionPolicyTooltip(modelData.executionPolicy)
                            }
                            PhIcon {
                                anchors.centerIn: parent
                                name: root.executionPolicyIcon(modelData.executionPolicy)
                                color: policyBadge.policyColor
                                size: 12
                            }
                            MouseArea {
                                id: policyHover
                                anchors.fill: parent
                                hoverEnabled: true
                                acceptedButtons: Qt.NoButton
                            }
                        }
                        Rectangle {
                            id: missingBadge
                            visible: nodeRect.broken
                            width: 20
                            height: 18
                            radius: 3
                            readonly property color missingColor: theme.color.graph.nodeMissing
                            color: Qt.rgba(missingColor.r, missingColor.g,
                                           missingColor.b, 0.14)
                            border.color: missingColor
                            border.width: 1
                            anchors.verticalCenter: parent.verticalCenter
                            PhToolTip {
                                hovered: missingHover.containsMouse
                                text: nodeRect.problem !== "" ? nodeRect.problem
                                      : modelData.scriptDiagnostic
                                      && modelData.scriptDiagnostic.length > 0
                                      ? modelData.scriptDiagnostic
                                      : qsTr("This node's script is missing. Restore the script asset to bring it back.")
                            }
                            PhIcon {
                                anchors.centerIn: parent
                                name: "alert-triangle"
                                color: missingBadge.missingColor
                                size: 12
                            }
                            MouseArea {
                                id: missingHover
                                anchors.fill: parent
                                hoverEnabled: true
                                acceptedButtons: Qt.NoButton
                            }
                        }
                        Rectangle {
                            id: asyncBadge
                            readonly property color statusColor:
                                root.asyncStatusColor(modelData)
                            visible: modelData.asyncNode === true
                            width: 20
                            height: 18
                            radius: 3
                            color: Qt.rgba(statusColor.r, statusColor.g,
                                           statusColor.b, 0.14)
                            border.color: statusColor
                            border.width: 1
                            anchors.verticalCenter: parent.verticalCenter
                            PhToolTip {
                                hovered: asyncHover.containsMouse
                                text: root.asyncStatusTooltip(modelData)
                            }
                            PhIcon {
                                anchors.centerIn: parent
                                name: root.asyncStatusIcon(modelData)
                                color: asyncBadge.statusColor
                                size: 12
                            }
                            MouseArea {
                                id: asyncHover
                                anchors.fill: parent
                                hoverEnabled: true
                                acceptedButtons: Qt.NoButton
                            }
                        }
                        Text {
                            text: modelData.name
                            textFormat: Text.PlainText
                            color: theme.color.textStrong; font.pixelSize: theme.font.size.medium; font.bold: true
                            elide: Text.ElideRight
                            anchors.verticalCenter: parent.verticalCenter
                            width: Math.min(implicitWidth,
                                            Math.max(0, parent.width
                                                - collapseToggle.width
                                                - parent.spacing
                                                - policyBadge.width
                                                - parent.spacing
                                                - (missingBadge.visible
                                                   ? missingBadge.width
                                                     + parent.spacing
                                                   : 0)
                                                - (asyncBadge.visible
                                                   ? asyncBadge.width
                                                     + parent.spacing
                                                   : 0)))
                        }
                        // Renamed nodes lose the type hint from their name, so
                        // show the friendly type as a dim subtitle.
                        Text {
                            id: typeLabel
                            // A node that is another graph goes by its name.
                            visible: (modelData.typeLabel ?? "") !== ""
                                     && modelData.name !== modelData.typeLabel
                                     && modelData.isPart !== true
                            text: modelData.typeLabel ?? ""
                            color: theme.color.textFaint; font.pixelSize: theme.font.size.small
                            elide: Text.ElideRight
                            anchors.verticalCenter: parent.verticalCenter
                            // What the name leaves: the name says more.
                            width: Math.min(implicitWidth, Math.max(0, parent.width - x))
                        }
                    }
                }

                Text {
                    visible: nodeRect.modelData.isComment === true
                             && !nodeRect.collapsed && !commentEditor.active
                    x: 12
                    y: root.headerH + 6
                    width: parent.width - 24
                    height: parent.height - y
                    clip: true
                    readonly property bool blank: (nodeRect.modelData.comment ?? "") === ""
                    text: blank ? root.commentHint : nodeRect.modelData.comment
                    textFormat: Text.PlainText
                    wrapMode: Text.Wrap
                    color: blank ? theme.color.textFaint : theme.color.text
                    font.pixelSize: theme.font.size.medium
                }
                Loader {
                    id: commentEditor
                    active: false
                    x: 6
                    y: root.headerH + 6
                    width: parent.width - 12
                    sourceComponent: PhTextAreaField {
                        objectName: "commentEditor"
                        text: nodeRect.modelData.comment ?? ""
                        focus: true
                        onCommit: t => graphModel.setNodeProperty(nodeRect.nodeId, "text", t)
                        // Left, it is read again. A rebuild waits until then.
                        property bool wasEdited: false
                        onEditingChanged: {
                            if (editing) {
                                wasEdited = true
                                root.fieldEditBegin()
                            } else if (wasEdited) {
                                root.fieldEditEnd()
                                // Not at once: what was typed is still to be
                                // handed over.
                                Qt.callLater(() => { commentEditor.active = false })
                            }
                        }
                        Component.onCompleted: Qt.callLater(startEditing)
                    }
                }

                // Parameter editors (reflection-driven: number/enum/bool).
                Column {
                    id: paramCol
                    x: 8
                    y: root.headerH + root.paramTopPad
                    width: parent.width - 16
                    spacing: 0
                    enabled: !nodeRect.locked
                    visible: !nodeRect.collapsed
                    Item {
                        visible: nodeRect.modelData.manualTrigger === true
                        width: paramCol.width
                        height: visible ? root.paramRowH : 0
                        PhButton {
                            text: "Trigger"
                            width: 74
                            height: 20
                            anchors.centerIn: parent
                            onClicked: {
                                nodeRect.selectSelf()
                                root.forceActiveFocus()
                                graphModel.executeNode(nodeRect.nodeId)
                            }
                        }
                    }
                    Repeater {
                        // Hidden rows are not built at all: a canvas of
                        // pin-only nodes carries no editors.
                        model: root.showsParams(nodeRect.modelData)
                               ? (nodeRect.modelData.params || []) : []
                        // The rows and the editors are the property panel's:
                        // whatever a type gets there, it gets here.
                        delegate: FocusScope {
                            id: paramRow
                            required property var modelData
                            width: paramCol.width
                            height: root.paramRowH
                            // A focused field holds off rebuilds, which would
                            // destroy it mid-edit.
                            onActiveFocusChanged: {
                                if (activeFocus) { nodeRect.selectSelf(); root.fieldEditBegin() }
                                else root.fieldEditEnd()
                            }
                            PropertyField {
                                anchors.left: parent.left; anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                compact: true
                                labelColumn: nodeRect.labels
                                prop: paramRow.modelData
                                objectKey: nodeRect.nodeId
                                commit: (n, v) => { nodeRect.selectSelf()
                                                    graphModel.setNodeProperty(nodeRect.nodeId, n, v) }
                                editBegin: () => { nodeRect.selectSelf(); graphModel.beginEdit()
                                                   root.fieldEditBegin() }
                                editEnd: () => { graphModel.endEdit(); root.fieldEditEnd() }
                                refCandidatesFor: t => graphModel.refCandidates(t)
                                commitRef: (n, id) => { nodeRect.selectSelf()
                                                        graphModel.setNodeRefProperty(nodeRect.nodeId, n, id) }
                                commitRefAsset: (n, path) => { nodeRect.selectSelf()
                                                               graphModel.setNodeRefPropertyFromAsset(nodeRect.nodeId, n, path) }
                                commitNewAsset: (n, t) => graphModel.newNodeAsset(nodeRect.nodeId, n, t)
                            }
                        }
                    }
                }

                // Outline drawn above the header/params (so they can't cover
                // it) but below the ports, which straddle the node edges. It
                // carries no MouseArea, so input passes through.
                Rectangle {
                    anchors.fill: parent
                    radius: nodeRect.radius
                    color: "transparent"
                    border.color: (root.selectedIds, root.isSelected(nodeRect.nodeId)) ? theme.color.graph.nodeSelected
                                                              : theme.color.graph.nodeBorder
                    border.width: (root.selectedIds, root.isSelected(nodeRect.nodeId)) ? 2 : 1
                }

                // A collapsed node's one IN and one OUT, where all its wires
                // meet. Dragging from one picks the pin on release, from what
                // it is dropped on.
                Repeater {
                    model: nodeRect.collapsed
                           ? [{ side: "in", ports: nodeRect.modelData.inputs },
                              { side: "out", ports: nodeRect.modelData.outputs }]
                             .filter(s => s.ports.length > 0)
                           : []
                    delegate: Item {
                        id: joint
                        required property var modelData
                        readonly property bool anyLinkable: {
                            if (!root.linking)
                                return true
                            for (var i = 0; i < modelData.ports.length; ++i)
                                if (root.linkPortState(modelData.ports[i].id) === "compatible")
                                    return true
                            return false
                        }
                        width: 1; height: 1
                        x: modelData.side === "in" ? 0 : nodeRect.width
                        y: root.headerH / 2
                        Rectangle {
                            anchors.centerIn: parent
                            width: root.portRadius * 2; height: root.portRadius * 2
                            radius: root.portRadius
                            opacity: joint.anyLinkable ? 1.0 : 0.35
                            color: root.portColor(joint.modelData.ports[0])
                            border.color: root.linking && joint.anyLinkable
                                          ? theme.color.graph.portCompatible
                                          : theme.color.graph.portBorder
                            border.width: root.linking && joint.anyLinkable ? 2 : 1
                            PhToolTip {
                                hovered: jointArea.containsMouse
                                when: !root.linking
                                text: joint.modelData.ports.map(p => root.portToolTip(p)).join("\n")
                            }
                            MouseArea {
                                id: jointArea
                                anchors.fill: parent; anchors.margins: -4
                                hoverEnabled: true
                                onPressed: root.beginLinkFromNode(nodeRect.nodeId,
                                                                  joint.modelData.side)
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
                    }
                }

                // Input ports (left edge).
                Repeater {
                    model: nodeRect.collapsed ? [] : modelData.inputs
                    delegate: Item {
                        required property var modelData
                        required property int index
                        readonly property string linkState: root.linkPortState(modelData.id)
                        width: 1; height: 1
                        x: 0
                        y: nodeRect.bodyTop + index * root.portRowH + root.portRowH / 2
                        Rectangle {
                            anchors.centerIn: parent
                            width: root.portRadius * 2; height: root.portRadius * 2
                            radius: root.portRadius
                            opacity: parent.linkState === "disabled" ? 0.35 : 1.0
                            color: root.portColor(parent.modelData)
                            border.color: parent.linkState === "compatible"
                                          ? theme.color.graph.portCompatible
                                          : theme.color.graph.portBorder
                            border.width: parent.linkState === "compatible" ? 2 : 1
                            PhToolTip {
                                hovered: inPortArea.containsMouse
                                when: !root.linking
                                text: root.portToolTip(parent.parent.modelData)
                            }
                            MouseArea {
                                id: inPortArea
                                anchors.fill: parent; anchors.margins: -4
                                hoverEnabled: true
                                onPressed: root.beginLinkFromPort(parent.parent.modelData.id)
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
                            text: root.humanizeName(parent.modelData.name)
                            textFormat: Text.PlainText
                            color: theme.color.graph.portLabel; font.pixelSize: theme.font.size.normal
                        }
                    }
                }

                // Output ports (right edge).
                Repeater {
                    model: nodeRect.collapsed ? [] : modelData.outputs
                    delegate: Item {
                        required property var modelData
                        required property int index
                        readonly property string linkState: root.linkPortState(modelData.id)
                        width: 1; height: 1
                        x: nodeRect.width
                        y: nodeRect.bodyTop + index * root.portRowH + root.portRowH / 2
                        Rectangle {
                            anchors.centerIn: parent
                            width: root.portRadius * 2; height: root.portRadius * 2
                            radius: root.portRadius
                            opacity: parent.linkState === "disabled" ? 0.35 : 1.0
                            color: root.portColor(parent.modelData)
                            border.color: parent.linkState === "compatible"
                                          ? theme.color.graph.portCompatible
                                          : theme.color.graph.portBorder
                            border.width: parent.linkState === "compatible" ? 2 : 1
                            PhToolTip {
                                hovered: outPortArea.containsMouse
                                when: !root.linking
                                text: root.portToolTip(parent.parent.modelData)
                            }
                            MouseArea {
                                id: outPortArea
                                anchors.fill: parent; anchors.margins: -4
                                hoverEnabled: true
                                onPressed: root.beginLinkFromPort(parent.parent.modelData.id)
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
                            id: outLabel
                            objectName: "outLabel"
                            readonly property var value: {
                                var v = root.portVals[parent.modelData.id]
                                return v === undefined ? parent.modelData.value : v
                            }
                            readonly property string label: root.humanizeName(parent.modelData.name)
                            // Inside the node: the whole row, or its right half
                            // when an input shares the row.
                            readonly property real room: nodeRect.width
                                * (parent.index < nodeRect.modelData.inputs.length ? 0.5 : 1) - 16
                            anchors.right: parent.right; anchors.rightMargin: 10
                            anchors.verticalCenter: parent.verticalCenter
                            width: Math.min(implicitWidth, Math.max(0, room))
                            text: value ? label + " = " + root.oneLine(value) : label
                            textFormat: Text.PlainText
                            maximumLineCount: 1; elide: Text.ElideRight
                            horizontalAlignment: Text.AlignRight
                            color: theme.color.graph.portLabel; font.pixelSize: theme.font.size.normal
                            PhToolTip {
                                when: outLabel.truncated && !root.linking
                                text: outLabel.label + " = " + outLabel.value
                                textFormat: Text.PlainText
                            }
                        }
                    }
                }

                // Live preview strip below the pins. Closed, nothing of it is
                // built and the model reads nothing for it.
                Loader {
                    active: nodeRect.modelData.previewVisible === true
                    anchors { left: parent.left; right: parent.right
                              bottom: parent.bottom }
                    anchors.margins: 6
                    height: root.previewH - 12
                    sourceComponent: NodePreview {
                        nodeId: nodeRect.nodeId
                        preview: root.nodePreviews[nodeRect.nodeId]
                        tint: root.portColor(root.previewPortOf(nodeRect.modelData))
                        portCount: (nodeRect.modelData.previewPorts || []).length
                        viewScale: world.scale
                    }
                }

                // Resize handle (bottom-right): live width override while
                // dragging, one undoable command on release.
                MouseArea {
                    id: resizeHandle
                    anchors { right: parent.right; bottom: parent.bottom }
                    width: 14; height: 14
                    cursorShape: Qt.SizeHorCursor
                    preventStealing: true
                    property real grabDX: 0
                    onPressed: (m) => {
                        var w = world.mapFromItem(resizeHandle, m.x, m.y)
                        grabDX = (nodeRect.x + nodeRect.width) - w.x
                    }
                    onPositionChanged: (m) => {
                        if (!pressed) return
                        var w = world.mapFromItem(resizeHandle, m.x, m.y)
                        root.live[nodeRect.nodeId] =
                            { w: Math.max(120, w.x + grabDX - nodeRect.x) }
                        root.rev++
                    }
                    onReleased: {
                        var l = root.live[nodeRect.nodeId]
                        if (l && l.w !== undefined)
                            graphModel.setNodeProperty(nodeRect.nodeId, "width", l.w)
                    }
                    Rectangle {
                        width: 8; height: 1; color: theme.color.graph.gridDash; rotation: -45
                        x: 4; y: 9
                    }
                    Rectangle {
                        width: 4; height: 1; color: theme.color.graph.gridDash; rotation: -45
                        x: 8; y: 11
                    }
                }

            }
        }
    }

    // Hint when empty.
    Text {
        anchors.centerIn: parent
        visible: root.nodeData.length === 0
        text: "Right-click to add a node"
        color: theme.color.graph.emptyHint; font.pixelSize: theme.font.size.huge
    }

    // Playback of this panel's scene, at the foot between the readouts.
    ScenePlaybackBar {
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 6
        z: 5
        sceneId: documentSceneId
    }

    // FPS readout: graph has no rendered viewport, so only the scene (runtime
    // update rate) is shown, and none for a model, which never runs. Polled on
    // a timer, not per frame: a FrameAnimation keeps the window rendering every
    // frame just to run, which kept the whole editor window redrawing and
    // presenting continuously.
    Text {
        id: fpsText
        visible: (editorState.sceneStates[documentSceneId] ?? "Stopped") !== "Model"
        anchors.left: parent.left
        anchors.bottom: parent.bottom
        anchors.margins: 6
        z: 1
        property real sceneFps: 0
        text: sceneFps.toFixed(2) + " FPS"
        color: theme.color.graph.overlayText
        font.pixelSize: theme.font.size.normal
    }
    Timer {
        interval: 250
        repeat: true
        running: fpsText.visible
        triggeredOnStart: true
        onTriggered: fpsText.sceneFps = graphModel ? graphModel.sceneFps() : 0
    }

    // Zoom readout (bottom-right). Click to reset to 100%.
    Text {
        id: zoomText
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.margins: 6
        z: 1
        text: Math.round(world.scale * 100) + "%"
        color: theme.color.graph.overlayText
        font.pixelSize: theme.font.size.normal
        MouseArea {
            anchors.fill: parent
            cursorShape: Qt.PointingHandCursor
            onClicked: root.zoomAt(root.width / 2, root.height / 2,
                                   1 / world.scale)
        }
    }

    // View controls (top-right), home where the 2D viewport has it.
    ViewportButtonGroup {
        anchors.top: parent.top
        anchors.right: parent.right
        anchors.margins: 6
        z: 5

        // Pins only on every node, properties left to the property panel.
        ViewportToolButton {
            icon: "adjustments"
            checked: !root.paramsHiddenAll
            label: root.paramsHiddenAll ? qsTr("Show properties on nodes")
                                        : qsTr("Hide properties on nodes")
            onTapped: root.paramsHiddenAll = !root.paramsHiddenAll
        }
        ViewportToolButton {
            icon: "home"
            label: qsTr("Frame all nodes")
            onTapped: root.frameAll()
        }
    }

    // Navigation tools down the right edge, where the 2D and 3D viewports
    // have them (under the 3D view's 84 px axis gizmo), so the hand is in the
    // same place whichever kind of scene is open. Press and drag off the
    // button: up / down zooms, any direction pans.
    ViewportButtonGroup {
        anchors.top: parent.top
        anchors.right: parent.right
        anchors.topMargin: 6 + 84 + 4
        anchors.rightMargin: 6
        vertical: true
        z: 5

        ViewportNavButton {
            view: root
            tool: root.navZoom
            icon: "zoom-in"
            toolTip: qsTr("Zoom — drag up or down")
        }
        ViewportNavButton {
            view: root
            tool: root.navPan
            icon: "hand-stop"
            toolTip: qsTr("Pan — drag")
        }
    }

    // ── Marquee (rubber-band) selection rectangle, in screen coordinates ──────
    PhMarqueeRect {
        z: 4
        area: root.marqueeActive
              ? Qt.rect(Math.min(root.marqueeX0, root.marqueeX1),
                        Math.min(root.marqueeY0, root.marqueeY1),
                        Math.abs(root.marqueeX1 - root.marqueeX0),
                        Math.abs(root.marqueeY1 - root.marqueeY0))
              : Qt.rect(0, 0, 0, 0)
    }

    // ── Breadcrumb: "Root > AAA > BBB", always shown (Root at the top level) ───
    Rectangle {
        id: breadcrumbBar
        anchors.left: parent.left
        anchors.top: parent.top
        anchors.margins: 6
        z: 5
        visible: root.breadcrumbData.length > 0
        height: 24
        width: crumbRow.width + 16
        radius: 4
        color: theme.color.graph.crumbBackground
        border.color: theme.color.graph.nodeBorder
        border.width: 1

        Row {
            id: crumbRow
            anchors.verticalCenter: parent.verticalCenter
            anchors.left: parent.left
            anchors.leftMargin: 8
            spacing: 4

            Repeater {
                model: root.breadcrumbData
                delegate: Row {
                    required property var modelData
                    required property int index
                    spacing: 4
                    Text {
                        text: index > 0 ? "›" : ""
                        color: theme.color.graph.crumbSeparator
                        font.pixelSize: theme.font.size.medium
                        anchors.verticalCenter: parent.verticalCenter
                    }
                    Text {
                        text: modelData.name
                        textFormat: Text.PlainText
                        color: index === root.breadcrumbData.length - 1
                               ? theme.color.graph.crumbCurrent
                               : theme.color.graph.crumbLink
                        font.pixelSize: theme.font.size.medium
                        font.bold: index === root.breadcrumbData.length - 1
                        anchors.verticalCenter: parent.verticalCenter
                        MouseArea {
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            enabled: index < root.breadcrumbData.length - 1
                            onClicked: graphModel.exitToDepth(index)
                        }
                    }
                }
            }
        }
    }

    // A press anywhere else puts the list away, and still does what it does.
    MouseArea {
        anchors.fill: parent
        z: 4
        visible: runs.open
        acceptedButtons: Qt.AllButtons
        onPressed: m => { runs.open = false; m.accepted = false }
    }

    GraphRuns {
        id: runs
        anchors.left: breadcrumbBar.left
        anchors.top: breadcrumbBar.bottom
        anchors.topMargin: 4
        z: 5
        view: graphModel ? graphModel.runView : null
    }

    SceneFlowView {
        id: flowView
        anchors.left: breadcrumbBar.left
        anchors.top: breadcrumbBar.bottom
        anchors.topMargin: 4
        z: 5
        view: root.flow
    }

    ShaderGraphView {
        anchors.right: parent.right
        anchors.bottom: zoomText.top
        anchors.margins: 6
        z: 5
        view: graphModel ? graphModel.shaderView : null
    }

    GraphChat {
        anchors.right: parent.right
        anchors.bottom: zoomText.top
        anchors.margins: 6
        z: 5
        model: graphModel
        chats: root.nodeData.filter(n => n.type === "ChatTriggerNode")
                                .map(n => ({ id: n.id, name: n.name }))
    }

    // Looking inside another graph: whose it is, and the way to change it.
    Rectangle {
        anchors.left: breadcrumbBar.right
        anchors.top: breadcrumbBar.top
        anchors.leftMargin: 6
        z: 5
        visible: root.viewedPart !== ""
        height: 24
        width: partRow.width + 16
        radius: 4
        color: theme.color.graph.crumbBackground
        border.color: theme.color.graph.nodeLocked
        border.width: 1

        Row {
            id: partRow
            anchors.verticalCenter: parent.verticalCenter
            anchors.left: parent.left
            anchors.leftMargin: 8
            spacing: 6
            PhIcon {
                anchors.verticalCenter: parent.verticalCenter
                name: "lock"
                color: theme.color.graph.nodeLocked
                size: 13
            }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: qsTr("Another graph, shown as it runs")
                color: theme.color.graph.crumbSeparator
                font.pixelSize: theme.font.size.medium
            }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: qsTr("Open Graph")
                color: theme.color.graph.crumbLink
                font.pixelSize: theme.font.size.medium
                font.underline: openPartArea.containsMouse
                MouseArea {
                    id: openPartArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: graphModel.openGraph(root.viewedPart)
                }
            }
        }
    }
}
