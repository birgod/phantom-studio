import QtQuick
import QtQuick.Controls
import "../common/controls"
import QtQuick.Layouts

// Reusable XYZ editor row. Text is updated imperatively (node switch, wheel,
// etc.) so it never goes stale via a binding that breaks on edit.
RowLayout {
    id: root
    property string label: ""
    property real vx: 0; property real vy: 0; property real vz: 0
    property int decimals: 3
    property real step: 0.01
    property var syncKey: null
    property var forceSyncKey: null
    signal xCommit(real v)
    signal yCommit(real v)
    signal zCommit(real v)
    // Edit-gesture boundaries: live edits apply between begin and end, and a
    // single undo command is recorded on end.
    signal editBegin()
    signal editEnd()

    onVxChanged: if (!xField.activeFocus) xField.text = vx.toFixed(decimals)
    onVyChanged: if (!yField.activeFocus) yField.text = vy.toFixed(decimals)
    onVzChanged: if (!zField.activeFocus) zField.text = vz.toFixed(decimals)
    onDecimalsChanged: syncText()
    onSyncKeyChanged: syncText()
    onForceSyncKeyChanged: syncText(true)

    function syncText(force) {
        if (force || !xField.activeFocus) xField.text = formattedValue(vx)
        if (force || !yField.activeFocus) yField.text = formattedValue(vy)
        if (force || !zField.activeFocus) zField.text = formattedValue(vz)
    }

    function formattedValue(value) {
        var normalized = Math.abs(value) < Math.pow(10, -decimals) * 0.5 ? 0 : value
        return normalized.toFixed(decimals)
    }

    function parsedValue(field, fallback) {
        var value = parseFloat(field.text)
        return Number.isFinite(value) ? value : fallback
    }

    // Wheel coalescing: one gesture per burst of wheel ticks.
    property bool _wheelActive: false
    Timer {
        id: wheelTimer; interval: 350
        onTriggered: { root.editEnd(); root._wheelActive = false }
    }
    function wheelStep(commitFn, v) {
        if (!_wheelActive) { _wheelActive = true; root.editBegin() }
        commitFn(v); wheelTimer.restart()
    }

    Layout.fillWidth: true; spacing: 2
    Text { text: label; color: "#aaaaaa"; font.pixelSize: 11; Layout.preferredWidth: 60 }
    Rectangle { width: 3; height: 20; color: "#f44747"; radius: 1 }
    PhTextField {
        id: xField; Layout.fillWidth: true
        font.pixelSize: 10; color: "#cccccc"; leftPadding: 3; implicitHeight: 24
        background: Rectangle { color: "#3c3c3c"; radius: 2 }
        Component.onCompleted: text = formattedValue(vx)
        onActiveFocusChanged: activeFocus ? root.editBegin() : root.editEnd()
        onTextEdited: { var v = parseFloat(text); if (Number.isFinite(v)) root.xCommit(v) }
        onEditingFinished: {
            var v = parseFloat(text); if (Number.isFinite(v)) { text = formattedValue(v); root.xCommit(v) }
        }
        WheelHandler {
            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
            onWheel: wheel => {
                var delta = wheel.angleDelta.y !== 0 ? wheel.angleDelta.y : wheel.pixelDelta.y
                if (delta === 0) return
                var s = (wheel.modifiers & Qt.ShiftModifier) ? step * 10 : step
                var v = parsedValue(xField, vx) + (delta / 120) * s
                xField.text = formattedValue(v); root.wheelStep(root.xCommit, v); wheel.accepted = true
            }
        }
    }
    Rectangle { width: 3; height: 20; color: "#6a9955"; radius: 1 }
    PhTextField {
        id: yField; Layout.fillWidth: true
        font.pixelSize: 10; color: "#cccccc"; leftPadding: 3; implicitHeight: 24
        background: Rectangle { color: "#3c3c3c"; radius: 2 }
        Component.onCompleted: text = formattedValue(vy)
        onActiveFocusChanged: activeFocus ? root.editBegin() : root.editEnd()
        onTextEdited: { var v = parseFloat(text); if (Number.isFinite(v)) root.yCommit(v) }
        onEditingFinished: {
            var v = parseFloat(text); if (Number.isFinite(v)) { text = formattedValue(v); root.yCommit(v) }
        }
        WheelHandler {
            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
            onWheel: wheel => {
                var delta = wheel.angleDelta.y !== 0 ? wheel.angleDelta.y : wheel.pixelDelta.y
                if (delta === 0) return
                var s = (wheel.modifiers & Qt.ShiftModifier) ? step * 10 : step
                var v = parsedValue(yField, vy) + (delta / 120) * s
                yField.text = formattedValue(v); root.wheelStep(root.yCommit, v); wheel.accepted = true
            }
        }
    }
    Rectangle { width: 3; height: 20; color: "#569cd6"; radius: 1 }
    PhTextField {
        id: zField; Layout.fillWidth: true
        font.pixelSize: 10; color: "#cccccc"; leftPadding: 3; implicitHeight: 24
        background: Rectangle { color: "#3c3c3c"; radius: 2 }
        Component.onCompleted: text = formattedValue(vz)
        onActiveFocusChanged: activeFocus ? root.editBegin() : root.editEnd()
        onTextEdited: { var v = parseFloat(text); if (Number.isFinite(v)) root.zCommit(v) }
        onEditingFinished: {
            var v = parseFloat(text); if (Number.isFinite(v)) { text = formattedValue(v); root.zCommit(v) }
        }
        WheelHandler {
            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
            onWheel: wheel => {
                var delta = wheel.angleDelta.y !== 0 ? wheel.angleDelta.y : wheel.pixelDelta.y
                if (delta === 0) return
                var s = (wheel.modifiers & Qt.ShiftModifier) ? step * 10 : step
                var v = parsedValue(zField, vz) + (delta / 120) * s
                zField.text = formattedValue(v); root.wheelStep(root.zCommit, v); wheel.accepted = true
            }
        }
    }
}
