import QtQuick
import QtQuick.Controls
import PhantomEditor
import QtQuick.Layouts

Rectangle {
    id: assetPanel
    color: theme.color.background
    enabled: editorState.projectOpen

    // ── View-morph state ──────────────────────────────────────────────────────
    // A single slider (assetModel.viewZoom, persisted) morphs the content area
    // between a project-wide expandable tree (left) and a large-thumbnail grid
    // of the current folder (right). The two ends show different data sets, so
    // the *view type* switches at a threshold. Grid cells interpolate above
    // that point; PhTreeView supplies the shared editor tree-row height.
    readonly property real zoom: assetModel.viewZoom
    readonly property var origin: assetModel.selectedOrigin
    readonly property real treeThreshold: 0.12
    // An asset shown on request from somewhere else (a component's script
    // reference, say). The model has already selected it; each view still has
    // to bring it into sight and put its own cursor on it.
    Connections {
        target: assetModel
        function onAssetRevealed(path, row) {
            if (assetPanel.gridMode) {
                if (row >= 0) {
                    assetGrid.currentIndex = row
                    assetGrid.positionViewAtIndex(row, GridView.Contain)
                }
                assetGrid.forceActiveFocus()
                return
            }
            var index = assetTreeModel.indexForPath(path)
            if (!index.valid)
                return
            // Every folder above it has to be open before the row exists.
            var ancestors = []
            for (var p = assetTreeModel.parentOf(index); p.valid;
                 p = assetTreeModel.parentOf(p))
                ancestors.unshift(p)
            for (var i = 0; i < ancestors.length; ++i)
                assetTree.expand(assetTree.rowAtIndex(ancestors[i]))
            assetTree.forceLayout()
            // The panel's own select, not just the selection model: the tree's
            // highlight is drawn from selectedTreePath, so setting the cursor
            // alone marks nothing.
            assetPanel.selectTreeRow(assetTree.rowAtIndex(index))
            assetTree.forceActiveFocus()
        }
    }

    readonly property bool gridMode: zoom >= treeThreshold
    readonly property real gridT: gridMode ? (zoom - treeThreshold) / (1.0 - treeThreshold) : 0
    function lerp(a, b, t) { return a + (b - a) * t }

    readonly property int cellW: Math.round(lerp(64, 130, gridT))
    readonly property int cellH: Math.round(cellW * 0.86)

    // On a mode switch, hand keyboard focus to the revealed view so arrow keys
    // work without a click first. Entering grid mode also syncs the grid's
    // folder to the current tree selection (the one place the grid follows the
    // tree — see selectTreeRow).
    onGridModeChanged: {
        if (gridMode) {
            if (selectedTreePath.length > 0)
                assetModel.revealPath(selectedTreePath)
            assetGrid.forceActiveFocus()
        } else {
            // The tree may have been reset while hidden; re-apply its shape now
            // that it lays out again.
            restoreTreeExpansion()
            assetTree.forceActiveFocus()
        }
    }

    // Re-apply expansion after every model reset (refresh). Connected here —
    // after the TreeView's own internal reset handler — so we restore against
    // the freshly rebuilt rows, not the stale pre-reset ones.
    Component.onCompleted: {
        assetTreeModel.modelReset.connect(() => assetPanel.restoreTreeExpansion())
        assetTreeModel.expandedPathsRestored.connect(() => assetPanel.restoreTreeExpansion())
    }

    Timer {
        id: searchDebounce
        interval: 150
        onTriggered: assetModel.searchText = searchField.text
    }

    // Path of the row right-clicked in the tree, and the row currently being
    // inline-renamed there ("" = none).
    property string selectedTreePath: ""
    property string renamingPath: ""
    property bool committingTreeRename: false

    function commitTreeRename(path, newName) {
        if (committingTreeRename)
            return
        committingTreeRename = true
        renamingPath = ""
        if (newName.trim().length > 0)
            assetModel.renameByPath(path, newName.trim())
        committingTreeRename = false
    }

    // Move the tree's keyboard cursor to `row` and scroll it into view. Uses a
    // lightweight inspector-only selection — it must NOT navigate the grid's
    // list model here, or the resulting model reset corrupts the tree's own
    // row tracking during rapid arrow navigation. The grid is synced to the
    // tree selection lazily, when the slider crosses into grid mode.
    function selectTreeRow(row, extend) {
        if (row < 0 || row >= assetTree.rows)
            return
        var idx = assetTree.index(row, 0)
        treeSel.setCurrentIndex(idx, ItemSelectionModel.ClearAndSelect)
        var path = assetTreeModel.pathAt(idx)
        selectedTreePath = path
        assetTree.positionViewAtRow(row, TableView.Contain)
        if (extend === true)
            assetModel.clickPath(path, false, true, treeRowPaths())
        else
            assetModel.previewSelectPath(path)
    }

    // The tree's rows in the order shown: what a Shift range spans there.
    function treeRowPaths() {
        var paths = []
        for (var r = 0; r < assetTree.rows; ++r)
            paths.push(assetTreeModel.pathAt(assetTree.index(r, 0)))
        return paths
    }

    function isPathSelected(path) {
        return path !== "" && assetModel.selectedPaths.indexOf(path) >= 0
    }

    // Cut and waiting for a paste: drawn faded, as a file manager does.
    function isPathCut(path) {
        return path !== "" && assetModel.cutPaths.indexOf(path) >= 0
    }

    // Holds something its file does not: saving the project would write it.
    function isPathModified(path) {
        return assetModel.modifiedPaths.length > 0 && assetModel.isPathModified(path)
    }

    // Delete deletes the selection (after asking).
    function deleteSelection() {
        if (assetModel.selectedPaths.length > 0)
            assetModel.deleteInteractive(assetModel.selectedPaths[0])
    }

    // Ctrl+C / Ctrl+X / Ctrl+D act on the selection; Ctrl+V pastes into
    // `pasteTarget`'s folder (empty: the folder the grid shows). Shared by both
    // views' key handlers.
    function handleClipboardKey(event, pasteTarget) {
        if (!(event.modifiers & Qt.ControlModifier))
            return false
        switch (event.key) {
        case Qt.Key_C:
            assetModel.copyToClipboard("")
            break
        case Qt.Key_X:
            assetModel.cutToClipboard("")
            break
        case Qt.Key_D:
            assetModel.duplicate("")
            break
        case Qt.Key_V:
            assetModel.pasteFromClipboard(pasteTarget)
            break
        default:
            return false
        }
        event.accepted = true
        return true
    }

    // ── Expansion persistence ─────────────────────────────────────────────────
    // Folders are tracked by absolute path (stable across refresh) so a rename/
    // create/delete/import — each of which rebuilds the model — keeps the tree's
    // open/closed shape instead of collapsing it. The model also carries those
    // paths into the project session so the same shape survives a restart.
    property bool _restoringTree: false

    function rememberExpanded(row, open) {
        var p = assetTreeModel.pathAt(assetTree.index(row, 0))
        if (!p)
            return
        assetTreeModel.setPathExpanded(p, open)
    }

    // Re-expand every row whose path was open, then restore the selected row.
    // Expanding shifts later rows but TreeView.rows lags until forceLayout, so
    // we loop until no further row needs expanding (same approach as outliner).
    function restoreTreeExpansion() {
        if (_restoringTree)
            return
        _restoringTree = true
        if (assetTree.forceLayout)
            assetTree.forceLayout()
        // While searching, reveal every match by expanding all folders;
        // otherwise restore only the user's saved expansion (by path).
        var searching = assetModel.searchText.length > 0
        var changed = true
        var guard = 0
        while (changed && guard < 128) {
            changed = false
            guard += 1
            for (var row = 0; row < assetTree.rows; ++row) {
                if (assetTree.isExpanded(row))
                    continue
                var p = assetTreeModel.pathAt(assetTree.index(row, 0))
                if (searching || (p && assetTreeModel.isPathExpanded(p))) {
                    assetTree.expand(row)
                    assetTree.forceLayout()
                    changed = true
                }
            }
        }
        // Reselect the previously current row so keyboard nav continues from it.
        if (selectedTreePath.length > 0) {
            for (var r = 0; r < assetTree.rows; ++r) {
                if (assetTreeModel.pathAt(assetTree.index(r, 0)) === selectedTreePath) {
                    treeSel.setCurrentIndex(assetTree.index(r, 0),
                                            ItemSelectionModel.ClearAndSelect)
                    break
                }
            }
        }
        _restoringTree = false
    }

    // Expand a path's ancestors and select it, so a just-created item (possibly
    // inside a collapsed folder) becomes visible for inline rename.
    function revealInTree(path) {
        var idx = assetTreeModel.indexForPath(path)
        if (!idx.valid)
            return
        assetTree.expandToIndex(idx)
        if (assetTree.forceLayout)
            assetTree.forceLayout()
        var row = assetTree.rowAtIndex(idx)
        if (row >= 0) {
            selectedTreePath = path
            treeSel.setCurrentIndex(idx, ItemSelectionModel.ClearAndSelect)
            assetTree.positionViewAtRow(row, TableView.Contain)
        }
    }

    // ── Shared icon/color helpers (used by both the grid and tree delegates) ──
    // Icon, colour and badge come from the model, which resolves them from the
    // asset type's declared metadata (PhAssetTypeDesc). No type branching here.
    function swatchColor(m) { return m.iconColor ?? theme.color.textDisabled }
    function iconName(m)    { return m.icon ?? "" }
    function badgeText(m)   { return m.badge ?? "FILE" }

    // On the swatch of its type, which is as dark in every theme.
    function iconColor(m) {
        return m.assetType === "parent" ? "#888888" : "#ffffff"
    }

    // Plain folders and the ".." parent entry are not draggable; assets and
    // resource containers are.
    function isDraggable(m) {
        return m.assetType !== "parent" && (!m.isDirectory || m.isContainer)
    }

    // ── Dragging out ──────────────────────────────────────────────────────────
    // What is being dragged stays faded where it came from until the drag
    // ends, and a card with its thumbnail and name follows the cursor -- the
    // two ways a drag says it is one.
    property var draggingPaths: []
    function isPathDragging(path) {
        return draggingPaths.length > 0 && draggingPaths.indexOf(path) >= 0
    }

    // Arm `delegate` (a tree row or grid cell, which carry `dragDescriptor`
    // and `dragPreview` for their Drag) to carry `m` out: the whole selection
    // when it is part of one, else it alone. Called just before Drag.active
    // turns on, since both are read as the drag starts.
    function prepareDrag(m, delegate) {
        var path = m.filePath ?? ""
        var descriptor = assetModel.dragFor(path, m.typeName ?? "", assetModel.selectedPaths)
        var parsed = JSON.parse(descriptor)
        delegate.dragDescriptor = descriptor
        delegate.dragPreview = editor.dragPreview({
            title: m.fileName ?? "",
            count: parsed.items ? parsed.items.length : 1,
            icon: iconName(m),
            color: String(swatchColor(m)),
            thumbnail: m.thumbnailUrl ?? ""
        })
        draggingPaths = isPathSelected(path)
            ? Array.prototype.slice.call(assetModel.selectedPaths) : [path]
    }

    function finishDrag() {
        draggingPaths = []
        editor.endDrag()
    }

    // ── Files dropped in from the desktop ─────────────────────────────────────
    // A row (or a grid folder) takes them into its folder: the folder itself,
    // or the one an asset row is in. Empty space takes them into the tree's
    // root, or the folder the grid shows. While a drop is held over one, that
    // folder and everything shown in it light up and the bar at the bottom
    // names it, so where the files go is never a guess.
    property string importTarget: ""
    property var importOwner: null

    // The folder empty space stands for.
    function fallbackImportPath() {
        return gridMode ? "" : assetModel.rootPath
    }

    function beginImportHover(owner, path) {
        importTarget = assetModel.importDirFor(path)
        importOwner = owner
    }

    // Only the zone that set it clears it: leaving one row and entering the
    // next can arrive in either order.
    function endImportHover(owner) {
        if (importOwner !== owner)
            return
        importTarget = ""
        importOwner = null
    }

    function isInImportTarget(path) {
        return importTarget !== "" && path !== ""
               && (path === importTarget || path.startsWith(importTarget + "/"))
    }

    function importDropped(drop, path) {
        var urls = []
        for (var i = 0; i < drop.urls.length; i++)
            urls.push(drop.urls[i].toString())
        var dir = assetModel.importDirFor(path)
        importTarget = ""
        importOwner = null
        // Deferred past the drop: the dialog is modal, and the drag source
        // (Explorer) stays blocked until the drop returns.
        Qt.callLater(() => assetModel.importInto(urls, dir))
    }

    // Opaque cover while no project is open.
    Rectangle {
        anchors.fill: parent
        z: 100
        visible: !editorState.projectOpen
        color: theme.color.background
        Text { anchors.centerIn: parent; text: "No project open"
               color: theme.color.textDisabled; font.pixelSize: theme.font.size.normal }
    }

    Connections {
        target: assetModel
        function onImportFailed(message) { errorToast.show(message) }
        function onRenameRequested(row) {
            assetGrid.positionViewAtIndex(row, GridView.Contain)
            assetGrid.renamingRow = row
        }
        function onRenameRequestedPath(path) {
            assetPanel.revealInTree(path)
            assetPanel.renamingPath = path
        }
        // New item: inline-rename it in whichever view is showing.
        function onCreatedItem(path, row) {
            if (assetPanel.gridMode) {
                assetGrid.positionViewAtIndex(row, GridView.Contain)
                assetGrid.renamingRow = row
            } else {
                assetPanel.revealInTree(path)
                assetPanel.renamingPath = path
            }
        }
        // Pasted: the model already selected it; bring it into sight.
        function onPastedItem(path, row) {
            if (assetPanel.gridMode) {
                if (row >= 0) {
                    assetGrid.currentIndex = row
                    assetGrid.positionViewAtIndex(row, GridView.Contain)
                }
            } else {
                assetPanel.revealInTree(path)
            }
        }
    }

    // ── Error toast ───────────────────────────────────────────────────────────
    Rectangle {
        id: errorToast
        z: 100
        anchors { bottom: parent.bottom; horizontalCenter: parent.horizontalCenter; bottomMargin: 40 }
        width: Math.min(parent.width - 24, errorText.implicitWidth + 24)
        height: errorText.implicitHeight + 16; radius: 6
        color: theme.color.dangerBackground; opacity: 0; visible: opacity > 0

        function show(msg) { errorText.text = msg; showAnim.restart() }

        SequentialAnimation { id: showAnim
            PropertyAnimation { target: errorToast; property: "opacity"; to: 1; duration: 150 }
            PauseAnimation    { duration: 3000 }
            PropertyAnimation { target: errorToast; property: "opacity"; to: 0; duration: 300 }
        }
        Text { id: errorText; anchors.centerIn: parent; color: "white"
               font.pixelSize: theme.font.size.normal; wrapMode: Text.WordWrap
               width: parent.width - 20; horizontalAlignment: Text.AlignHCenter }
    }

    // ── Main layout ───────────────────────────────────────────────────────────
    ColumnLayout {
        anchors.fill: parent; anchors.margins: 4; spacing: 4

        RowLayout {
            Layout.fillWidth: true
            PhTextField {
                id: searchField
                Layout.fillWidth: true
                implicitHeight: 24
                placeholderText: "Search"
                rightPadding: 24
                // Debounced: each keystroke restarts the timer; the model
                // rebuild (which prunes to matches) runs once typing settles.
                onTextChanged: searchDebounce.restart()
                PhIcon {
                    anchors.right: parent.right
                    anchors.rightMargin: 6
                    anchors.verticalCenter: parent.verticalCenter
                    name: "search"
                    color: theme.color.iconMuted
                    size: 14
                }
            }
        }

        Item {
            Layout.fillWidth: true; Layout.fillHeight: true

            // ── Tree view (slider left of threshold) ──────────────────────────
            PhTreeView {
                id: assetTree
                anchors.fill: parent
                visible: !assetPanel.gridMode
                model: assetTreeModel
                clip: true
                reuseItems: true
                // Drive arrow keys ourselves: Up/Down move the cursor, Left/
                // Right collapse/expand, Enter opens (mirrors the outliner).
                keyNavigationEnabled: false

                selectionModel: ItemSelectionModel {
                    id: treeSel
                    model: assetTreeModel
                }

                // Track expansion by path (skip our own restore passes).
                onExpanded: (row) => {
                    if (!assetPanel._restoringTree)
                        assetPanel.rememberExpanded(row, true)
                }
                onCollapsed: (row) => {
                    if (!assetPanel._restoringTree)
                        assetPanel.rememberExpanded(row, false)
                }

                Keys.onPressed: (event) => {
                    // Before the cursor check: a paste needs no row.
                    if (assetPanel.handleClipboardKey(event, assetPanel.selectedTreePath))
                        return
                    var row = assetTree.currentRow
                    // Nothing focused yet: first arrow/Enter lands on row 0.
                    if (row < 0) {
                        switch (event.key) {
                        case Qt.Key_Down:
                        case Qt.Key_Up:
                        case Qt.Key_Right:
                        case Qt.Key_Left:
                        case Qt.Key_Return:
                        case Qt.Key_Enter:
                            assetPanel.selectTreeRow(0)
                            event.accepted = true
                            return
                        default:
                            return
                        }
                    }
                    var idx = assetTree.index(row, 0)
                    var isDir = assetTreeModel.isDirAt(idx)
                    var isOpen = assetTree.isExpanded(row)
                    var extend = (event.modifiers & Qt.ShiftModifier) !== 0
                    switch (event.key) {
                    case Qt.Key_Down:
                        assetPanel.selectTreeRow(row + 1, extend)
                        event.accepted = true
                        break
                    case Qt.Key_Up:
                        assetPanel.selectTreeRow(row - 1, extend)
                        event.accepted = true
                        break
                    case Qt.Key_Delete:
                        assetPanel.deleteSelection()
                        event.accepted = true
                        break
                    case Qt.Key_Right:
                        // Collapsed folder -> expand; expanded -> step into the
                        // first child (the next visible row).
                        if (isDir && !isOpen)
                            assetTree.expand(row)
                        else if (isDir && isOpen)
                            assetPanel.selectTreeRow(row + 1)
                        event.accepted = true
                        break
                    case Qt.Key_Left:
                        // Expanded folder -> collapse; otherwise jump to parent.
                        if (isDir && isOpen) {
                            assetTree.collapse(row)
                        } else {
                            var prow = assetTree.rowAtIndex(assetTreeModel.parentOf(idx))
                            if (prow >= 0)
                                assetPanel.selectTreeRow(prow)
                        }
                        event.accepted = true
                        break
                    case Qt.Key_Return:
                    case Qt.Key_Enter:
                        if (isDir)
                            assetTree.toggleExpanded(row)
                        else
                            assetModel.openOrActivatePath(assetTreeModel.pathAt(idx))
                        event.accepted = true
                        break
                    }
                }

                delegate: Item {
                    id: treeDelegate
                    implicitWidth: assetTree.width
                    implicitHeight: assetTree.itemHeight
                    required property TreeView treeView
                    required property bool expanded
                    required property bool hasChildren
                    required property int depth
                    required property int row
                    readonly property var nodeIndex: treeView.index(row, 0)
                    readonly property bool selected: assetPanel.isPathSelected(model.filePath ?? "")
                    readonly property real contentOpacity:
                        assetPanel.isPathCut(model.filePath ?? "")
                        || assetPanel.isPathDragging(model.filePath ?? "") ? 0.45 : 1
                    // Not "" to "": see the grid's.
                    readonly property bool isRenaming: assetPanel.renamingPath !== ""
                                                       && assetPanel.renamingPath === model.filePath
                                                       && model.assetType !== "parent"

                    // Set by assetPanel.prepareDrag as the drag begins.
                    property string dragDescriptor: ""
                    property string dragPreview: ""
                    Drag.active: treeMouse.isDragging
                    Drag.dragType: Drag.Automatic
                    // An asset dropped anywhere adds something; it never moves
                    // the file, so the cursor says copy.
                    Drag.supportedActions: Qt.CopyAction
                    Drag.proposedAction: Qt.CopyAction
                    Drag.mimeData: ({ "application/x-phantom-dragitem": treeDelegate.dragDescriptor })
                    Drag.imageSource: treeDelegate.dragPreview
                    // The card hangs below-right of the pointer, clear of it.
                    Drag.hotSpot.x: -16
                    Drag.hotSpot.y: -16
                    Drag.onDragStarted: editor.beginDrag(treeDelegate.dragDescriptor)
                    // isDragging stays set until the next press: cleared here,
                    // a drag cancelled with Esc while the button is still down
                    // would start again on the next move.
                    Drag.onDragFinished: assetPanel.finishDrag()

                    Rectangle {
                        anchors.fill: parent
                        color: selected ? theme.color.selection
                             : treeMouse.containsMouse ? theme.color.rowHover : "transparent"
                    }

                    // Files held over this folder, or over something in it:
                    // the folder's own row is framed, its contents tinted.
                    Rectangle {
                        anchors.fill: parent
                        visible: assetPanel.isInImportTarget(model.filePath ?? "")
                        color: theme.color.drop.acceptFill
                        border.color: theme.color.drop.accept
                        border.width: (model.filePath ?? "") === assetPanel.importTarget ? 1 : 0
                    }

                    // Expand/collapse chevron.
                    PhIcon {
                        id: chevron
                        x: 4 + depth * 14
                        anchors.verticalCenter: parent.verticalCenter
                        visible: hasChildren
                        name: expanded ? "chevron-down" : "chevron-right"
                        color: theme.color.textMuted
                        size: 12
                    }

                    // Type swatch + icon (mirrors the grid's swatch, scaled down).
                    PhRoundedFill {
                        id: treeSwatch
                        x: 20 + depth * 14
                        anchors.verticalCenter: parent.verticalCenter
                        width: model.isScene ? 20 : 18
                        height: 16
                        radius: 3
                        opacity: treeDelegate.contentOpacity
                        color: assetPanel.swatchColor(model)
                        Image {
                            anchors.fill: parent
                            source: model.thumbnailUrl ?? ""
                            visible: source.toString().length > 0
                            fillMode: Image.PreserveAspectFit
                            asynchronous: true
                            cache: true
                        }
                        PhIcon {
                            anchors.centerIn: parent
                            visible: (model.thumbnailUrl ?? "").length === 0
                                     && assetPanel.iconName(model) !== ""
                            name: assetPanel.iconName(model)
                            color: assetPanel.iconColor(model)
                            size: 12
                        }
                        // Only the badge can outgrow the swatch, so only it is
                        // clipped. A clip on the swatch itself gives every row
                        // a clip of its own, and rows that do not share a clip
                        // cannot be drawn in one batch: the tree then costs a
                        // batch per icon, each one its own set of GPU buffers.
                        Item {
                            anchors.fill: parent
                            clip: true
                            visible: (model.thumbnailUrl ?? "").length === 0
                                     && assetPanel.iconName(model) === ""
                            Text {
                                anchors.centerIn: parent
                                text: assetPanel.badgeText(model)
                                color: theme.color.background; font.pixelSize: theme.font.size.tiny - 2; font.bold: true
                            }
                        }
                    }

                    // Unsaved, said the way a document's tab says it.
                    Rectangle {
                        id: treeModifiedMark
                        anchors.right: parent.right
                        anchors.rightMargin: 8
                        anchors.verticalCenter: parent.verticalCenter
                        width: 6; height: 6; radius: 3
                        visible: assetPanel.isPathModified(model.filePath ?? "")
                        color: theme.color.modified
                    }

                    Loader {
                        anchors.left: treeSwatch.right
                        anchors.leftMargin: 6
                        anchors.right: treeModifiedMark.visible ? treeModifiedMark.left : parent.right
                        anchors.rightMargin: treeModifiedMark.visible ? 6 : 8
                        anchors.verticalCenter: parent.verticalCenter
                        height: parent.height
                        opacity: treeDelegate.contentOpacity
                        sourceComponent: treeDelegate.isRenaming ? treeRenameField : treeNameLabel

                        Component {
                            id: treeNameLabel
                            Text {
                                text: model.fileName ?? ""
                                color: model.isLoaded ? theme.color.accent : theme.color.text
                                font.pixelSize: theme.font.size.medium
                                verticalAlignment: Text.AlignVCenter
                                elide: Text.ElideRight
                            }
                        }
                        Component {
                            id: treeRenameField
                            PhTextField {
                                text: model.fileName ?? ""
                                font.pixelSize: theme.font.size.medium
                                color: theme.color.text
                                implicitHeight: 20
                                leftPadding: 3
                                background: Rectangle { color: theme.color.field.backgroundFlat; radius: theme.metric.radiusSmall }
                                Component.onCompleted: { selectAll(); forceActiveFocus() }
                                onEditingFinished: assetPanel.commitTreeRename(model.filePath ?? "", text)
                                Keys.onEscapePressed: assetPanel.renamingPath = ""
                            }
                        }
                    }

                    MouseArea {
                        id: treeMouse
                        anchors.fill: parent
                        enabled: !treeDelegate.isRenaming
                        acceptedButtons: Qt.LeftButton | Qt.RightButton
                        hoverEnabled: true
                        // The view would take the press as a flick before the
                        // drag threshold is reached, and the drag never
                        // starts (the outliner's rows do the same).
                        preventStealing: true
                        property point pressPos
                        property bool isDragging: false

                        onPressed: (mouse) => {
                            pressPos = Qt.point(mouse.x, mouse.y)
                            isDragging = false
                        }
                        onPositionChanged: (mouse) => {
                            if (pressed && !isDragging && assetPanel.isDraggable(model)) {
                                var dx = mouse.x - pressPos.x
                                var dy = mouse.y - pressPos.y
                                if (dx * dx + dy * dy > 64) {
                                    assetPanel.prepareDrag(model, treeDelegate)
                                    isDragging = true
                                }
                            }
                        }
                        onReleased: { isDragging = false }
                        onClicked: (mouse) => {
                            assetTree.forceActiveFocus()
                            const path = model.filePath ?? ""
                            assetPanel.selectedTreePath = path
                            treeSel.setCurrentIndex(nodeIndex, ItemSelectionModel.ClearAndSelect)
                            if (mouse.button === Qt.RightButton) {
                                // The menu acts on the selection the row is
                                // part of; another row is picked on its own.
                                if (!selected)
                                    assetModel.previewSelectPath(path)
                                assetModel.showContextMenuForPath(
                                    model.assetType === "parent" ? "" : path)
                                return
                            }
                            // Light selection only; the grid follows on slide.
                            const range = (mouse.modifiers & Qt.ShiftModifier) !== 0
                            assetModel.clickPath(path,
                                                 (mouse.modifiers & Qt.ControlModifier) !== 0,
                                                 range,
                                                 range ? assetPanel.treeRowPaths() : [])
                        }
                        onDoubleClicked: (mouse) => {
                            if (mouse.button !== Qt.LeftButton)
                                return
                            if (hasChildren)
                                treeView.toggleExpanded(row)
                            if (model.isDirectory)
                                return
                            if (model.isScene)
                                assetModel.activateByPath(model.filePath ?? "")
                            else if (!model.isContainer)
                                assetModel.openByPath(model.filePath ?? "")
                        }
                    }

                    // Chevron hit area (toggles without selecting).
                    MouseArea {
                        z: 2
                        x: chevron.x
                        width: chevron.width + 8
                        height: parent.height
                        visible: hasChildren
                        enabled: hasChildren
                        onClicked: treeView.toggleExpanded(row)
                    }

                    // Files from the desktop, into this row's folder. The
                    // folder shows it (above); this only says no, for a folder
                    // that cannot take them.
                    PhDropZone {
                        id: treeImportDrop
                        anchors.fill: parent
                        z: 3
                        keys: ["text/uri-list"]
                        showOverlay: rejecting
                        rejectText: ""
                        borderWidth: 1
                        accepts: () => assetModel.importDirFor(model.filePath ?? "") !== ""
                        onHoverStarted: assetPanel.beginImportHover(treeImportDrop, model.filePath ?? "")
                        onHoverEnded: assetPanel.endImportHover(treeImportDrop)
                        onItemDropped: (descriptor, drop) =>
                            assetPanel.importDropped(drop, model.filePath ?? "")
                    }
                }
            }

            // ── Grid view (slider at/above threshold) ─────────────────────────
            GridView {
                id: assetGrid
                anchors.fill: parent
                visible: assetPanel.gridMode
                model: assetModel
                cellWidth: assetPanel.cellW; cellHeight: assetPanel.cellH; clip: true
                focus: true

                // Keyboard cursor ring (distinct from the asset-selection
                // border, so folders are reachable by arrow keys too). Only
                // shown while the grid has focus.
                highlightFollowsCurrentItem: true
                highlightMoveDuration: 0
                highlight: Rectangle {
                    visible: assetGrid.activeFocus
                    color: "transparent"; radius: 3
                    border.color: theme.color.accent; border.width: 1
                }

                Keys.onPressed: (event) => {
                    if (assetPanel.handleClipboardKey(event, ""))
                        return
                    switch (event.key) {
                    case Qt.Key_Up:    assetGrid.moveCurrentIndexUp();    break
                    case Qt.Key_Down:  assetGrid.moveCurrentIndexDown();  break
                    case Qt.Key_Left:  assetGrid.moveCurrentIndexLeft();  break
                    case Qt.Key_Right: assetGrid.moveCurrentIndexRight(); break
                    case Qt.Key_Return:
                    case Qt.Key_Enter:
                        if (assetGrid.currentIndex >= 0)
                            assetModel.activateRow(assetGrid.currentIndex)
                        event.accepted = true
                        return
                    case Qt.Key_Delete:
                        assetPanel.deleteSelection()
                        event.accepted = true
                        return
                    default:
                        return
                    }
                    event.accepted = true
                    if (assetGrid.currentIndex >= 0)
                        assetModel.selectAsset(assetGrid.currentIndex)
                }

                property int renamingRow: -1
                // The view hands the keyboard to its current item whenever the
                // list is read anew, as it is right after an item was made: that
                // would take it from the name's editor and end the renaming. So
                // none is current meanwhile.
                property int renamedRow: -1
                onRenamingRowChanged: {
                    if (renamingRow >= 0) {
                        renamedRow = renamingRow
                        currentIndex = -1
                    } else {
                        // Once the editor is gone, or it would be told that it
                        // lost the keyboard, and commit what Escape dropped.
                        Qt.callLater(standOnRenamed)
                    }
                }
                function standOnRenamed() {
                    if (renamingRow < 0 && currentIndex < 0)
                        currentIndex = Math.min(renamedRow, count - 1)
                }
                // renameItem() resets the model, which steals focus from the
                // edit field and re-fires onEditingFinished — guard against the
                // re-entrant commit (a nested model reset crashes the view).
                property bool committingRename: false

                function commitRename(row, newName) {
                    if (committingRename)
                        return
                    committingRename = true
                    renamingRow = -1 // tear the editor down first
                    if (newName.trim().length > 0)
                        assetModel.renameItem(row, newName.trim())
                    committingRename = false
                }

                delegate: Rectangle {
                    id: assetDelegate
                    width: assetPanel.cellW - 4; height: assetPanel.cellH - 4
                    readonly property bool selected: model.assetType !== "parent"
                                                     && assetPanel.isPathSelected(model.filePath ?? "")
                    // Files from the desktop held over this folder (or "..").
                    readonly property bool importTarget: gridImportDrop.enabled
                        && (model.filePath ?? "") === assetPanel.importTarget
                    color: importTarget ? theme.color.drop.acceptFill
                         : selected ? theme.color.selectionSoft
                         : rma.containsMouse ? theme.color.rowHover : "transparent"
                    border.color: importTarget ? theme.color.drop.accept
                                : selected ? theme.color.accent : "transparent"
                    border.width: 1
                    radius: 3

                    // An item being made has no row yet, which reads -1 as no
                    // renaming does: each one then opened its name's editor for
                    // a moment, which took the focus from the search field.
                    readonly property bool isRenaming: index >= 0
                                                       && assetGrid.renamingRow === index
                                                       && model.assetType !== "parent"
                    readonly property string displayName: model.fileName ?? ""
                    readonly property string icon: assetPanel.iconName(model)

                    // Every asset drags as the same unified descriptor; the drop
                    // target decides what it becomes (see PhEditor.dragKey /
                    // PhDropServer). Set by assetPanel.prepareDrag; see the
                    // tree row for the rest.
                    property string dragDescriptor: ""
                    property string dragPreview: ""
                    Drag.active: rma.isDragging
                    Drag.dragType: Drag.Automatic
                    Drag.supportedActions: Qt.CopyAction
                    Drag.proposedAction: Qt.CopyAction
                    Drag.mimeData: ({ "application/x-phantom-dragitem": assetDelegate.dragDescriptor })
                    Drag.imageSource: assetDelegate.dragPreview
                    Drag.hotSpot.x: -16
                    Drag.hotSpot.y: -16
                    Drag.onDragStarted: editor.beginDrag(assetDelegate.dragDescriptor)
                    Drag.onDragFinished: assetPanel.finishDrag()

                    Column {
                        anchors.centerIn: parent; spacing: 3
                        opacity: assetPanel.isPathCut(model.filePath ?? "")
                                 || assetPanel.isPathDragging(model.filePath ?? "") ? 0.45 : 1
                        Rectangle {
                            anchors.horizontalCenter: parent.horizontalCenter
                            width: Math.round(assetPanel.cellW * 0.56)
                            height: Math.round(assetPanel.cellH * 0.55)
                            radius: 3
                            color: assetPanel.swatchColor(model)
                            Image {
                                anchors.fill: parent
                                source: model.thumbnailUrl ?? ""
                                visible: source.toString().length > 0
                                fillMode: Image.PreserveAspectFit
                                asynchronous: true
                                cache: true
                            }
                            // Typed assets: icon when no thumbnail is available
                            // (shared with the outliner's scene icons).
                            PhIcon {
                                anchors.centerIn: parent
                                visible: assetDelegate.icon !== ""
                                         && (model.thumbnailUrl ?? "").length === 0
                                name: assetDelegate.icon
                                color: assetPanel.iconColor(model)
                                size: Math.round(assetPanel.cellW * 0.26)
                            }
                            PhLicenseBadge {
                                objectName: "licenseBadge"
                                margin: 2
                                license: model.license ?? ""
                                isRestricted: model.isRestricted ?? false
                            }
                            // Unsaved: a mark on the corner, outside the
                            // picture so no thumbnail can hide it.
                            Rectangle {
                                anchors.right: parent.right
                                anchors.top: parent.top
                                anchors.rightMargin: -3
                                anchors.topMargin: -3
                                width: 9; height: 9; radius: 4.5
                                visible: assetPanel.isPathModified(model.filePath ?? "")
                                color: theme.color.modified
                                border.color: theme.color.background
                                border.width: 1.5
                            }
                            // Clipped on its own, not with the swatch: see the
                            // tree's badge.
                            Item {
                                anchors.fill: parent
                                clip: true
                                visible: (model.thumbnailUrl ?? "").length === 0
                                         && assetDelegate.icon === ""
                                Text { anchors.centerIn: parent
                                       text: assetPanel.badgeText(model)
                                       color: theme.color.background
                                       font.pixelSize: theme.font.size.tiny - 1; font.bold: true }
                            }
                        }

                        // ── Inline rename editor / label ──────────────────────
                        Loader {
                            anchors.horizontalCenter: parent.horizontalCenter
                            width: assetPanel.cellW - 8
                            sourceComponent: isRenaming ? renameField : nameLabel

                            Component {
                                id: nameLabel
                                Text {
                                    width: assetPanel.cellW - 8; text: assetDelegate.displayName
                                    color: model.isLoaded ? theme.color.accent : theme.color.textSubtle
                                    font.pixelSize: Math.round(assetPanel.lerp(9, 11, assetPanel.gridT))
                                    elide: Text.ElideMiddle
                                    horizontalAlignment: Text.AlignHCenter
                                }
                            }

                            Component {
                                id: renameField
                                PhTextField {
                                    width: assetPanel.cellW - 8
                                    text: assetDelegate.displayName
                                    font.pixelSize: theme.font.size.small
                                    color: theme.color.text
                                    horizontalAlignment: Text.AlignHCenter
                                    background: Rectangle { color: theme.color.field.backgroundFlat; radius: theme.metric.radiusSmall }
                                    Component.onCompleted: { selectAll(); forceActiveFocus() }
                                    onEditingFinished: assetGrid.commitRename(index, text)
                                    Keys.onEscapePressed: assetGrid.renamingRow = -1
                                }
                            }
                        }
                    }

                    // A folder (or "..") takes files from the desktop into
                    // itself; any other cell leaves them to the grid around
                    // it, which is the folder shown.
                    PhDropZone {
                        id: gridImportDrop
                        anchors.fill: parent
                        z: 3
                        enabled: model.assetType === "directory"
                                 || model.assetType === "parent"
                        keys: ["text/uri-list"]
                        showOverlay: rejecting
                        rejectText: ""
                        radius: 3
                        borderWidth: 1
                        accepts: () => assetModel.importDirFor(model.filePath ?? "") !== ""
                        onHoverStarted: assetPanel.beginImportHover(gridImportDrop, model.filePath ?? "")
                        onHoverEnded: assetPanel.endImportHover(gridImportDrop)
                        onItemDropped: (descriptor, drop) =>
                            assetPanel.importDropped(drop, model.filePath ?? "")
                    }

                    MouseArea { id: rma; anchors.fill: parent; hoverEnabled: true
                        acceptedButtons: Qt.LeftButton | Qt.RightButton
                        // As the tree's rows: a flick must not take the drag.
                        preventStealing: true
                        property point pressPos
                        property bool isDragging: false

                        onPressed: (mouse) => {
                            pressPos = Qt.point(mouse.x, mouse.y)
                            isDragging = false
                        }
                        onPositionChanged: (mouse) => {
                            if (pressed && !isDragging && assetPanel.isDraggable(model)) {
                                var dx = mouse.x - pressPos.x
                                var dy = mouse.y - pressPos.y
                                if (dx * dx + dy * dy > 64) {
                                    assetPanel.prepareDrag(model, assetDelegate)
                                    isDragging = true
                                }
                            }
                        }
                        onReleased: { isDragging = false }

                        onClicked: (mouse) => {
                            assetGrid.forceActiveFocus()
                            assetGrid.currentIndex = index
                            if (assetGrid.renamingRow >= 0) {
                                assetGrid.renamingRow = -1
                                return
                            }
                            const isParent = model.assetType === "parent"
                            const path = model.filePath ?? ""
                            if (mouse.button === Qt.RightButton) {
                                // The menu acts on the selection the item is
                                // part of; another item is picked on its own.
                                if (!isParent && !assetPanel.isPathSelected(path))
                                    assetModel.clickPath(path, false, false, [])
                                assetModel.showContextMenu(isParent ? -1 : index)
                            } else if (!isParent) {
                                const range = (mouse.modifiers & Qt.ShiftModifier) !== 0
                                assetModel.clickPath(path,
                                                     (mouse.modifiers & Qt.ControlModifier) !== 0,
                                                     range,
                                                     range ? assetModel.folderPaths() : [])
                            }
                        }
                        onDoubleClicked: (mouse) => {
                            if (model.isDirectory)
                                assetModel.navigateInto(index)
                            else if (model.isScene)
                                assetModel.activateScene(index)
                            else if (!model.isContainer)
                                assetModel.openAsset(model.filePath)
                        }
                    }
                }
            }

            // Right-click on empty area
            MouseArea {
                anchors.fill: parent
                acceptedButtons: Qt.RightButton
                z: -1
                onClicked: (mouse) => assetModel.showContextMenu(-1)
            }

            // Files from the desktop dropped on empty space: into the tree's
            // root, or the folder the grid shows. Under the views, so the
            // rows and folders over it take theirs first.
            PhDropZone {
                id: panelImportDrop
                anchors.fill: parent
                z: -1
                keys: ["text/uri-list"]
                radius: 4
                // In the tree, the root's rows light up instead.
                showOverlay: assetPanel.gridMode || rejecting
                fillOnAccept: false
                acceptText: ""
                rejectText: qsTr("Plugin assets are read-only")
                accepts: () => assetModel.importDirFor(assetPanel.fallbackImportPath()) !== ""
                onHoverStarted: assetPanel.beginImportHover(panelImportDrop,
                                                            assetPanel.fallbackImportPath())
                onHoverEnded: assetPanel.endImportHover(panelImportDrop)
                onItemDropped: (descriptor, drop) =>
                    assetPanel.importDropped(drop, assetPanel.fallbackImportPath())
            }

            // Where the files held over the panel will go, by name.
            Rectangle {
                id: importBar
                z: 10
                visible: assetPanel.importTarget !== ""
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.bottom: parent.bottom
                anchors.bottomMargin: 8
                width: Math.min(parent.width - 16, importRow.implicitWidth + 24)
                height: importRow.implicitHeight + 12
                radius: height / 2
                color: theme.color.drop.label
                border.color: theme.color.drop.accept
                border.width: 1

                Row {
                    id: importRow
                    anchors.centerIn: parent
                    spacing: 6
                    PhIcon {
                        anchors.verticalCenter: parent.verticalCenter
                        name: "folder"
                        color: theme.color.drop.accept
                        size: 14
                    }
                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        width: Math.min(implicitWidth, importBar.parent.width - 60)
                        elide: Text.ElideMiddle
                        text: qsTr("Import into %1").arg(
                                  assetPanel.importTarget.substring(
                                      assetPanel.importTarget.lastIndexOf("/") + 1))
                        color: theme.color.drop.labelText
                        font.pixelSize: theme.font.size.medium
                        font.bold: true
                    }
                }
            }
        }

        // ── Where the selected one is from, when that is an asset site ────────
        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 4
            Layout.rightMargin: 4
            visible: assetPanel.origin.provider !== undefined
            spacing: 8

            PhLink {
                objectName: "originLicense"
                Layout.fillWidth: true
                readonly property string license: assetPanel.origin.license ?? ""
                readonly property string authors: assetPanel.origin.authors ?? ""
                text: authors === "" ? license
                    : license === "" ? qsTr("By %1").arg(authors)
                                     : qsTr("%1, by %2").arg(license).arg(authors)
                url: assetPanel.origin.licenseUrl ?? ""
                onOpened: url => assetModel.openLink(url)
            }
            PhLink {
                objectName: "originPage"
                visible: url !== ""
                restColor: theme.color.accent
                isExternal: true
                text: qsTr("View on %1").arg(assetPanel.origin.provider ?? "")
                url: assetPanel.origin.url ?? ""
                onOpened: url => assetModel.openLink(url)
            }
        }

        // ── Bottom toolbar: create / import + view-morph slider ───────────────
        RowLayout {
            Layout.fillWidth: true
            spacing: 4

            PhToolButton { iconName: "plus"; implicitWidth: 22; implicitHeight: 22
                toolTip: "New asset..."
                // In tree mode create into the selected folder (or the selected
                // asset's folder); in grid mode use the displayed folder.
                onClicked: assetModel.showCreateAssetMenu(
                               assetPanel.gridMode ? "" : assetPanel.selectedTreePath)
            }
            PhToolButton { iconName: "file-import"; implicitWidth: 22; implicitHeight: 22
                toolTip: "Import file..."
                onClicked: assetModel.importFileInteractive()
            }

            // Sort: shows the current criterion + direction, opens the menu.
            PhToolButton {
                readonly property var keyNames: ["Name", "Type", "Date"]
                text: keyNames[assetModel.sortKey] ?? "Name"
                iconName: assetModel.sortAscending ? "sort-ascending" : "sort-descending"
                font.pixelSize: theme.font.size.small; implicitHeight: 22
                toolTip: "Sort"
                onClicked: assetModel.showSortMenu()
            }

            Item { Layout.fillWidth: true }

            PhIcon {
                opacity: assetPanel.gridMode ? 0.5 : 1.0
                name: "sitemap"
                color: theme.color.iconActive
                size: 14
            }
            PhSlider {
                id: zoomSlider
                objectName: "zoom"
                Layout.preferredWidth: 120
                Layout.fillWidth: true // as far as there is room
                Layout.minimumWidth: 40; Layout.maximumWidth: 120
                implicitHeight: 22
                from: 0.0; to: 1.0
                value: assetModel.viewZoom
                onMoved: assetModel.viewZoom = value
            }
            PhIcon {
                opacity: assetPanel.gridMode ? 1.0 : 0.5
                name: "layout-board-split"
                color: theme.color.iconActive
                size: 14
            }
        }
    }
}
