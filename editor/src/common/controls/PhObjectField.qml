import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Reusable object-reference row: shows the referenced object's name, accepts
// asset drops, and opens an object search dialog from the right-edge icon.
// Candidates come from `candidatesProvider` (already filtered to subclasses of
// the reference type by the host model).
RowLayout {
    id: root
    property string label: ""
    property string valueName: "None"
    property string currentId: ""
    property string refTypeName: ""
    // function() -> [{id, name}]; the search button shows only when provided.
    property var candidatesProvider: null
    property bool acceptDrops: true
    property var dropKeys: ["application/x-phantom-asset-path"]
    signal commitId(string id)
    signal commitAsset(string path)

    readonly property bool hasValue: valueName.length > 0 && valueName !== "None"

    function openSearch() {
        var r = editor.openDialog("qrc:/src/common/dialogs/ObjectSearchForm.qml",
                                  refTypeName.length > 0 ? "Select " + refTypeName : "Select Object",
                                  { candidates: candidatesProvider(), currentId: currentId })
        if (r.id !== undefined) root.commitId(r.id)
    }

    Layout.fillWidth: true; spacing: 2
    Text { visible: label.length > 0; text: label; color: "#aaaaaa"; font.pixelSize: 11; Layout.preferredWidth: 60 }
    Rectangle {
        id: fieldRect
        Layout.fillWidth: true; implicitHeight: 24; radius: 2
        color: drop.containsDrag ? "#1a3a4a" : "#3c3c3c"
        border.color: (drop.containsDrag || activeFocus) ? "#4ec9b0" : "transparent"
        border.width: 1
        activeFocusOnTab: true

        // Click the field body to focus it (highlight); the search icon opens
        // the picker.
        MouseArea {
            anchors.fill: parent
            onClicked: fieldRect.forceActiveFocus()
        }

        Text {
            anchors { left: parent.left; right: searchButton.visible ? searchButton.left : parent.right
                      verticalCenter: parent.verticalCenter; leftMargin: 4; rightMargin: 2 }
            text: root.valueName
            color: root.hasValue ? "#cccccc" : "#666666"
            font.pixelSize: 10; elide: Text.ElideMiddle
        }
        DropArea {
            id: drop
            anchors.fill: parent
            enabled: root.acceptDrops
            keys: root.dropKeys
            onDropped: event => {
                for (var i = 0; i < root.dropKeys.length; ++i) {
                    var path = event.getDataAsString(root.dropKeys[i])
                    if (path) { root.commitAsset(path); return }
                }
            }
        }
        Rectangle {
            id: searchButton
            visible: root.candidatesProvider !== null
            anchors { right: parent.right; top: parent.top; bottom: parent.bottom; margins: 1 }
            width: 22; radius: 2
            color: searchArea.containsMouse ? "#4a4a4a" : "transparent"
            Image {
                anchors.centerIn: parent
                source: "image://phicon/search?color=%23999999"
                sourceSize: Qt.size(12, 12)
            }
            MouseArea {
                id: searchArea
                anchors.fill: parent; hoverEnabled: true
                onClicked: root.openSearch()
            }
        }
    }
}
