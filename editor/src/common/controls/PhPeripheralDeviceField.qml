import QtQuick
import QtQuick.Layouts

// Pin-header picker: editable text (a board may be unplugged when a scene is
// authored, and the id is what the scene stores) plus a right-edge dropdown of
// the devices every registered provider currently offers. The menu shows each
// device's name and commits its id, through the native choice menu (QML popups
// misposition inside QQuickWidget).
//
// Empty means "the only device there is", which is what a machine with one
// board reads as -- so the field starts blank rather than pre-picking one.
RowLayout {
    id: root
    property string label: ""
    // The panel's label column, when the panel has one: its width, and an
    // edge to drag it by.
    property PhLabelColumn labelColumn: null
    property real labelWidth: labelColumn ? labelColumn.width : 60
    property string value: ""
    property var syncKey: null
    property var forceSyncKey: null
    signal commit(string deviceId)

    onValueChanged: if (!field.activeFocus) field.text = value
    onSyncKeyChanged: if (!field.activeFocus) field.text = value
    onForceSyncKeyChanged: field.text = value

    function browse() {
        var devices = editor.listPeripheralDevices()
        var labels = []
        var ids = []
        for (var i = 0; i < devices.length; ++i) {
            labels.push(devices[i].label + "  (" + devices[i].id + ")")
            ids.push(devices[i].id)
        }
        if (ids.length === 0) {
            labels = [qsTr("(no devices found)")]
            ids = [field.text]
        }
        editor.showChoiceMenu(labels, ids.indexOf(field.text), function(idx) {
            if (idx >= 0) { field.text = ids[idx]; root.commit(ids[idx]) }
        }, field)
    }

    Layout.fillWidth: true; spacing: 2
    Text { visible: label.length > 0; text: label; color: theme.color.textMuted
           font.pixelSize: theme.font.size.normal; Layout.preferredWidth: root.labelWidth
           PhLabelColumnHandle { column: root.labelColumn } }
    PhTextField {
        id: field
        Layout.fillWidth: true
        font.pixelSize: theme.font.size.small; color: theme.color.text
        leftPadding: 3; rightPadding: 26
        implicitHeight: 24
        background: Rectangle { color: theme.color.control.background
                                radius: theme.metric.radiusSmall }
        Component.onCompleted: text = root.value
        onEditingFinished: if (text !== root.value) root.commit(text)

        Rectangle {
            anchors { right: parent.right; top: parent.top; bottom: parent.bottom; margins: 1 }
            width: 22; radius: 2
            color: browseArea.containsMouse ? theme.color.control.hover : "transparent"
            Image {
                anchors.centerIn: parent
                source: "image://phicon/chevron-down?color=%23999999"
                sourceSize: Qt.size(10, 10)
            }
            MouseArea {
                id: browseArea
                anchors.fill: parent; hoverEnabled: true
                onClicked: root.browse()
            }
        }
    }
}
