import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Phantom 1.0

Rectangle {
    id: root
    color: "#1e1e1e"

    ColumnLayout {
        anchors.fill: parent
        spacing: 1

        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 1

            // Hierarchy
            Rectangle {
                Layout.preferredWidth: 220; Layout.fillHeight: true
                color: "#252526"
                ColumnLayout {
                    anchors.fill: parent; anchors.margins: 4; spacing: 4
                    RowLayout {
                        Layout.fillWidth: true
                        Text { text: "Hierarchy"; color: "#cccccc"; font.pixelSize: 12; font.bold: true }
                        Item { Layout.fillWidth: true }
                        ToolButton { text: "+"; implicitWidth: 22; implicitHeight: 22
                            onClicked: {
                                var idx = hierarchyList.currentIndex >= 0
                                    ? hierarchyModel.index(hierarchyList.currentIndex, 0)
                                    : hierarchyModel.index(-1, -1)
                                hierarchyModel.addNode(idx, "Node")
                                hierarchyModel.refresh()
                            }
                        }
                        ToolButton { text: "-"; implicitWidth: 22; implicitHeight: 22
                            onClicked: {
                                if (hierarchyList.currentIndex >= 0) {
                                    hierarchyModel.removeNode(hierarchyModel.index(hierarchyList.currentIndex, 0))
                                    hierarchyList.currentIndex = -1
                                    propertyModel.setNodePointer(null)
                                }
                            }
                        }
                    }
                    ListView {
                        id: hierarchyList
                        Layout.fillWidth: true; Layout.fillHeight: true
                        model: hierarchyModel; clip: true; currentIndex: -1
                        delegate: Rectangle {
                            width: hierarchyList.width; height: 22
                            color: hierarchyList.currentIndex === index ? "#094771"
                                 : maH.containsMouse ? "#2a2d2e" : "transparent"
                            Text { anchors.verticalCenter: parent.verticalCenter; leftPadding: 8
                                   text: model.nodeName ?? model.display ?? ""
                                   color: model.active ? "#cccccc" : "#777777"; font.pixelSize: 12 }
                            MouseArea { id: maH; anchors.fill: parent; hoverEnabled: true
                                onClicked: {
                                    hierarchyList.currentIndex = index
                                    propertyModel.setNodePointer(
                                        hierarchyModel.nodePointer(hierarchyModel.index(index, 0)))
                                }
                            }
                        }
                    }
                }
            }

            // Viewport
            Rectangle {
                Layout.fillWidth: true; Layout.fillHeight: true; color: "#1a1a2e"
                PhScene3dView { id: scene3dView; anchors.fill: parent }
                Text { anchors.top: parent.top; anchors.left: parent.left; anchors.margins: 6
                       text: "3D Viewport"; color: "#444444"; font.pixelSize: 11 }
            }

            // Properties — clip + ColumnLayout, NO Flickable/ScrollView
            Rectangle {
                Layout.preferredWidth: 250; Layout.fillHeight: true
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
                                RowLayout { visible: modelData.type === "PhCameraComponent3d"; spacing: 4
                                    Text { text: "FOV"; color: "#777777"; font.pixelSize: 10; Layout.preferredWidth: 48 }
                                    Text { text: (modelData.fov ?? 60).toFixed(1); color: "#cccccc"; font.pixelSize: 10 } }
                                RowLayout { visible: modelData.type === "PhLightComponent3d"; spacing: 4
                                    Text { text: "Intensity"; color: "#777777"; font.pixelSize: 10; Layout.preferredWidth: 48 }
                                    Text { text: (modelData.intensity ?? 1).toFixed(2); color: "#cccccc"; font.pixelSize: 10 } }
                                RowLayout { visible: modelData.type === "PhMeshRendererComponent3d"; spacing: 4
                                    Text { text: "Scene3D"; color: "#777777"; font.pixelSize: 10; Layout.preferredWidth: 48 }
                                    TextField { Layout.fillWidth: true; text: modelData.scene_container_id ?? ""
                                        font.pixelSize: 10; color: "#cccccc"; leftPadding: 3; implicitHeight: 20
                                        background: Rectangle { color: "#3c3c3c"; radius: 2 }
                                        onEditingFinished: propertyModel.setSceneContainerPath(modelData.index, text) } }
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
        }

        // Asset browser
        Rectangle {
            Layout.fillWidth: true; Layout.preferredHeight: 160; color: "#1e1e1e"
            ColumnLayout {
                anchors.fill: parent; anchors.margins: 4; spacing: 4
                RowLayout {
                    Layout.fillWidth: true
                    Text { text: "Assets"; color: "#cccccc"; font.pixelSize: 12; font.bold: true }
                    Text { text: assetModel.currentPath; color: "#555555"; font.pixelSize: 10
                           elide: Text.ElideLeft; Layout.fillWidth: true }
                    ToolButton { text: "^"; implicitWidth: 22; implicitHeight: 22; onClicked: assetModel.navigateUp() }
                    ToolButton { text: "R"; implicitWidth: 22; implicitHeight: 22; onClicked: assetModel.refresh() }
                }
                GridView {
                    Layout.fillWidth: true; Layout.fillHeight: true
                    model: assetModel; cellWidth: 80; cellHeight: 68; clip: true
                    delegate: Rectangle {
                        width: 76; height: 64; color: rma.containsMouse ? "#2a2d2e" : "transparent"; radius: 3
                        Column {
                            anchors.centerIn: parent; spacing: 3
                            Rectangle {
                                anchors.horizontalCenter: parent.horizontalCenter
                                width: 30; height: 20; radius: 3
                                color: model.isDirectory               ? "#569cd6"
                                     : model.assetType === "scene3d"     ? "#4ec9b0"
                                     : model.assetType === "mesh3d"    ? "#7aa2f7"
                                     : model.assetType === "texture"   ? "#ce9178"
                                     : model.assetType === "scene"     ? "#dcdcaa"
                                     : model.assetType === "material"  ? "#f0a070"
                                     : model.assetType === "shader"    ? "#c586c0" : "#666666"
                                Text { anchors.centerIn: parent
                                       text: model.isDirectory              ? "DIR"
                                           : model.assetType === "scene3d"    ? "3D"
                                           : model.assetType === "mesh3d"   ? "MSH"
                                           : model.assetType === "texture"  ? "TEX"
                                           : model.assetType === "scene"    ? "SCN"
                                           : model.assetType === "material" ? "MAT"
                                           : model.assetType === "shader"   ? "SHD" : "FILE"
                                       color: "#1e1e1e"; font.pixelSize: 8; font.bold: true }
                            }
                            Text { anchors.horizontalCenter: parent.horizontalCenter
                                   width: 68; text: model.fileName
                                   color: model.isLoaded ? "#4ec9b0" : "#999999"
                                   font.pixelSize: 10; elide: Text.ElideMiddle
                                   horizontalAlignment: Text.AlignHCenter }
                        }
                        MouseArea { id: rma; anchors.fill: parent; hoverEnabled: true
                            onDoubleClicked: { if (model.isDirectory) assetModel.navigateInto(index) } }
                    }
                }
            }
        }
    }
}
