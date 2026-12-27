import QtQuick
import QtQuick.Layouts
import "PhCurve.js" as Curve

// A curve (AnimationChannel) edited where it is drawn: drag a key, double-click
// to add one, Delete to take one away, and the chosen key's numbers below.
// A Bezier key also shows its tangents; Alt drags one side alone.
//
// Every edit commits all the keys. The model holds still during a gesture, so
// what is drawn is the field's own copy until the model answers.
ColumnLayout {
    id: root

    property var keys: []
    property int decimals: 3
    property real step: 0.01
    property real min: -Infinity
    property real max: Infinity
    // Keys go from here to here, unless they already lie beyond.
    property real from: 0
    property real to: 1
    property var syncKey: null
    property var forceSyncKey: null
    signal commit(var keys)
    signal editBegin()
    signal editEnd()

    property var shown: []
    property int selected: -1
    // Counts the choices made, not the places a choice moves to as it is
    // typed or dragged past another: what the fields below start over on.
    property int choice: 0
    readonly property var selectedKey: shown[selected] ?? null
    // What there are fields for, and what the selected key has besides.
    readonly property var interps: {
        var all = ["Constant", "Linear", "Bezier", "Auto"]
        var own = selectedKey ? selectedKey.interp : "Auto"
        return all.indexOf(own) < 0 ? all.concat([own]) : all
    }
    // What the plot spans, still while something is dragged over it.
    property var view: ({ t0: 0, t1: 1, v0: 0, v1: 1 })

    spacing: theme.metric.spacingTiny
    onKeysChanged: sync()
    onSyncKeyChanged: sync()
    onForceSyncKeyChanged: { choose(-1); sync() }
    Component.onCompleted: sync()

    function choose(index) {
        selected = index
        ++choice
    }
    function sync() {
        if (area.grab) return
        shown = Array.from(keys ?? [])
        if (selected >= shown.length) selected = shown.length - 1
        fit()
    }
    function fit() {
        var t0 = from, t1 = to, low = 0, high = 1
        if (shown.length > 0) {
            t0 = Math.min(t0, shown[0].time)
            t1 = Math.max(t1, shown[shown.length - 1].time)
        }
        for (var i = 0; i <= 64 && shown.length > 0; ++i) {
            var v = Curve.evaluate(shown, t0 + (t1 - t0) * i / 64)
            low = Math.min(low, v); high = Math.max(high, v)
        }
        for (var key of shown) { low = Math.min(low, key.value); high = Math.max(high, key.value) }
        var margin = (high - low) * 0.08
        view = { t0: t0, t1: t1, v0: low - margin, v1: high + margin }
    }
    function clampedValue(v) { return Math.max(min, Math.min(max, v)) }
    function clampedTime(t) { return Math.max(view.t0, Math.min(view.t1, t)) }

    // One key changed (or, past the last, added) and all of them sent.
    function put(index, change) {
        var key = Object.assign({ time: 0, value: 0, inTangent: 0, outTangent: 0,
                                  interp: "Auto" }, shown[index] ?? {}, change)
        var moved = Curve.moved(shown, index, key, "time")
        shown = moved.items
        selected = moved.index
        root.commit(shown)
    }
    function setInterp(interp) {
        // The tangents a Bezier starts from are the ones already drawn.
        var change = { interp: interp }
        if (interp === "Bezier" && selectedKey.interp !== "Bezier") {
            var next = shown[selected + 1]
            var slope = selectedKey.interp === "Linear" && next && next.time > selectedKey.time
                      ? (next.value - selectedKey.value) / (next.time - selectedKey.time)
                      : Curve.autoSlope(shown, selected)
            change.outTangent = slope
            if (next && next.interp !== "Bezier")
                shown = shown.map(function(key, i) {
                    return i !== selected + 1 ? key : Object.assign({}, key, {
                        inTangent: selectedKey.interp === "Linear"
                                   ? slope : Curve.autoSlope(shown, i) }) })
        }
        put(selected, change)
        fit()
    }
    function add() {
        root.editBegin()
        if (shown.length === 0) {
            var start = clampedValue(1)
            put(0, { time: from, value: start })
            put(1, { time: to, value: start })
        } else {
            // Halfway to the next key, or into the longer end that is left.
            var i = Math.max(0, selected)
            var time = i + 1 < shown.length ? (shown[i].time + shown[i + 1].time) / 2
                     : view.t1 > shown[i].time ? (shown[i].time + view.t1) / 2
                     : (shown[i].time + (i > 0 ? shown[i - 1].time : view.t0)) / 2
            put(shown.length, { time: time, value: clampedValue(Curve.evaluate(shown, time)),
                                interp: shown[i].interp === "Bezier" ? "Auto" : shown[i].interp })
        }
        root.editEnd()
        ++choice
        fit()
    }
    function removeSelected() {
        if (!selectedKey) return
        shown = shown.filter(function(key, i) { return i !== selected })
        choose(Math.min(selected, shown.length - 1))
        root.editBegin()
        root.commit(shown)
        root.editEnd()
        fit()
    }

    Rectangle {
        id: plot
        objectName: "curvePlot"
        Layout.fillWidth: true
        implicitHeight: 104
        color: theme.color.field.backgroundFlat
        radius: theme.metric.radiusSmall
        border.width: activeFocus ? 1 : 0
        border.color: theme.color.focusRing
        activeFocusOnTab: true
        property bool clearFocusOnOutsidePress: true
        readonly property int pad: 6

        function xOf(t) {
            return pad + (t - root.view.t0) / (root.view.t1 - root.view.t0) * (width - 2 * pad)
        }
        function yOf(v) {
            return height - (v - root.view.v0) / (root.view.v1 - root.view.v0) * height
        }
        function timeAt(x) {
            return root.view.t0 + (x - pad) / (width - 2 * pad) * (root.view.t1 - root.view.t0)
        }
        function valueAt(y) {
            return root.view.v0 + (height - y) / height * (root.view.v1 - root.view.v0)
        }
        // The chosen key's tangent handles, each {side, x, y}.
        function handles() {
            var key = root.selectedKey, made = []
            if (!key) return made
            var place = function(side, slope) {
                var dx = (width - 2 * pad) / (root.view.t1 - root.view.t0)
                var dy = -slope * height / (root.view.v1 - root.view.v0)
                var length = Math.hypot(dx, dy)
                var sign = side === "out" ? 1 : -1
                made.push({ side: side, x: xOf(key.time) + sign * 30 * dx / length,
                            y: yOf(key.value) + sign * 30 * dy / length })
            }
            if (root.selected > 0 && root.shown[root.selected - 1].interp === "Bezier")
                place("in", key.inTangent)
            if (root.selected + 1 < root.shown.length && key.interp === "Bezier")
                place("out", key.outTangent)
            return made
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
            id: canvas
            anchors.fill: parent
            readonly property var inputs: [root.shown, root.selected, root.view, theme.color.accent]
            onInputsChanged: requestPaint()
            onWidthChanged: requestPaint()
            onPaint: {
                var ctx = getContext("2d")
                ctx.reset()
                var view = root.view
                // The lines a value is read against.
                var raw = (view.v1 - view.v0) / 3
                var unit = Math.pow(10, Math.floor(Math.log(raw) / Math.LN10))
                var spacing = (raw / unit > 5 ? 10 : raw / unit > 2 ? 5 : raw / unit > 1 ? 2 : 1) * unit
                ctx.font = "9px sans-serif"
                ctx.lineWidth = 1
                for (var v = Math.ceil(view.v0 / spacing) * spacing; v <= view.v1; v += spacing) {
                    var y = Math.round(plot.yOf(v)) + 0.5
                    ctx.strokeStyle = theme.color.timeline.gridStrong
                    ctx.globalAlpha = Math.abs(v) < spacing * 1e-6 ? 1 : 0.6
                    ctx.beginPath(); ctx.moveTo(0, y); ctx.lineTo(width, y); ctx.stroke()
                    ctx.globalAlpha = 1
                    ctx.fillStyle = theme.color.textFaint
                    ctx.fillText(Number(v.toPrecision(6)).toString(), 3, y - 2)
                }
                if (root.shown.length === 0) return

                ctx.strokeStyle = theme.color.accent
                ctx.lineWidth = 1.5
                ctx.beginPath()
                for (var x = 0; x <= width; ++x) {
                    var at = plot.yOf(Curve.evaluate(root.shown, plot.timeAt(x)))
                    if (x === 0) ctx.moveTo(x, at); else ctx.lineTo(x, at)
                }
                ctx.stroke()

                var chosen = root.selectedKey
                ctx.lineWidth = 1
                ctx.strokeStyle = ctx.fillStyle = theme.color.textMuted
                for (var handle of plot.handles()) {
                    ctx.beginPath()
                    ctx.moveTo(plot.xOf(chosen.time), plot.yOf(chosen.value))
                    ctx.lineTo(handle.x, handle.y)
                    ctx.stroke()
                    ctx.beginPath(); ctx.arc(handle.x, handle.y, 3, 0, 2 * Math.PI); ctx.fill()
                }
                for (var i = 0; i < root.shown.length; ++i) {
                    var key = root.shown[i]
                    // One dragged out of the plot waits at its edge.
                    var ky = Math.max(4, Math.min(height - 4, plot.yOf(key.value)))
                    ctx.beginPath()
                    ctx.arc(plot.xOf(key.time), ky, i === root.selected ? 4.5 : 3.5, 0, 2 * Math.PI)
                    ctx.fillStyle = i === root.selected ? theme.color.text : theme.color.accent
                    ctx.fill()
                }
            }
        }
        PhLabel {
            anchors.centerIn: parent
            width: parent.width - 48
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.Wrap
            visible: root.shown.length === 0
            text: qsTr("No keys. Double-click to add one.")
            color: theme.color.textSubtle
            font.pixelSize: theme.font.size.small
        }
        MouseArea {
            id: area
            anchors.fill: parent
            hoverEnabled: true
            preventStealing: true
            // What is held: "key", or the "in" or "out" tangent.
            property string grab: ""
            property bool editing: false
            property point start

            function hit(x, y) {
                for (var handle of plot.handles())
                    if (Math.hypot(handle.x - x, handle.y - y) < 7) return handle.side
                var best = -1, distance = 9
                for (var i = 0; i < root.shown.length; ++i) {
                    var away = Math.hypot(plot.xOf(root.shown[i].time) - x,
                                          plot.yOf(root.shown[i].value) - y)
                    if (away < distance) { best = i; distance = away }
                }
                if (best < 0) return ""
                root.choose(best)
                return "key"
            }
            function begin() {
                if (editing) return
                editing = true
                root.editBegin()
            }
            function finish() {
                grab = ""
                if (!editing) return
                editing = false
                root.editEnd()
                root.fit()
            }
            cursorShape: grab !== "" ? Qt.ClosedHandCursor : Qt.CrossCursor
            onPressed: mouse => {
                plot.forceActiveFocus()
                grab = hit(mouse.x, mouse.y)
                start = Qt.point(mouse.x, mouse.y)
            }
            onDoubleClicked: mouse => {
                if (grab !== "") return
                begin()
                grab = "key"
                ++root.choice
                var near = root.shown[Math.max(0, root.shown.length - 1)]
                root.put(root.shown.length, {
                    time: root.clampedTime(plot.timeAt(mouse.x)),
                    value: root.clampedValue(plot.valueAt(mouse.y)),
                    interp: near && near.interp !== "Bezier" ? near.interp : "Auto" })
            }
            onPositionChanged: mouse => {
                if (grab === "" || !root.selectedKey) return
                if (!editing && Math.hypot(mouse.x - start.x, mouse.y - start.y) < 3) return
                begin()
                var time = plot.timeAt(mouse.x), value = plot.valueAt(mouse.y)
                if (grab === "key") {
                    root.put(root.selected, { time: root.clampedTime(time),
                                              value: root.clampedValue(value) })
                    return
                }
                // Straight up is a slope without end: short of it.
                var least = (root.view.t1 - root.view.t0) * 0.01
                var run = grab === "out" ? Math.max(least, time - root.selectedKey.time)
                                         : Math.min(-least, time - root.selectedKey.time)
                var slope = (value - root.selectedKey.value) / run
                var change = {}
                change[grab + "Tangent"] = slope
                if (!(mouse.modifiers & Qt.AltModifier))
                    change[grab === "out" ? "inTangent" : "outTangent"] = slope
                root.put(root.selected, change)
            }
            onReleased: finish()
            onCanceled: finish()
        }
    }
    RowLayout {
        Layout.fillWidth: true
        spacing: theme.metric.spacingSmall
        // Always there: appearing with a choice would move the plot from under
        // the cursor that made it.
        enabled: root.selectedKey !== null
        opacity: enabled ? 1 : 0.4
        PhFloatField {
            label: qsTr("Time"); labelWidth: 30
            Layout.preferredWidth: 1
            decimals: root.decimals; step: root.step
            min: root.view.t0; max: root.view.t1
            mixed: root.selectedKey === null
            value: root.selectedKey?.time ?? 0
            forceSyncKey: root.choice
            onCommit: v => root.put(root.selected, { time: v })
            onEditBegin: root.editBegin()
            onEditEnd: root.editEnd()
        }
        PhFloatField {
            label: qsTr("Value"); labelWidth: 32
            Layout.preferredWidth: 1
            decimals: root.decimals; step: root.step
            min: root.min; max: root.max
            mixed: root.selectedKey === null
            value: root.selectedKey?.value ?? 0
            forceSyncKey: root.choice
            onCommit: v => root.put(root.selected, { value: v })
            onEditBegin: root.editBegin()
            onEditEnd: { root.editEnd(); root.fit() }
        }
    }
    RowLayout {
        Layout.fillWidth: true
        spacing: theme.metric.spacingSmall
        PhComboField {
            Layout.fillWidth: true
            enabled: root.selectedKey !== null
            model: root.interps
            currentIndex: root.interps.indexOf(root.selectedKey?.interp ?? "")
            onActivated: i => root.setInterp(root.interps[i])
            onEditBegin: root.editBegin()
            onEditEnd: root.editEnd()
        }
        PhToolButton { iconName: "plus"; toolTip: qsTr("Add a key"); onClicked: root.add() }
        PhToolButton { iconName: "minus"; toolTip: qsTr("Remove the chosen key (Delete)")
                       enabled: root.selectedKey !== null; onClicked: root.removeSelected() }
    }
}
