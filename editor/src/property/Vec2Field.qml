import QtQuick
import QtQuick.Controls
import "../common/controls"
import QtQuick.Layouts

// Reusable XY editor row. Text is updated imperatively (never via a binding that
// would break on edit) so it stays correct when the selection changes.
RowLayout {
    id: root
    property string label: ""
    property real vx: 0; property real vy: 0
    property int decimals: 3
    property real step: 0.01
    property var syncKey: null
    property var forceSyncKey: null
    signal xCommit(real v)
    signal yCommit(real v)
    signal editBegin()
    signal editEnd()

    onVxChanged: if (!xField2.activeFocus) xField2.text = vx.toFixed(decimals)
    onVyChanged: if (!yField2.activeFocus) yField2.text = vy.toFixed(decimals)
    onDecimalsChanged: syncText()
    onSyncKeyChanged: syncText()
    onForceSyncKeyChanged: syncText(true)

    function syncText(force) {
        if (force || !xField2.activeFocus) xField2.text = formattedValue(vx)
        if (force || !yField2.activeFocus) yField2.text = formattedValue(vy)
    }
    function formattedValue(value) {
        var normalized = Math.abs(value) < Math.pow(10, -decimals) * 0.5 ? 0 : value
        return normalized.toFixed(decimals)
    }
    function parsedValue(field, fallback) {
        var value = parseFloat(field.text)
        return Number.isFinite(value) ? value : fallback
    }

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
        id: xField2; Layout.fillWidth: true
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
                var v = parsedValue(xField2, vx) + (delta / 120) * s
                xField2.text = formattedValue(v); root.wheelStep(root.xCommit, v); wheel.accepted = true
            }
        }
    }
    Rectangle { width: 3; height: 20; color: "#6a9955"; radius: 1 }
    PhTextField {
        id: yField2; Layout.fillWidth: true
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
                var v = parsedValue(yField2, vy) + (delta / 120) * s
                yField2.text = formattedValue(v); root.wheelStep(root.yCommit, v); wheel.accepted = true
            }
        }
    }
}
