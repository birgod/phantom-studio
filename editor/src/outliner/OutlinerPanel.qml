import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Rectangle {
    id: outlinerPanel
    color: "#252526"
    enabled: editorState.projectOpen
    property var draggedIndex
    property bool draggingNode: false
    property var expandedKeys: ({})
    property bool preservingExpandedKeys: false
    readonly property string outlinerDragKey: "application/x-phantom-outliner-node"

    // Opaque cover while no project is open: a flat empty panel matching the
    // theme rather than dimmed/stale content.
    Rectangle {
        anchors.fill: parent
        z: 100
        visible: !editorState.projectOpen
        color: outlinerPanel.color
        Text { anchors.centerIn: parent; text: "No project open"
               color: "#555555"; font.pixelSize: 11 }
    }

    Connections {
        target: outlinerModel
        function onModelAboutToBeReset() {
            if (!outlinerPanel.preservingExpandedKeys)
                outlinerPanel.rememberExpandedRows()
        }
        function onModelReset() {
            Qt.callLater(outlinerPanel.syncTreeView)
        }
        function onRowsRemoved() {
            Qt.callLater(outlinerPanel.syncTreeView)
        }
        function onRowsInserted() {
            Qt.callLater(outlinerPanel.syncTreeView)
        }
    }

    function creationParentIndex() {
        return selModel.currentIndex.valid
            ? selModel.currentIndex
            : outlinerModel.index(-1, -1)
    }

    function selectByStableKey(key) {
        if (!key)
            return false
        syncTreeView()
        for (var row = 0; row < treeView.rows; ++row) {
            var idx = treeView.index(row, 0)
            if (outlinerModel.stableKey(idx) !== key)
                continue
            selModel.setCurrentIndex(idx, ItemSelectionModel.ClearAndSelect)
            outlinerModel.selectItem(idx)
            return true
        }
        return false
    }

    function prepareCreation(parentIdx) {
        rememberExpandedRows()
        var parentKey = outlinerModel.stableKey(parentIdx)
        if (parentKey)
            expandedKeys[parentKey] = true
        preservingExpandedKeys = true
    }

    function rebuildAfterCreation(newIdx, parentIdx) {
        if (!newIdx || !newIdx.valid) {
            preservingExpandedKeys = false
            return
        }
        var newKey = outlinerModel.stableKey(newIdx)
        var currentParentIdx = outlinerModel.parentIndex(newIdx)
        var parentKey = outlinerModel.stableKey(currentParentIdx)
        if (parentKey)
            expandedKeys[parentKey] = true
        outlinerModel.rebuild()
        preservingExpandedKeys = false
        if (!selectByStableKey(newKey))
            syncTreeView()
    }

    function rememberExpandedRows() {
        var next = ({})
        for (var row = 0; row < treeView.rows; ++row) {
            if (!treeView.isExpanded(row))
                continue
            var key = outlinerModel.stableKey(treeView.index(row, 0))
            if (key)
                next[key] = true
        }
        expandedKeys = next
    }

    function restoreExpandedRows() {
        var changed = true
        var guard = 0
        while (changed && guard < 32) {
            changed = false
            guard += 1
            for (var row = 0; row < treeView.rows; ++row) {
                var idx = treeView.index(row, 0)
                var key = outlinerModel.stableKey(idx)
                if (key && expandedKeys[key] && !treeView.isExpanded(row)) {
                    treeView.expand(row)
                    changed = true
                }
            }
        }
    }

    function syncTreeView() {
        if (treeView.forceLayout)
            treeView.forceLayout()
        restoreExpandedRows()
    }

    function typeBadgeColor(sceneType) {
        if (sceneType === "3D")
            return "#569cd6"
        if (sceneType === "2D")
            return "#4ec9b0"
        if (sceneType === "Graph")
            return "#c586c0"
        return "#858585"
    }

    function sceneTypeIcon(sceneType) {
        if (sceneType === "3D")
            return "cube"
        if (sceneType === "2D")
            return "square"
        if (sceneType === "Graph")
            return "binary-tree"
        return ""
    }

    function stateColor(sceneState) {
        if (sceneState === "Running")
            return "#6a9955"
        if (sceneState === "Paused")
            return "#d7ba7d"
        return "#858585"
    }

    function sceneStateIcon(sceneState) {
        if (sceneState === "Running")
            return "player-play"
        if (sceneState === "Paused")
            return "player-pause"
        return "player-stop"
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 4
        spacing: 4

        RowLayout {
            Layout.fillWidth: true
            spacing: 4
            TextField {
                Layout.fillWidth: true
                implicitHeight: 24
                placeholderText: "Search"
                color: "#dddddd"
                placeholderTextColor: "#777777"
                font.pixelSize: 12
                selectByMouse: true
                rightPadding: 24
                background: Rectangle {
                    color: "#1e1e1e"
                    border.color: "#3c3c3c"
                    radius: 3
                }
                onTextChanged: outlinerModel.searchText = text

                Image {
                    anchors.right: parent.right
                    anchors.rightMargin: 6
                    anchors.verticalCenter: parent.verticalCenter
                    width: 14
                    height: 14
                    smooth: true
                    sourceSize.width: 14
                    sourceSize.height: 14
                    source: "image://phicon/search?color=%23777777"
                }
            }
            ToolButton {
                id: sceneFilter
                implicitHeight: 24
                implicitWidth: 28
                padding: 0
                onClicked: filterMenu.popup(0, height)
                background: Rectangle {
                    color: sceneFilter.hovered ? "#2a2d2e" : "transparent"
                    border.color: "#3c3c3c"
                    radius: 3
                }
                contentItem: Image {
                    fillMode: Image.Pad
                    horizontalAlignment: Image.AlignHCenter
                    verticalAlignment: Image.AlignVCenter
                    smooth: true
                    sourceSize.width: 16
                    sourceSize.height: 16
                    source: "image://phicon/filter?color=%23cccccc"
                }
                Menu {
                    id: filterMenu
                    Instantiator {
                        id: filterItems
                        model: ["All Scenes", "Object Scenes", "Graph Scenes", "Active Scene", "Bound to Selection"]
                        delegate: MenuItem {
                            text: modelData
                            checkable: true
                            checked: outlinerModel.sceneFilter === index
                            onTriggered: outlinerModel.sceneFilter = index
                        }
                        onObjectAdded: (index, object) => filterMenu.insertItem(index, object)
                        onObjectRemoved: (index, object) => filterMenu.removeItem(object)
                    }
                }
            }
        }

        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true

            TreeView {
                id: treeView
                anchors.fill: parent
                model: outlinerModel
                clip: true
                interactive: !outlinerPanel.draggingNode
                reuseItems: false

                selectionModel: ItemSelectionModel {
                    id: selModel
                    model: outlinerModel
                }

                delegate: Item {
                    implicitWidth: treeView.width
                    implicitHeight: 24
                    required property TreeView treeView
                    required property bool expanded
                    required property bool hasChildren
                    required property int depth
                    required property int row
                    readonly property var nodeIndex: treeView.index(row, 0)
                    readonly property bool selected: treeView.currentRow === row
                    readonly property bool isScene: model.itemKind === "scene"
                    readonly property bool canDrag: model.movable === true

                    function dropMode(y) {
                        if (y < implicitHeight * 0.15)
                            return "before"
                        if (y > implicitHeight * 0.85)
                            return "after"
                        return "child"
                    }

                    Drag.active: nodeMouse.isDragging && canDrag
                    Drag.dragType: Drag.Automatic
                    Drag.keys: [outlinerPanel.outlinerDragKey]
                    Drag.mimeData: ({ "application/x-phantom-outliner-node": "node" })
                    Drag.supportedActions: Qt.MoveAction
                    Drag.hotSpot.x: width / 2
                    Drag.hotSpot.y: height / 2
                    Drag.onDragFinished: {
                        nodeMouse.isDragging = false
                        outlinerPanel.draggingNode = false
                        outlinerPanel.draggedIndex = undefined
                    }

                    Rectangle {
                        anchors.fill: parent
                        color: nodeMouse.isDragging ? "#3a3d41"
                             : selected ? "#094771"
                             : nodeMouse.containsMouse ? "#2a2d2e" : "transparent"
                    }

                    Image {
                        id: indicator
                        x: 4 + depth * 14
                        y: (parent.height - height) / 2
                        width: 12
                        height: 12
                        visible: hasChildren
                        smooth: true
                        sourceSize.width: 12
                        sourceSize.height: 12
                        source: "image://phicon/"
                                + (expanded ? "chevron-down" : "chevron-right")
                                + "?color=%23999999"
                    }

                    Rectangle {
                        id: typeBadge
                        x: 20 + depth * 14
                        anchors.verticalCenter: parent.verticalCenter
                        width: isScene ? 20 : 18
                        height: 16
                        radius: 3
                        color: outlinerPanel.typeBadgeColor(model.sceneType)
                        opacity: isScene ? 0.95 : 0.35
                        Image {
                            anchors.centerIn: parent
                            visible: isScene
                            width: 12
                            height: 12
                            smooth: true
                            sourceSize.width: 12
                            sourceSize.height: 12
                            source: "image://phicon/"
                                    + outlinerPanel.sceneTypeIcon(model.sceneType)
                                    + "?color=%23ffffff"
                        }
                        Text {
                            anchors.centerIn: parent
                            visible: !isScene
                            text: model.itemKind === "graphNode" ? "G" : "O"
                            color: "#ffffff"
                            font.pixelSize: 9
                            font.bold: true
                        }
                    }

                    Text {
                        anchors.left: typeBadge.right
                        anchors.leftMargin: 6
                        anchors.right: stateBadge.left
                        anchors.rightMargin: 6
                        height: parent.height
                        text: model.nodeName ?? model.display ?? ""
                        color: model.active ? "#cccccc" : "#777777"
                        font.pixelSize: 12
                        font.bold: model.activeScene === true
                        verticalAlignment: Text.AlignVCenter
                        elide: Text.ElideRight
                    }

                    Image {
                        id: stateBadge
                        anchors.right: parent.right
                        anchors.rightMargin: 8
                        anchors.verticalCenter: parent.verticalCenter
                        width: isScene ? 14 : 0
                        height: 14
                        visible: isScene
                        smooth: true
                        sourceSize.width: 14
                        sourceSize.height: 14
                        source: "image://phicon/"
                                + outlinerPanel.sceneStateIcon(model.sceneState)
                                + "?color=" + encodeURIComponent(outlinerPanel.stateColor(model.sceneState))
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
                            if (canDrag && pressed && (mouse.buttons & Qt.LeftButton) && !isDragging) {
                                var dx = mouse.x - pressPos.x
                                var dy = mouse.y - pressPos.y
                                if (dx * dx + dy * dy > 64) {
                                    outlinerPanel.draggedIndex = nodeIndex
                                    outlinerPanel.draggingNode = true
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
                            outlinerModel.selectItem(nodeIndex)
                            if (mouse.button === Qt.RightButton) {
                                nodeContextMenu.targetIndex = nodeIndex
                                nodeContextMenu.canCreate = outlinerModel.canCreateChild(nodeIndex)
                                nodeContextMenu.canDelete = outlinerModel.canDelete(nodeIndex)
                                nodeContextMenu.canSavePrefab = outlinerModel.canSavePrefab(nodeIndex)
                                nodeContextMenu.isGraphScene = outlinerModel.isGraphSceneItem(nodeIndex)
                                nodeContextMenu.popup()
                            }
                        }
                        onDoubleClicked: (mouse) => {
                            if (mouse.button === Qt.LeftButton && hasChildren)
                                treeView.toggleExpanded(row)
                        }
                    }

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
                        keys: [outlinerPanel.outlinerDragKey]
                        property real dragY: height / 2
                        readonly property string currentDropMode: dropMode(dragY)

                        onEntered: (drag) => dragY = drag.y
                        onPositionChanged: (drag) => dragY = drag.y
                        onDropped: (drop) => {
                            var sourceIndex = drop.source ? drop.source.nodeIndex
                                                          : outlinerPanel.draggedIndex
                            if (!sourceIndex)
                                return

                            var oldParentIdx = outlinerModel.parentIndex(sourceIndex)
                            var newIndex
                            var mode = dropMode(drop.y)
                            if (mode === "child") {
                                newIndex = outlinerModel.reparentNode(sourceIndex, nodeIndex)
                            } else {
                                var parentIdx = outlinerModel.parentIndex(nodeIndex)
                                var insertRow = outlinerModel.rowInParent(nodeIndex)
                                if (mode === "after")
                                    insertRow += 1
                                newIndex = outlinerModel.moveNode(sourceIndex, parentIdx, insertRow)
                            }

                            if (newIndex.valid) {
                                if (oldParentIdx.valid
                                        && outlinerModel.childCount(oldParentIdx) === 0) {
                                    var oldParentRow = treeView.rowAtIndex(oldParentIdx)
                                    if (oldParentRow >= 0)
                                        treeView.collapse(oldParentRow)
                                }
                                if (mode === "child")
                                    treeView.expand(row)
                                selModel.setCurrentIndex(newIndex, ItemSelectionModel.ClearAndSelect)
                            }
                            drop.accept(Qt.MoveAction)
                        }

                        Rectangle {
                            anchors.fill: parent
                            visible: parent.containsDrag && parent.currentDropMode === "child"
                            color: "#4ec9b0"
                            opacity: 0.10
                        }
                        Rectangle {
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            height: 2
                            visible: parent.containsDrag && parent.currentDropMode === "before"
                            color: "#4ec9b0"
                        }
                        Rectangle {
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            height: 2
                            visible: parent.containsDrag && parent.currentDropMode === "after"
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
                            outlinerPanel.prepareCreation(parentIdx)
                            var newIdx = outlinerModel.addNode(parentIdx, "Node")
                            outlinerPanel.rebuildAfterCreation(newIdx, parentIdx)
                        }
                    }
                    MenuSeparator {}
                    Instantiator {
                        id: presetItems
                        model: createMenu.targetIndex !== undefined
                               ? outlinerModel.presetCatalog(createMenu.targetIndex) : []
                        delegate: MenuItem {
                            text: modelData.name
                            onTriggered: {
                                var parentIdx = createMenu.targetIndex
                                outlinerPanel.prepareCreation(parentIdx)
                                var newIdx = outlinerModel.instantiatePreset(modelData.id, parentIdx)
                                outlinerPanel.rebuildAfterCreation(newIdx, parentIdx)
                            }
                        }
                        onObjectAdded: (index, object) => createMenu.insertItem(index + 2, object)
                        onObjectRemoved: (index, object) => createMenu.removeItem(object)
                    }
                    MenuSeparator {}
                    Instantiator {
                        id: graphItems
                        model: createMenu.targetIndex !== undefined
                               ? outlinerModel.graphNodeCatalog(createMenu.targetIndex) : []
                        delegate: MenuItem {
                            text: modelData
                            onTriggered: {
                                var parentIdx = createMenu.targetIndex
                                outlinerPanel.prepareCreation(parentIdx)
                                var newIdx = outlinerModel.addGraphNode(parentIdx, modelData)
                                outlinerPanel.rebuildAfterCreation(newIdx, parentIdx)
                            }
                        }
                        onObjectAdded: (index, object) => createMenu.insertItem(index + 3 + presetItems.count, object)
                        onObjectRemoved: (index, object) => createMenu.removeItem(object)
                    }
                    onAboutToShow: {
                        presetItems.model = outlinerModel.presetCatalog(createMenu.targetIndex)
                        graphItems.model = outlinerModel.graphNodeCatalog(createMenu.targetIndex)
                    }
                }

                Menu {
                    id: nodeContextMenu
                    property var targetIndex
                    property bool canCreate: false
                    property bool canDelete: false
                    property bool canSavePrefab: false
                    property bool isGraphScene: false

                    MenuItem {
                        visible: nodeContextMenu.canCreate
                        text: nodeContextMenu.isGraphScene ? "Add Graph Node" : "Add Object"
                        onTriggered: {
                            if (nodeContextMenu.targetIndex) {
                                createMenu.targetIndex = nodeContextMenu.targetIndex
                                createMenu.popup()
                            }
                        }
                    }
                    MenuSeparator {
                        visible: nodeContextMenu.canCreate
                                 && (nodeContextMenu.canDelete || nodeContextMenu.canSavePrefab)
                    }
                    MenuItem {
                        visible: nodeContextMenu.canDelete
                        text: "Delete"
                        onTriggered: {
                            if (nodeContextMenu.targetIndex) {
                                outlinerPanel.rememberExpandedRows()
                                outlinerPanel.preservingExpandedKeys = true
                                outlinerModel.removeNode(nodeContextMenu.targetIndex)
                                outlinerPanel.preservingExpandedKeys = false
                                selModel.clearCurrentIndex()
                                outlinerPanel.syncTreeView()
                            }
                        }
                    }
                    MenuItem {
                        visible: nodeContextMenu.canSavePrefab
                        text: "Save as Prefab"
                        onTriggered: {
                            if (nodeContextMenu.targetIndex) {
                                var path = outlinerModel.saveNodeAsPrefab(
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
                    if (filePath) {
                        var parentIdx = outlinerModel.index(-1, -1)
                        outlinerPanel.prepareCreation(parentIdx)
                        var newIdx = outlinerModel.addNodeWithSceneContainer(filePath)
                        outlinerPanel.rebuildAfterCreation(newIdx, parentIdx)
                    }
                    drop.accept()
                }
                Rectangle {
                    anchors.fill: parent
                    visible: parent.containsDrag
                    color: "#4ec9b0"
                    opacity: 0.08
                    radius: 4
                    border.color: "#4ec9b0"
                    border.width: 2
                }
            }

            DropArea {
                anchors.fill: parent
                keys: ["application/x-phantom-asset-path"]
                onDropped: (drop) => {
                    var filePath = drop.getDataAsString("application/x-phantom-asset-path")
                    if (filePath) {
                        var parentIdx = outlinerModel.index(-1, -1)
                        outlinerPanel.prepareCreation(parentIdx)
                        var newIdx = outlinerModel.addNodeWithTexture(filePath)
                        outlinerPanel.rebuildAfterCreation(newIdx, parentIdx)
                    }
                    drop.accept()
                }
                Rectangle {
                    anchors.fill: parent
                    visible: parent.containsDrag
                    color: "#4ec9b0"
                    opacity: 0.08
                    radius: 4
                    border.color: "#4ec9b0"
                    border.width: 2
                }
            }
        }
    }
}
