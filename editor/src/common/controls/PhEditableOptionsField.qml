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
    // Optional: function() -> {options, labels}, asked as the menu opens: what
    // there is may have changed since (a device, a server's answer).
    property var optionsNow: null
    property var syncKey: null
    property var forceSyncKey: null
    signal commit(string value)

    onValueChanged: if (!field.activeFocus) field.text = value
    onSyncKeyChanged: if (!field.activeFocus) field.text = value
    onForceSyncKeyChanged: field.text = value

    function browse() {
        const now = optionsNow ? optionsNow() : { options: root.options, labels: root.labels }
        var values = now.options ?? []
        var shown = (now.labels ?? []).length === values.length ? now.labels : values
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
        // What it means to leave it empty, when the choices say.
        placeholderText: {
            const empty = (root.options ?? []).indexOf("")
            return empty >= 0 ? (root.labels?.[empty] ?? "") : ""
        }
        Component.onCompleted: text = root.value
        onEditingFinished: if (text !== root.value) root.commit(text)

        Rectangle {
            anchors { right: parent.right; top: parent.top; bottom: parent.bottom; margins: 1 }
            width: 22; radius: 2
            color: browseArea.containsMouse ? theme.color.control.hover : "transparent"
            PhIcon {
                anchors.centerIn: parent
                name: "chevron-down"
                color: theme.color.textMuted
                size: 10
            }
            MouseArea {
                id: browseArea
                anchors.fill: parent; hoverEnabled: true
                onClicked: root.browse()
            }
        }
    }
}
