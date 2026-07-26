import QtQuick
import QtQuick.Controls
import "../controls"
import QtQuick.Layouts

// Single text-field form. Context props: `label`, `initialText`.
Item {
    id: form
    implicitWidth: 340
    implicitHeight: col.implicitHeight + 24

    property var result: ({ name: field.text.trim() })

    ColumnLayout {
        id: col
        anchors { left: parent.left; right: parent.right; top: parent.top; margins: 12 }
        spacing: 8

        PhLabel { text: label }
        PhTextField {
            id: field
            Layout.fillWidth: true
            text: initialText
            onAccepted: dialog.accept()
            Component.onCompleted: { selectAll(); forceActiveFocus() }
        }
    }
}
