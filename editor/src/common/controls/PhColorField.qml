import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "PhNumberExpr.js" as NumberExpr

// Reusable RGBA color row: one 0-1 text field per channel plus a swatch button
// that opens the native color picker. Text is updated imperatively (same sync
// model as Vec3Field) so it never goes stale via a binding that breaks on edit.
RowLayout {
    id: root
    property string label: ""
    // The panel's label column, when the panel has one: its width, and an
    // edge to drag it by.
    property PhLabelColumn labelColumn: null
    property real labelWidth: labelColumn ? labelColumn.width : 60
    property real cr: 1; property real cg: 1; property real cb: 1; property real ca: 1
    property int decimals: 2
    property real step: 0.01
    property var syncKey: null
    property var forceSyncKey: null
    signal commit(real r, real g, real b, real a)
    signal editBegin()
    signal editEnd()

    readonly property color value: Qt.rgba(cr, cg, cb, ca)

    function formattedValue(v) {
        var n = Math.abs(v) < Math.pow(10, -decimals) * 0.5 ? 0 : v
        return n.toFixed(decimals)
    }
    function commitChannel(key, v) {
        var c = { r: cr, g: cg, b: cb, a: ca }
        c[key] = Math.max(0, Math.min(1, v))
        root.commit(c.r, c.g, c.b, c.a)
    }


    // Each channel shows its whole number: where four beside each other have no
    // room for that, they are two and two.
    TextMetrics { id: widestText; font.pixelSize: theme.font.size.small; text: root.formattedValue(1) }
    readonly property real channelWidth: Math.ceil(widestText.advanceWidth) + 14
    readonly property real channelsWidth:
        width - swatchButton.width - spacing - (label.length > 0 ? labelWidth + spacing : 0)

    Layout.fillWidth: true; spacing: 2
    Text { visible: label.length > 0; text: label; color: theme.color.textMuted
           font.pixelSize: theme.font.size.normal; Layout.preferredWidth: root.labelWidth
           PhLabelColumnHandle { column: root.labelColumn } }
    GridLayout {
        objectName: "channels"
        Layout.fillWidth: true; Layout.preferredWidth: 1
        columns: root.channelsWidth < 4 * root.channelWidth + 3 * columnSpacing ? 2 : 4
        rowSpacing: 2; columnSpacing: 2
        Repeater {
            model: [
                { key: "r", tint: theme.color.axis.x },
                { key: "g", tint: theme.color.axis.y },
                { key: "b", tint: theme.color.axis.z },
                { key: "a", tint: theme.color.axis.w }
            ]
            RowLayout {
                id: channel
                required property var modelData
                readonly property real channelValue: root["c" + modelData.key]
                readonly property var rowSyncKey: root.syncKey
                readonly property var rowForceSyncKey: root.forceSyncKey
                function sync(force) {
                    if (force || (!channelField.activeFocus && !scrub.scrubbing))
                        channelField.text = root.formattedValue(channelValue)
                }
                onChannelValueChanged: sync(false)
                onRowSyncKeyChanged: sync(false)
                onRowForceSyncKeyChanged: sync(true)
                // preferredWidth 1 + fillWidth: equal share regardless of content.
                Layout.fillWidth: true; Layout.preferredWidth: 1; spacing: 2
                PhTextField {
                    id: channelField
                    Layout.fillWidth: true
                    accentColor: channel.modelData.tint
                    font.pixelSize: theme.font.size.small; color: theme.color.text
                    leftPadding: accentLeftPadding; rightPadding: 3; implicitHeight: 24
                    background: Rectangle { color: theme.color.field.backgroundFlat
                                            radius: theme.metric.radiusSmall }
                    // Only commit a typed edit when the user actually changed the
                    // text: editingFinished also fires on plain focus-out, which
                    // would commit a value frozen at focus time over one driven
                    // externally.
                    property bool _dirty: false
                    // What a relative "+=0.1" is relative to: the value shown
                    // before it.
                    property real _base: 0
                    // The last value given since it took focus, which the channel
                    // goes back to from what is no number.
                    property real _held: 0
                    Component.onCompleted: channel.sync(true)
                    onActiveFocusChanged: {
                        if (activeFocus) { _dirty = false; _base = channel.channelValue; _held = _base; root.editBegin() }
                        else root.editEnd()
                    }
                    onTextEdited: {
                        _dirty = true
                        var v = NumberExpr.resolve(text, _base)
                        if (!Number.isFinite(v)) return
                        _held = Math.max(0, Math.min(1, v))
                        root.commitChannel(channel.modelData.key, v)
                    }
                    onEditingFinished: {
                        if (!_dirty) return
                        _dirty = false
                        var v = NumberExpr.resolve(text, _base)
                        if (Number.isFinite(v)) {
                            v = Math.max(0, Math.min(1, v))
                            _base = v; _held = v
                            text = root.formattedValue(v); root.commitChannel(channel.modelData.key, v)
                        } else text = root.formattedValue(_held)
                    }
                    PhScrubArea {
                        id: scrub
                        field: channelField
                        step: root.step
                        property real _start: 0
                        onScrubStarted: { _start = channel.channelValue; root.editBegin() }
                        onScrubbed: total => {
                            var v = Math.max(0, Math.min(1, _start + total))
                            channelField.text = root.formattedValue(v)
                            root.commitChannel(channel.modelData.key, v)
                        }
                        onScrubFinished: root.editEnd()
                    }
                    // `ticks` steps up or down from what the channel shows: wheel
                    // notches or the arrow keys, Shift x10. Both only reach a
                    // focused channel, so this commits into the already-open
                    // focus session directly. The new value is left selected,
                    // ready to be typed over.
                    function stepBy(ticks, modifiers) {
                        var s = (modifiers & Qt.ShiftModifier) ? root.step * 10 : root.step
                        var v = NumberExpr.resolve(text, _base)
                        if (!Number.isFinite(v)) v = channel.channelValue
                        v = Math.max(0, Math.min(1, v + ticks * s))
                        _base = v; _held = v
                        text = root.formattedValue(v)
                        selectAll()
                        root.commitChannel(channel.modelData.key, v)
                    }
                    Keys.onUpPressed: event => stepBy(1, event.modifiers)
                    Keys.onDownPressed: event => stepBy(-1, event.modifiers)
                    WheelHandler {
                        enabled: channelField.activeFocus
                        acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                        onWheel: wheel => {
                            var delta = wheel.angleDelta.y !== 0 ? wheel.angleDelta.y : wheel.pixelDelta.y
                            if (delta === 0) return
                            wheel.accepted = true
                            channelField.stepBy(delta / 120, wheel.modifiers)
                        }
                    }
                }
            }
        }
    }
    // Swatch button: white backing makes alpha visible; click opens the picker.
    Rectangle {
        id: swatchButton
        Layout.preferredWidth: 32; Layout.preferredHeight: 24
        Layout.fillHeight: true
        radius: theme.metric.radiusSmall; color: "#ffffff"
        activeFocusOnTab: true
        property bool clearFocusOnOutsidePress: true
        border.color: activeFocus || swatchArea.containsMouse
                      ? theme.color.focusRing : theme.color.field.border
        Rectangle { anchors.fill: parent; anchors.margins: 1; radius: 2; color: root.value }
        MouseArea {
            id: swatchArea
            anchors.fill: parent; hoverEnabled: true
            onPressed: swatchButton.forceActiveFocus()
            onClicked: {
                editor.showColorDialog(root.value, function(r, g, b, a) {
                    root.commit(r, g, b, a)
                }, swatchButton)
            }
        }
    }
}
