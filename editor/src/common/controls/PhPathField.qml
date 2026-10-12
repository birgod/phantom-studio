import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Reusable file/directory path row: editable text plus a right-edge browse
// button opening the native picker (`mode` is "open" | "save" | "directory").
// Accepts OS file drops. Same imperative sync model as the other fields.
RowLayout {
    id: root
    property string label: ""
    // The panel's label column, when the panel has one: its width, and an
    // edge to drag it by.
    property PhLabelColumn labelColumn: null
    property real labelWidth: labelColumn ? labelColumn.width : 60
    property string value: ""
    property string mode: "open"
    property string filter: ""
    property string title: ""
    property var syncKey: null
    property var forceSyncKey: null
    signal commit(string path)

    onValueChanged: if (!field.activeFocus) field.text = value
    onSyncKeyChanged: if (!field.activeFocus) field.text = value
    onForceSyncKeyChanged: field.text = value

    function browse() {
        var p = editor.pickPath(mode, title.length > 0 ? title
                                : mode === "directory" ? "Select Directory"
                                : mode === "save" ? "Save File" : "Select File",
                                filter, field.text)
        if (p.length > 0) { field.text = p; root.commit(p) }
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
        background: Rectangle {
            color: drop.containsDrag ? theme.color.selectionSoft
                                     : theme.color.control.background
            border.color: drop.containsDrag ? theme.color.focusRing : "transparent"
            radius: 2
        }
        Component.onCompleted: text = root.value
        onEditingFinished: if (text !== root.value) root.commit(text)

        DropArea {
            id: drop
            anchors.fill: parent
            onDropped: event => {
                if (!event.hasUrls || event.urls.length === 0)
                    return
                var p = decodeURIComponent(String(event.urls[0]).replace(/^file:\/\//, ""))
                field.text = p; root.commit(p)
            }
        }
        Rectangle {
            anchors { right: parent.right; top: parent.top; bottom: parent.bottom; margins: 1 }
            width: 22; radius: 2
            color: browseArea.containsMouse ? theme.color.control.hover : "transparent"
            Image {
                anchors.centerIn: parent
                source: "image://phicon/folder?color=%23999999"
                sourceSize: Qt.size(12, 12)
            }
            MouseArea {
                id: browseArea
                anchors.fill: parent; hoverEnabled: true
                onClicked: root.browse()
            }
        }
    }
}
