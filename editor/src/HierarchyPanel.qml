import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Rectangle {
    id: hierarchyPanel
    color: "#252526"
    property var draggedIndex
    property bool draggingNode: false
    readonly property string hierarchyDragKey: "application/x-phantom-hierarchy-node"

    Connections {
        target: hierarchyModel
        function onSceneChanged() {
            selModel.clearCurrentIndex()
            propertyModel.setNodePointer(null)
        }
    }

    function creationParentIndex() {
        return selModel.currentIndex.valid
            ? selModel.currentIndex
            : hierarchyModel.index(-1, -1)
    }

    function selectCreated(newIdx, parentIdx) {
        if (!newIdx || !newIdx.valid)
            return
        var parentRow = treeView.rowAtIndex(parentIdx)
        if (parentRow >= 0)
            treeView.expand(parentRow)
        selModel.setCurrentIndex(newIdx, ItemSelectionModel.ClearAndSelect)
        hierarchyModel.selectNode(newIdx)
    }

    ColumnLayout {
        anchors.fill: parent; anchors.margins: 4; spacing: 4

        RowLayout {
            Layout.fillWidth: true
            Text { text: "Hierarchy"; color: "#cccccc"; font.pixelSize: 12; font.bold: true }
            Item { Layout.fillWidth: true }
            ToolButton { text: "+"; implicitWidth: 22; implicitHeight: 22
                onClicked: {
                    createMenu.targetIndex = hierarchyPanel.creationParentIndex()
                    createMenu.popup()
                }
            }
            ToolButton { text: "-"; implicitWidth: 22; implicitHeight: 22
                onClicked: {
                    if (selModel.currentIndex.valid) {
                        hierarchyModel.removeNode(selModel.currentIndex)
                        propertyModel.setNodePointer(null)
                    }
                }
            }
        }

        Item {
            Layout.fillWidth: true; Layout.fillHeight: true

            TreeView {
                id: treeView
                anchors.fill: parent
                model: hierarchyModel; clip: true
                interactive: !hierarchyPanel.draggingNode

            selectionModel: ItemSelectionModel {
                id: selModel
                model: hierarchyModel
            }

            delegate: Item {
                implicitWidth: treeView.width
                implicitHeight: 22
                required property TreeView treeView
                required property bool expanded
                required property bool hasChildren
                required property int depth
                required property int row
                readonly property var nodeIndex: treeView.index(row, 0)
                readonly property bool selected: treeView.currentRow === row

                function dropMode(y) {
                    if (y < implicitHeight * 0.15)
                        return "before"
                    if (y > implicitHeight * 0.85)
                        return "after"
                    return "child"
                }

                Drag.active: nodeMouse.isDragging
                Drag.dragType: Drag.Automatic
                Drag.keys: [hierarchyPanel.hierarchyDragKey]
                Drag.mimeData: ({ "application/x-phantom-hierarchy-node": "node" })
                Drag.supportedActions: Qt.MoveAction
                Drag.hotSpot.x: width / 2
                Drag.hotSpot.y: height / 2
                Drag.onDragFinished: {
                    nodeMouse.isDragging = false
                    hierarchyPanel.draggingNode = false
                    hierarchyPanel.draggedIndex = undefined
                }

                Rectangle {
                    anchors.fill: parent
                    color: nodeMouse.isDragging ? "#3a3d41"
                         : selected ? "#094771"
                         : nodeMouse.containsMouse ? "#2a2d2e" : "transparent"
                }

                Text {
                    id: indicator
                    x: 4 + depth * 14
                    width: 12
                    height: parent.height
                    visible: hasChildren
                    text: expanded ? "v" : ">"
                    color: "#999999"
                    font.pixelSize: 10
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }

                Text {
                    anchors.left: parent.left
                    anchors.leftMargin: 20 + depth * 14
                    anchors.right: parent.right
                    height: parent.height
                    text: model.nodeName ?? model.display ?? ""
                    color: model.active ? "#cccccc" : "#777777"
                    font.pixelSize: 12
                    verticalAlignment: Text.AlignVCenter
                    elide: Text.ElideRight
                }

                MouseArea {
                    id: nodeMouse
                    z: 5
                    anchors.fill: parent
                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                    hoverEnabled: true
                    preventStealing: true
                    property point pressPos
                    property bool isDragging: false

                    onPressed: (mouse) => {
                        pressPos = Qt.point(mouse.x, mouse.y)
                        isDragging = false
                        mouse.accepted = true
                    }
                    onPositionChanged: (mouse) => {
                        if (pressed && (mouse.buttons & Qt.LeftButton) && !isDragging) {
                            var dx = mouse.x - pressPos.x
                            var dy = mouse.y - pressPos.y
                            if (dx * dx + dy * dy > 64) {
                                hierarchyPanel.draggedIndex = nodeIndex
                                hierarchyPanel.draggingNode = true
                                isDragging = true
                            }
                        }
                        if (isDragging)
                            mouse.accepted = true
                    }
                    onReleased: {
                        if (isDragging)
                            isDragging = false
                    }
                    onClicked: (mouse) => {
                        selModel.setCurrentIndex(nodeIndex, ItemSelectionModel.ClearAndSelect)
                        hierarchyModel.selectNode(nodeIndex)
                        if (mouse.button === Qt.RightButton) {
                            nodeContextMenu.targetIndex = nodeIndex
                            nodeContextMenu.popup()
                        }
                    }
                    onDoubleClicked: (mouse) => {
                        if (mouse.button === Qt.LeftButton && hasChildren)
                            treeView.toggleExpanded(row)
                    }
                }

                // Expand/collapse only via the triangle indicator (above the row
                // MouseArea so a row click selects without toggling).
                MouseArea {
                    z: 6
                    x: indicator.x
                    width: indicator.width + 8
                    height: parent.height
                    visible: hasChildren
                    enabled: hasChildren
                    onClicked: treeView.toggleExpanded(row)
                }

                DropArea {
                    anchors.fill: parent
                    z: 10
                    keys: [hierarchyPanel.hierarchyDragKey]
                    property real dragY: height / 2
                    readonly property string currentDropMode: dropMode(dragY)

                    onEntered: (drag) => dragY = drag.y
                    onPositionChanged: (drag) => dragY = drag.y
                    onDropped: (drop) => {
                        var sourceIndex = drop.source ? drop.source.nodeIndex
                                                      : hierarchyPanel.draggedIndex
                        if (!sourceIndex)
                            return

                        var oldParentIdx = hierarchyModel.parentIndex(sourceIndex)
                        var newIndex
                        var mode = dropMode(drop.y)
                        if (mode === "child") {
                            newIndex = hierarchyModel.reparentNode(
                                        sourceIndex,
                                        nodeIndex)
                        } else {
                            var parentIdx = hierarchyModel.parentIndex(nodeIndex)
                            var insertRow = hierarchyModel.rowInParent(nodeIndex)
                            if (mode === "after")
                                insertRow += 1
                            newIndex = hierarchyModel.moveNode(sourceIndex,
                                                              parentIdx,
                                                              insertRow)
                        }

                        if (newIndex.valid) {
                            if (oldParentIdx.valid
                                    && hierarchyModel.childCount(oldParentIdx) === 0) {
                                var oldParentRow = treeView.rowAtIndex(oldParentIdx)
                                if (oldParentRow >= 0)
                                    treeView.collapse(oldParentRow)
                            }
                            if (mode === "child")
                                treeView.expand(row)
                            selModel.setCurrentIndex(
                                        newIndex,
                                        ItemSelectionModel.ClearAndSelect)
                        }
                        drop.accept(Qt.MoveAction)
                    }

                    Rectangle {
                        anchors.fill: parent
                        visible: parent.containsDrag
                                 && parent.currentDropMode === "child"
                        color: "#4ec9b0"
                        opacity: 0.10
                    }
                    Rectangle {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        height: 2
                        visible: parent.containsDrag
                                 && parent.currentDropMode === "before"
                        color: "#4ec9b0"
                    }
                    Rectangle {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        height: 2
                        visible: parent.containsDrag
                                 && parent.currentDropMode === "after"
                        color: "#4ec9b0"
                    }
                }

            }

            Menu {
                id: createMenu
                property var targetIndex

                MenuItem {
                    text: "Empty Node"
                    onTriggered: {
                        var parentIdx = createMenu.targetIndex
                        var newIdx = hierarchyModel.addNode(parentIdx, "Node")
                        hierarchyPanel.selectCreated(newIdx, parentIdx)
                    }
                }
                MenuSeparator {}
                Instantiator {
                    id: presetItems
                    model: hierarchyModel.presetCatalog()
                    delegate: MenuItem {
                        text: modelData.name
                        onTriggered: {
                            var parentIdx = createMenu.targetIndex
                            var newIdx = hierarchyModel.instantiatePreset(
                                        modelData.id, parentIdx)
                            hierarchyPanel.selectCreated(newIdx, parentIdx)
                        }
                    }
                    // Items follow "Empty Node" + separator (indices 0 and 1).
                    onObjectAdded: (index, object) => createMenu.insertItem(index + 2, object)
                    onObjectRemoved: (index, object) => createMenu.removeItem(object)
                }
                // Presets depend on the active scene type (2D/3D); refresh on open.
                onAboutToShow: presetItems.model = hierarchyModel.presetCatalog()
            }

            Menu {
                id: nodeContextMenu
                property var targetIndex

                MenuItem {
                    text: "Create Child"
                    onTriggered: {
                        if (nodeContextMenu.targetIndex) {
                            createMenu.targetIndex = nodeContextMenu.targetIndex
                            createMenu.popup()
                        }
                    }
                }
                MenuSeparator {}
                MenuItem {
                    text: "Delete Node"
                    onTriggered: {
                        if (nodeContextMenu.targetIndex) {
                            hierarchyModel.selectNode(hierarchyModel.index(-1, -1))
                            hierarchyModel.removeNode(nodeContextMenu.targetIndex)
                        }
                    }
                }
                MenuItem {
                    text: "Move to Scene Root"
                    onTriggered: {
                        if (nodeContextMenu.targetIndex) {
                            var newIndex = hierarchyModel.reparentNode(
                                        nodeContextMenu.targetIndex,
                                        hierarchyModel.index(-1, -1))
                            if (newIndex.valid)
                                selModel.setCurrentIndex(newIndex,
                                                         ItemSelectionModel.ClearAndSelect)
                        }
                    }
                }
                MenuItem {
                    text: "Save as Prefab"
                    onTriggered: {
                        if (nodeContextMenu.targetIndex) {
                            var path = hierarchyModel.saveNodeAsPrefab(
                                        nodeContextMenu.targetIndex,
                                        assetModel.currentPath)
                            if (path)
                                assetModel.refresh()
                        }
                    }
                }
            }
        }

        DropArea {
            anchors.fill: parent
            keys: ["application/x-phantom-scene-container-path"]
            onDropped: (drop) => {
                var filePath = drop.getDataAsString("application/x-phantom-scene-container-path")
                if (filePath)
                    hierarchyModel.addNodeWithSceneContainer(filePath)
                drop.accept()
            }
            Rectangle {
                anchors.fill: parent; visible: parent.containsDrag
                color: "#4ec9b0"; opacity: 0.08; radius: 4
                border.color: "#4ec9b0"; border.width: 2
            }
        }

        DropArea {
            anchors.fill: parent
            keys: ["application/x-phantom-asset-path"]
            onDropped: (drop) => {
                var filePath = drop.getDataAsString("application/x-phantom-asset-path")
                if (filePath)
                    hierarchyModel.addNodeWithTexture(filePath)
                drop.accept()
            }
            Rectangle {
                anchors.fill: parent; visible: parent.containsDrag
                color: "#4ec9b0"; opacity: 0.08; radius: 4
                border.color: "#4ec9b0"; border.width: 2
            }
        }

        } // Item
    }
}
