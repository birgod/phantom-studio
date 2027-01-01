import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import PhantomEditor

Rectangle {
    id: outlinerPanel
    color: theme.color.surface
    enabled: editorState.projectOpen
    property string draggedKey: ""
    property bool draggingNode: false
    property bool draggedIsScene: false
    property var activeNodeDropArea
    property real nodeDropLineY: 0
    property bool nodeDropLineVisible: false
    readonly property string outlinerDragKey: "application/x-phantom-outliner-node"

    // Stable key of the row currently in inline-rename mode ("" = none).
    property string renamingKey: ""
    // The name the rename opens with, read from the model by key. ⚠️ Not from
    // the delegate: right after an insert a reused delegate can still hold the
    // row that used to sit there, and committing that wrote another object's
    // name into the new node.
    property string renamingText: ""
    // renameItem() may reset the model (scene rename), which steals focus and
    // re-fires onEditingFinished; guard against the re-entrant commit.
    property bool committingRename: false
    // The row whose rename was opened by creating it: its name is part of
    // adding it (one undo step), not a rename of its own.
    property string namingKey: ""

    function beginRename(key) {
        renamingText = outlinerModel.nameOf(outlinerModel.indexForStableKey(key))
        renamingKey = key
    }

    // The renamed row is found by its key, not the delegate's row number, for
    // the same reason the text is.
    function commitRename(newName) {
        if (committingRename || renamingKey === "")
            return
        committingRename = true
        var key = renamingKey
        var naming = namingKey !== "" && namingKey === key
        renamingKey = "" // tear the editor down first
        namingKey = ""
        var index = outlinerModel.indexForStableKey(key)
        if (index.valid && newName.trim().length > 0) {
            if (naming)
                outlinerModel.nameNewItem(index, newName.trim())
            else
                outlinerModel.renameItem(index, newName.trim())
        }
        committingRename = false
    }

    function cancelRename() {
        renamingKey = ""
        namingKey = ""
    }

    // A filtered tree may not show what is about to be made, so the search
    // goes first; `index` is found again in the tree that leaves.
    function clearSearchFor(index) {
        if (searchField.text === "")
            return index
        var key = outlinerModel.stableKey(index)
        searchField.text = ""
        return key ? outlinerModel.indexForStableKey(key) : index
    }

    // Opaque cover while no project is open: a flat empty panel matching the
    // theme rather than dimmed/stale content.
    Rectangle {
        anchors.fill: parent
        z: 100
        visible: !editorState.projectOpen
        color: outlinerPanel.color
        Text { anchors.centerIn: parent; text: "No project open"
               color: theme.color.textDisabled; font.pixelSize: theme.font.size.normal }
    }

    // Restore synchronously while the reset is delivered, before the first
    // frame after it gets painted (rowsChanged alone can land in the view's
    // polish phase, flashing one collapsed frame). Connected here — after all
    // bindings evaluated — so it runs AFTER the TreeView's internal proxy has
    // processed the reset; a Connections declared above the TreeView would be
    // invoked first and restore against the stale pre-reset rows.
    Component.onCompleted: outlinerModel.modelReset.connect(() => outlinerPanel.syncTreeView())

    Connections {
        target: outlinerModel

        // Apply the pending structural rebuild now, inside the same event as
        // the model sync: the dataChanged that follows then rebinds reused
        // delegates before the next frame (otherwise the row after a removal
        // paints one stale frame).
        function onSyncCompleted() {
            treeView.forceLayout()
        }

        // The model's expansion keys were replaced (project session restore):
        // re-apply them to the freshly populated rows.
        function onExpandedKeysRestored() {
            outlinerPanel.syncTreeView()
        }

        // Another editor (e.g. the graph canvas) selected an object: mirror it
        // as the current row without reporting the already-applied selection
        // back to the shared model. Empty key clears the selection.
        function onExternalSelectionRequested(stableKey) {
            if (stableKey) {
                if (outlinerPanel.selectByStableKey(stableKey, false))
                    treeView.positionViewAtRow(treeView.currentRow, TableView.Contain)
            } else
                selModel.clearCurrentIndex()
        }

        // Native context-menu actions delegate back here so the TreeView keeps
        // ownership of expansion/selection state.
        function onRequestCreateEmpty(parent) {
            parent = outlinerPanel.clearSearchFor(parent)
            outlinerPanel.prepareCreation(parent)
            var newIdx = outlinerModel.addNode(parent, "Node")
            outlinerPanel.renameAfterCreation(newIdx, parent)
        }
        function onRequestCreatePreset(presetId, parent) {
            parent = outlinerPanel.clearSearchFor(parent)
            outlinerPanel.prepareCreation(parent)
            var newIdx = outlinerModel.instantiatePreset(presetId, parent)
            outlinerPanel.renameAfterCreation(newIdx, parent)
        }
        function onRequestDelete(index) {
            outlinerModel.removeNode(index)
            selModel.clearCurrentIndex()
            outlinerPanel.syncTreeView()
        }
        function onRequestDuplicate(index) {
            outlinerPanel.duplicateAt(index)
        }
        function onRequestCopy(index) {
            outlinerModel.copyNode(index)
        }
        function onRequestCut(index) {
            outlinerPanel.cutAt(index)
        }
        function onRequestPaste(index) {
            outlinerPanel.pasteInto(index)
        }
        function onRequestSavePrefab(index) {
            outlinerModel.saveNodeAsPrefab(index, assetModel.currentPath)
        }
        function onPrefabSaveFinished(path, saved) {
            if (saved)
                assetModel.refresh()
        }
        function onRenameRequested(index) {
            outlinerPanel.beginRename(outlinerModel.stableKey(index))
        }
    }

    function creationParentIndex() {
        return selModel.currentIndex.valid
            ? selModel.currentIndex
            : outlinerModel.index(-1, -1)
    }

    function selectByStableKey(key, reportSelection) {
        if (!key)
            return false
        syncTreeView()
        for (var row = 0; row < treeView.rows; ++row) {
            var idx = treeView.index(row, 0)
            if (outlinerModel.stableKey(idx) !== key)
                continue
            selModel.setCurrentIndex(idx, ItemSelectionModel.ClearAndSelect)
            if (reportSelection !== false)
                outlinerModel.selectItem(idx)
            return true
        }
        return false
    }

    // Shift extends the selection from the anchor, as Shift+click does.
    function selectRow(row, extend) {
        if (row < 0 || row >= treeView.rows)
            return
        var idx = treeView.index(row, 0)
        selModel.setCurrentIndex(idx, ItemSelectionModel.ClearAndSelect)
        outlinerModel.clickItem(idx, false, extend === true,
                                extend === true ? rowKeys() : [])
        treeView.positionViewAtRow(row, TableView.Contain)
    }

    // The rows in the order the tree shows them: what a Shift range spans.
    function rowKeys() {
        var keys = []
        for (var row = 0; row < treeView.rows; ++row)
            keys.push(outlinerModel.stableKey(treeView.index(row, 0)))
        return keys
    }

    function prepareCreation(parentIdx) {
        outlinerModel.setKeyExpanded(outlinerModel.stableKey(parentIdx), true)
    }

    // `selected` says the model already selected what it created (the copies
    // of a set); the row is then only made current.
    function rebuildAfterCreation(newIdx, parentIdx, selected) {
        if (!newIdx || !newIdx.valid)
            return
        var newKey = outlinerModel.stableKey(newIdx)
        var currentParentIdx = outlinerModel.parentIndex(newIdx)
        outlinerModel.setKeyExpanded(outlinerModel.stableKey(currentParentIdx), true)
        outlinerModel.rebuild()
        if (!selectByStableKey(newKey, selected !== true))
            syncTreeView()
    }

    // A new node is selected (and so active) and its name opens for editing,
    // so it can be named in the same gesture. Escape keeps the default name.
    function renameAfterCreation(newIdx, parentIdx) {
        if (!newIdx || !newIdx.valid)
            return
        // Taken before the rebuild, which may replace the item behind newIdx.
        var key = outlinerModel.stableKey(newIdx)
        rebuildAfterCreation(newIdx, parentIdx)
        for (var row = 0; row < treeView.rows; ++row) {
            if (outlinerModel.stableKey(treeView.index(row, 0)) === key) {
                treeView.positionViewAtRow(row, TableView.Contain)
                break
            }
        }
        beginRename(key)
        namingKey = key
    }

    // The copies land as new rows, so reuse the creation bookkeeping: expand
    // their parent, rebuild, and make the last copy the current row.
    function duplicateAt(index) {
        var newIdx = outlinerModel.duplicateNode(index)
        rebuildAfterCreation(newIdx, outlinerModel.parentIndex(index), true)
    }

    function pasteInto(index) {
        index = clearSearchFor(index)
        prepareCreation(index)
        var newIdx = outlinerModel.pasteNode(index)
        rebuildAfterCreation(newIdx, index, true)
    }

    function cutAt(index) {
        if (outlinerModel.cutNode(index)) {
            selModel.clearCurrentIndex()
            syncTreeView()
        }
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
                if (key && outlinerModel.isKeyExpanded(key) && !treeView.isExpanded(row)) {
                    treeView.expand(row)
                    // Expanding shifts later rows but treeView.rows lags until
                    // the next layout; sync it so this loop reaches them.
                    treeView.forceLayout()
                    changed = true
                }
            }
        }
    }

    property bool _restoring: false
    function syncTreeView() {
        if (_restoring)
            return
        _restoring = true
        if (treeView.forceLayout)
            treeView.forceLayout()
        restoreExpandedRows()
        _restoring = false
    }

    function typeBadgeColor(sceneType) {
        if (sceneType === "3D")
            return theme.color.sceneType.scene3d
        if (sceneType === "2D")
            return theme.color.sceneType.scene2d
        if (sceneType === "Composite")
            return theme.color.sceneType.sceneComposite
        if (sceneType === "Graph")
            return theme.color.sceneType.graph
        return theme.color.sceneType.unknown
    }

    function sceneTypeIcon(sceneType) {
        if (sceneType === "3D")
            return "cube"
        if (sceneType === "2D")
            return "square-rotated"
        if (sceneType === "Composite")
            return "square"
        if (sceneType === "Graph")
            return "binary-tree"
        return ""
    }

    function itemIcon(itemKind, sceneType) {
        if (itemKind === "scene")
            return sceneTypeIcon(sceneType)
        if (itemKind === "node")
            return sceneType === "3D" ? "box"
                 : sceneType === "2D" ? "square-rotated" : "rectangle"
        if (itemKind === "graphNode")
            return "point"
        return ""
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 4
        spacing: 4

        RowLayout {
            Layout.fillWidth: true
            spacing: 4
            PhTextField {
                id: searchField
                Layout.fillWidth: true
                implicitHeight: 24
                placeholderText: "Search"
                rightPadding: 24
                onTextChanged: outlinerModel.searchText = text
                PhToolTip { text: qsTr("Search by name, type or tag; \"tag:enemy\" finds only the nodes with that tag") }

                PhIcon {
                    anchors.right: parent.right
                    anchors.rightMargin: 6
                    anchors.verticalCenter: parent.verticalCenter
                    name: "search"
                    color: theme.color.iconMuted
                    size: 14
                }
            }
            PhToolButton {
                id: sceneFilter
                implicitHeight: 24
                implicitWidth: 28
                padding: 0
                onClicked: outlinerModel.showFilterMenu()
                background: Rectangle {
                    color: sceneFilter.hovered ? theme.color.rowHover : "transparent"
                    border.color: theme.color.border
                    radius: 3
                }
                iconName: "filter"
            }
        }

        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true

            PhTreeView {
                id: treeView
                anchors.fill: parent
                model: outlinerModel
                clip: true
                interactive: !outlinerPanel.draggingNode
                focus: true
                // Drive arrow-key navigation ourselves so Left/Right collapse
                // and expand the current row instead of moving the column.
                keyNavigationEnabled: false

                Keys.onPressed: (event) => {
                    var row = treeView.currentRow
                    if (row < 0)
                        return
                    var idx = treeView.index(row, 0)
                    if (event.modifiers & Qt.ControlModifier) {
                        switch (event.key) {
                        case Qt.Key_D:
                            outlinerPanel.duplicateAt(idx)
                            event.accepted = true
                            return
                        case Qt.Key_C:
                            outlinerModel.copyNode(idx)
                            event.accepted = true
                            return
                        case Qt.Key_X:
                            outlinerPanel.cutAt(idx)
                            event.accepted = true
                            return
                        case Qt.Key_V:
                            outlinerPanel.pasteInto(idx)
                            event.accepted = true
                            return
                        case Qt.Key_A:
                            outlinerModel.selectAllIn(idx)
                            event.accepted = true
                            return
                        }
                    }
                    switch (event.key) {
                    case Qt.Key_Down:
                        outlinerPanel.selectRow(row + 1, (event.modifiers & Qt.ShiftModifier) !== 0)
                        event.accepted = true
                        break
                    case Qt.Key_Up:
                        outlinerPanel.selectRow(row - 1, (event.modifiers & Qt.ShiftModifier) !== 0)
                        event.accepted = true
                        break
                    case Qt.Key_Delete:
                    case Qt.Key_Backspace:
                        if (outlinerModel.canDelete(idx)) {
                            outlinerModel.removeNode(idx)
                            selModel.clearCurrentIndex()
                            outlinerPanel.syncTreeView()
                        }
                        event.accepted = true
                        break
                    case Qt.Key_Right:
                        treeView.expand(row)
                        event.accepted = true
                        break
                    case Qt.Key_Left:
                        treeView.collapse(row)
                        event.accepted = true
                        break
                    }
                }
                // Pool and rebind delegates instead of destroying them on
                // structural changes: recreated Images reload provider icons
                // asynchronously (one blank frame), reused ones don't.
                reuseItems: true

                // Track expansion continuously by stable key (user clicks and
                // programmatic restores alike). Granular model updates keep
                // expansion by themselves; the keys are re-applied only after
                // the full resets (search/filter changes) via the modelReset
                // connection below — forcing a re-sync from rowsChanged would
                // run mid-insert/remove and paint a half-updated layout.
                onExpanded: (row, depth) => {
                    var key = outlinerModel.stableKey(treeView.index(row, 0))
                    outlinerModel.setKeyExpanded(key, true)
                }
                onCollapsed: (row, recursive) => {
                    var key = outlinerModel.stableKey(treeView.index(row, 0))
                    outlinerModel.setKeyExpanded(key, false)
                }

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
                    // Asked at the moment of use, never cached: a binding on `row`
                    // does not re-run when the row keeps its number but the item
                    // behind it is replaced (a node moved under a sibling), and
                    // the stale index points at a freed item.
                    function nodeIndex() { return treeView.index(row, 0) }
                    readonly property string itemKey: model.stableKey
                    readonly property bool selected: model.selected === true
                    readonly property bool isScene: model.itemKind === "scene"
                    // Scenes drag to reorder; nodes drag to reparent/move.
                    readonly property bool canDrag: model.movable === true || isScene
                    readonly property bool isRenaming:
                        outlinerPanel.renamingKey !== ""
                        && outlinerPanel.renamingKey === model.stableKey
                    // Only spatial nodes carry an active/inactive toggle.
                    readonly property bool hasActiveToggle: model.itemKind === "node"
                    // Every scene object can be edit-locked; scenes cannot.
                    readonly property bool hasLockToggle: !isScene
                    readonly property bool lockedSelf: model.locked === true
                    readonly property bool lockedHier: model.lockedInHierarchy === true
                    // Locked through a parent: shown but not directly togglable.
                    readonly property bool inheritedLock: lockedHier && !lockedSelf
                    // An asset drag is on that this row would not take: it
                    // steps back, so the rows that would stand out.
                    readonly property bool dropDimmed: editor.activeDrag !== ""
                                                       && !assetDrop.available
                                                       && !assetDrop.acceptable
                    readonly property real dropOpacity: dropDimmed ? 0.4 : 1.0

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
                    Drag.mimeData: ({ "application/x-phantom-outliner-node": itemKey })
                    Drag.supportedActions: Qt.MoveAction
                    Drag.hotSpot.x: width / 2
                    Drag.hotSpot.y: height / 2
                    Drag.onDragFinished: {
                        outlinerPanel.draggingNode = false
                        outlinerPanel.draggedKey = ""
                        outlinerPanel.draggedIsScene = false
                        outlinerPanel.activeNodeDropArea = undefined
                        outlinerPanel.nodeDropLineVisible = false
                        Qt.callLater(function() { nodeMouse.isDragging = false })
                    }

                    Rectangle {
                        anchors.fill: parent
                        color: nodeMouse.isDragging ? theme.color.rowDragging
                             : selected ? theme.color.selection
                             : nodeMouse.containsMouse ? theme.color.rowHover : "transparent"
                    }

                    PhIcon {
                        id: indicator
                        x: 4 + depth * 14
                        y: (parent.height - height) / 2
                        visible: hasChildren
                        name: expanded ? "chevron-down" : "chevron-right"
                        color: theme.color.textMuted
                        size: 12
                    }

                    PhRoundedFill {
                        id: typeBadge
                        x: 20 + depth * 14
                        anchors.verticalCenter: parent.verticalCenter
                        width: isScene ? 20 : 18
                        height: 16
                        radius: 3
                        color: outlinerPanel.typeBadgeColor(model.sceneType)
                        opacity: (isScene ? 0.95 : 0.35) * dropOpacity
                        PhIcon {
                            anchors.centerIn: parent
                            name: outlinerPanel.itemIcon(model.itemKind, model.sceneType)
                            color: "#ffffff"
                            size: 12
                        }
                    }

                    Loader {
                        id: nameLoader
                        anchors.left: typeBadge.right
                        anchors.leftMargin: 6
                        anchors.right: parent.right
                        anchors.rightMargin: isScene ? 70
                                           : tagLabel.visible ? 50 + tagIcon.width + 6
                                           : hasActiveToggle ? 28 : 8
                        anchors.verticalCenter: parent.verticalCenter
                        height: parent.height
                        opacity: dropOpacity
                        readonly property string displayName:
                            model.nodeName ?? model.display ?? ""
                        sourceComponent: isRenaming ? renameField : nameLabel

                        Component {
                            id: nameLabel
                            Text {
                                text: nameLoader.displayName
                                // A model's own steps back behind what a
                                // person put there.
                                color: !model.active ? theme.color.textFaint
                                     : model.ofModel ? theme.color.textMuted
                                     : theme.color.text
                                font.pixelSize: theme.font.size.medium
                                verticalAlignment: Text.AlignVCenter
                                elide: Text.ElideRight
                            }
                        }

                        Component {
                            id: renameField
                            PhTextField {
                                font.pixelSize: theme.font.size.medium
                                color: theme.color.text
                                implicitHeight: 20
                                leftPadding: 3
                                background: Rectangle { color: theme.color.field.backgroundFlat; radius: theme.metric.radiusSmall }
                                // Assigned once, not bound: a late model update
                                // must not overwrite what is being typed.
                                Component.onCompleted: {
                                    text = outlinerPanel.renamingText
                                    selectAll()
                                    forceActiveFocus()
                                }
                                onEditingFinished: outlinerPanel.commitRename(text)
                                Keys.onEscapePressed: outlinerPanel.cancelRename()
                            }
                        }
                    }

                    // The tag, between the name and the lock: its icon always,
                    // the word in what room the name leaves it. A click on it
                    // (nodeMouse) shows only the nodes that have it.
                    Item {
                        id: tagLabel
                        readonly property string tag: model.tag ?? ""
                        readonly property real room: parent.width - 50 - nameLoader.x
                                                     - nameLoader.implicitWidth - 8
                        readonly property string filter: "tag:" + tag
                        readonly property bool hasRoom: room >= 36
                        readonly property bool hovered: visible && nodeMouse.containsMouse
                                                        && holds(nodeMouse.mouseX)
                        // By type: a tag may be called as something every
                        // object of the language has ("constructor").
                        readonly property var given: editor.tagColors?.all[tag]
                        readonly property color plain: hovered ? theme.color.text
                                                               : theme.color.textFaint
                        // As tall as the row, and a little wider than it is
                        // drawn: the icon alone is small to hit.
                        function holds(rowX) {
                            return visible && rowX >= x - 4 && rowX <= x + width + 2
                        }
                        function toggleFilter() {
                            searchField.text = searchField.text === filter ? "" : filter
                        }
                        visible: tag !== "" && !isRenaming
                        anchors { right: parent.right; rightMargin: 50
                                  verticalCenter: parent.verticalCenter }
                        width: hasRoom ? Math.min(room, 14 + Math.ceil(tagText.implicitWidth))
                                       : tagIcon.width
                        height: tagText.implicitHeight
                        opacity: dropOpacity
                        PhIcon {
                            id: tagIcon
                            anchors.verticalCenter: parent.verticalCenter
                            objectName: "tagIcon"
                            name: "tag"; size: 11
                            color: typeof tagLabel.given === "string" ? tagLabel.given
                                                                      : tagLabel.plain
                        }
                        Text {
                            id: tagText
                            objectName: "tagText"
                            anchors { left: tagIcon.right; leftMargin: 3; right: parent.right }
                            visible: tagLabel.hasRoom
                            text: tagLabel.tag
                            textFormat: Text.PlainText
                            elide: Text.ElideRight
                            color: tagLabel.plain
                            font.pixelSize: theme.font.size.small
                        }
                        PhToolTip {
                            hovered: tagLabel.hovered
                            when: !nodeMouse.pressed
                            textFormat: Text.PlainText
                            text: searchField.text === tagLabel.filter
                                  ? qsTr("Show every node again")
                                  : qsTr("Tag: %1\nClick to show only the nodes with it").arg(tagLabel.tag)
                        }
                    }

                    // Per-scene playback controls (Play/Pause · Stop · Step).
                    PhPlaybackBar {
                        id: playbackBar
                        z: 20
                        anchors.right: parent.right
                        anchors.rightMargin: 6
                        anchors.verticalCenter: parent.verticalCenter
                        visible: isScene && model.sceneState !== "Model"
                        iconSize: 12
                        running: model.sceneState === "Running"
                        paused: model.sceneState === "Paused"
                        onPlayPauseClicked: running ? outlinerModel.pauseScene(nodeIndex())
                                                    : outlinerModel.startScene(nodeIndex())
                        onStopClicked: outlinerModel.stopScene(nodeIndex())
                        onStepClicked: outlinerModel.stepScene(nodeIndex())
                    }

                    // Lock toggle: flips the object's edit lock through the
                    // model. Inherited locks are shown but cannot be toggled
                    // here (unlock the locking ancestor instead).
                    MouseArea {
                        id: lockToggle
                        z: 20
                        anchors.right: parent.right
                        anchors.rightMargin: 26
                        anchors.verticalCenter: parent.verticalCenter
                        width: 20
                        height: parent.height
                        visible: hasLockToggle
                        enabled: hasLockToggle && !inheritedLock
                        hoverEnabled: true
                        opacity: (containsMouse || nodeMouse.containsMouse
                                  || lockedHier) ? 1.0 : 0.0
                        onClicked: model.locked = !model.locked
                        PhIcon {
                            anchors.centerIn: parent
                            name: lockedHier ? "lock" : "lock-open"
                            color: inheritedLock ? theme.color.textDisabled
                                 : lockedSelf ? theme.color.warning
                                 : lockToggle.containsMouse ? theme.color.textBright
                                                            : theme.color.textMuted
                            size: 14
                        }
                    }

                    // Eye toggle: flips the node's `active` property through the
                    // model (command server), so the inspector stays in sync.
                    MouseArea {
                        id: eyeToggle
                        z: 20
                        anchors.right: parent.right
                        anchors.rightMargin: 4
                        anchors.verticalCenter: parent.verticalCenter
                        width: 20
                        height: parent.height
                        visible: hasActiveToggle
                        enabled: hasActiveToggle
                        hoverEnabled: true
                        // Show only on hover or when inactive, so active rows
                        // stay uncluttered (Blender/Unity convention).
                        opacity: (containsMouse || nodeMouse.containsMouse
                                  || !model.active) ? 1.0 : 0.0
                        onClicked: model.active = !model.active
                        PhIcon {
                            anchors.centerIn: parent
                            name: model.active ? "eye" : "eye-off"
                            color: !model.active ? theme.color.iconMuted
                                 : eyeToggle.containsMouse ? theme.color.textBright
                                                           : theme.color.iconActive
                            size: 14
                        }
                    }

                    MouseArea {
                        id: nodeMouse
                        z: 5
                        anchors.fill: parent
                        // Yield to the inline rename field for click/cursor input.
                        enabled: !isRenaming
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
                                    outlinerPanel.draggedKey = itemKey
                                    outlinerPanel.draggedIsScene = isScene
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
                            treeView.forceActiveFocus()
                            if (mouse.button === Qt.RightButton) {
                                // The menu acts on the selection the row is
                                // part of; another row is picked on its own.
                                if (!selected) {
                                    selModel.setCurrentIndex(nodeIndex(), ItemSelectionModel.ClearAndSelect)
                                    outlinerModel.selectItem(nodeIndex())
                                }
                                outlinerModel.showContextMenu(nodeIndex())
                                return
                            }
                            if (mouse.modifiers === Qt.NoModifier && tagLabel.holds(mouse.x)) {
                                tagLabel.toggleFilter()
                                return
                            }
                            const range = (mouse.modifiers & Qt.ShiftModifier) !== 0
                            selModel.setCurrentIndex(nodeIndex(), ItemSelectionModel.ClearAndSelect)
                            outlinerModel.clickItem(nodeIndex(),
                                                    (mouse.modifiers & Qt.ControlModifier) !== 0,
                                                    range,
                                                    range ? outlinerPanel.rowKeys() : [])
                        }
                        onDoubleClicked: (mouse) => {
                            if (mouse.button !== Qt.LeftButton || tagLabel.holds(mouse.x))
                                return
                            // Graph nodes focus/frame in the graph canvas;
                            // other items keep the expand-toggle behavior.
                            if (model.itemKind === "graphNode")
                                outlinerModel.activateItem(nodeIndex())
                            else if (hasChildren)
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
                        id: nodeDropArea
                        anchors.fill: parent
                        z: 10
                        keys: [outlinerPanel.outlinerDragKey]
                        property real dragY: height / 2
                        // Scene drag onto another scene is a 2-way reorder (no
                        // nesting), so collapse the middle "child" band away.
                        readonly property bool sceneReorder:
                            outlinerPanel.draggedIsScene && isScene
                        readonly property string currentDropMode:
                            sceneReorder ? (dragY >= height / 2 ? "after" : "before")
                                         : dropMode(dragY)

                        function updateDropIndicator() {
                            outlinerPanel.activeNodeDropArea = nodeDropArea
                            if (currentDropMode === "child") {
                                outlinerPanel.nodeDropLineVisible = false
                                return
                            }
                            var edgeY = currentDropMode === "before" ? 0 : height
                            outlinerPanel.nodeDropLineY =
                                nodeDropArea.mapToItem(treeView, 0, edgeY).y
                            outlinerPanel.nodeDropLineVisible = true
                        }

                        onEntered: (drag) => {
                            dragY = drag.y
                            updateDropIndicator()
                        }
                        onPositionChanged: (drag) => {
                            dragY = drag.y
                            updateDropIndicator()
                        }
                        onExited: {
                            if (outlinerPanel.activeNodeDropArea === nodeDropArea) {
                                outlinerPanel.activeNodeDropArea = undefined
                                outlinerPanel.nodeDropLineVisible = false
                            }
                        }
                        onDropped: (drop) => {
                            outlinerPanel.activeNodeDropArea = undefined
                            outlinerPanel.nodeDropLineVisible = false
                            var sourceKey = outlinerPanel.draggedKey
                            if (!sourceKey)
                                sourceKey = drop.getDataAsString(
                                    outlinerPanel.outlinerDragKey)
                            var sourceIndex = outlinerModel.indexForStableKey(
                                sourceKey)
                            var targetIndex = outlinerModel.indexForStableKey(itemKey)
                            if (!sourceIndex.valid || !targetIndex.valid)
                                return

                            // A scene source only reorders relative to another
                            // scene; never let it fall through to node reparent.
                            var sourceIsScene = sourceKey.indexOf("scene:") === 0
                            if (sourceIsScene) {
                                if (isScene && sourceKey !== itemKey) {
                                    outlinerModel.reorderScene(
                                        sourceIndex, targetIndex,
                                        currentDropMode === "after")
                                    drop.accept(Qt.MoveAction)
                                }
                                return
                            }

                            var oldParentIdx = outlinerModel.parentIndex(sourceIndex)
                            var newIndex
                            var mode = currentDropMode
                            if (mode === "child") {
                                newIndex = outlinerModel.reparentNode(sourceIndex, targetIndex)
                            } else {
                                var parentIdx = outlinerModel.parentIndex(targetIndex)
                                var insertRow = outlinerModel.rowInParent(targetIndex)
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
                                outlinerModel.selectItem(newIndex)
                            }
                            drop.accept(Qt.MoveAction)
                        }

                        Rectangle {
                            anchors.fill: parent
                            visible: outlinerPanel.activeNodeDropArea === parent
                                     && parent.containsDrag
                                     && parent.currentDropMode === "child"
                            color: theme.color.accent
                            opacity: 0.10
                        }
                    }

                    // Asset drags land on a specific row: a scene parents at its
                    // root, a node parents under itself. The engine answers
                    // whether the drop would produce anything, so a row that
                    // would not take it is refused as it is hovered, and dims
                    // (dropDimmed) the moment the drag starts.
                    PhDropZone {
                        id: assetDrop
                        anchors.fill: parent
                        z: 11
                        // A row is too small to say why; its tint says no.
                        showAvailable: false
                        rejectText: ""
                        borderWidth: 1
                        accepts: (descriptor) => outlinerModel.canDropItem(descriptor, nodeIndex())
                        onItemDropped: (descriptor, drop) => {
                            outlinerPanel.prepareCreation(nodeIndex())
                            // The model selects what it made (all of a dragged set).
                            var newIdx = outlinerModel.dropItem(descriptor, nodeIndex())
                            outlinerPanel.rebuildAfterCreation(newIdx, nodeIndex(), true)
                            if (newIdx.valid)
                                treeView.expand(row)
                        }
                    }
                }

            }

            Rectangle {
                z: 100
                anchors.left: treeView.left
                anchors.right: treeView.right
                y: Math.max(treeView.y,
                            Math.min(treeView.y + treeView.height - height,
                                     treeView.y + outlinerPanel.nodeDropLineY
                                     - height / 2))
                height: 2
                visible: outlinerPanel.nodeDropLineVisible
                color: theme.color.accent
            }

        }
    }
}
