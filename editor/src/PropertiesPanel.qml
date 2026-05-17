import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Rectangle {
    color: "#252526"; clip: true

    ColumnLayout {
        anchors { left: parent.left; right: parent.right; top: parent.top }
        anchors.margins: 8
        spacing: 4

        Text { text: propertyModel.hasNode ? propertyModel.name : "Properties"
               color: "#cccccc"; font.pixelSize: 12; font.bold: true }

        Text { visible: !propertyModel.hasNode
               text: "No node selected"; color: "#555555"; font.pixelSize: 11 }

        // Active
        RowLayout { visible: propertyModel.hasNode; Layout.fillWidth: true
            Text { text: "Active"; color: "#aaaaaa"; font.pixelSize: 11; Layout.preferredWidth: 64 }
            CheckBox { checked: propertyModel.active; onToggled: propertyModel.active = checked; implicitHeight: 20 }
        }

        // Tag
        RowLayout { visible: propertyModel.hasNode; Layout.fillWidth: true; spacing: 4
            Text { text: "Tag"; color: "#aaaaaa"; font.pixelSize: 11; Layout.preferredWidth: 64 }
            TextField { Layout.fillWidth: true; text: propertyModel.tag
                font.pixelSize: 11; color: "#cccccc"; leftPadding: 4; implicitHeight: 22
                background: Rectangle { color: "#3c3c3c"; radius: 2 }
                onEditingFinished: propertyModel.tag = text }
        }

        // Transform header
        Rectangle { visible: propertyModel.hasNode; Layout.fillWidth: true; implicitHeight: 20; color: "#2d2d2d"
            Text { anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter
                   leftPadding: 8; text: "Transform"; color: "#569cd6"; font.pixelSize: 11; font.bold: true } }

        // Position
        RowLayout { visible: propertyModel.hasNode; Layout.fillWidth: true; spacing: 2
            Text { text: "Pos"; color: "#aaaaaa"; font.pixelSize: 11; Layout.preferredWidth: 32 }
            Rectangle { width: 3; height: 16; color: "#f44747"; radius: 1 }
            TextField { Layout.preferredWidth: 50; text: propertyModel.posX.toFixed(3)
                font.pixelSize: 10; color: "#cccccc"; leftPadding: 3; implicitHeight: 20
                background: Rectangle { color: "#3c3c3c"; radius: 2 }
                onEditingFinished: propertyModel.posX = parseFloat(text) }
            Rectangle { width: 3; height: 16; color: "#6a9955"; radius: 1 }
            TextField { Layout.preferredWidth: 50; text: propertyModel.posY.toFixed(3)
                font.pixelSize: 10; color: "#cccccc"; leftPadding: 3; implicitHeight: 20
                background: Rectangle { color: "#3c3c3c"; radius: 2 }
                onEditingFinished: propertyModel.posY = parseFloat(text) }
            Rectangle { width: 3; height: 16; color: "#569cd6"; radius: 1 }
            TextField { Layout.preferredWidth: 50; text: propertyModel.posZ.toFixed(3)
                font.pixelSize: 10; color: "#cccccc"; leftPadding: 3; implicitHeight: 20
                background: Rectangle { color: "#3c3c3c"; radius: 2 }
                onEditingFinished: propertyModel.posZ = parseFloat(text) }
        }

        // Scale
        RowLayout { visible: propertyModel.hasNode; Layout.fillWidth: true; spacing: 2
            Text { text: "Scl"; color: "#aaaaaa"; font.pixelSize: 11; Layout.preferredWidth: 32 }
            Rectangle { width: 3; height: 16; color: "#f44747"; radius: 1 }
            TextField { Layout.preferredWidth: 50; text: propertyModel.scaleX.toFixed(3)
                font.pixelSize: 10; color: "#cccccc"; leftPadding: 3; implicitHeight: 20
                background: Rectangle { color: "#3c3c3c"; radius: 2 }
                onEditingFinished: propertyModel.scaleX = parseFloat(text) }
            Rectangle { width: 3; height: 16; color: "#6a9955"; radius: 1 }
            TextField { Layout.preferredWidth: 50; text: propertyModel.scaleY.toFixed(3)
                font.pixelSize: 10; color: "#cccccc"; leftPadding: 3; implicitHeight: 20
                background: Rectangle { color: "#3c3c3c"; radius: 2 }
                onEditingFinished: propertyModel.scaleY = parseFloat(text) }
            Rectangle { width: 3; height: 16; color: "#569cd6"; radius: 1 }
            TextField { Layout.preferredWidth: 50; text: propertyModel.scaleZ.toFixed(3)
                font.pixelSize: 10; color: "#cccccc"; leftPadding: 3; implicitHeight: 20
                background: Rectangle { color: "#3c3c3c"; radius: 2 }
                onEditingFinished: propertyModel.scaleZ = parseFloat(text) }
        }

        // Components header
        Rectangle { visible: propertyModel.hasNode; Layout.fillWidth: true; implicitHeight: 20; color: "#2d2d2d"
            Text { anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter
                   leftPadding: 8; text: "Components"; color: "#569cd6"; font.pixelSize: 11; font.bold: true } }

        // Component list
        Repeater {
            model: propertyModel.hasNode ? propertyModel.components : []
            delegate: Rectangle {
                Layout.fillWidth: true; Layout.bottomMargin: 2
                color: "#2d2d2d"; radius: 4
                implicitHeight: cBody.implicitHeight + 16
                ColumnLayout {
                    id: cBody
                    anchors { left: parent.left; right: parent.right; top: parent.top; margins: 8 }
                    spacing: 4
                    RowLayout {
                        Layout.fillWidth: true
                        Text { text: modelData.type ?? ""; color: "#dcdcaa"; font.pixelSize: 11; font.bold: true }
                        Item { Layout.fillWidth: true }
                        ToolButton { text: "x"; implicitWidth: 18; implicitHeight: 18; font.pixelSize: 9
                            onClicked: propertyModel.removeComponentAt(modelData.index) }
                    }
                    RowLayout { visible: modelData.type === "PhCamera3d"; spacing: 4
                        Text { text: "FOV"; color: "#777777"; font.pixelSize: 10; Layout.preferredWidth: 48 }
                        Text { text: (modelData.fov ?? 60).toFixed(1); color: "#cccccc"; font.pixelSize: 10 } }
                    RowLayout { visible: modelData.type === "PhLight3d"; spacing: 4
                        Text { text: "Intensity"; color: "#777777"; font.pixelSize: 10; Layout.preferredWidth: 48 }
                        Text { text: (modelData.intensity ?? 1).toFixed(2); color: "#cccccc"; font.pixelSize: 10 } }
                    RowLayout { visible: modelData.type === "PhMeshRenderer3d"; spacing: 4
                        Text { text: "Model"; color: "#777777"; font.pixelSize: 10; Layout.preferredWidth: 48 }
                        TextField { Layout.fillWidth: true; text: modelData.model_path ?? ""
                            font.pixelSize: 10; color: "#cccccc"; leftPadding: 3; implicitHeight: 20
                            background: Rectangle { color: "#3c3c3c"; radius: 2 }
                            onEditingFinished: propertyModel.setModelPath(modelData.index, text) } }
                }
            }
        }

        // Component add buttons
        RowLayout { visible: propertyModel.hasNode; Layout.fillWidth: true; spacing: 4
            Button { text: "Camera"; font.pixelSize: 10; implicitHeight: 22; onClicked: propertyModel.addCameraComponent() }
            Button { text: "Light";  font.pixelSize: 10; implicitHeight: 22; onClicked: propertyModel.addLightComponent() }
            Button { text: "Mesh";   font.pixelSize: 10; implicitHeight: 22; onClicked: propertyModel.addMeshRendererComponent() }
        }

        Item { Layout.fillHeight: true }
    }
}
