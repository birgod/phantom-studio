import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "PhNumberExpr.js" as NumberExpr

// Reusable single-float row (same imperative sync model as Vec2Field to avoid
// stale text when switching nodes).
RowLayout {
    id: root
    property string label: ""
    // The panel's label column, when the panel has one: its width, and an
    // edge to drag it by.
    property PhLabelColumn labelColumn: null
    property real labelWidth: labelColumn ? labelColumn.width : 60
    property real value: 0
    property int decimals: 2
    property real step: 1.0
    // Whole-value mode (see PhIntField): rounds parsed and committed values.
    property bool integer: false
    // Slider mode: groove + handle next to the field. Requires a finite
    // min/max range.
    property bool slider: false
    property real min: -Infinity
    property real max: Infinity
    property var syncKey: null
    property var forceSyncKey: null
    // The selected objects disagree: "—" until it is edited, which starts from
    // `value` (the active object's).
    property bool mixed: false
    signal commit(real v)
    // While mixed, "+=10", the wheel and a scrub change each selected object
    // from its own value: a relative edit (NumberExpr.relativeEdit) for the
    // host to apply to every one of them.
    signal commitRelative(var edit)
    // A right-click on the label: the row's menu, which the panel owns.
    signal labelMenuRequested()
    signal editBegin()
    signal editEnd()

    onValueChanged: syncValue()
    onDecimalsChanged: syncText()
    onMixedChanged: syncText()
    onSyncKeyChanged: syncValue()
    onForceSyncKeyChanged: syncValue(true)
    Component.onCompleted: syncValue()

    function syncText(force) {
        if (force || (!field.activeFocus && !sliderItem.pressed && !scrub.scrubbing))
            field.text = mixed ? "\u2014" : formattedValue(value)
    }
    function syncValue(force) {
        // Release keeps the local position until the model publishes its value.
        // Rebinding on !pressed would briefly restore the pre-drag snapshot.
        if (force || !sliderItem.pressed) sliderItem.value = value
        syncText(force)
    }
    function formattedValue(v) {
        if (integer) return Math.round(v).toString()
        var n = Math.abs(v) < Math.pow(10, -decimals) * 0.5 ? 0 : v
        return n.toFixed(decimals)
    }
    // The typed value; a relative one ("+=10") is relative to what the field
    // showed before it.
    function parsedValue(fallback) {
        var v = NumberExpr.resolve(field.text, field._base)
        if (!Number.isFinite(v)) return fallback
        return clamped(integer ? Math.round(v) : v)
    }
    function clamped(v) {
        return Math.max(min, Math.min(max, v))
    }
    // The slider follows what the field commits. The model is frozen during
    // the edit gesture, so waiting for `value` would leave the handle where
    // the gesture began.
    function showOnSlider(v) {
        if (!sliderItem.pressed) sliderItem.value = v
    }
    // A value from the field: committed, and shown on the slider.
    function commitFromField(v) {
        showOnSlider(v)
        root.commit(v)
    }
    // Each selected object changed from its own value; the field shows what
    // that makes of the active one's.
    function commitRelativeChange(op, by) {
        root.commitRelative(NumberExpr.relativeEdit(op, by, min, max))
        var v = NumberExpr.apply(op, by, field._base)
        if (Number.isFinite(v)) field._base = clamped(integer ? Math.round(v) : v)
        field._held = field._base
        field._relative = true
        field.text = formattedValue(field._base)
        showOnSlider(field._base)
    }

    // `ticks` steps up or down from what the field shows: wheel notches or
    // the arrow keys, Shift x10. Both only reach a focused field (WheelHandler
    // enabled: activeFocus), so the focus edit-session is already open — just
    // commit into it. A separate wheel session ending on a timer would commit
    // mid-edit and rebuild the delegate, stealing focus. The new
    // value is left selected, ready to be typed over.
    function stepBy(ticks, modifiers) {
        var s = (modifiers & Qt.ShiftModifier) ? step * 10 : step
        field._typed = true
        if (mixed) {
            // Whatever was typed is replaced, not committed on focus-out.
            field._dirty = false
            commitRelativeChange("+", ticks * s)
        } else {
            var v = parsedValue(value) + ticks * s
            v = clamped(integer ? Math.round(v) : v)
            field._base = v; field._held = v
            field.text = formattedValue(v); commitFromField(v)
        }
        field.selectAll()
    }

    Layout.fillWidth: true; spacing: theme.metric.spacingTiny
    Text { visible: label.length > 0; text: label; color: theme.color.textMuted
           font.pixelSize: theme.font.size.normal; Layout.preferredWidth: root.labelWidth
           MouseArea { anchors.fill: parent; acceptedButtons: Qt.RightButton
                       onClicked: root.labelMenuRequested() }
           PhLabelColumnHandle { column: root.labelColumn } }
    Slider {
        id: sliderItem
        visible: root.slider
        Layout.fillWidth: true; implicitHeight: 24; padding: 0
        // Drag continuously for float values; only whole-value sliders snap.
        // (root.step still drives the field's wheel/typing increment.)
        from: root.min; to: root.max; stepSize: root.integer ? root.step : 0
        property real _lastValue: root.value
        onMoved: {
            var v = integer ? Math.round(value) : value
            _lastValue = v
            // Drive the readout locally: the model is frozen during the drag
            // gesture, so onValueChanged won't fire to update the text. Even a
            // focused field follows: the slider is what is being moved now,
            // and whatever was typed is replaced rather than committed again
            // on focus-out.
            field.text = formattedValue(v)
            field._base = v; field._held = v; field._dirty = false
            root.commit(v)
        }
        onPressedChanged: {
            if (pressed) { _lastValue = value; root.editBegin() }
            else { root.commit(integer ? Math.round(_lastValue) : _lastValue); root.editEnd() }
        }
        background: Rectangle {
            x: 0; y: (sliderItem.availableHeight - height) / 2
            width: sliderItem.availableWidth; height: 4
            radius: theme.metric.radiusSmall; color: theme.color.slider.groove
            Rectangle { width: sliderItem.visualPosition * parent.width
                        height: parent.height; color: theme.color.slider.fill
                        radius: theme.metric.radiusSmall }
        }
        handle: Rectangle {
            x: sliderItem.visualPosition * (sliderItem.availableWidth - width)
            y: (sliderItem.availableHeight - height) / 2
            width: 12; height: 12; radius: 6
            color: sliderItem.pressed ? theme.color.slider.handleActive
                                      : theme.color.slider.handle
        }
    }
    PhTextField {
        id: field
        Layout.fillWidth: !root.slider
        Layout.preferredWidth: root.slider ? 50 : -1
        font.pixelSize: theme.font.size.small; color: theme.color.text
        leftPadding: 3; implicitHeight: 24
        background: Rectangle { color: theme.color.field.backgroundFlat
                                radius: theme.metric.radiusSmall }
        // Only commit a typed edit when the user actually changed the text:
        // editingFinished also fires on plain focus-out, which would otherwise
        // commit a value frozen at focus time over one driven externally.
        property bool _dirty: false
        // Typed into since it took focus. A mixed field left untouched goes
        // back to "—"; an edited one keeps what was typed until the model has it.
        property bool _typed: false
        // What a relative "+=10" is relative to: the value shown before it,
        // which each committed edit moves on.
        property real _base: 0
        // A relative edit reached a mixed selection: still mixed, so "—"
        // again once editing ends.
        property bool _relative: false
        // The last value given since it took focus, which the field goes back
        // to from what is no number; null before one is.
        property var _held: null
        Component.onCompleted: root.syncText(true)
        onActiveFocusChanged: {
            if (activeFocus) {
                _dirty = false; _typed = false; _relative = false; _base = value; _held = null
                if (root.mixed) text = formattedValue(value)
                root.editBegin()
            } else {
                root.editEnd()
                if (root.mixed && (!_typed || _relative)) root.syncText()
            }
        }
        onTextEdited: {
            _dirty = true; _typed = true
            // Mixed, a relative edit is each object's own, made once on Enter
            // rather than again with every key.
            if (root.mixed && NumberExpr.isRelative(text)) return
            var v = parsedValue(NaN)
            if (Number.isFinite(v)) { _relative = false; _held = v; root.commitFromField(v) }
        }
        onEditingFinished: {
            if (!_dirty) return
            _dirty = false
            var p = NumberExpr.parse(text)
            if (p !== null && p.op !== undefined && root.mixed) {
                root.commitRelativeChange(p.op, p.by)
                return
            }
            var v = parsedValue(NaN)
            if (Number.isFinite(v)) {
                text = formattedValue(v); _base = v; _held = v; _relative = false
                root.commitFromField(v)
            } else if (_held !== null) text = formattedValue(_held)
            else root.syncText(true)
        }
        WheelHandler {
            // Only scrub with the wheel while the field is being edited
            // (focused); otherwise the wheel passes through to scroll/zoom.
            enabled: field.activeFocus
            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
            onWheel: wheel => {
                var delta = wheel.angleDelta.y !== 0 ? wheel.angleDelta.y : wheel.pixelDelta.y
                if (delta === 0) return
                wheel.accepted = true
                root.stepBy(delta / 120, wheel.modifiers)
            }
        }
        Keys.onUpPressed: event => root.stepBy(1, event.modifiers)
        Keys.onDownPressed: event => root.stepBy(-1, event.modifiers)
        PhScrubArea {
            id: scrub
            field: field
            step: root.step
            // Whole values would race past a pixel each.
            pixelsPerStep: root.integer ? 4 : 1
            property real _start: 0
            property real _sent: 0
            onScrubStarted: { _start = root.value; _sent = 0; root.editBegin() }
            onScrubbed: total => {
                if (root.integer) total = Math.round(total)
                // The readout is driven locally: the model is frozen during
                // the gesture.
                field.text = formattedValue(clamped(_start + total))
                if (root.mixed) {
                    // Each object moves by the same amount from its own value.
                    var by = total - _sent
                    if (by === 0) return
                    _sent = total
                    root.showOnSlider(clamped(_start + total))
                    root.commitRelative(NumberExpr.relativeEdit("+", by, root.min, root.max))
                    return
                }
                root.commitFromField(clamped(_start + total))
            }
            onScrubFinished: { root.editEnd(); if (root.mixed) root.syncText() }
        }
    }
}
