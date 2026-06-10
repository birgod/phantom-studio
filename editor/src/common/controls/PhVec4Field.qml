import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Reusable XYZW editor row: one field per channel with a left tint bar. Text is
// updated imperatively (node switch, wheel, etc.) so it never goes stale via a
// binding that breaks on edit.
RowLayout {
    id: root
    property string label: ""
    property real vx: 0; property real vy: 0; property real vz: 0; property real vw: 0
    property int decimals: 3
    property real step: 0.01
    property var syncKey: null
    property var forceSyncKey: null
    signal xCommit(real v)
    signal yCommit(real v)
    signal zCommit(real v)
    signal wCommit(real v)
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
        else if (key === "z") root.zCommit(v)
        else root.wCommit(v)
    }

    // Wheel coalescing: one gesture per burst of wheel ticks.
    property bool _wheelActive: false
    Timer {
        id: wheelTimer; interval: 350
        onTriggered: { root.editEnd(); root._wheelActive = false }
    }
    function wheelStep(key, v) {
        if (!_wheelActive) { _wheelActive = true; root.editBegin() }
        root.commitChannel(key, v); wheelTimer.restart()
    }

    Layout.fillWidth: true; spacing: 2
    Text { visible: label.length > 0; text: label; color: "#aaaaaa"; font.pixelSize: 11; Layout.preferredWidth: 60 }
    Repeater {
        model: [
            { key: "x", tint: "#f44747" },
            { key: "y", tint: "#6a9955" },
            { key: "z", tint: "#569cd6" },
            { key: "w", tint: "#cccccc" }
        ]
        RowLayout {
            id: channel
            required property var modelData
            readonly property real channelValue: root["v" + modelData.key]
            readonly property var rowSyncKey: root.syncKey
            readonly property var rowForceSyncKey: root.forceSyncKey
            readonly property int rowDecimals: root.decimals
            function sync(force) {
                if (force || !channelField.activeFocus)
                    channelField.text = root.formattedValue(channelValue)
            }
            onChannelValueChanged: sync(false)
            onRowSyncKeyChanged: sync(false)
            onRowForceSyncKeyChanged: sync(true)
            onRowDecimalsChanged: sync(false)
            // preferredWidth 1 + fillWidth: equal share regardless of content.
            Layout.fillWidth: true; Layout.preferredWidth: 1; spacing: 2
            Rectangle { width: 3; height: 20; color: channel.modelData.tint; radius: 1 }
            PhTextField {
                id: channelField
                Layout.fillWidth: true
                font.pixelSize: 10; color: "#cccccc"; leftPadding: 3; implicitHeight: 24
                background: Rectangle { color: "#3c3c3c"; radius: 2 }
                Component.onCompleted: channel.sync(true)
                onActiveFocusChanged: activeFocus ? root.editBegin() : root.editEnd()
                onTextEdited: { var v = parseFloat(text); if (Number.isFinite(v)) root.commitChannel(channel.modelData.key, v) }
                onEditingFinished: {
                    var v = parseFloat(text)
                    if (Number.isFinite(v)) { text = root.formattedValue(v); root.commitChannel(channel.modelData.key, v) }
                }
                WheelHandler {
                    acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                    onWheel: wheel => {
                        var delta = wheel.angleDelta.y !== 0 ? wheel.angleDelta.y : wheel.pixelDelta.y
                        if (delta === 0) return
                        var s = (wheel.modifiers & Qt.ShiftModifier) ? root.step * 10 : root.step
                        var v = parseFloat(channelField.text)
                        if (!Number.isFinite(v)) v = channel.channelValue
                        v += (delta / 120) * s
                        channelField.text = root.formattedValue(v)
                        root.wheelStep(channel.modelData.key, v); wheel.accepted = true
                    }
                }
            }
        }
    }
}
