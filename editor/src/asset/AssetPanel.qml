import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs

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

    // ── Native file picker ────────────────────────────────────────────────────
    FileDialog {
        id: filePickerDialog
        title: "Import Asset"
        fileMode: FileDialog.OpenFiles
        nameFilters: [
            "All supported (*.png *.jpg *.jpeg *.bmp *.tga *.glb *.gltf *.fbx *.obj)",
            "Images (*.png *.jpg *.jpeg *.bmp *.tga)",
            "3D Models (*.glb *.gltf *.fbx *.obj)"
        ]
        onAccepted: {
            var urls = []
            for (var i = 0; i < selectedFiles.length; i++)
                urls.push(selectedFiles[i].toString())
            assetModel.importWithDialog(urls)
        }
    }

    // ── Create asset type picker ──────────────────────────────────────────────
    Menu {
        id: typePickerMenu
        property var types: []
        Instantiator {
            model: typePickerMenu.types
            delegate: MenuItem {
                text: modelData
                onTriggered: {
                    nameDialog.selectedType = modelData
                    const defaultNames = { "scene": "NewScene", "PhScene3d": "NewScene" }
                    const base = defaultNames[modelData] || modelData.toLowerCase()
                    nameDialog.nameField.text = base + ".asset"
                    nameDialog.open()
                }
            }
            onObjectAdded: (index, object) => typePickerMenu.insertItem(index, object)
            onObjectRemoved: (index, object) => typePickerMenu.removeItem(object)
        }
    }

    Dialog {
        id: nameDialog
        title: "Create Asset"
        modal: true; standardButtons: Dialog.Ok | Dialog.Cancel
        anchors.centerIn: parent; width: 320

        property string selectedType: ""
        property alias nameField: nameInput

        onAccepted: {
            const fname = nameInput.text.trim()
            if (fname.length > 0) assetModel.createAsset(selectedType, fname)
        }

        ColumnLayout {
            width: parent.width; spacing: 8
            Text { text: "Type: " + nameDialog.selectedType; color: "#aaaaaa"; font.pixelSize: 11 }
            TextField {
                id: nameInput; Layout.fillWidth: true
                placeholderText: "filename.asset"; color: "#cccccc"
                background: Rectangle { color: "#3c3c3c"; radius: 3 }
            }
        }
    }

    // ── New folder dialog ─────────────────────────────────────────────────────
    Dialog {
        id: folderDialog
        title: "New Folder"
        modal: true; standardButtons: Dialog.Ok | Dialog.Cancel
        anchors.centerIn: parent; width: 280

        onAccepted: {
            const name = folderInput.text.trim()
            if (name.length > 0) assetModel.createFolder(name)
        }
        onOpened: { folderInput.text = "NewFolder"; folderInput.selectAll() }

        TextField {
            id: folderInput; width: parent.width
            placeholderText: "FolderName"; color: "#cccccc"
            background: Rectangle { color: "#3c3c3c"; radius: 3 }
        }
    }

    // ── Delete confirmation dialog ────────────────────────────────────────────
    Dialog {
        id: deleteDialog
        title: "Delete"
        modal: true; standardButtons: Dialog.Yes | Dialog.No
        anchors.centerIn: parent; width: 300

        property int targetRow: -1
        property string targetName: ""

        onAccepted: {
            if (targetRow >= 0) assetModel.deleteItem(targetRow)
        }

        Text {
            width: parent.width; wrapMode: Text.WordWrap
            text: "Delete \"" + deleteDialog.targetName + "\"?"
            color: "#cccccc"; font.pixelSize: 12
        }
    }

    // ── System font picker dialog ─────────────────────────────────────────────
    Dialog {
        id: systemFontDialog
        title: "Import System Font"
        modal: true; standardButtons: Dialog.Ok | Dialog.Cancel
        anchors.centerIn: parent; width: 360

        onOpened: {
            familyCombo.model = assetModel.systemFontFamilies()
            if (familyCombo.count > 0) familyCombo.currentIndex = 0
        }
        onAccepted: {
            if (familyCombo.currentText.length > 0)
                assetModel.importSystemFont(familyCombo.currentText,
                                            styleCombo.currentText,
                                            copyRadio.checked)
        }

        ColumnLayout {
            width: parent.width; spacing: 8
            Text { text: "Family"; color: "#aaaaaa"; font.pixelSize: 11 }
            ComboBox {
                id: familyCombo; Layout.fillWidth: true; editable: true
                onCurrentTextChanged: styleCombo.model =
                    assetModel.systemFontStyles(currentText)
            }
            Text { text: "Style"; color: "#aaaaaa"; font.pixelSize: 11 }
            ComboBox { id: styleCombo; Layout.fillWidth: true }
            RowLayout {
                spacing: 12
                RadioButton { id: copyRadio; text: "Copy into project"; checked: true }
                RadioButton { id: refRadio; text: "Reference" }
            }
        }
    }

    // ── Right-click context menu ──────────────────────────────────────────────
    Menu {
        id: contextMenu
        property int targetRow: -1
        property bool targetIsDirectory: false
        property string targetName: ""

        MenuItem {
            text: "Import File..."
            onTriggered: filePickerDialog.open()
        }
        MenuItem {
            text: "System Font..."
            onTriggered: systemFontDialog.open()
        }
        MenuSeparator {}
        MenuItem {
            text: "New Asset..."
            onTriggered: {
                typePickerMenu.types = assetModel.availableAssetTypes()
                typePickerMenu.popup()
            }
        }
        MenuItem {
            text: "New Folder..."
            onTriggered: folderDialog.open()
        }
        MenuSeparator { visible: contextMenu.targetRow >= 0 }
        MenuItem {
            visible: contextMenu.targetRow >= 0
            text: "Delete"
            onTriggered: {
                deleteDialog.targetRow  = contextMenu.targetRow
                deleteDialog.targetName = contextMenu.targetName
                deleteDialog.open()
            }
        }
    }

    // ── Main layout ───────────────────────────────────────────────────────────
    ColumnLayout {
        anchors.fill: parent; anchors.margins: 4; spacing: 4

        RowLayout {
            Layout.fillWidth: true
            Text { text: "Assets"; color: "#cccccc"; font.pixelSize: 12; font.bold: true }
            Text { text: assetModel.currentPath; color: "#555555"; font.pixelSize: 10
                   elide: Text.ElideLeft; Layout.fillWidth: true }
            ToolButton { text: "+"; implicitWidth: 22; implicitHeight: 22
                onClicked: {
                    typePickerMenu.types = assetModel.availableAssetTypes()
                    typePickerMenu.popup()
                }
            }
            ToolButton { text: "↓"; implicitWidth: 22; implicitHeight: 22
                ToolTip.text: "Import file..."; ToolTip.visible: hovered; ToolTip.delay: 500
                onClicked: filePickerDialog.open()
            }
            ToolButton { text: "^"; implicitWidth: 22; implicitHeight: 22; onClicked: assetModel.navigateUp() }
            ToolButton { text: "R"; implicitWidth: 22; implicitHeight: 22; onClicked: assetModel.refresh() }
        }

        Item {
            Layout.fillWidth: true; Layout.fillHeight: true

            GridView {
                id: assetGrid
                anchors.fill: parent
                model: assetModel; cellWidth: 80; cellHeight: 68; clip: true

                property int renamingRow: -1

                function commitRename(row, newName) {
                    if (newName.trim().length > 0)
                        assetModel.renameItem(row, newName.trim())
                    renamingRow = -1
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
                            color: model.assetType === "parent"                  ? "#3a3a3a"
                                 : model.isDirectory                             ? "#569cd6"
                                 : model.assetType === "scene3d"                  ? "#4ec9b0"
                                 : model.assetType === "mesh3d"                  ? "#7aa2f7"
                                 : model.assetType === "prefab"                  ? "#b5cea8"
                                 : assetModel.isTextureType(model.assetType)    ? "#ce9178"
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
                            Text { anchors.centerIn: parent
                                   visible: (model.thumbnailUrl ?? "").length === 0
                                   text: model.assetType === "parent"               ? "↑"
                                       : model.isDirectory                          ? "DIR"
                                       : model.assetType === "scene3d"               ? "3D"
                                       : model.assetType === "mesh3d"               ? "MSH"
                                       : model.assetType === "prefab"               ? "PRE"
                                       : assetModel.isTextureType(model.assetType) ? "TEX"
                                       : assetModel.isSceneType(model.assetType)   ? "SCN"
                                       : model.assetType === "material"            ? "MAT"
                                       : model.assetType === "shader"              ? "SHD" : "FILE"
                                   color: model.assetType === "parent" ? "#888888" : "#1e1e1e"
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
                                TextField {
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
                                contextMenu.targetRow = isParent ? -1 : index
                                contextMenu.targetIsDirectory = model.isDirectory
                                contextMenu.targetName = model.fileName
                                contextMenu.popup()
                            } else {
                                if (!model.isDirectory || model.assetType === "scene3d")
                                    assetModel.selectAsset(index)
                            }
                        }
                        onDoubleClicked: (mouse) => {
                            // Double-click on the label area (lower half) → rename
                            if (mouse.y > 32 && model.assetType !== "parent") {
                                assetGrid.renamingRow = index
                                return
                            }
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
                onClicked: (mouse) => {
                    contextMenu.targetRow = -1
                    contextMenu.targetIsDirectory = false
                    contextMenu.targetName = ""
                    contextMenu.popup()
                }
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
