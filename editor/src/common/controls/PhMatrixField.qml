import QtQuick
import QtQuick.Layouts
import "PhNumberExpr.js" as NumberExpr

// Reusable square-matrix editor: the cells laid out as the matrix reads.
//
// A row of nine or sixteen fields would match the shape of every other value
// editor here, and would be unreadable: a matrix is the one value whose
// *arrangement* is what makes it legible. Text is updated imperatively, like
// the vector fields, so a cell being typed into is never overwritten by an
// external change.
GridLayout {
    id: root

    // Side length: 2, 3 or 4. One control for all three, because nothing about
    // editing a matrix changes with its size.
    property int size: 4
    // Cell values by "m<row><col>" -- the same keys the model converts to and
    // from, so nothing between here and the engine has to agree about ordering.
    property var cells: ({})
    property int decimals: 3
    property real step: 0.01
    property var syncKey: null
    property var forceSyncKey: null

    // One cell at a time. The rest is merged from what is already there, the
    // way one channel of a vector commits.
    signal cellCommit(string key, real v)
    signal editBegin()
    signal editEnd()

    function keyOf(row, col) { return "m" + row + col }
    function formattedValue(v) {
        var n = Math.abs(v) < Math.pow(10, -decimals) * 0.5 ? 0 : v
        return n.toFixed(decimals)
    }

    columns: root.size
    columnSpacing: theme.metric.spacingTiny
    rowSpacing: theme.metric.spacingTiny

    Repeater {
        // Flat, so each cell knows where it is without reaching outside itself.
        model: root.size * root.size

        PhTextField {
            id: cellField
            required property int index
            readonly property int cellRow: Math.floor(index / root.size)
            readonly property int cellCol: index % root.size
            readonly property real cellValue:
                Number(root.cells[root.keyOf(cellRow, cellCol)] ?? 0)
            readonly property var cellSyncKey: root.syncKey
            readonly property var cellForceSyncKey: root.forceSyncKey
            readonly property int cellDecimals: root.decimals

            function sync(force) {
                if (force || (!cellField.activeFocus && !scrub.scrubbing))
                    cellField.text = root.formattedValue(cellValue)
            }
            onCellValueChanged: sync(false)
            onCellSyncKeyChanged: sync(false)
            onCellForceSyncKeyChanged: sync(true)
            onCellDecimalsChanged: sync(false)

            // preferredWidth 1 + fillWidth: an equal share whatever is in them.
            Layout.fillWidth: true; Layout.preferredWidth: 1
            // The diagonal tinted, so the matrix reads as a shape rather than
            // as sixteen numbers.
            accentColor: cellRow === cellCol ? theme.color.accent : "transparent"
            font.pixelSize: theme.font.size.small; color: theme.color.text
            leftPadding: accentLeftPadding; implicitHeight: 24
            background: Rectangle { color: theme.color.field.backgroundFlat
                                    radius: theme.metric.radiusSmall }

            // Only commit a typed edit when the text actually changed:
            // editingFinished also fires on plain focus-out, which would commit
            // a stale value over one driven from elsewhere.
            property bool dirty: false
            // What a relative "+=1" is relative to: the value shown before it.
            property real base: 0
            // The last value given since it took focus, which the cell goes
            // back to from what is no number.
            property real held: 0
            Component.onCompleted: sync(true)
            onActiveFocusChanged: {
                if (activeFocus) { dirty = false; base = cellValue; held = base; root.editBegin() }
                else root.editEnd()
            }
            onTextEdited: {
                dirty = true
                var v = NumberExpr.resolve(text, base)
                if (!Number.isFinite(v)) return
                held = v
                root.cellCommit(root.keyOf(cellRow, cellCol), v)
            }
            onEditingFinished: {
                if (!dirty) return
                dirty = false
                var v = NumberExpr.resolve(text, base)
                if (Number.isFinite(v)) {
                    text = root.formattedValue(v)
                    base = v; held = v
                    root.cellCommit(root.keyOf(cellRow, cellCol), v)
                } else text = root.formattedValue(held)
            }
            PhScrubArea {
                id: scrub
                field: cellField
                step: root.step
                property real start: 0
                onScrubStarted: { start = cellField.cellValue; root.editBegin() }
                onScrubbed: total => {
                    cellField.text = root.formattedValue(start + total)
                    root.cellCommit(root.keyOf(cellField.cellRow, cellField.cellCol), start + total)
                }
                onScrubFinished: root.editEnd()
            }
            // `ticks` steps up or down from what the cell shows: wheel notches
            // or the arrow keys, Shift x10. The new value is left selected,
            // ready to be typed over.
            function stepBy(ticks, modifiers) {
                var s = (modifiers & Qt.ShiftModifier) ? root.step * 10 : root.step
                var v = NumberExpr.resolve(text, base)
                if (!Number.isFinite(v)) v = cellValue
                v += ticks * s
                base = v; held = v
                text = root.formattedValue(v)
                selectAll()
                root.cellCommit(root.keyOf(cellRow, cellCol), v)
            }
            Keys.onUpPressed: event => stepBy(1, event.modifiers)
            Keys.onDownPressed: event => stepBy(-1, event.modifiers)
            WheelHandler {
                enabled: cellField.activeFocus
                acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                onWheel: wheel => {
                    var delta = wheel.angleDelta.y !== 0
                                ? wheel.angleDelta.y : wheel.pixelDelta.y
                    if (delta === 0) return
                    wheel.accepted = true
                    cellField.stepBy(delta / 120, wheel.modifiers)
                }
            }
        }
    }
}
