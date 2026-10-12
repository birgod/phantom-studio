import QtQuick
import QtQuick.Layouts

// Serial device path row: editable text (a device may be unplugged when set)
// plus a right-edge dropdown listing currently-available ports, chosen through
// the native choice menu (QML popups misposition inside QQuickWidget).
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
    signal commit(string path)

    onValueChanged: if (!field.activeFocus) field.text = value
    onSyncKeyChanged: if (!field.activeFocus) field.text = value
    onForceSyncKeyChanged: field.text = value

    function browse() {
        var ports = editor.listSerialPorts()
        if (ports.length === 0)
            ports = [field.text.length > 0 ? field.text : "(no ports found)"]
        var current = ports.indexOf(field.text)
        editor.showChoiceMenu(ports, current, function(idx) {
            if (idx >= 0) { field.text = ports[idx]; root.commit(ports[idx]) }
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
