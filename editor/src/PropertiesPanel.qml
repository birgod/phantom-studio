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

        // Rotation
        RowLayout { visible: propertyModel.hasNode; Layout.fillWidth: true; spacing: 2
            Text { text: "Rot"; color: "#aaaaaa"; font.pixelSize: 11; Layout.preferredWidth: 32 }
            Rectangle { width: 3; height: 16; color: "#f44747"; radius: 1 }
            TextField { Layout.preferredWidth: 50; text: propertyModel.rotX.toFixed(2)
                font.pixelSize: 10; color: "#cccccc"; leftPadding: 3; implicitHeight: 20
                background: Rectangle { color: "#3c3c3c"; radius: 2 }
                onEditingFinished: propertyModel.rotX = parseFloat(text) }
            Rectangle { width: 3; height: 16; color: "#6a9955"; radius: 1 }
            TextField { Layout.preferredWidth: 50; text: propertyModel.rotY.toFixed(2)
                font.pixelSize: 10; color: "#cccccc"; leftPadding: 3; implicitHeight: 20
                background: Rectangle { color: "#3c3c3c"; radius: 2 }
                onEditingFinished: propertyModel.rotY = parseFloat(text) }
            Rectangle { width: 3; height: 16; color: "#569cd6"; radius: 1 }
            TextField { Layout.preferredWidth: 50; text: propertyModel.rotZ.toFixed(2)
                font.pixelSize: 10; color: "#cccccc"; leftPadding: 3; implicitHeight: 20
                background: Rectangle { color: "#3c3c3c"; radius: 2 }
                onEditingFinished: propertyModel.rotZ = parseFloat(text) }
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
                    // Camera properties
                    RowLayout { visible: modelData.type === "PhCamera3d"; spacing: 4; Layout.fillWidth: true
                        Text { text: "FOV"; color: "#777777"; font.pixelSize: 10; Layout.preferredWidth: 48 }
                        TextField { Layout.fillWidth: true; text: (modelData.fov ?? 60).toFixed(1)
                            font.pixelSize: 10; color: "#cccccc"; leftPadding: 3; implicitHeight: 20
                            background: Rectangle { color: "#3c3c3c"; radius: 2 }
                            onEditingFinished: propertyModel.setCameraFov(modelData.index, parseFloat(text)) } }
                    RowLayout { visible: modelData.type === "PhCamera3d"; spacing: 4; Layout.fillWidth: true
                        Text { text: "Near"; color: "#777777"; font.pixelSize: 10; Layout.preferredWidth: 48 }
                        TextField { Layout.fillWidth: true; text: (modelData.near_plane ?? 0.1).toFixed(3)
                            font.pixelSize: 10; color: "#cccccc"; leftPadding: 3; implicitHeight: 20
                            background: Rectangle { color: "#3c3c3c"; radius: 2 }
                            onEditingFinished: propertyModel.setCameraNearPlane(modelData.index, parseFloat(text)) } }
                    RowLayout { visible: modelData.type === "PhCamera3d"; spacing: 4; Layout.fillWidth: true
                        Text { text: "Far"; color: "#777777"; font.pixelSize: 10; Layout.preferredWidth: 48 }
                        TextField { Layout.fillWidth: true; text: (modelData.far_plane ?? 1000).toFixed(1)
                            font.pixelSize: 10; color: "#cccccc"; leftPadding: 3; implicitHeight: 20
                            background: Rectangle { color: "#3c3c3c"; radius: 2 }
                            onEditingFinished: propertyModel.setCameraFarPlane(modelData.index, parseFloat(text)) } }
                    // Light properties
                    RowLayout { visible: modelData.type === "PhLight3d"; spacing: 4; Layout.fillWidth: true
                        Text { text: "Type"; color: "#777777"; font.pixelSize: 10; Layout.preferredWidth: 48 }
                        ComboBox { model: ["Directional","Point","Spot"]
                            currentIndex: ["Directional","Point","Spot"].indexOf(modelData.light_type ?? "Directional")
                            font.pixelSize: 10; implicitHeight: 22; Layout.fillWidth: true
                            onActivated: propertyModel.setLightType(modelData.index, currentText) } }
                    RowLayout { visible: modelData.type === "PhLight3d"; spacing: 4; Layout.fillWidth: true
                        Text { text: "Intensity"; color: "#777777"; font.pixelSize: 10; Layout.preferredWidth: 48 }
                        TextField { Layout.fillWidth: true; text: (modelData.intensity ?? 1).toFixed(3)
                            font.pixelSize: 10; color: "#cccccc"; leftPadding: 3; implicitHeight: 20
                            background: Rectangle { color: "#3c3c3c"; radius: 2 }
                            onEditingFinished: propertyModel.setLightIntensity(modelData.index, parseFloat(text)) } }
                    RowLayout { visible: modelData.type === "PhLight3d"; spacing: 4; Layout.fillWidth: true
                        Text { text: "Color"; color: "#777777"; font.pixelSize: 10; Layout.preferredWidth: 48 }
                        TextField { Layout.preferredWidth: 40; text: (modelData.color_r ?? 1).toFixed(2)
                            font.pixelSize: 10; color: "#f44747"; leftPadding: 3; implicitHeight: 20
                            background: Rectangle { color: "#3c3c3c"; radius: 2 }
                            onEditingFinished: propertyModel.setLightColor(modelData.index, parseFloat(text), modelData.color_g ?? 1, modelData.color_b ?? 1) }
                        TextField { Layout.preferredWidth: 40; text: (modelData.color_g ?? 1).toFixed(2)
                            font.pixelSize: 10; color: "#6a9955"; leftPadding: 3; implicitHeight: 20
                            background: Rectangle { color: "#3c3c3c"; radius: 2 }
                            onEditingFinished: propertyModel.setLightColor(modelData.index, modelData.color_r ?? 1, parseFloat(text), modelData.color_b ?? 1) }
                        TextField { Layout.preferredWidth: 40; text: (modelData.color_b ?? 1).toFixed(2)
                            font.pixelSize: 10; color: "#569cd6"; leftPadding: 3; implicitHeight: 20
                            background: Rectangle { color: "#3c3c3c"; radius: 2 }
                            onEditingFinished: propertyModel.setLightColor(modelData.index, modelData.color_r ?? 1, modelData.color_g ?? 1, parseFloat(text)) } }
                    // MeshRenderer properties
                    RowLayout { visible: modelData.type === "PhMeshRenderer3d"; spacing: 4; Layout.fillWidth: true
                        Text { text: "Model"; color: "#777777"; font.pixelSize: 10; Layout.preferredWidth: 48 }
                        TextField { Layout.fillWidth: true; text: modelData.model_uuid ?? ""
                            font.pixelSize: 10; color: "#cccccc"; leftPadding: 3; implicitHeight: 20
                            background: Rectangle { color: "#3c3c3c"; radius: 2 }
                            onEditingFinished: propertyModel.setModelPath(modelData.index, text) } }
                    RowLayout { visible: modelData.type === "PhMeshRenderer3d"; spacing: 4; Layout.fillWidth: true
                        Text { text: "Shadows"; color: "#777777"; font.pixelSize: 10; Layout.preferredWidth: 48 }
                        CheckBox { checked: modelData.cast_shadows ?? true; implicitHeight: 20
                            onToggled: propertyModel.setMeshCastShadows(modelData.index, checked) } }
                }
            }
        }

        // Component add buttons
        RowLayout { visible: propertyModel.hasNode; Layout.fillWidth: true; spacing: 4
            Button { text: "Camera"; font.pixelSize: 10; implicitHeight: 22; onClicked: propertyModel.addCameraComponent() }
            Button { text: "Light";  font.pixelSize: 10; implicitHeight: 22; onClicked: propertyModel.addLightComponent() }
            Button { text: "Mesh";   font.pixelSize: 10; implicitHeight: 22; onClicked: propertyModel.addMeshRendererComponent() }
        }

        // ── Asset info ─────────────────────────────────────────────────────────

        Rectangle { visible: assetPropertyModel.hasAsset; Layout.fillWidth: true; implicitHeight: 20; color: "#2d2d2d"
            Text { anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter
                   leftPadding: 8; text: "Asset"; color: "#ce9178"; font.pixelSize: 11; font.bold: true } }

        RowLayout { visible: assetPropertyModel.hasAsset; Layout.fillWidth: true; spacing: 4
            Text { text: "Name"; color: "#aaaaaa"; font.pixelSize: 11; Layout.preferredWidth: 64 }
            Text { text: assetPropertyModel.assetName; color: "#cccccc"; font.pixelSize: 11 }
        }
        RowLayout { visible: assetPropertyModel.hasAsset; Layout.fillWidth: true; spacing: 4
            Text { text: "Type"; color: "#aaaaaa"; font.pixelSize: 11; Layout.preferredWidth: 64 }
            Text { text: assetPropertyModel.assetType; color: "#4ec9b0"; font.pixelSize: 11 }
        }
        RowLayout { visible: assetPropertyModel.hasAsset; Layout.fillWidth: true; spacing: 4
            Text { text: "Mode"; color: "#aaaaaa"; font.pixelSize: 11; Layout.preferredWidth: 64 }
            Text { text: assetPropertyModel.assetMode; color: "#cccccc"; font.pixelSize: 11 }
        }
        RowLayout { visible: assetPropertyModel.hasAsset; Layout.fillWidth: true; spacing: 4
            Text { text: "UUID"; color: "#aaaaaa"; font.pixelSize: 11; Layout.preferredWidth: 64 }
            Text { text: assetPropertyModel.assetUuid; color: "#666666"; font.pixelSize: 9
                   elide: Text.ElideMiddle; Layout.fillWidth: true }
        }
        RowLayout { visible: assetPropertyModel.hasAsset; Layout.fillWidth: true; spacing: 4
            Text { text: "Source"; color: "#aaaaaa"; font.pixelSize: 11; Layout.preferredWidth: 64 }
            TextField {
                Layout.fillWidth: true; text: assetPropertyModel.assetSource
                font.pixelSize: 10; color: "#cccccc"; leftPadding: 3; implicitHeight: 20
                background: Rectangle { color: "#3c3c3c"; radius: 2 }
                onEditingFinished: assetPropertyModel.assetSource = text
            }
        }

        // ── Resource properties (reflection) ───────────────────────────────────

        Rectangle {
            visible: assetPropertyModel.hasAsset && assetPropertyModel.resourceProperties.length > 0
            Layout.fillWidth: true; implicitHeight: 20; color: "#2d2d2d"
            Text { anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter
                   leftPadding: 8; text: "Resource"; color: "#569cd6"; font.pixelSize: 11; font.bold: true }
        }

        Repeater {
            model: assetPropertyModel.hasAsset ? assetPropertyModel.resourceProperties : []
            delegate: RowLayout {
                Layout.fillWidth: true; spacing: 4

                // Capture immutable per-delegate data to avoid use-after-free
                // when assetChanged() rebuilds the Repeater mid-callback.
                readonly property string propName:     modelData.name
                readonly property string propTypeName: modelData.typeName
                readonly property bool   propReadonly: modelData.readonly

                Text {
                    text: propName; color: "#aaaaaa"; font.pixelSize: 11
                    Layout.preferredWidth: 64
                }
                // bool
                CheckBox {
                    visible: propTypeName === "bool" && !propReadonly
                    checked: modelData.value === true
                    implicitHeight: 20
                    onToggled: {
                        var n = propName; var v = checked
                        Qt.callLater(function() {
                            assetPropertyModel.setResourceProperty(n, v)
                        })
                    }
                }
                Text {
                    visible: propTypeName === "bool" && propReadonly
                    text: modelData.value ? "true" : "false"
                    color: "#cccccc"; font.pixelSize: 11
                }
                // numeric (float, double, int)
                TextField {
                    visible: (propTypeName === "float" || propTypeName === "double" ||
                              propTypeName === "int") && !propReadonly
                    Layout.fillWidth: true
                    text: propTypeName === "int"
                          ? modelData.value.toString()
                          : Number(modelData.value).toFixed(4)
                    font.pixelSize: 10; color: "#cccccc"; leftPadding: 3; implicitHeight: 20
                    background: Rectangle { color: "#3c3c3c"; radius: 2 }
                    onEditingFinished: {
                        var n = propName; var t = propTypeName; var s = text
                        Qt.callLater(function() {
                            assetPropertyModel.setResourceProperty(
                                n, t === "int" ? parseInt(s) : parseFloat(s))
                        })
                    }
                }
                Text {
                    visible: (propTypeName === "float" || propTypeName === "double" ||
                              propTypeName === "int") && propReadonly
                    text: propTypeName === "int"
                          ? modelData.value.toString()
                          : Number(modelData.value).toFixed(4)
                    color: "#888888"; font.pixelSize: 11
                }
                // string
                TextField {
                    visible: propTypeName === "string" && !propReadonly
                    Layout.fillWidth: true
                    text: modelData.value
                    font.pixelSize: 10; color: "#cccccc"; leftPadding: 3; implicitHeight: 20
                    background: Rectangle { color: "#3c3c3c"; radius: 2 }
                    onEditingFinished: {
                        var n = propName; var s = text
                        Qt.callLater(function() {
                            assetPropertyModel.setResourceProperty(n, s)
                        })
                    }
                }
                Text {
                    visible: propTypeName === "string" && propReadonly
                    text: modelData.value; color: "#888888"; font.pixelSize: 10
                    elide: Text.ElideMiddle; Layout.fillWidth: true
                }
            }
        }

        Item { Layout.fillHeight: true }
    }
}
