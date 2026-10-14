import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "PhNumberExpr.js" as NumberExpr

// Reusable XYZ editor row: one field per channel with a left tint bar. Text is
// updated imperatively (node switch, wheel, etc.) so it never goes stale via a
// binding that breaks on edit.
RowLayout {
    id: root
    property string label: ""
    // The panel's label column, when the panel has one: its width, and an
    // edge to drag it by.
    property PhLabelColumn labelColumn: null
    property real labelWidth: labelColumn ? labelColumn.width : 60
    property real vx: 0; property real vy: 0; property real vz: 0
    property int decimals: 3
    property real step: 0.01
    property var syncKey: null
    property var forceSyncKey: null
    // The selected objects disagree, on every channel or on one: "—" until it
    // is edited, which starts from the active object's value.
    property bool mixed: false
    property bool mixedX: false; property bool mixedY: false; property bool mixedZ: false
    signal xCommit(real v)
    signal yCommit(real v)
    signal zCommit(real v)
    // Edit-gesture boundaries: live edits apply between begin and end, and a
    // single undo command is recorded on end.
    signal editBegin()
    signal editEnd()

    function formattedValue(v) {
        var n = Math.abs(v) < Math.pow(10, -decimals) * 0.5 ? 0 : v
        return n.toFixed(decimals)
    }
    function commitChannel(key, v) {
        if (key === "x") root.xCommit(v)
        else if (key === "y") root.yCommit(v)
        else root.zCommit(v)
    }

    // Wheel coalescing: one gesture per burst of wheel ticks.
    // Wheel only fires while a channel is focused (WheelHandler enabled:
    // activeFocus), so commit into the already-open focus session directly.
    function wheelStep(key, v) { root.commitChannel(key, v) }

    Layout.fillWidth: true; spacing: theme.metric.spacingTiny
    Text { visible: label.length > 0; text: label; color: theme.color.textMuted
           font.pixelSize: theme.font.size.normal; Layout.preferredWidth: root.labelWidth
           PhLabelColumnHandle { column: root.labelColumn } }
    Repeater {
        model: [
            { key: "x", tint: theme.color.axis.x },
            { key: "y", tint: theme.color.axis.y },
            { key: "z", tint: theme.color.axis.z }
        ]
        RowLayout {
            id: channel
            required property var modelData
            readonly property real channelValue: root["v" + modelData.key]
            readonly property var rowSyncKey: root.syncKey
            readonly property var rowForceSyncKey: root.forceSyncKey
            readonly property int rowDecimals: root.decimals
            readonly property bool channelMixed:
                root.mixed || root["mixed" + modelData.key.toUpperCase()]
            function sync(force) {
                if (force || !channelField.activeFocus)
                    channelField.text = channelMixed ? "\u2014"
                                                     : root.formattedValue(channelValue)
            }
            onChannelMixedChanged: sync(false)
            onChannelValueChanged: sync(false)
            onRowSyncKeyChanged: sync(false)
            onRowForceSyncKeyChanged: sync(true)
            onRowDecimalsChanged: sync(false)
            // preferredWidth 1 + fillWidth: equal share regardless of content.
            Layout.fillWidth: true; Layout.preferredWidth: 1; spacing: theme.metric.spacingTiny
            PhTextField {
                id: channelField
                Layout.fillWidth: true
                accentColor: channel.modelData.tint
                font.pixelSize: theme.font.size.small; color: theme.color.text
                leftPadding: accentLeftPadding; implicitHeight: 24
                background: Rectangle { color: theme.color.field.backgroundFlat
                                        radius: theme.metric.radiusSmall }
                // Only commit a typed edit when the user actually changed the
                // text: editingFinished also fires on plain focus-out, which
                // would commit a value frozen at focus time over one driven
                // externally.
                property bool _dirty: false
                // Typed into since it took focus. A mixed channel left
                // untouched goes back to "—"; an edited one keeps what was
                // typed until the model has it.
                property bool _typed: false
                Component.onCompleted: channel.sync(true)
                onActiveFocusChanged: {
                    if (activeFocus) {
                        _dirty = false; _typed = false
                        if (channel.channelMixed)
                            text = root.formattedValue(channel.channelValue)
                        root.editBegin()
                    } else {
                        root.editEnd()
                        if (channel.channelMixed && !_typed) channel.sync(false)
                    }
                }
                onTextEdited: { _dirty = true; _typed = true; var v = NumberExpr.evaluate(text); if (Number.isFinite(v)) root.commitChannel(channel.modelData.key, v) }
                onEditingFinished: {
                    if (!_dirty) return
                    _dirty = false
                    var v = NumberExpr.evaluate(text)
                    if (Number.isFinite(v)) { text = root.formattedValue(v); root.commitChannel(channel.modelData.key, v) }
                }
                WheelHandler {
                    enabled: channelField.activeFocus
                    acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                    onWheel: wheel => {
                        var delta = wheel.angleDelta.y !== 0 ? wheel.angleDelta.y : wheel.pixelDelta.y
                        if (delta === 0) return
                        var s = (wheel.modifiers & Qt.ShiftModifier) ? root.step * 10 : root.step
                        var v = NumberExpr.evaluate(channelField.text)
                        if (!Number.isFinite(v)) v = channel.channelValue
                        v += (delta / 120) * s
                        channelField._typed = true
                        channelField.text = root.formattedValue(v)
                        root.wheelStep(channel.modelData.key, v); wheel.accepted = true
                    }
                }
            }
        }
    }
}
