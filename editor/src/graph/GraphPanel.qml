import QtQuick
import QtQuick.Controls
import "../common/controls"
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

    // Snapshots + derived lookup tables, rebuilt on graphChanged.
    property var nodeData: []
    property var connData: []
    property var nodeById: ({})
    property var portMap: ({})
    property var portById: ({})
    // Live port values ({portId: text}), refreshed per tick while the scene
    // runs — overrides the snapshot value without rebuilding delegates.
    property var portVals: ({})
    // Live node preview images ({nodeId: image://phlive URL}); a node with an
    // entry grows a preview strip below its ports.
    property var nodePreviews: ({})
    property var previousPortVals: ({})
    property var pulsePorts: ({})
    property var dataPulseConnections: ({})
    property int pulseSerial: 0

    // Live drag overrides (id -> {x,y}) and a revision counter that geometry
    // bindings depend on so they re-evaluate without rebuilding delegates.
    property var live: ({})
    property int rev: 0

    // Primary selection (mirrored to the outliner/inspector hub) plus the full
    // multi-selection set (id -> true) used for group/delete/drag.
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

    // Keep the model informed of the selection so native menus can act on it.
    onSelectedIdsChanged: if (graphModel) graphModel.setCanvasSelection(selectionList())

    // Breadcrumb path (root -> current group) as [{id,name}].
    property var breadcrumbData: []

    // Per-container view transform (pan/zoom). Each group (and the root) keeps
    // its own view so entering/leaving a group restores where you last were
    // instead of carrying over the parent's transform.
    property var viewTransforms: ({})
    property string currentContainerKey: ""
    // A node the canvas should center on once it appears in the current
    // container (set by an outliner double-click focus request).
    property string pendingFocusId: ""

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
        // After a rebuild no delegate (hence no field) is focused; reset the
        // guard so a lost focus-out signal can't leave it stuck.
        editingFields = 0
        syncPortValues(graphModel ? graphModel.portValues() : ({}))
        pulsePorts = ({})
        dataPulseConnections = ({})
        rev++
    }

    // Friendly display name, by the one rule every panel uses.
    readonly property PhNaming naming: PhNaming {}
    function humanizeName(s) { return naming.humanize(s) }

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
    // Inform the shared hub of the primary selection (empty picks the scene).
    function syncPrimary(id) { selectedNodeId = id; graphModel.selectNode(id) }
    function selectOnly(id) {
        var m = {}; m[id] = true; selectedIds = m
        syncPrimary(id)
    }
    function toggleSelect(id) {
        var m = Object.assign({}, selectedIds)
        if (id in m) {
            delete m[id]; selectedIds = m
            var keys = Object.keys(m)
            syncPrimary(keys.length ? keys[keys.length - 1] : "")
        } else {
            m[id] = true; selectedIds = m
            syncPrimary(id)
        }
    }
    function clearSelection() {
        selectedIds = ({}); selectedNodeId = ""
        graphModel.selectNode("")
    }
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
        syncPrimary(keys.length ? keys[keys.length - 1] : "")
    }

    function nodeX(id, fallback) { return (id in live && live[id].x !== undefined) ? live[id].x : fallback }
    function nodeY(id, fallback) { return (id in live && live[id].y !== undefined) ? live[id].y : fallback }
    function nodeW(id, fallback) { return (id in live && live[id].w !== undefined) ? live[id].w : fallback }
    function nodeWidthOf(n) { return nodeW(n.id, n.width > 0 ? n.width : nodeWidth) }

    function paramsHeight(n) {
        var count = n.params ? n.params.length : 0
        if (n.manualTrigger === true)
            count += 1
        return count > 0 ? paramTopPad + count * paramRowH : 0
    }

    function previewHeight(n) {
        return nodePreviews[n.id] !== undefined ? 108 : 0
    }

    function nodeHeight(n) {
        var rows = Math.max(n.inputs.length, n.outputs.length, 1)
        return headerH + paramsHeight(n) + rows * portRowH + 8
               + previewHeight(n)
    }

    function portCenter(portId) {
        var pm = portMap[portId]
        if (!pm) return null
        var n = nodeById[pm.nodeId]
        if (!n) return null
        var bx = nodeX(n.id, n.x)
        var by = nodeY(n.id, n.y)
        var px = pm.side === "in" ? bx : bx + nodeWidthOf(n)
        var py = by + headerH + paramsHeight(n)
                 + pm.index * portRowH + portRowH / 2
        return { x: px, y: py }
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

    function linkPortState(portId) {
        if (!linking)
            return "idle"
        if (portId === linkFromPort)
            return "source"
        return portsCompatible(linkFromPort, portId) ? "compatible" : "disabled"
    }

    // Released a link drag at world point (wx,wy): connect to the nearest port.
    function finishLinkAt(wx, wy) {
        if (!linking) return
        var best = null, bestD = 18 * 18
        for (var key in portMap) {
            if (key === linkFromPort) continue
            if (!portsCompatible(linkFromPort, key)) continue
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
        // Outliner (or another editor) selected a node: mirror the highlight.
        // Keep the local multi-selection when the incoming id is already part of
        // it (this also absorbs the echo of our own selectNode calls).
        function onSelectionChanged(id) {
            if (id === "") { root.selectedIds = ({}); root.selectedNodeId = ""; return }
            if (root.isSelected(id)) { root.selectedNodeId = id; return }
            var m = {}; m[id] = true
            root.selectedIds = m
            root.selectedNodeId = id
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
    // view under the old container and restore the new one's — or center on the
    // origin for a container visited for the first time.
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
            // First visit: center the world origin in the viewport at 1:1.
            world.scale = 1; world.x = width / 2; world.y = height / 2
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
    // Center on the pending focus target once it exists in the current view.
    function tryFocusPending() {
        if (!pendingFocusId)
            return
        if (nodeById[pendingFocusId] && centerOnNode(pendingFocusId)) {
            selectOnly(pendingFocusId)
            pendingFocusId = ""
        }
    }

    // Zoom about the view point (vx,vy), clamping the scale.
    function zoomAt(vx, vy, factor) {
        var ns = Math.max(0.2, Math.min(3.0, world.scale * factor))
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
        }
        if ((e.key === Qt.Key_Delete || e.key === Qt.Key_Backspace)
                && selectionList().length > 0) {
            var ids = selectionList()
            for (var i = 0; i < ids.length; ++i)
                graphModel.removeNode(ids[i])
            clearSelection()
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

        // Connections.
        Repeater {
            model: root.connData
            delegate: Shape {
                id: conn
                required property var modelData
                property var a: { root.rev; root.portCenter(modelData.from) }
                property var b: { root.rev; root.portCenter(modelData.to) }
                readonly property var fromPort: root.portById[modelData.from]
                readonly property bool execLine:
                    !!fromPort && fromPort.kind === "exec"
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
                readonly property real lineAngle:
                    Math.atan2(lineDy, lineDx) * 180 / Math.PI
                visible: a !== null && b !== null
                preferredRendererType: Shape.CurveRenderer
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
                    strokeColor: lineHover.hovered
                                 ? Qt.lighter(root.portIdColor(modelData.from),
                                              1.3)
                                 : root.portIdColor(modelData.from)
                    strokeWidth: lineHover.hovered ? 3 : 2
                    fillColor: "transparent"
                    startX: conn.a ? conn.a.x : 0
                    startY: conn.a ? conn.a.y : 0
                    PathLine {
                        x: conn.b ? conn.b.x : 0
                        y: conn.b ? conn.b.y : 0
                    }
                }
                Item {
                    id: pulseFlow
                    visible: conn.visible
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

                // Invisible hover strip along the segment so the delete handle
                // only shows while the pointer is near the line.
                Item {
                    id: hoverStrip
                    visible: conn.visible
                    readonly property real ax: conn.a ? conn.a.x : 0
                    readonly property real ay: conn.a ? conn.a.y : 0
                    x: ax; y: ay - height / 2
                    width: conn.lineLength; height: 14
                    transformOrigin: Item.Left
                    rotation: conn.lineAngle
                    HoverHandler { id: lineHover }
                }

                // Delete handle at the curve midpoint.
                Rectangle {
                    width: 12; height: 12; radius: 6
                    color: del.containsMouse ? theme.color.error
                                             : theme.color.graph.deleteHandle
                    border.color: theme.color.error; border.width: 1
                    x: (conn.a && conn.b ? (conn.a.x + conn.b.x) / 2 : 0) - 6
                    y: (conn.a && conn.b ? (conn.a.y + conn.b.y) / 2 : 0) - 6
                    visible: conn.visible && (lineHover.hovered || del.containsMouse)
                    MouseArea {
                        id: del
                        anchors.fill: parent; hoverEnabled: true
                        onClicked: graphModel.removeConnection(conn.modelData.id)
                    }
                    Image {
                        anchors.centerIn: parent
                        source: "image://phicon/x?color=%23cccccc"
                        sourceSize: Qt.size(8, 8)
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
                strokeColor: root.portIdColor(root.linkFromPort); strokeWidth: 2; fillColor: "transparent"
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
                readonly property bool locked: modelData.locked === true
                // Its class is gone -- the script asset was deleted, or the
                // file stopped compiling. The node keeps its place and its
                // wires so that undoing that brings it back whole; saying so
                // here is what stops it reading as an ordinary empty node.
                readonly property bool scriptMissing: modelData.scriptMissing === true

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
                height: root.nodeHeight(modelData)
                radius: 6
                color: theme.color.graph.node
                border.width: (locked || scriptMissing) ? 1 : 0
                border.color: scriptMissing ? theme.color.graph.nodeMissing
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
                        moving = false
                        root.dragStart = ({})
                        root.endDrag()
                        graphModel.endEdit()
                        graphModel.endNodeDrag()
                    }
                    // Double-clicking a group descends into its sub-graph.
                    onDoubleClicked: (m) => {
                        if (m.button === Qt.LeftButton
                                && nodeRect.modelData.isGroup === true)
                            graphModel.enterGroup(nodeRect.nodeId)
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
                        root.rev++
                    }
                    onReleased: { armed = false; commitMove() }
                    onCanceled: {
                        armed = false
                        if (!moving)
                            return
                        moving = false
                        root.dragStart = ({})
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
                    // Edit-lock indicator (toggled from the Outliner / Inspector).
                    Image {
                        visible: nodeRect.locked
                        anchors.right: parent.right; anchors.rightMargin: 6
                        anchors.verticalCenter: parent.verticalCenter
                        width: 13; height: 13; smooth: true
                        sourceSize.width: 13; sourceSize.height: 13
                        source: "image://phicon/lock?color=%23e0b050"
                    }
                    Row {
                        anchors.left: parent.left; anchors.leftMargin: 8
                        anchors.right: parent.right
                        anchors.rightMargin: nodeRect.locked ? 24 : 8
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 5
                        Rectangle {
                            id: policyBadge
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
                            ToolTip.visible: policyHover.containsMouse
                            ToolTip.delay: 450
                            ToolTip.text:
                                root.executionPolicyTooltip(modelData.executionPolicy)
                            Image {
                                anchors.centerIn: parent
                                width: 12
                                height: 12
                                sourceSize.width: 12
                                sourceSize.height: 12
                                smooth: true
                                source: "image://phicon/"
                                        + root.executionPolicyIcon(
                                            modelData.executionPolicy)
                                        + "?color="
                                        + encodeURIComponent(policyBadge.policyColor)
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
                            visible: nodeRect.scriptMissing
                            width: 20
                            height: 18
                            radius: 3
                            readonly property color missingColor: theme.color.graph.nodeMissing
                            color: Qt.rgba(missingColor.r, missingColor.g,
                                           missingColor.b, 0.14)
                            border.color: missingColor
                            border.width: 1
                            anchors.verticalCenter: parent.verticalCenter
                            ToolTip.visible: missingHover.containsMouse
                            ToolTip.delay: 450
                            ToolTip.text: modelData.scriptDiagnostic
                                          && modelData.scriptDiagnostic.length > 0
                                          ? modelData.scriptDiagnostic
                                          : qsTr("This node's script is missing. Restore the script asset to bring it back.")
                            Image {
                                anchors.centerIn: parent
                                width: 12
                                height: 12
                                sourceSize.width: 12
                                sourceSize.height: 12
                                smooth: true
                                source: "image://phicon/alert-triangle?color="
                                        + encodeURIComponent(missingBadge.missingColor)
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
                            ToolTip.visible: asyncHover.containsMouse
                            ToolTip.delay: 450
                            ToolTip.text: root.asyncStatusTooltip(modelData)
                            Image {
                                anchors.centerIn: parent
                                width: 12
                                height: 12
                                sourceSize.width: 12
                                sourceSize.height: 12
                                smooth: true
                                source: "image://phicon/"
                                        + root.asyncStatusIcon(modelData)
                                        + "?color="
                                        + encodeURIComponent(asyncBadge.statusColor)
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
                            color: theme.color.textStrong; font.pixelSize: theme.font.size.medium; font.bold: true
                            elide: Text.ElideRight
                            anchors.verticalCenter: parent.verticalCenter
                            width: Math.min(implicitWidth,
                                            Math.max(0, parent.width
                                                - policyBadge.width
                                                - parent.spacing
                                                - (missingBadge.visible
                                                   ? missingBadge.width
                                                     + parent.spacing
                                                   : 0)
                                                - (asyncBadge.visible
                                                   ? asyncBadge.width
                                                     + parent.spacing
                                                   : 0)
                                                - (typeLabel.visible
                                                   ? typeLabel.implicitWidth
                                                     + parent.spacing
                                                   : 0)))
                        }
                        // Renamed nodes lose the type hint from their name, so
                        // show the friendly type as a dim subtitle.
                        Text {
                            id: typeLabel
                            visible: (modelData.typeLabel ?? "") !== ""
                                     && modelData.name !== modelData.typeLabel
                            text: modelData.typeLabel ?? ""
                            color: theme.color.textFaint; font.pixelSize: theme.font.size.small
                            elide: Text.ElideRight
                            anchors.verticalCenter: parent.verticalCenter
                        }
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
                        model: nodeRect.modelData.params || []
                        delegate: Row {
                            required property var modelData
                            width: paramCol.width
                            height: root.paramRowH
                            spacing: 4
                            Text {
                                text: root.humanizeName(modelData.label ?? modelData.name)
                                color: theme.color.graph.portLabel; font.pixelSize: theme.font.size.small
                                width: 46; elide: Text.ElideRight
                                anchors.verticalCenter: parent.verticalCenter
                            }
                            PhFloatField {
                                visible: modelData.kind === "number"
                                width: parent.width - 50
                                anchors.verticalCenter: parent.verticalCenter
                                integer: modelData.integer === true
                                step: modelData.integer === true ? 1 : 0.1
                                value: modelData.kind === "number" ? Number(modelData.value) : 0
                                onCommit: v => graphModel.setNodeProperty(
                                    nodeRect.nodeId, modelData.name, v)
                                onEditBegin: { nodeRect.selectSelf(); graphModel.beginEdit(); root.fieldEditBegin() }
                                onEditEnd: { graphModel.endEdit(); root.fieldEditEnd() }
                            }
                            PhTextField {
                                visible: modelData.kind === "string"
                                width: parent.width - 50
                                font.pixelSize: theme.font.size.small; color: theme.color.text; leftPadding: 3
                                implicitHeight: 24
                                anchors.verticalCenter: parent.verticalCenter
                                background: Rectangle { color: theme.color.field.backgroundFlat
                                                        radius: theme.metric.radiusSmall }
                                text: modelData.kind === "string" ? (modelData.value ?? "") : ""
                                onActiveFocusChanged: {
                                    if (activeFocus) { nodeRect.selectSelf(); root.fieldEditBegin() }
                                    else root.fieldEditEnd()
                                }
                                onEditingFinished: graphModel.setNodeProperty(
                                    nodeRect.nodeId, modelData.name, text)
                            }
                            PhPathField {
                                visible: modelData.kind === "path"
                                width: parent.width - 50
                                anchors.verticalCenter: parent.verticalCenter
                                mode: modelData.pathMode ?? "open"
                                filter: modelData.pathFilter ?? ""
                                value: modelData.kind === "path" ? (modelData.value ?? "") : ""
                                onCommit: path => { nodeRect.selectSelf(); graphModel.setNodeProperty(
                                    nodeRect.nodeId, modelData.name, path) }
                            }
                            PhComboField {
                                visible: modelData.kind === "enum"
                                width: parent.width - 50
                                anchors.verticalCenter: parent.verticalCenter
                                // Bindings evaluate for every kind (the control
                                // is created regardless of visibility), so guard
                                // against non-enum params whose value is a string.
                                model: modelData.kind === "enum" ? modelData.options : []
                                currentIndex: modelData.kind === "enum" ? modelData.value : 0
                                onOpened: nodeRect.selectSelf()
                                onActivated: idx => graphModel.setNodeProperty(
                                    nodeRect.nodeId, modelData.name, idx)
                            }
                            PhPeripheralDeviceField {
                                visible: modelData.kind === "peripheralDevice"
                                width: parent.width - 50
                                anchors.verticalCenter: parent.verticalCenter
                                value: modelData.kind === "peripheralDevice"
                                       ? (modelData.value ?? "") : ""
                                onCommit: id => {
                                    nodeRect.selectSelf()
                                    graphModel.setNodeProperty(
                                        nodeRect.nodeId, modelData.name, id)
                                }
                            }
                            PhGpioPinField {
                                visible: modelData.kind === "gpioPin"
                                width: parent.width - 50
                                anchors.verticalCenter: parent.verticalCenter
                                // Which header's pins to list; the row carries
                                // it (PhMeta::WidgetSource).
                                deviceId: modelData.widgetSource ?? ""
                                value: modelData.kind === "gpioPin"
                                       ? Number(modelData.value) : -1
                                onCommit: pin => {
                                    nodeRect.selectSelf()
                                    graphModel.setNodeProperty(
                                        nodeRect.nodeId, modelData.name, pin)
                                }
                            }
                            PhBoolField {
                                visible: modelData.kind === "bool"
                                width: parent.width - 50
                                checked: modelData.value
                                anchors.verticalCenter: parent.verticalCenter
                                onToggled: { nodeRect.selectSelf(); graphModel.setNodeProperty(
                                    nodeRect.nodeId, modelData.name, checked) }
                            }
                            // Target object picker (id stored, label shown).
                            PhObjectField {
                                visible: modelData.kind === "objectRef"
                                width: parent.width - 50
                                anchors.verticalCenter: parent.verticalCenter
                                acceptDrops: false
                                refTypeName: "Object"
                                currentId: modelData.kind === "objectRef" ? (modelData.value ?? "") : ""
                                valueName: {
                                    if (modelData.kind !== "objectRef") return "None"
                                    var opts = modelData.options ?? []
                                    for (var i = 0; i < opts.length; ++i)
                                        if (opts[i].id === modelData.value) return opts[i].label
                                    return "None"
                                }
                                candidatesProvider: () => (modelData.options ?? [])
                                    .map(o => ({ id: o.id, name: o.label }))
                                onCommitId: id => { nodeRect.selectSelf(); graphModel.setNodeProperty(
                                    nodeRect.nodeId, modelData.name, id) }
                            }
                            // Property-of-target picker.
                            PhComboField {
                                visible: modelData.kind === "propertyRef"
                                width: parent.width - 50
                                anchors.verticalCenter: parent.verticalCenter
                                model: modelData.kind === "propertyRef" ? (modelData.options ?? []) : []
                                currentIndex: modelData.kind === "propertyRef" && modelData.options
                                    ? modelData.options.indexOf(modelData.value) : -1
                                onOpened: nodeRect.selectSelf()
                                onActivated: idx => graphModel.setNodeProperty(
                                    nodeRect.nodeId, modelData.name, modelData.options[idx])
                            }
                            // Resource reference picker (e.g. a texture).
                            PhObjectField {
                                visible: modelData.kind === "resourceRef"
                                width: parent.width - 50
                                anchors.verticalCenter: parent.verticalCenter
                                acceptDrops: false
                                refTypeName: modelData.refTypeName ?? ""
                                currentId: modelData.kind === "resourceRef" ? (modelData.value ?? "") : ""
                                valueName: modelData.kind === "resourceRef" ? (modelData.valueName ?? "None") : "None"
                                candidatesProvider: () => (modelData.options ?? [])
                                onCommitId: id => { nodeRect.selectSelf(); graphModel.setNodeResourceProperty(
                                    nodeRect.nodeId, modelData.name, id) }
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

                // Input ports (left edge).
                Repeater {
                    model: modelData.inputs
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
                            text: root.humanizeName(parent.modelData.name)
                            color: theme.color.graph.portLabel; font.pixelSize: theme.font.size.normal
                        }
                    }
                }

                // Output ports (right edge).
                Repeater {
                    model: modelData.outputs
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
                            text: {
                                var v = root.portVals[parent.modelData.id]
                                if (v === undefined) v = parent.modelData.value
                                var label = root.humanizeName(parent.modelData.name)
                                return v ? label + " = " + v : label
                            }
                            color: theme.color.graph.portLabel; font.pixelSize: theme.font.size.normal
                        }
                    }
                }

                // Live image preview strip (preview sink nodes), below the
                // port rows.
                Rectangle {
                    visible: root.nodePreviews[nodeRect.nodeId] !== undefined
                    anchors { left: parent.left; right: parent.right
                              bottom: parent.bottom }
                    anchors.margins: 6
                    height: root.previewHeight(nodeRect.modelData) - 12
                    color: theme.color.graph.canvas
                    radius: 3
                    PhLiveImage {
                        anchors.fill: parent
                        anchors.margins: 2
                        source: root.nodePreviews[nodeRect.nodeId] ?? ""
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

    // FPS readout: graph has no rendered viewport, so only the scene (runtime
    // update rate) is shown. Polled on a timer, not per frame: a FrameAnimation
    // keeps the window rendering every frame just to run, which kept the whole
    // editor window redrawing and presenting continuously.
    Text {
        id: fpsText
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
        running: true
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

    // ── Marquee (rubber-band) selection rectangle, in screen coordinates ──────
    Rectangle {
        visible: root.marqueeActive
        z: 4
        x: Math.min(root.marqueeX0, root.marqueeX1)
        y: Math.min(root.marqueeY0, root.marqueeY1)
        width: Math.abs(root.marqueeX1 - root.marqueeX0)
        height: Math.abs(root.marqueeY1 - root.marqueeY0)
        color: theme.color.graph.marqueeFill
        border.color: theme.color.graph.marqueeBorder
        border.width: 1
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
}
