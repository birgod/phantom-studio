import QtQuick
import QtQuick.Controls
import PhantomEditor
import QtQuick.Layouts

// Object search form (see PhObjectField). Context props: `candidates`
// ([{id, name}]), `currentId`, `offersNone`. Result: { id } of the chosen entry
// ("" = None).
Item {
    id: form
    implicitWidth: 380
    implicitHeight: 420

    readonly property var entries: {
        var list = offersNone ? [{ id: "", name: "None" }] : []
        var f = searchField.text.toLowerCase()
        for (var i = 0; i < candidates.length; ++i)
            if (f.length === 0 || candidates[i].name.toLowerCase().includes(f))
                list.push(candidates[i])
        return list
    }
    property var result: list.currentIndex >= 0 && list.currentIndex < entries.length
                         ? ({ id: entries[list.currentIndex].id }) : ({})

    ColumnLayout {
        anchors.fill: parent; anchors.margins: 12
        spacing: 8

        PhTextField {
            id: searchField
            Layout.fillWidth: true
            placeholderText: "Search..."
            onAccepted: dialog.accept()
            Component.onCompleted: forceActiveFocus()
            Keys.onDownPressed: list.incrementCurrentIndex()
            Keys.onUpPressed: list.decrementCurrentIndex()
        }
        ListView {
            id: list
            Layout.fillWidth: true; Layout.fillHeight: true
            clip: true; model: form.entries
            onModelChanged: {
                // What is searched for is something, and not None.
                var idx = offersNone && searchField.text.length > 0 && form.entries.length > 1 ? 1 : 0
                for (var i = 0; i < form.entries.length; ++i)
                    if (form.entries[i].id === currentId && currentId.length > 0) { idx = i; break }
                currentIndex = idx
            }
            delegate: Rectangle {
                required property var modelData
                required property int index
                width: list.width; height: 22; radius: 2
                color: list.currentIndex === index ? theme.color.selectionSoft
                     : rowArea.containsMouse ? theme.color.rowHover : "transparent"
                Text {
                    anchors { left: parent.left; right: parent.right
                              verticalCenter: parent.verticalCenter; leftMargin: 6 }
                    text: modelData.name
                    color: modelData.id === "" ? theme.color.textSubtle : theme.color.text
                    font.pixelSize: theme.font.size.normal; elide: Text.ElideRight
                }
                MouseArea {
                    id: rowArea
                    anchors.fill: parent; hoverEnabled: true
                    onClicked: list.currentIndex = index
                    onDoubleClicked: { list.currentIndex = index; dialog.accept() }
                }
            }
        }
    }
}
