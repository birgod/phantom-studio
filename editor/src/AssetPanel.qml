import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Rectangle {
    color: "#1e1e1e"

    property var pendingImportUrls: []

    function processNextImport() {
        if (pendingImportUrls.length === 0) return
        importDialog.pendingUrl = pendingImportUrls[0]
        pendingImportUrls = pendingImportUrls.slice(1)
        importDialog.open()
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

    // ── Reference / Copy dialog (shown on drop or file pick) ─────────────────
    Dialog {
        id: importDialog
        title: "Import Asset"
        modal: true
        anchors.centerIn: parent
        width: 300
        closePolicy: Popup.CloseOnEscape

        property string pendingUrl: ""

        onClosed: processNextImport()

        // No standard buttons — we provide our own to avoid OK/Cancel ambiguity
        footer: RowLayout {
            spacing: 8
            Item { Layout.fillWidth: true }
            Button {
                text: "Reference"
                onClicked: {
                    assetModel.importAsReference(importDialog.pendingUrl)
                    importDialog.close()
                }
            }
            Button {
                text: "Copy"
                onClicked: {
                    assetModel.importAsCopy(importDialog.pendingUrl)
                    importDialog.close()
                }
            }
            Button {
                text: "Cancel"
                onClicked: importDialog.close()
            }
            Item { width: 4 }
        }

        ColumnLayout {
            width: parent.width; spacing: 8
            Text {
                Layout.fillWidth: true
                text: "How to import this file?"
                color: "#cccccc"; font.pixelSize: 12; font.bold: true
            }
            Text {
                Layout.fillWidth: true
                text: importDialog.pendingUrl.split("/").pop()
                color: "#888888"; font.pixelSize: 11
                elide: Text.ElideLeft
            }
            Rectangle { Layout.fillWidth: true; height: 1; color: "#333333" }
            Text {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                text: "<b>Reference</b> — links to the original file.\n" +
                      "<b>Copy</b> — copies the file into the project's data directory."
                color: "#aaaaaa"; font.pixelSize: 11
            }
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

    // ── Right-click context menu ──────────────────────────────────────────────
    Menu {
        id: contextMenu
        property int targetRow: -1
        property bool targetIsDirectory: false
        property string targetName: ""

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
                    width: 76; height: 64
                    color: (assetModel.selectedRow === index && !model.isDirectory) ? "#1a3a4a"
                         : rma.containsMouse ? "#2a2d2e" : "transparent"
                    border.color: (assetModel.selectedRow === index && !model.isDirectory) ? "#4ec9b0" : "transparent"
                    border.width: 1
                    radius: 3

                    readonly property bool isRenaming: assetGrid.renamingRow === index
                                                       && model.assetType !== "parent"

                    Drag.active: rma.isDragging
                    Drag.dragType: Drag.Automatic
                    Drag.mimeData: ({ "application/x-phantom-model-path": model.filePath ?? "" })
                    Drag.hotSpot.x: width / 2
                    Drag.hotSpot.y: height / 2

                    Column {
                        anchors.centerIn: parent; spacing: 3
                        Rectangle {
                            anchors.horizontalCenter: parent.horizontalCenter
                            width: 30; height: 20; radius: 3
                            color: model.assetType === "parent"                  ? "#3a3a3a"
                                 : model.isDirectory                             ? "#569cd6"
                                 : model.assetType === "model"                  ? "#4ec9b0"
                                 : model.assetType === "texture"                ? "#ce9178"
                                 : assetModel.isSceneType(model.assetType)      ? "#dcdcaa"
                                 : model.assetType === "material"               ? "#f0a070"
                                 : model.assetType === "shader"                 ? "#c586c0" : "#666666"
                            Text { anchors.centerIn: parent
                                   text: model.assetType === "parent"               ? "↑"
                                       : model.isDirectory                          ? "DIR"
                                       : model.assetType === "model"               ? "MDL"
                                       : model.assetType === "texture"             ? "TEX"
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
                                    width: 68; text: model.fileName
                                    color: model.isLoaded ? "#4ec9b0" : "#999999"
                                    font.pixelSize: 10; elide: Text.ElideMiddle
                                    horizontalAlignment: Text.AlignHCenter
                                }
                            }

                            Component {
                                id: renameField
                                TextField {
                                    width: 68
                                    text: model.fileName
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
                            if (pressed && !isDragging && model.assetType === "model" && !model.isDirectory) {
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
                                if (!model.isDirectory)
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
                            else if (model.assetType !== "model")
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
                    pendingImportUrls = urls
                    processNextImport()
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
