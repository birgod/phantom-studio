import QtQuick
import QtQuick.Layouts

// A string chosen from a list or typed in: editable text plus a right-edge
// dropdown of the choices the object offers (PhMeta::OptionsMethod), chosen through
// the native choice menu as PhSerialPortField does. For values that may not be
// on offer yet -- a ROS topic whose publisher starts only once the device is in
// use -- where a fixed combo would leave nothing to pick.
RowLayout {
    id: root
    property string value: ""
    // Values, and what the menu shows for each (value\tlabel lines); the value
    // is what is committed.
    property var options: []
    property var labels: []
    property var syncKey: null
    property var forceSyncKey: null
    signal commit(string value)

    onValueChanged: if (!field.activeFocus) field.text = value
    onSyncKeyChanged: if (!field.activeFocus) field.text = value
    onForceSyncKeyChanged: field.text = value

    function browse() {
        var values = root.options ?? []
        var shown = (root.labels ?? []).length === values.length ? root.labels : values
        if (values.length === 0)
            return
        editor.showChoiceMenu(shown, values.indexOf(field.text), function(idx) {
            if (idx >= 0) { field.text = values[idx]; root.commit(values[idx]) }
        }, field)
    }

    Layout.fillWidth: true; spacing: 2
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
