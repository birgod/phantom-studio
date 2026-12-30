import QtQuick
import "PhNumberExpr.js" as NumberExpr

// One channel of a vector row (PhVec2Field, PhVec3Field, PhVec4Field): typed
// arithmetic, the wheel while editing, and a sideways drag while not.
//
// Text is updated imperatively (node switch, wheel, etc.) so it never goes
// stale via a binding that breaks on edit.
PhTextField {
    id: control

    property real value: 0
    // The selected objects disagree on this channel: "—" until it is edited,
    // which starts from `value` (the active object's).
    property bool mixed: false
    property int decimals: 3
    property real step: 0.01
    property var syncKey: null
    property var forceSyncKey: null

    signal commit(real v)
    // While mixed, "+=10", the wheel and a scrub change each selected object
    // from its own value: a relative edit (NumberExpr.relativeEdit) for the
    // host to apply to every one of them.
    signal commitRelative(var edit)
    signal editBegin()
    signal editEnd()

    function formattedValue(v) {
        var n = Math.abs(v) < Math.pow(10, -decimals) * 0.5 ? 0 : v
        return n.toFixed(decimals)
    }
    function sync(force) {
        if (force || (!activeFocus && !scrub.scrubbing))
            text = mixed ? "—" : formattedValue(value)
    }
    onMixedChanged: sync(false)
    onValueChanged: sync(false)
    onSyncKeyChanged: sync(false)
    onForceSyncKeyChanged: sync(true)
    onDecimalsChanged: sync(false)
    Component.onCompleted: sync(true)

    // Each selected object changed from its own value; the field shows what
    // that makes of the active one's.
    function commitRelativeChange(op, by) {
        commitRelative(NumberExpr.relativeEdit(op, by))
        var v = NumberExpr.apply(op, by, _base)
        if (Number.isFinite(v)) _base = v
        _held = _base
        _relative = true
        text = formattedValue(_base)
    }

    font.pixelSize: theme.font.size.small; color: theme.color.text
    leftPadding: accentLeftPadding; implicitHeight: 24
    background: Rectangle { color: theme.color.field.backgroundFlat
                            radius: theme.metric.radiusSmall }

    // Only commit a typed edit when the user actually changed the text:
    // editingFinished also fires on plain focus-out, which would commit a
    // value frozen at focus time over one driven externally.
    property bool _dirty: false
    // Typed into since it took focus. A mixed channel left untouched goes back
    // to "—"; an edited one keeps what was typed until the model has it.
    property bool _typed: false
    // What a relative "+=10" is relative to: the value shown before it, which
    // each committed edit moves on.
    property real _base: 0
    // A relative edit reached a mixed selection: still mixed, so "—" again
    // once editing ends.
    property bool _relative: false
    // The last value given since it took focus, which the channel goes back to
    // from what is no number; null before one is.
    property var _held: null

    onActiveFocusChanged: {
        if (activeFocus) {
            _dirty = false; _typed = false; _relative = false; _base = value; _held = null
            if (mixed) text = formattedValue(value)
            editBegin()
        } else {
            editEnd()
            if (mixed && (!_typed || _relative)) sync(false)
        }
    }
    onTextEdited: {
        _dirty = true; _typed = true
        // Mixed, a relative edit is each object's own, made once on Enter
        // rather than again with every key.
        if (mixed && NumberExpr.isRelative(text)) return
        var v = NumberExpr.resolve(text, _base)
        if (Number.isFinite(v)) { _relative = false; _held = v; commit(v) }
    }
    onEditingFinished: {
        if (!_dirty) return
        _dirty = false
        var p = NumberExpr.parse(text)
        if (p !== null && p.op !== undefined && mixed) {
            commitRelativeChange(p.op, p.by)
            return
        }
        var v = NumberExpr.resolve(text, _base)
        if (Number.isFinite(v)) {
            text = formattedValue(v); _base = v; _held = v; _relative = false
            commit(v)
        } else if (_held !== null) text = formattedValue(_held)
        else sync(true)
    }

    // `ticks` steps up or down from what the channel shows: wheel notches or
    // the arrow keys, Shift x10. Both only reach a focused channel, so this
    // commits into the focus edit session that is already open. The new value
    // is left selected, ready to be typed over.
    function stepBy(ticks, modifiers) {
        var s = (modifiers & Qt.ShiftModifier) ? step * 10 : step
        _typed = true
        if (mixed) {
            // Whatever was typed is replaced, not committed on focus-out.
            _dirty = false
            commitRelativeChange("+", ticks * s)
        } else {
            var v = NumberExpr.resolve(text, _base)
            if (!Number.isFinite(v)) v = value
            v += ticks * s
            _base = v; _held = v
            text = formattedValue(v)
            commit(v)
        }
        selectAll()
    }
    Keys.onUpPressed: event => stepBy(1, event.modifiers)
    Keys.onDownPressed: event => stepBy(-1, event.modifiers)

    WheelHandler {
        enabled: control.activeFocus
        acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
        onWheel: wheel => {
            var delta = wheel.angleDelta.y !== 0 ? wheel.angleDelta.y : wheel.pixelDelta.y
            if (delta === 0) return
            wheel.accepted = true
            control.stepBy(delta / 120, wheel.modifiers)
        }
    }

    PhScrubArea {
        id: scrub
        field: control
        step: control.step
        // Whole values would race past a pixel each.
        pixelsPerStep: control.decimals === 0 ? 4 : 1
        property real _start: 0
        property real _sent: 0
        onScrubStarted: { _start = control.value; _sent = 0; control.editBegin() }
        onScrubbed: total => {
            if (control.decimals === 0) total = Math.round(total)
            // The readout is driven locally: the model is frozen during the
            // gesture.
            control.text = control.formattedValue(_start + total)
            if (control.mixed) {
                // Each object moves by the same amount from its own value.
                var by = total - _sent
                if (by === 0) return
                _sent = total
                control.commitRelative(NumberExpr.relativeEdit("+", by))
                return
            }
            control.commit(_start + total)
        }
        onScrubFinished: { control.editEnd(); if (control.mixed) control.sync(false) }
    }
}
