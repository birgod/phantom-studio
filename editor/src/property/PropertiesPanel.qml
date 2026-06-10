import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Rectangle {
    color: "#252526"; clip: true
    enabled: editorState.projectOpen

    // Opaque cover while no project is open.
    Rectangle {
        anchors.fill: parent
        z: 100
        visible: !editorState.projectOpen
        color: "#252526"
        Text { anchors.centerIn: parent; text: "No project open"
               color: "#555555"; font.pixelSize: 11 }
    }

    ColumnLayout {
        anchors { left: parent.left; right: parent.right; top: parent.top }
        anchors.margins: 8
        spacing: 4

        Text { text: propertyModel.hasNode2d ? propertyModel.name2d
                   : propertyModel.hasNode ? propertyModel.name
                   : propertyModel.hasResource ? propertyModel.resourceName
                   : propertyModel.hasScene ? propertyModel.sceneName : "Properties"
               color: "#cccccc"; font.pixelSize: 12; font.bold: true }

        Text { visible: !propertyModel.hasNode && !propertyModel.hasNode2d && !propertyModel.hasResource && !propertyModel.hasScene && !propertyModel.hasObject
               text: "No selection"; color: "#555555"; font.pixelSize: 11 }

        // ── Scene ─────────────────────────────────────────────────────────

        Rectangle { visible: propertyModel.hasScene; Layout.fillWidth: true; implicitHeight: 20; color: "#2d2d2d"
            Text { anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter
                   leftPadding: 8; text: "Scene"; color: "#4ec9b0"; font.pixelSize: 11; font.bold: true } }

        // Unified scene playback controls (Stopped / Running / Paused).
        RowLayout {
            id: sceneBar
            visible: propertyModel.hasScene
            Layout.fillWidth: true
            spacing: 6
            readonly property bool active: propertyModel.sceneRunning || propertyModel.scenePaused
            Button {
                // Play (stopped) / Pause (running) / Resume (paused).
                text: propertyModel.sceneRunning ? "⏸ Pause"
                    : propertyModel.scenePaused ? "▶ Resume" : "▶ Play"
                padding: 5
                onClicked: propertyModel.sceneRunning ? propertyModel.pauseScene()
                                                      : propertyModel.startScene()
            }
            Button {
                text: "■ Stop"
                padding: 5
                enabled: sceneBar.active
                onClicked: propertyModel.stopScene()
            }
            Button {
                // Stepping only makes sense while paused (running already
                // advances every frame).
                text: "Step"
                padding: 5
                enabled: propertyModel.scenePaused
                onClicked: propertyModel.stepScene()
            }
            Item { Layout.fillWidth: true }
        }

        Repeater {
            model: propertyModel.hasScene ? propertyModel.sceneProperties : []
            delegate: PropertyField {
                prop: modelData
                revisionKey: propertyModel.revision
                commit: (n, v) => propertyModel.setSceneProperty(n, v)
                editBegin: () => propertyModel.beginEdit()
                editEnd: () => propertyModel.endEdit()
            }
        }

        // ── Selected object (e.g. graph node) ──────────────────────────────

        Rectangle { visible: propertyModel.hasObject; Layout.fillWidth: true; implicitHeight: 20; color: "#2d2d2d"
            Text { anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter
                   leftPadding: 8; text: propertyModel.objectName + " (" + propertyModel.objectTypeName + ")"
                   color: "#4ec9b0"; font.pixelSize: 11; font.bold: true } }

        Repeater {
            model: propertyModel.hasObject ? propertyModel.objectProperties : []
            delegate: PropertyField {
                prop: modelData
                revisionKey: propertyModel.revision
                commit: (n, v) => propertyModel.setObjectProperty(n, v)
                editBegin: () => propertyModel.beginEdit()
                editEnd: () => propertyModel.endEdit()
            }
        }

        // ── Resource ─────────────────────────────────────────────────────

        Rectangle { visible: propertyModel.hasResource; Layout.fillWidth: true; implicitHeight: 20; color: "#2d2d2d"
            Text { anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter
                   leftPadding: 8; text: propertyModel.resourceTypeName; color: "#4ec9b0"; font.pixelSize: 11; font.bold: true } }

        Repeater {
            model: propertyModel.hasResource ? propertyModel.resourceProperties : []
            delegate: PropertyField {
                prop: modelData
                revisionKey: propertyModel.revision
                objectKey: propertyModel.resourceKey
                commit: (n, v) => propertyModel.setResourceProperty(n, v)
                editBegin: () => propertyModel.beginEdit()
                editEnd: () => propertyModel.endEdit()
            }
        }

        // ── 2D Node ──────────────────────────────────────────────────────

        RowLayout { visible: propertyModel.hasNode2d; Layout.fillWidth: true
            Text { text: "Active"; color: "#aaaaaa"; font.pixelSize: 11; Layout.preferredWidth: 64 }
            CheckBox { checked: propertyModel.active2d; onToggled: propertyModel.active2d = checked; implicitHeight: 20 }
        }
        RowLayout { visible: propertyModel.hasNode2d; Layout.fillWidth: true; spacing: 4
            Text { text: "Tag"; color: "#aaaaaa"; font.pixelSize: 11; Layout.preferredWidth: 64 }
            TextField { Layout.fillWidth: true; text: propertyModel.tag2d
                font.pixelSize: 11; color: "#cccccc"; leftPadding: 4; implicitHeight: 24
                background: Rectangle { color: "#3c3c3c"; radius: 2 }
                onEditingFinished: propertyModel.tag2d = text }
        }

        Rectangle { visible: propertyModel.hasNode2d; Layout.fillWidth: true; implicitHeight: 20; color: "#2d2d2d"
            Text { anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter
                   leftPadding: 8; text: "Transform 2D"; color: "#569cd6"; font.pixelSize: 11; font.bold: true } }

        Vec2Field { visible: propertyModel.hasNode2d
            label: "Position"; decimals: 1; step: 1.0
            syncKey: propertyModel.nodeKey2d; forceSyncKey: propertyModel.nodeKey2d
            vx: propertyModel.posX2d; vy: propertyModel.posY2d
            onXCommit: v => propertyModel.posX2d = v
            onYCommit: v => propertyModel.posY2d = v
            onEditBegin: propertyModel.beginEdit(); onEditEnd: propertyModel.endEdit()
        }
        FloatField { visible: propertyModel.hasNode2d
            label: "Rotation"; decimals: 2; step: 1.0
            syncKey: propertyModel.nodeKey2d; forceSyncKey: propertyModel.nodeKey2d
            value: propertyModel.rot2d
            onCommit: v => propertyModel.rot2d = v
            onEditBegin: propertyModel.beginEdit(); onEditEnd: propertyModel.endEdit()
        }
        Vec2Field { visible: propertyModel.hasNode2d
            label: "Scale"; decimals: 3; step: 0.01
            syncKey: propertyModel.nodeKey2d; forceSyncKey: propertyModel.nodeKey2d
            vx: propertyModel.scaleX2d; vy: propertyModel.scaleY2d
            onXCommit: v => propertyModel.scaleX2d = v
            onYCommit: v => propertyModel.scaleY2d = v
            onEditBegin: propertyModel.beginEdit(); onEditEnd: propertyModel.endEdit()
        }
        Vec2Field { visible: propertyModel.hasNode2d
            label: "Size"; decimals: 1; step: 1.0
            syncKey: propertyModel.nodeKey2d; forceSyncKey: propertyModel.nodeKey2d
            vx: propertyModel.sizeW; vy: propertyModel.sizeH
            onXCommit: v => propertyModel.sizeW = v
            onYCommit: v => propertyModel.sizeH = v
            onEditBegin: propertyModel.beginEdit(); onEditEnd: propertyModel.endEdit()
        }
        Vec2Field { visible: propertyModel.hasNode2d
            label: "Pivot"; decimals: 3; step: 0.01
            syncKey: propertyModel.nodeKey2d; forceSyncKey: propertyModel.nodeKey2d
            vx: propertyModel.pivotX; vy: propertyModel.pivotY
            onXCommit: v => propertyModel.pivotX = v
            onYCommit: v => propertyModel.pivotY = v
            onEditBegin: propertyModel.beginEdit(); onEditEnd: propertyModel.endEdit()
        }
        RowLayout { visible: propertyModel.hasNode2d; Layout.fillWidth: true; spacing: 2
            property bool _wheelActive: false
            Timer { id: opacityWheelTimer; interval: 350
                onTriggered: { propertyModel.endEdit(); parent._wheelActive = false } }
            Text { text: "Opacity"; color: "#aaaaaa"; font.pixelSize: 11; Layout.preferredWidth: 60 }
            Slider {
                id: opacitySlider; Layout.fillWidth: true; implicitHeight: 24; padding: 0
                from: 0; to: 1; stepSize: 0.01; value: propertyModel.opacity2d
                onMoved: propertyModel.opacity2d = value
                onPressedChanged: pressed ? propertyModel.beginEdit() : propertyModel.endEdit()
                background: Rectangle {
                    x: 0; y: (opacitySlider.availableHeight - height) / 2
                    width: opacitySlider.availableWidth; height: 4; radius: 2; color: "#555555"
                    Rectangle { width: opacitySlider.visualPosition * parent.width
                                height: parent.height; color: "#569cd6"; radius: 2 }
                }
                handle: Rectangle {
                    x: opacitySlider.visualPosition * opacitySlider.availableWidth - width / 2
                    y: (opacitySlider.availableHeight - height) / 2
                    width: 12; height: 12; radius: 6
                    color: opacitySlider.pressed ? "#cccccc" : "#aaaaaa"
                }
            }
            TextField { Layout.preferredWidth: 42
                text: propertyModel.opacity2d.toFixed(2)
                font.pixelSize: 10; color: "#cccccc"; leftPadding: 3; implicitHeight: 24
                background: Rectangle { color: "#3c3c3c"; radius: 2 }
                onEditingFinished: { var v = parseFloat(text); if (Number.isFinite(v)) propertyModel.opacity2d = Math.max(0, Math.min(1, v)) }
                WheelHandler {
                    acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                    onWheel: wheel => {
                        var delta = wheel.angleDelta.y !== 0 ? wheel.angleDelta.y : wheel.pixelDelta.y
                        if (delta === 0) return
                        var s = (wheel.modifiers & Qt.ShiftModifier) ? 0.1 : 0.01
                        var v = Math.max(0, Math.min(1, (parseFloat(parent.text) || propertyModel.opacity2d) + (delta / 120) * s))
                        parent.text = v.toFixed(2)
                        if (!parent.parent._wheelActive) { parent.parent._wheelActive = true; propertyModel.beginEdit() }
                        propertyModel.opacity2d = v; opacityWheelTimer.restart(); wheel.accepted = true
                    }
                }
            }
        }
        RowLayout { visible: propertyModel.hasNode2d; Layout.fillWidth: true; spacing: 2
            property bool _wheelActive: false
            Timer { id: zOrderWheelTimer; interval: 350
                onTriggered: { propertyModel.endEdit(); parent._wheelActive = false } }
            Text { text: "Z-Order"; color: "#aaaaaa"; font.pixelSize: 11; Layout.preferredWidth: 60 }
            TextField { Layout.fillWidth: true
                text: propertyModel.zOrder2d.toString()
                font.pixelSize: 10; color: "#cccccc"; leftPadding: 3; implicitHeight: 24
                background: Rectangle { color: "#3c3c3c"; radius: 2 }
                onEditingFinished: { var v = parseInt(text); if (Number.isFinite(v)) propertyModel.zOrder2d = v }
                WheelHandler {
                    acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                    onWheel: wheel => {
                        var delta = wheel.angleDelta.y !== 0 ? wheel.angleDelta.y : wheel.pixelDelta.y
                        if (delta === 0) return
                        var v = parseInt(parent.text) + (delta > 0 ? 1 : -1)
                        parent.text = v.toString()
                        if (!parent.parent._wheelActive) { parent.parent._wheelActive = true; propertyModel.beginEdit() }
                        propertyModel.zOrder2d = v; zOrderWheelTimer.restart(); wheel.accepted = true
                    }
                }
            }
        }

        Rectangle { visible: propertyModel.hasNode2d; Layout.fillWidth: true; implicitHeight: 20; color: "#2d2d2d"
            Text { anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter
                   leftPadding: 8; text: "Components"; color: "#569cd6"; font.pixelSize: 11; font.bold: true } }

        Repeater {
            model: propertyModel.hasNode2d ? propertyModel.components2d : []
            delegate: Rectangle {
                id: comp2dDelegate
                Layout.fillWidth: true; Layout.bottomMargin: 2
                color: "#2d2d2d"; radius: 4
                implicitHeight: c2dBody.implicitHeight + 16
                readonly property int compIndex: modelData.index
                ColumnLayout {
                    id: c2dBody
                    anchors { left: parent.left; right: parent.right; top: parent.top; margins: 8 }
                    spacing: 4
                    RowLayout {
                        Layout.fillWidth: true
                        Text { text: modelData.type ?? ""; color: "#dcdcaa"; font.pixelSize: 11; font.bold: true }
                        Item { Layout.fillWidth: true }
                        ToolButton {
                            id: rmComp2d
                            text: ""; implicitWidth: 18; implicitHeight: 18
                            contentItem: Text { text: "x"; color: "#cccccc"; font.pixelSize: 8
                                horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter }
                            onClicked: propertyModel.removeComponent2dAt(modelData.index)
                        }
                    }

                    // SpriteRenderer: Texture drop slot
                    RowLayout {
                        visible: modelData.type === "PhSpriteRendererComponent2d"
                        Layout.fillWidth: true; spacing: 4
                        Text { text: "Texture"; color: "#777777"; font.pixelSize: 10; Layout.preferredWidth: 72 }
                        Item {
                            Layout.fillWidth: true; implicitHeight: 24
                            Rectangle {
                                anchors.fill: parent; radius: 2
                                color: textureDrop.containsDrag ? "#1a3a4a" : "#3c3c3c"
                                border.color: textureDrop.containsDrag ? "#4ec9b0" : "transparent"
                                border.width: 1
                                Text {
                                    anchors { left: parent.left; right: parent.right
                                              leftMargin: 4; verticalCenter: parent.verticalCenter }
                                    text: modelData.textureName ?? "None"
                                    color: (modelData.textureName && modelData.textureName !== "None") ? "#cccccc" : "#666666"
                                    font.pixelSize: 10; elide: Text.ElideMiddle
                                }
                                DropArea {
                                    id: textureDrop
                                    anchors.fill: parent
                                    keys: ["application/x-phantom-asset-path"]
                                    onDropped: {
                                        var path = drop.getDataAsString("application/x-phantom-asset-path")
                                        if (path)
                                            propertyModel.setSpriteTexture2dFromAsset(comp2dDelegate.compIndex, path)
                                    }
                                }
                            }
                        }
                    }

                    Repeater {
                        model: modelData.properties ?? []
                        delegate: PropertyField {
                            prop: modelData
                            revisionKey: propertyModel.revision
                            objectKey: propertyModel.nodeKey2d
                            commit: (n, v) => propertyModel.setComponent2dProperty(comp2dDelegate.compIndex, n, v)
                            editBegin: () => propertyModel.beginEdit()
                            editEnd: () => propertyModel.endEdit()
                        }
                    }
                }
            }
        }

        Button {
            id: addComp2dButton
            visible: propertyModel.hasNode2d; text: ""; Layout.fillWidth: true; font.pixelSize: 9; implicitHeight: 22
            contentItem: Text { text: "Add Component"; color: "#cccccc"; font.pixelSize: 9
                horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter }
            onClicked: addComp2dMenu.popup()
            Menu {
                id: addComp2dMenu
                Repeater {
                    model: propertyModel.componentTypes2d
                    MenuItem {
                        id: addComp2dItem; property string labelText: modelData
                        text: ""; font.pixelSize: 9; implicitHeight: 22
                        contentItem: Text { text: addComp2dItem.labelText; color: "#cccccc"; font.pixelSize: 9
                            verticalAlignment: Text.AlignVCenter; elide: Text.ElideRight }
                        onTriggered: propertyModel.addComponent2d(labelText)
                    }
                }
            }
        }

        // ── 3D Node ──────────────────────────────────────────────────────

        // Active
        RowLayout { visible: propertyModel.hasNode; Layout.fillWidth: true
            Text { text: "Active"; color: "#aaaaaa"; font.pixelSize: 11; Layout.preferredWidth: 64 }
            CheckBox { checked: propertyModel.active; onToggled: propertyModel.active = checked; implicitHeight: 20 }
        }

        // Tag
        RowLayout { visible: propertyModel.hasNode; Layout.fillWidth: true; spacing: 4
            Text { text: "Tag"; color: "#aaaaaa"; font.pixelSize: 11; Layout.preferredWidth: 64 }
            TextField { Layout.fillWidth: true; text: propertyModel.tag
                font.pixelSize: 11; color: "#cccccc"; leftPadding: 4; implicitHeight: 24
                background: Rectangle { color: "#3c3c3c"; radius: 2 }
                onEditingFinished: propertyModel.tag = text }
        }

        // Transform header
        Rectangle { visible: propertyModel.hasNode; Layout.fillWidth: true; implicitHeight: 20; color: "#2d2d2d"
            Text { anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter
                   leftPadding: 8; text: "Transform"; color: "#569cd6"; font.pixelSize: 11; font.bold: true } }

        // Position
        Vec3Field { visible: propertyModel.hasNode
            label: "Position"
            decimals: propertyModel.positionMeta.decimals ?? 3
            step:     propertyModel.positionMeta.step     ?? 0.1
            syncKey: propertyModel.revision
            forceSyncKey: propertyModel.nodeKey
            vx: propertyModel.posX; vy: propertyModel.posY; vz: propertyModel.posZ
            onXCommit: v => propertyModel.posX = v
            onYCommit: v => propertyModel.posY = v
            onZCommit: v => propertyModel.posZ = v
            onEditBegin: propertyModel.beginEdit(); onEditEnd: propertyModel.endEdit() }

        // Rotation
        Vec3Field { visible: propertyModel.hasNode
            label: "Rotation"
            decimals: propertyModel.rotationMeta.decimals ?? 2
            step:     propertyModel.rotationMeta.step     ?? 1.0
            syncKey: propertyModel.revision
            forceSyncKey: propertyModel.nodeKey
            vx: propertyModel.rotX; vy: propertyModel.rotY; vz: propertyModel.rotZ
            onXCommit: v => propertyModel.rotX = v
            onYCommit: v => propertyModel.rotY = v
            onZCommit: v => propertyModel.rotZ = v
            onEditBegin: propertyModel.beginEdit(); onEditEnd: propertyModel.endEdit() }

        // Scale
        Vec3Field { visible: propertyModel.hasNode
            label: "Scale"
            decimals: propertyModel.scaleMeta.decimals ?? 3
            step:     propertyModel.scaleMeta.step     ?? 0.01
            syncKey: propertyModel.revision
            forceSyncKey: propertyModel.nodeKey
            vx: propertyModel.scaleX; vy: propertyModel.scaleY; vz: propertyModel.scaleZ
            onXCommit: v => propertyModel.scaleX = v
            onYCommit: v => propertyModel.scaleY = v
            onZCommit: v => propertyModel.scaleZ = v
            onEditBegin: propertyModel.beginEdit(); onEditEnd: propertyModel.endEdit() }

        // Components header
        Rectangle { visible: propertyModel.hasNode; Layout.fillWidth: true; implicitHeight: 20; color: "#2d2d2d"
            Text { anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter
                   leftPadding: 8; text: "Components"; color: "#569cd6"; font.pixelSize: 11; font.bold: true } }

        // Component list
        Repeater {
            model: propertyModel.hasNode ? propertyModel.components : []
            delegate: Rectangle {
                id: compDelegate
                Layout.fillWidth: true; Layout.bottomMargin: 2
                color: "#2d2d2d"; radius: 4
                implicitHeight: cBody.implicitHeight + 16

                readonly property int compIndex: modelData.index

                ColumnLayout {
                    id: cBody
                    anchors { left: parent.left; right: parent.right; top: parent.top; margins: 8 }
                    spacing: 4
                    RowLayout {
                        Layout.fillWidth: true
                        Text { text: modelData.type ?? ""; color: "#dcdcaa"; font.pixelSize: 11; font.bold: true }
                        Item { Layout.fillWidth: true }
                        ToolButton {
                            id: removeComponentButton
                            property string labelText: "x"
                            text: ""; implicitWidth: 18; implicitHeight: 18; font.pixelSize: 8
                            contentItem: Text {
                                text: removeComponentButton.labelText
                                color: "#cccccc"
                                font.pixelSize: 8
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }
                            onClicked: propertyModel.removeComponentAt(modelData.index)
                        }
                    }
                    // MeshRenderer: Mesh + Materials
                    ColumnLayout {
                        visible: modelData.type === "PhMeshRendererComponent3d"
                        Layout.fillWidth: true; spacing: 4

                        // Mesh slot
                        RowLayout {
                            Layout.fillWidth: true; spacing: 4
                            Text { text: "Mesh"; color: "#777777"; font.pixelSize: 10; Layout.preferredWidth: 72 }
                            Item {
                                Layout.fillWidth: true; implicitHeight: 24
                                Rectangle {
                                    anchors.fill: parent; radius: 2
                                    color: meshDrop.containsDrag ? "#1a3a4a" : "#3c3c3c"
                                    border.color: meshDrop.containsDrag ? "#4ec9b0" : "transparent"
                                    border.width: 1
                                    Text {
                                        anchors { left: parent.left; right: parent.right
                                                  leftMargin: 4; verticalCenter: parent.verticalCenter }
                                        text: modelData.meshName ?? "None"
                                        color: (modelData.meshName && modelData.meshName !== "None") ? "#cccccc" : "#666666"
                                        font.pixelSize: 10; elide: Text.ElideMiddle
                                    }
                                    DropArea {
                                        id: meshDrop
                                        anchors.fill: parent
                                        keys: ["application/x-phantom-scene-container-path"]
                                        onDropped: {
                                            var path = drop.getDataAsString("application/x-phantom-scene-container-path")
                                            if (path)
                                                propertyModel.setMeshFromAsset(compIndex, path)
                                        }
                                    }
                                }
                            }
                        }

                        // Materials header
                        Text {
                            visible: (modelData.materialSlots ?? []).length > 0
                            text: "Materials"; color: "#aaaaaa"; font.pixelSize: 10; font.bold: true
                        }

                        // Material slot list
                        Repeater {
                            model: modelData.materialSlots ?? []
                            delegate: RowLayout {
                                Layout.fillWidth: true; spacing: 4
                                Text {
                                    text: "[" + modelData.index + "] " + modelData.slotName
                                    color: "#777777"; font.pixelSize: 10
                                    Layout.preferredWidth: 72; elide: Text.ElideRight
                                }
                                Item {
                                    Layout.fillWidth: true; implicitHeight: 20
                                    Rectangle {
                                        anchors.fill: parent; radius: 2; color: "#3c3c3c"
                                        Text {
                                            anchors { left: parent.left; right: parent.right
                                                      leftMargin: 4; verticalCenter: parent.verticalCenter }
                                            text: modelData.materialName ?? "None"
                                            color: (modelData.materialName && modelData.materialName !== "None") ? "#cccccc" : "#666666"
                                            font.pixelSize: 10; elide: Text.ElideMiddle
                                        }
                                    }
                                }
                            }
                        }
                    }

                    // Generic properties from reflection
                    Repeater {
                        model: modelData.properties ?? []
                        delegate: PropertyField {
                            prop: modelData
                            revisionKey: propertyModel.revision
                            objectKey: propertyModel.nodeKey
                            commit: (n, v) => propertyModel.setComponentProperty(compDelegate.compIndex, n, v)
                            refCandidatesFor: t => propertyModel.getRefCandidates(t)
                            commitRef: (n, id) => propertyModel.setRefProperty(compDelegate.compIndex, n, id)
                            commitRefAsset: (n, p) => propertyModel.setRefPropertyFromAsset(compDelegate.compIndex, n, p)
                            editBegin: () => propertyModel.beginEdit()
                            editEnd: () => propertyModel.endEdit()
                        }
                    }
                }
            }
        }

        // Add Component button
        Button {
            id: addComponentButton
            property string labelText: "Add Component"
            visible: propertyModel.hasNode
            text: ""
            Layout.fillWidth: true; font.pixelSize: 9; implicitHeight: 22
            contentItem: Text {
                text: addComponentButton.labelText
                color: "#cccccc"
                font.pixelSize: 9
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
            }

            onClicked: addComponentMenu.popup()

            Menu {
                id: addComponentMenu
                Repeater {
                    model: propertyModel.componentTypes
                    MenuItem {
                        id: addComponentMenuItem
                        property string labelText: modelData
                        text: ""
                        font.pixelSize: 9
                        implicitHeight: 22
                        contentItem: Text {
                            text: addComponentMenuItem.labelText
                            color: "#cccccc"
                            font.pixelSize: 9
                            verticalAlignment: Text.AlignVCenter
                            elide: Text.ElideRight
                        }
                        onTriggered: propertyModel.addComponent(labelText)
                    }
                }
            }
        }

        Item { Layout.fillHeight: true }
    }
}
