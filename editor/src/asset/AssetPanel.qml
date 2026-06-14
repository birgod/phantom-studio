import QtQuick
import QtQuick.Controls
import "../common/controls"
import QtQuick.Layouts

Rectangle {
    color: "#1e1e1e"
    enabled: editorState.projectOpen

    // Opaque cover while no project is open.
    Rectangle {
        anchors.fill: parent
        z: 100
        visible: !editorState.projectOpen
        color: "#1e1e1e"
        Text { anchors.centerIn: parent; text: "No project open"
               color: "#555555"; font.pixelSize: 11 }
    }

    Connections {
        target: assetModel
        function onImportFailed(message) { errorToast.show(message) }
        function onRenameRequested(row) {
            assetGrid.positionViewAtIndex(row, GridView.Contain)
            assetGrid.renamingRow = row
        }
    }

    // ── Error toast ───────────────────────────────────────────────────────────
    Rectangle {
        id: errorToast
        z: 100
        anchors { bottom: parent.bottom; horizontalCenter: parent.horizontalCenter; bottomMargin: 12 }
        width: Math.min(parent.width - 24, errorText.implicitWidth + 24)
        height: errorText.implicitHeight + 16; radius: 6
        color: "#c0392b"; opacity: 0; visible: opacity > 0

        function show(msg) { errorText.text = msg; showAnim.restart() }

        SequentialAnimation { id: showAnim
            PropertyAnimation { target: errorToast; property: "opacity"; to: 1; duration: 150 }
            PauseAnimation    { duration: 3000 }
            PropertyAnimation { target: errorToast; property: "opacity"; to: 0; duration: 300 }
        }
        Text { id: errorText; anchors.centerIn: parent; color: "white"
               font.pixelSize: 11; wrapMode: Text.WordWrap
               width: parent.width - 20; horizontalAlignment: Text.AlignHCenter }
    }

    // ── Main layout ───────────────────────────────────────────────────────────
    ColumnLayout {
        anchors.fill: parent; anchors.margins: 4; spacing: 4

        RowLayout {
            Layout.fillWidth: true
            Text { text: "Assets"; color: "#cccccc"; font.pixelSize: 12; font.bold: true }
            Text { text: assetModel.currentPath; color: "#555555"; font.pixelSize: 10
                   elide: Text.ElideLeft; Layout.fillWidth: true }
            PhToolButton { text: "+"; font.pixelSize: 12; implicitWidth: 22; implicitHeight: 22
                onClicked: assetModel.showCreateAssetMenu()
            }
            PhToolButton { text: "↓"; font.pixelSize: 12; implicitWidth: 22; implicitHeight: 22
                ToolTip.text: "Import file..."; ToolTip.visible: hovered; ToolTip.delay: 500
                onClicked: assetModel.importFileInteractive()
            }
            PhToolButton { text: "^"; font.pixelSize: 12; implicitWidth: 22; implicitHeight: 22; onClicked: assetModel.navigateUp() }
            PhToolButton { text: "R"; font.pixelSize: 12; implicitWidth: 22; implicitHeight: 22; onClicked: assetModel.refresh() }
        }

        Item {
            Layout.fillWidth: true; Layout.fillHeight: true

            GridView {
                id: assetGrid
                anchors.fill: parent
                model: assetModel; cellWidth: 80; cellHeight: 68; clip: true

                property int renamingRow: -1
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
                    width: 76; height: 64
                    color: (assetModel.selectedRow === index && !model.isDirectory) ? "#1a3a4a"
                         : rma.containsMouse ? "#2a2d2e" : "transparent"
                    border.color: (assetModel.selectedRow === index && !model.isDirectory) ? "#4ec9b0" : "transparent"
                    border.width: 1
                    radius: 3

                    readonly property bool isRenaming: assetGrid.renamingRow === index
                                                       && model.assetType !== "parent"
                    readonly property string displayName: model.fileName ?? ""
                    // "3D" | "2D" | "Graph" | "" — drives the scene icons,
                    // shared with the outliner badges. Uses the raw reflected
                    // type name (assetType is the coarse display category).
                    readonly property string sceneKind:
                        assetModel.sceneKind(model.typeName ?? "")
                    readonly property bool isFont: model.assetType === "font"
                    readonly property bool isTexture: assetModel.isTextureType(model.assetType)
                    readonly property bool isModel: model.assetType === "scene3d"
                    readonly property bool isMesh: model.assetType === "mesh3d"
                    readonly property bool isMaterial: model.assetType === "material"
                    readonly property bool isParent: model.assetType === "parent"
                    // Model containers are navigable (isDirectory) but should
                    // not present as plain folders.
                    readonly property bool isFolder: model.isDirectory === true
                                                     && !isModel && !isParent

                    Drag.active: rma.isDragging
                    Drag.dragType: Drag.Automatic
                    // One key per type so stacked DropAreas dispatch correctly:
                    // textures -> asset-path, models/meshes -> scene-container.
                    Drag.mimeData: assetModel.isTextureType(model.assetType)
                        ? ({ "application/x-phantom-asset-path": model.filePath ?? "" })
                        : ({ "application/x-phantom-scene-container-path": model.filePath ?? "" })
                    Drag.hotSpot.x: width / 2
                    Drag.hotSpot.y: height / 2

                    Column {
                        anchors.centerIn: parent; spacing: 3
                        Rectangle {
                            anchors.horizontalCenter: parent.horizontalCenter
                            width: 44; height: 36; radius: 3
                            color: isParent                                      ? "#3a3a3a"
                                 : isModel                                       ? "#4ec9b0"
                                 : model.isDirectory                             ? "#569cd6"
                                 : model.assetType === "mesh3d"                  ? "#7aa2f7"
                                 : model.assetType === "prefab"                  ? "#b5cea8"
                                 : assetModel.isTextureType(model.assetType)    ? "#ce9178"
                                 : isFont                                       ? "#d7ba7d"
                                 : sceneKind === "3D"                           ? "#569cd6"
                                 : sceneKind === "2D"                           ? "#4ec9b0"
                                 : sceneKind === "Graph"                        ? "#c586c0"
                                 : assetModel.isSceneType(model.assetType)      ? "#dcdcaa"
                                 : model.assetType === "material"               ? "#f0a070"
                                 : model.assetType === "shader"                 ? "#c586c0" : "#666666"
                            clip: true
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
                            Image {
                                anchors.centerIn: parent
                                visible: (sceneKind !== "" || isFont || isTexture || isModel
                                          || isMesh || isMaterial || isFolder || isParent)
                                         && (model.thumbnailUrl ?? "").length === 0
                                smooth: true
                                sourceSize: Qt.size(20, 20)
                                source: isParent  ? "image://phicon/folder-up?color=%23888888"
                                      : isFont    ? "image://phicon/typography?color=%23ffffff"
                                      : isTexture ? "image://phicon/photo?color=%23ffffff"
                                      : isModel   ? "image://phicon/package?color=%23ffffff"
                                      : isMesh    ? "image://phicon/vector-triangle?color=%23ffffff"
                                      : isMaterial ? "image://phicon/sphere?color=%23ffffff"
                                      : isFolder  ? "image://phicon/folder?color=%23ffffff"
                                      : sceneKind === "" ? ""
                                      : "image://phicon/" + (sceneKind === "3D" ? "cube"
                                                           : sceneKind === "2D" ? "square"
                                                           : "binary-tree") + "?color=%23ffffff"
                            }
                            Text { anchors.centerIn: parent
                                   visible: (model.thumbnailUrl ?? "").length === 0 && sceneKind === ""
                                            && !isFont && !isTexture && !isModel && !isMesh
                                            && !isMaterial && !isFolder && !isParent
                                   text: model.assetType === "prefab"               ? "PRE"
                                       : assetModel.isSceneType(model.assetType)   ? "SCN"
                                       : model.assetType === "shader"              ? "SHD" : "FILE"
                                   color: "#1e1e1e"
                                   font.pixelSize: 8; font.bold: true }
                        }

                        // ── Inline rename editor / label ──────────────────────
                        Loader {
                            anchors.horizontalCenter: parent.horizontalCenter
                            width: 68
                            sourceComponent: isRenaming ? renameField : nameLabel

                            Component {
                                id: nameLabel
                                Text {
                                    width: 68; text: assetDelegate.displayName
                                    color: model.isLoaded ? "#4ec9b0" : "#999999"
                                    font.pixelSize: 10; elide: Text.ElideMiddle
                                    horizontalAlignment: Text.AlignHCenter
                                }
                            }

                            Component {
                                id: renameField
                                PhTextField {
                                    width: 68
                                    text: assetDelegate.displayName
                                    font.pixelSize: 10
                                    color: "#cccccc"
                                    horizontalAlignment: Text.AlignHCenter
                                    background: Rectangle { color: "#3c3c3c"; radius: 2 }
                                    Component.onCompleted: { selectAll(); forceActiveFocus() }
                                    onEditingFinished: assetGrid.commitRename(index, text)
                                    Keys.onEscapePressed: assetGrid.renamingRow = -1
                                }
                            }
                        }
                    }

                    MouseArea { id: rma; anchors.fill: parent; hoverEnabled: true
                        acceptedButtons: Qt.LeftButton | Qt.RightButton
                        property point pressPos
                        property bool isDragging: false

                        onPressed: (mouse) => {
                            pressPos = Qt.point(mouse.x, mouse.y)
                            isDragging = false
                        }
                        onPositionChanged: (mouse) => {
                            if (pressed && !isDragging &&
                                    (model.assetType === "scene3d" || model.assetType === "mesh3d"
                                     || model.assetType === "prefab"
                                     || assetModel.isTextureType(model.assetType))) {
                                var dx = mouse.x - pressPos.x
                                var dy = mouse.y - pressPos.y
                                if (dx * dx + dy * dy > 64)
                                    isDragging = true
                            }
                        }
                        onReleased: { isDragging = false }

                        onClicked: (mouse) => {
                            if (assetGrid.renamingRow >= 0) {
                                assetGrid.renamingRow = -1
                                return
                            }
                            if (mouse.button === Qt.RightButton) {
                                const isParent = model.assetType === "parent"
                                assetModel.showContextMenu(isParent ? -1 : index)
                            } else {
                                if (!model.isDirectory || model.assetType === "scene3d")
                                    assetModel.selectAsset(index)
                            }
                        }
                        onDoubleClicked: (mouse) => {
                            if (model.isDirectory)
                                assetModel.navigateInto(index)
                            else if (assetModel.isSceneType(model.assetType))
                                assetModel.activateScene(index)
                            else if (model.assetType !== "scene3d")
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

            // Drop zone
            DropArea {
                anchors.fill: parent
                keys: ["text/uri-list"]
                onDropped: (drop) => {
                    var urls = []
                    for (var i = 0; i < drop.urls.length; i++)
                        urls.push(drop.urls[i].toString())
                    assetModel.importWithDialog(urls)
                }
                Rectangle {
                    anchors.fill: parent; visible: parent.containsDrag
                    color: "#4ec9b0"; opacity: 0.08; radius: 4
                    border.color: "#4ec9b0"; border.width: 2
                }
                Text {
                    anchors.centerIn: parent; visible: parent.containsDrag
                    text: "Drop to import"; color: "#4ec9b0"
                    font.pixelSize: 14; font.bold: true
                }
            }
        }
    }
}
