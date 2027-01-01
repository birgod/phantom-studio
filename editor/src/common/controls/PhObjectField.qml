import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Reusable object-reference row: shows the referenced object's name, accepts
// asset drops, and opens an object search dialog from the right-edge icon.
// Candidates come from `candidatesProvider` (already filtered to subclasses of
// the reference type by the host model).
RowLayout {
    id: root
    property string label: ""
    // The panel's label column, when the panel has one: its width, and an
    // edge to drag it by.
    property PhLabelColumn labelColumn: null
    property real labelWidth: labelColumn ? labelColumn.width : 60
    property string valueName: "None"
    // What an empty reference means when it is not nothing ("Default (...)").
    property string emptyName: ""
    property string currentId: ""
    property string refTypeName: ""
    // function() -> [{id, name}]; the search button shows only when provided.
    property var candidatesProvider: null
    property bool acceptDrops: true
    // A reference the object cannot be pointed elsewhere: the value is shown
    // and can be followed, but not picked, dropped on or cleared.
    property bool readOnly: false
    // `currentId` is an asset's path and not an id: followed the same, but not
    // dragged into a field that takes ids.
    property bool isPath: false
    // Whether nothing can be chosen too.
    property bool offersNone: true
    // Set when the choices are fixed (a scene-object reference whose object
    // says which ones fit): the ids it may take. A scene object dragged in --
    // from the outliner, or from another such field -- is then accepted when
    // it is one of them, or the node one of them sits on.
    property var choiceIds: null
    // What a button that makes one says; none without it.
    property string newLabel: ""
    signal newRequested()
    signal commitId(string id)

    readonly property string outlinerDragKey: "application/x-phantom-outliner-node"

    // The choice a drag stands for, or "" -- see PhEditor::objectChoiceForDrop.
    function choiceForDrag(event) {
        if (!choiceIds)
            return ""
        var raw = event.getDataAsString(outlinerDragKey)
        if (!raw)
            raw = event.getDataAsString(editor.dragKey)
        return raw ? editor.objectChoiceForDrop(raw, choiceIds) : ""
    }
    signal commitAsset(string path)

    readonly property bool hasValue: valueName.length > 0 && valueName !== "None"
    // Thumbnail for the referenced resource (empty when none/not made yet);
    // re-resolved whenever the value changes, and when it is made or its asset
    // is saved.
    readonly property string thumbUrl:
        !hasValue || currentId === "" ? ""
            : madeThumbUrl !== "" ? madeThumbUrl : editor.thumbnailForResource(currentId, 32)
    property string madeThumbUrl: ""
    onCurrentIdChanged: madeThumbUrl = ""
    Connections {
        target: editor
        ignoreUnknownSignals: true
        function onThumbnailReady(resourceId, url) {
            if (resourceId === root.currentId) root.madeThumbUrl = url
        }
        // The old one stays until there is another.
        function onAssetSaved(assetId) {
            const url = assetId === root.currentId ? editor.thumbnailForResource(assetId, 32) : ""
            if (url !== "") root.madeThumbUrl = url
        }
    }

    // A font may also be one of this computer's: it becomes an asset of the
    // project that knows it by its name.
    readonly property bool offersSystemFonts: refTypeName === "FontResource" && choiceIds === null

    function openSearch() {
        if (offersSystemFonts) {
            const font = editor.openDialog("qrc:/src/common/dialogs/FontSearchForm.qml", "Select Font",
                                           { candidates: candidatesProvider(), currentId: currentId })
            if (font.family !== undefined) {
                const made = editor.systemFontAsset(font.family, font.style)
                if (made !== "") root.commitId(made)
            } else if (font.id !== undefined) {
                root.commitId(font.id)
            }
            return
        }
        var r = editor.openDialog("qrc:/src/common/dialogs/ObjectSearchForm.qml",
                                  refTypeName.length > 0 ? "Select " + refTypeName : "Select Object",
                                  { candidates: candidatesProvider(), currentId: currentId,
                                    offersNone: offersNone })
        if (r.id !== undefined) root.commitId(r.id)
    }

    Layout.fillWidth: true; spacing: 2
    Text { visible: label.length > 0; text: label; color: theme.color.textMuted
           font.pixelSize: theme.font.size.normal; Layout.preferredWidth: root.labelWidth
           PhLabelColumnHandle { column: root.labelColumn } }
    Rectangle {
        id: fieldRect
        Layout.fillWidth: true; implicitHeight: 24; radius: 2
        // The drop zone's state in the field's own box: lit while a drag that
        // fits is on, red when one that does not is held over it.
        color: drop.dropState === "accept" ? theme.color.selectionSoft
             : drop.dropState === "reject" ? theme.color.drop.rejectFill
             : theme.color.control.background
        border.color: drop.dropState === "accept" || activeFocus ? theme.color.focusRing
                    : drop.dropState === "reject" ? theme.color.drop.reject
                    : drop.dropState === "available" ? theme.color.drop.available
                    : "transparent"
        border.width: 1
        activeFocusOnTab: true
        // This field focuses the container itself rather than a TextInput.
        // Let the common QQuickWidget focus boundary end that focus when the
        // user presses elsewhere.
        property bool clearFocusOnOutsidePress: true

        // Drag the referenced object out as a unified object descriptor, so it
        // can be dropped into another reference slot (same mechanism as assets).
        Drag.active: dragArea.dragging
        Drag.dragType: Drag.Automatic
        Drag.mimeData: ({ "application/x-phantom-dragitem":
            editor.makeObjectDrag(root.currentId, root.refTypeName, "", root.valueName) })
        Drag.hotSpot.x: width / 2
        Drag.hotSpot.y: height / 2

        // Click focuses the field (highlight); a drag past the threshold (when a
        // value is present) starts an object drag. The search icon opens the
        // picker.
        MouseArea {
            id: dragArea
            anchors.fill: parent
            property point pressPos
            property bool dragging: false
            onPressed: (m) => { pressPos = Qt.point(m.x, m.y); dragging = false
                                fieldRect.forceActiveFocus() }
            onPositionChanged: (m) => {
                if (pressed && !dragging && !root.isPath && root.hasValue && root.currentId.length > 0) {
                    var dx = m.x - pressPos.x, dy = m.y - pressPos.y
                    if (dx * dx + dy * dy > 64)
                        dragging = true
                }
            }
            onReleased: dragging = false
            // Where did this value come from? Show it in the asset browser.
            // The same gesture on every reference field, whatever it points at.
            onDoubleClicked: {
                if (root.currentId.length > 0)
                    editor.revealResource(root.currentId)
            }
        }

        // Thumbnail chip for the referenced resource (leading), when available.
        Rectangle {
            id: thumbChip
            visible: root.thumbUrl.length > 0
            anchors { left: parent.left; verticalCenter: parent.verticalCenter; leftMargin: 3 }
            width: 18; height: 18; radius: 2
            color: theme.color.overlay; clip: true
            Image {
                objectName: "thumbnail"
                anchors.fill: parent; anchors.margins: 1
                source: root.thumbUrl
                fillMode: Image.PreserveAspectFit
                asynchronous: true; smooth: true; cache: false
            }
        }
        Text {
            anchors { left: thumbChip.visible ? thumbChip.right : parent.left
                      right: revealButton.visible ? revealButton.left
                             : newButton.visible ? newButton.left
                             : searchButton.visible ? searchButton.left : parent.right
                      verticalCenter: parent.verticalCenter; leftMargin: 4; rightMargin: 2 }
            text: !root.hasValue && root.emptyName.length > 0 ? root.emptyName : root.valueName
            color: root.hasValue ? theme.color.control.text
                                 : theme.color.control.textDisabled
            font.pixelSize: theme.font.size.small; elide: Text.ElideMiddle
        }
        // The engine answers whether this slot takes the dragged payload, so
        // an incompatible drag reads as refused instead of silently doing
        // nothing on release. The field's box shows the state (dropState).
        PhDropZone {
            id: drop
            anchors.fill: parent
            showOverlay: false
            enabled: (root.acceptDrops || root.choiceIds !== null) && !root.readOnly
            keys: root.choiceIds !== null ? [editor.dragKey, root.outlinerDragKey]
                                          : [editor.dragKey]
            // A fixed set of choices reads the outliner's key too, which only
            // the event carries; asked without one (`available`), the
            // descriptor is all there is.
            accepts: (descriptor, event) => root.choiceIds !== null
                ? (event ? root.choiceForDrag(event) !== ""
                         : !!descriptor
                           && editor.objectChoiceForDrop(descriptor, root.choiceIds) !== "")
                : editor.canDropOnSlot(descriptor, root.refTypeName)
            onItemDropped: (descriptor, event) => {
                if (root.choiceIds !== null) {
                    root.commitId(root.choiceForDrag(event))
                    return
                }
                // A slot holds one value: of a dragged set, the first.
                var item = JSON.parse(descriptor)
                if (item.items)
                    item = item.items[0] ?? {}
                if (item.kind === "object" && item.objectId)
                    root.commitId(item.objectId)
                else if (item.path)
                    root.commitAsset(item.fragment ? item.path + "#" + item.fragment
                                                   : item.path)
            }
        }
        // Where this value came from. A button rather than only a gesture: the
        // way back to an asset is the kind of thing that has to be visible to be
        // used at all.
        Rectangle {
            id: revealButton
            visible: root.hasValue && root.currentId.length > 0
            anchors {
                right: newButton.visible ? newButton.left
                       : searchButton.visible ? searchButton.left : parent.right
                top: parent.top; bottom: parent.bottom; margins: 1
            }
            width: 22; radius: 2
            color: revealArea.containsMouse ? theme.color.control.hover : "transparent"
            PhIcon {
                anchors.centerIn: parent
                name: "target"
                color: theme.color.textMuted
                size: 12
            }
            MouseArea {
                id: revealArea
                anchors.fill: parent; hoverEnabled: true
                onClicked: editor.revealResource(root.currentId)
            }
        }

        Rectangle {
            id: newButton
            objectName: "newAsset"
            visible: root.newLabel !== "" && !root.readOnly
            anchors {
                right: searchButton.visible ? searchButton.left : parent.right
                top: parent.top; bottom: parent.bottom; margins: 1
            }
            width: 22; radius: 2
            color: newArea.containsMouse ? theme.color.control.hover : "transparent"
            PhIcon {
                anchors.centerIn: parent
                name: "plus"
                color: theme.color.textMuted
                size: 12
            }
            MouseArea {
                id: newArea
                anchors.fill: parent; hoverEnabled: true
                onClicked: root.newRequested()
            }
            PhToolTip { text: root.newLabel; hovered: newArea.containsMouse }
        }

        Rectangle {
            id: searchButton
            visible: root.candidatesProvider !== null && !root.readOnly
            anchors { right: parent.right; top: parent.top; bottom: parent.bottom; margins: 1 }
            width: 22; radius: 2
            color: searchArea.containsMouse ? theme.color.control.hover : "transparent"
            PhIcon {
                anchors.centerIn: parent
                name: "search"
                color: theme.color.textMuted
                size: 12
            }
            MouseArea {
                id: searchArea
                anchors.fill: parent; hoverEnabled: true
                onClicked: root.openSearch()
            }
        }
    }
}
