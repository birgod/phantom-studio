import QtQuick
import QtQuick.Layouts

// Serial device path row: editable text (a device may be unplugged when set)
// plus a right-edge dropdown listing currently-available ports, chosen through
// the native choice menu (QML popups misposition inside QQuickWidget).
RowLayout {
    id: root
    property string label: ""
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
        })
    }

    Layout.fillWidth: true; spacing: 2
    Text { visible: label.length > 0; text: label; color: "#aaaaaa"; font.pixelSize: 11; Layout.preferredWidth: 60 }
    PhTextField {
        id: field
        Layout.fillWidth: true
        font.pixelSize: 10; color: "#cccccc"; leftPadding: 3; rightPadding: 26
        implicitHeight: 24
        background: Rectangle { color: "#3c3c3c"; radius: 2 }
        Component.onCompleted: text = root.value
        onEditingFinished: if (text !== root.value) root.commit(text)

        Rectangle {
            anchors { right: parent.right; top: parent.top; bottom: parent.bottom; margins: 1 }
            width: 22; radius: 2
            color: browseArea.containsMouse ? "#4a4a4a" : "transparent"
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
