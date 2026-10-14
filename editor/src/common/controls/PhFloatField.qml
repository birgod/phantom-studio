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
    signal editBegin()
    signal editEnd()

    onValueChanged: syncValue()
    onDecimalsChanged: syncText()
    onMixedChanged: syncText()
    onSyncKeyChanged: syncValue()
    onForceSyncKeyChanged: syncValue(true)
    Component.onCompleted: syncValue()

    function syncText(force) {
        if (force || (!field.activeFocus && !sliderItem.pressed))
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
    function parsedValue(fallback) {
        var v = NumberExpr.evaluate(field.text)
        if (!Number.isFinite(v)) return fallback
        return clamped(integer ? Math.round(v) : v)
    }
    function clamped(v) {
        return Math.max(min, Math.min(max, v))
    }

    // The wheel only fires while the field is focused (WheelHandler
    // enabled: activeFocus), so the focus edit-session is already open — just
    // commit into it. A separate wheel session used to end on a timer, which
    // committed mid-edit and rebuilt the delegate, stealing focus.
    function wheelStep(v) { root.commit(v) }

    Layout.fillWidth: true; spacing: theme.metric.spacingTiny
    Text { visible: label.length > 0; text: label; color: theme.color.textMuted
           font.pixelSize: theme.font.size.normal; Layout.preferredWidth: root.labelWidth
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
            // gesture, so onValueChanged won't fire to update the text.
            if (!field.activeFocus) field.text = formattedValue(v)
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
        Component.onCompleted: root.syncText(true)
        onActiveFocusChanged: {
            if (activeFocus) {
                _dirty = false; _typed = false
                if (root.mixed) text = formattedValue(value)
                root.editBegin()
            } else {
                root.editEnd()
                if (root.mixed && !_typed) root.syncText()
            }
        }
        onTextEdited: { _dirty = true; _typed = true; var v = parsedValue(NaN); if (Number.isFinite(v)) root.commit(v) }
        onEditingFinished: {
            if (!_dirty) return
            _dirty = false
            var v = parsedValue(NaN); if (Number.isFinite(v)) { text = formattedValue(v); root.commit(v) }
        }
        WheelHandler {
            // Only scrub with the wheel while the field is being edited
            // (focused); otherwise the wheel passes through to scroll/zoom.
            enabled: field.activeFocus
            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
            onWheel: wheel => {
                var delta = wheel.angleDelta.y !== 0 ? wheel.angleDelta.y : wheel.pixelDelta.y
                if (delta === 0) return
                var s = (wheel.modifiers & Qt.ShiftModifier) ? step * 10 : step
                var v = parsedValue(value) + (delta / 120) * s
                v = clamped(integer ? Math.round(v) : v)
                field._typed = true
                field.text = formattedValue(v); root.wheelStep(v); wheel.accepted = true
            }
        }
    }
}
