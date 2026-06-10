import QtQuick
import QtQuick.Controls
import "../common/controls"
import QtQuick.Layouts

// Reusable single-float row (same imperative sync model as Vec2Field to avoid
// stale text when switching nodes).
RowLayout {
    id: root
    property string label: ""
    property real value: 0
    property int decimals: 2
    property real step: 1.0
    property var syncKey: null
    property var forceSyncKey: null
    signal commit(real v)
    signal editBegin()
    signal editEnd()

    onValueChanged: if (!field.activeFocus) field.text = formattedValue(value)
    onDecimalsChanged: syncText()
    onSyncKeyChanged: syncText()
    onForceSyncKeyChanged: syncText(true)

    function syncText(force) {
        if (force || !field.activeFocus) field.text = formattedValue(value)
    }
    function formattedValue(v) {
        var n = Math.abs(v) < Math.pow(10, -decimals) * 0.5 ? 0 : v
        return n.toFixed(decimals)
    }
    function parsedValue(fallback) {
        var v = parseFloat(field.text)
        return Number.isFinite(v) ? v : fallback
    }

    property bool _wheelActive: false
    Timer {
        id: wheelTimer; interval: 350
        onTriggered: { root.editEnd(); root._wheelActive = false }
    }
    function wheelStep(v) {
        if (!_wheelActive) { _wheelActive = true; root.editBegin() }
        root.commit(v); wheelTimer.restart()
    }

    Layout.fillWidth: true; spacing: 2
    Text { text: label; color: "#aaaaaa"; font.pixelSize: 11; Layout.preferredWidth: 60 }
    PhTextField {
        id: field; Layout.fillWidth: true
        font.pixelSize: 10; color: "#cccccc"; leftPadding: 3; implicitHeight: 24
        background: Rectangle { color: "#3c3c3c"; radius: 2 }
        Component.onCompleted: text = formattedValue(value)
        onActiveFocusChanged: activeFocus ? root.editBegin() : root.editEnd()
        onTextEdited: { var v = parseFloat(text); if (Number.isFinite(v)) root.commit(v) }
        onEditingFinished: {
            var v = parseFloat(text); if (Number.isFinite(v)) { text = formattedValue(v); root.commit(v) }
        }
        WheelHandler {
            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
            onWheel: wheel => {
                var delta = wheel.angleDelta.y !== 0 ? wheel.angleDelta.y : wheel.pixelDelta.y
                if (delta === 0) return
                var s = (wheel.modifiers & Qt.ShiftModifier) ? step * 10 : step
                var v = parsedValue(value) + (delta / 120) * s
                field.text = formattedValue(v); root.wheelStep(v); wheel.accepted = true
            }
        }
    }
}
