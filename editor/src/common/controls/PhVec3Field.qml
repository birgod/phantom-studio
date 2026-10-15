import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Reusable XYZ editor row: one PhChannelField per channel with a left tint bar.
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
    // A relative edit of channel `key` ("x", "y", "z") for every selected
    // object (PhChannelField.commitRelative).
    signal relativeCommit(string key, var edit)
    // Edit-gesture boundaries: live edits apply between begin and end, and a
    // single undo command is recorded on end.
    // A right-click on the label: the row's menu, which the panel owns.
    signal labelMenuRequested()
    signal editBegin()
    signal editEnd()

    function commitChannel(key, v) {
        if (key === "x") root.xCommit(v)
        else if (key === "y") root.yCommit(v)
        else root.zCommit(v)
    }

    Layout.fillWidth: true; spacing: theme.metric.spacingTiny
    Text { visible: label.length > 0; text: label; color: theme.color.textMuted
           font.pixelSize: theme.font.size.normal; Layout.preferredWidth: root.labelWidth
           MouseArea { anchors.fill: parent; acceptedButtons: Qt.RightButton
                       onClicked: root.labelMenuRequested() }
           PhLabelColumnHandle { column: root.labelColumn } }
    Repeater {
        model: [
            { key: "x", tint: theme.color.axis.x },
            { key: "y", tint: theme.color.axis.y },
            { key: "z", tint: theme.color.axis.z }
        ]
        PhChannelField {
            required property var modelData
            // preferredWidth 1 + fillWidth: equal share regardless of content.
            Layout.fillWidth: true; Layout.preferredWidth: 1
            accentColor: modelData.tint
            value: root["v" + modelData.key]
            mixed: root.mixed || root["mixed" + modelData.key.toUpperCase()]
            decimals: root.decimals; step: root.step
            syncKey: root.syncKey; forceSyncKey: root.forceSyncKey
            onCommit: v => root.commitChannel(modelData.key, v)
            onCommitRelative: e => root.relativeCommit(modelData.key, e)
            onEditBegin: root.editBegin()
            onEditEnd: root.editEnd()
        }
    }
}
