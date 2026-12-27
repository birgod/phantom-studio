import QtQuick
import QtQuick.Layouts
import "PhCurve.js" as Curve

// A gradient edited on its own bar: drag a stop, double-click to add one,
// Delete to take one away, and the chosen stop's place and colour below.
//
// Every edit commits all the stops. The model holds still during a gesture, so
// what is drawn is the field's own copy until the model answers.
ColumnLayout {
    id: root

    property var stops: []
    property var syncKey: null
    property var forceSyncKey: null
    signal commit(var stops)
    signal editBegin()
    signal editEnd()

    property var shown: []
    property int selected: -1
    // Counts the choices made, not the places a choice moves to as it is
    // typed or dragged past another: what the fields below start over on.
    property int choice: 0
    readonly property var selectedStop: shown[selected] ?? null

    spacing: theme.metric.spacingTiny
    onStopsChanged: sync()
    onSyncKeyChanged: sync()
    onForceSyncKeyChanged: { choose(-1); sync() }
    Component.onCompleted: sync()

    function choose(index) {
        selected = index
        ++choice
    }
    function sync() {
        if (area.grabbed) return
        shown = Array.from(stops ?? [])
        if (selected >= shown.length) selected = shown.length - 1
    }
    // One stop changed (or, past the last, added) and all of them sent.
    function put(index, change) {
        var stop = Object.assign({ position: 0 }, shown[index] ?? {}, change)
        var moved = Curve.moved(shown, index, stop, "position")
        shown = moved.items
        selected = moved.index
        root.commit(shown)
    }
    // What a new stop there does not change: the colour it already has.
    function addAt(position) {
        var c = Curve.color(shown, position)
        put(shown.length, { position: position, color: { r: c.r, g: c.g, b: c.b, a: c.a } })
    }
    function add() {
        var i = Math.max(0, selected)
        var here = shown[i]?.position ?? 0
        var next = shown[i + 1]?.position ?? 1
        if (next <= here && i > 0) next = shown[i - 1].position
        root.editBegin()
        addAt(shown.length === 0 ? 0 : (here + next) / 2)
        root.editEnd()
        ++choice
    }
    function removeSelected() {
        if (!selectedStop) return
        shown = shown.filter(function(stop, i) { return i !== selected })
        choose(Math.min(selected, shown.length - 1))
        root.editBegin()
        root.commit(shown)
        root.editEnd()
    }

    Item {
        id: bar
        objectName: "gradientBar"
        Layout.fillWidth: true
        implicitHeight: 34
        activeFocusOnTab: true
        property bool clearFocusOnOutsidePress: true
        readonly property int pad: 6
        readonly property int stripHeight: 20

        function xOf(position) { return pad + position * (width - 2 * pad) }
        function positionAt(x) {
            return Math.max(0, Math.min(1, (x - pad) / (width - 2 * pad)))
        }

        Keys.onShortcutOverride: event => {
            event.accepted = event.key === Qt.Key_Delete || event.key === Qt.Key_Backspace
        }
        Keys.onPressed: event => {
            if (event.key !== Qt.Key_Delete && event.key !== Qt.Key_Backspace) return
            event.accepted = true
            root.removeSelected()
        }

        Canvas {
            anchors.fill: parent
            readonly property var inputs: [root.shown, root.selected, bar.activeFocus,
                                           theme.color.accent]
            onInputsChanged: requestPaint()
            onWidthChanged: requestPaint()
            onPaint: {
                var ctx = getContext("2d")
                ctx.reset()
                var strip = bar.stripHeight, left = bar.pad, right = width - bar.pad
                // Squares behind, for the alpha to show against.
                for (var cx = left, column = 0; cx < right; cx += 5, ++column)
                    for (var row = 0; row * 5 < strip; ++row) {
                        ctx.fillStyle = (row + column) % 2 ? "#8c8c8c" : "#c8c8c8"
                        ctx.fillRect(cx, row * 5, Math.min(5, right - cx), 5)
                    }
                for (var x = left; x < right; ++x) {
                    ctx.fillStyle = Curve.css(Curve.color(root.shown, bar.positionAt(x + 0.5)))
                    ctx.fillRect(x, 0, 1, strip)
                }
                for (var i = 0; i < root.shown.length; ++i) {
                    var stop = root.shown[i]
                    var at = bar.xOf(stop.position)
                    ctx.beginPath()
                    ctx.moveTo(at, strip - 3)
                    ctx.lineTo(at + 5, strip + 3)
                    ctx.lineTo(at + 5, height - 1)
                    ctx.lineTo(at - 5, height - 1)
                    ctx.lineTo(at - 5, strip + 3)
                    ctx.closePath()
                    ctx.fillStyle = Curve.css({ r: stop.color.r, g: stop.color.g,
                                                b: stop.color.b, a: 1 })
                    ctx.fill()
                    ctx.lineWidth = i === root.selected ? 2 : 1
                    ctx.strokeStyle = i === root.selected
                                    ? (bar.activeFocus ? theme.color.accent : theme.color.text)
                                    : theme.color.textMuted
                    ctx.stroke()
                }
            }
        }
        MouseArea {
            id: area
            anchors.fill: parent
            hoverEnabled: true
            preventStealing: true
            property bool grabbed: false
            property bool editing: false
            property real startX: 0

            function begin() {
                if (editing) return
                editing = true
                root.editBegin()
            }
            function finish() {
                grabbed = false
                if (!editing) return
                editing = false
                root.editEnd()
            }
            cursorShape: grabbed ? Qt.SizeHorCursor : Qt.PointingHandCursor
            onPressed: mouse => {
                bar.forceActiveFocus()
                startX = mouse.x
                var best = -1, distance = 8
                for (var i = 0; i < root.shown.length; ++i) {
                    var away = Math.abs(bar.xOf(root.shown[i].position) - mouse.x)
                    if (away < distance) { best = i; distance = away }
                }
                grabbed = best >= 0
                if (grabbed) root.choose(best)
            }
            onDoubleClicked: mouse => {
                if (grabbed) return
                begin()
                grabbed = true
                ++root.choice
                root.addAt(bar.positionAt(mouse.x))
            }
            onPositionChanged: mouse => {
                if (!grabbed || !root.selectedStop) return
                if (!editing && Math.abs(mouse.x - startX) < 3) return
                begin()
                root.put(root.selected, { position: bar.positionAt(mouse.x) })
            }
            onReleased: finish()
            onCanceled: finish()
        }
    }
    PhColorField {
        // Always there: appearing with a choice would move what is below.
        enabled: root.selectedStop !== null
        opacity: enabled ? 1 : 0.4
        forceSyncKey: root.choice
        cr: root.selectedStop?.color.r ?? 1; cg: root.selectedStop?.color.g ?? 1
        cb: root.selectedStop?.color.b ?? 1; ca: root.selectedStop?.color.a ?? 1
        onCommit: (r, g, b, a) => root.put(root.selected, { color: { r: r, g: g, b: b, a: a } })
        onEditBegin: root.editBegin()
        onEditEnd: root.editEnd()
    }
    RowLayout {
        Layout.fillWidth: true
        spacing: theme.metric.spacingSmall
        PhFloatField {
            Layout.fillWidth: true
            label: qsTr("Position"); labelWidth: 48
            enabled: root.selectedStop !== null
            opacity: enabled ? 1 : 0.4
            mixed: root.selectedStop === null
            decimals: 3; step: 0.01; min: 0; max: 1
            value: root.selectedStop?.position ?? 0
            forceSyncKey: root.choice
            onCommit: v => root.put(root.selected, { position: v })
            onEditBegin: root.editBegin()
            onEditEnd: root.editEnd()
        }
        PhToolButton { iconName: "plus"; toolTip: qsTr("Add a stop"); onClicked: root.add() }
        PhToolButton { iconName: "minus"; toolTip: qsTr("Remove the chosen stop (Delete)")
                       enabled: root.selectedStop !== null; onClicked: root.removeSelected() }
    }
}
