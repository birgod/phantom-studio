import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Rectangle {
    color: "#1e1e1e"

    // Error toast shown when importFailed signal fires
    Connections {
        target: resourceModel
        function onImportFailed(message) { errorToast.show(message) }
    }

    Rectangle {
        id: errorToast
        z: 100
        anchors { bottom: parent.bottom; horizontalCenter: parent.horizontalCenter; bottomMargin: 12 }
        width: Math.min(parent.width - 24, errorText.implicitWidth + 24)
        height: errorText.implicitHeight + 16; radius: 6
        color: "#c0392b"; opacity: 0; visible: opacity > 0

        function show(msg) {
            errorText.text = msg
            showAnim.restart()
        }

        SequentialAnimation { id: showAnim
            PropertyAnimation { target: errorToast; property: "opacity"; to: 1; duration: 150 }
            PauseAnimation    { duration: 3000 }
            PropertyAnimation { target: errorToast; property: "opacity"; to: 0; duration: 300 }
        }

        Text { id: errorText; anchors.centerIn: parent; color: "white"
               font.pixelSize: 11; wrapMode: Text.WordWrap
               width: parent.width - 20; horizontalAlignment: Text.AlignHCenter }
    }

    // Menu: choose resource type
    Menu {
        id: typePickerMenu
        property var types: []
        Instantiator {
            model: typePickerMenu.types
            delegate: MenuItem {
                text: modelData
                onTriggered: {
                    nameDialog.selectedType = modelData
                    nameDialog.nameField.text = modelData.toLowerCase() + ".asset"
                    nameDialog.open()
                }
            }
            onObjectAdded: (index, object) => typePickerMenu.insertItem(index, object)
            onObjectRemoved: (index, object) => typePickerMenu.removeItem(object)
        }
    }

    // Dialog: enter file name
    Dialog {
        id: nameDialog
        title: "Create Resource"
        modal: true; standardButtons: Dialog.Ok | Dialog.Cancel
        anchors.centerIn: parent
        width: 320

        property string selectedType: ""
        property alias nameField: nameInput

        onAccepted: {
            const fname = nameInput.text.trim()
            if (fname.length > 0)
                resourceModel.createResource(selectedType, fname)
        }

        ColumnLayout {
            width: parent.width; spacing: 8
            Text { text: "Type: " + nameDialog.selectedType; color: "#aaaaaa"; font.pixelSize: 11 }
            TextField {
                id: nameInput
                Layout.fillWidth: true
                placeholderText: "filename.asset"
                color: "#cccccc"
                background: Rectangle { color: "#3c3c3c"; radius: 3 }
            }
        }
    }

    ColumnLayout {
        anchors.fill: parent; anchors.margins: 4; spacing: 4

        RowLayout {
            Layout.fillWidth: true
            Text { text: "Resources"; color: "#cccccc"; font.pixelSize: 12; font.bold: true }
            Text { text: resourceModel.currentPath; color: "#555555"; font.pixelSize: 10
                   elide: Text.ElideLeft; Layout.fillWidth: true }
            ToolButton { text: "+"; implicitWidth: 22; implicitHeight: 22
                onClicked: {
                    typePickerMenu.types = resourceModel.availableResourceTypes()
                    typePickerMenu.popup()
                }
            }
            ToolButton { text: "^"; implicitWidth: 22; implicitHeight: 22; onClicked: resourceModel.navigateUp() }
            ToolButton { text: "R"; implicitWidth: 22; implicitHeight: 22; onClicked: resourceModel.refresh() }
        }

        // Grid + drop target
        Item {
            Layout.fillWidth: true; Layout.fillHeight: true

            GridView {
                anchors.fill: parent
                model: resourceModel; cellWidth: 80; cellHeight: 68; clip: true
                delegate: Rectangle {
                    width: 76; height: 64; color: rma.containsMouse ? "#2a2d2e" : "transparent"; radius: 3
                    Column {
                        anchors.centerIn: parent; spacing: 3
                        Rectangle {
                            anchors.horizontalCenter: parent.horizontalCenter
                            width: 30; height: 20; radius: 3
                            color: model.isDirectory            ? "#569cd6"
                                 : model.fileType === "model"   ? "#4ec9b0"
                                 : model.fileType === "texture" ? "#ce9178"
                                 : model.fileType === "scene"   ? "#dcdcaa"
                                 : model.fileType === "shader"  ? "#c586c0" : "#666666"
                            Text { anchors.centerIn: parent
                                   text: model.isDirectory          ? "DIR"
                                       : model.fileType === "model"   ? "MDL"
                                       : model.fileType === "texture" ? "TEX"
                                       : model.fileType === "scene"   ? "SCN"
                                       : model.fileType === "shader"  ? "SHD" : "FILE"
                                   color: "#1e1e1e"; font.pixelSize: 8; font.bold: true }
                        }
                        Text { anchors.horizontalCenter: parent.horizontalCenter
                               width: 68; text: model.fileName
                               color: model.isLoaded ? "#4ec9b0" : "#999999"
                               font.pixelSize: 10; elide: Text.ElideMiddle
                               horizontalAlignment: Text.AlignHCenter }
                    }
                    MouseArea { id: rma; anchors.fill: parent; hoverEnabled: true
                        onDoubleClicked: {
                            if (model.isDirectory) {
                                resourceModel.navigateInto(index)
                            } else if (model.fileType === "model") {
                                hierarchyModel.addNodeWithMesh(model.filePath)
                            }
                        }
                    }
                }
            }

            // Drop zone — accepts files dragged from the OS file manager
            DropArea {
                anchors.fill: parent
                keys: ["text/uri-list"]

                onDropped: (drop) => {
                    for (var i = 0; i < drop.urls.length; i++)
                        resourceModel.importFile(drop.urls[i].toString())
                }

                // Highlight while dragging over
                Rectangle {
                    anchors.fill: parent
                    visible: parent.containsDrag
                    color: "#4ec9b0"; opacity: 0.08; radius: 4
                    border.color: "#4ec9b0"; border.width: 2
                }
                Text {
                    anchors.centerIn: parent
                    visible: parent.containsDrag
                    text: "Drop to import"; color: "#4ec9b0"
                    font.pixelSize: 14; font.bold: true
                }
            }
        }
    }
}
