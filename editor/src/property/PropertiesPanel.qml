import QtQuick
import QtQuick.Controls
import "../common/controls"
import QtQuick.Layouts

Rectangle {
    id: root
    color: theme.color.surface; clip: true
    enabled: editorState.projectOpen

    // Friendly display name, by the one rule every panel uses.
    readonly property PhNaming naming: PhNaming {}
    // A commit rebuilds resourceProperties, which recreates the delegates, so a
    // second deferred commit runs after its delegate's context is gone -- even
    // `root` no longer resolves there. The closures are created here instead,
    // where the scope outlives every delegate.
    readonly property var resourceHooks: ({
        commit: (n, v) => propertyModel.setResourceProperty(n, v),
        refCandidatesFor: t => propertyModel.getRefCandidates(t),
        commitRef: (n, id) => propertyModel.setResourceRefProperty(n, id),
        commitRefAsset: (n, p) => propertyModel.setResourceRefPropertyFromAsset(n, p),
        commitRefListElement: (n, i, id) => propertyModel.setResourceRefListElement(n, i, id),
        commitRefListAsset: (n, i, p) => propertyModel.setResourceRefListElementFromAsset(n, i, p),
        commitListElementValue: (n, i, v) => propertyModel.setResourceListElementValue(n, i, v),
        commitListElementKey: (n, i, k) => propertyModel.setResourceListElementKey(n, i, k),
        commitListAppend: (n) => propertyModel.appendResourceListElement(n),
        commitListRemove: (n, i) => propertyModel.removeResourceListElementAt(n, i),
        codeComplete: (n, code, cursor) => propertyModel.completeScriptResource(code, cursor),
        codeRun: (n, code) => n === "text" ? propertyModel.runScriptResourceWithCode(code)
                                           : propertyModel.runScriptResource(),
        editBegin: () => propertyModel.beginEdit(),
        editEnd: () => propertyModel.endEdit(),
        rowMenu: (n, editable) => propertyModel.showPropertyMenu("resource", -1, false, n, editable)
    })
    function humanizeName(s) { return naming.humanize(s) }
    // A value on one row: a reply from a model is paragraphs.
    function oneLine(v) { return String(v).replace(/\s*\n\s*/g, " ") }

    // A node's transform and each of its components, in one frame. One
    // definition, so the rows in every card start and end at the same x and
    // the values line up across them -- the transform used to sit outside any
    // card, 8px wider on each side than the components below it.
    //
    // The header is Unity's: a fold arrow (Alt folds every card), the
    // component's enabled switch, its title, its own edit lock and a menu
    // (right-click anywhere on the header too). Dragging the header reorders.
    component PropertyCard: Rectangle {
        id: card
        property string title: ""
        property string toolTip: ""
        // What the fold is kept under (a component's type name); folding one
        // card folds that card on every object.
        property string cardKey: ""
        readonly property bool collapsed:
            cardKey !== "" && propertyModel.collapsedCards.indexOf(cardKey) >= 0
        // A component's switches and menu; the transform has none.
        property bool isComponent: false
        property bool cardEnabled: true
        property bool cardLocked: false
        // The ⋮ menu (and right-click); every component has one.
        property bool hasMenu: isComponent
        // Its own edit lock (cardLocked): every component, and the transform.
        property bool hasLock: isComponent
        property string lockToolTip: "Lock edits"
        // Dragged past `dragBounds` (the panel), the header carries this
        // descriptor out as an ordinary drag: onto another node in the
        // outliner, the component moves there.
        property Item dragBounds: null
        property string dragDescriptor: ""
        // Where a dragged card would land: a line above this one, or below it.
        property bool dropAbove: false
        property bool dropBelow: false
        signal enabledToggled(bool on)
        signal lockToggled()
        signal menuRequested()
        // A header drag, at `y` in the parent's coordinates; ended by dropped().
        signal dragMoved(real y)
        signal dropped()
        // The reorder is off: the drag left the panel, or was taken away.
        signal dragCanceled()

        Drag.dragType: Drag.Automatic
        Drag.active: headerArea.outside
        Drag.supportedActions: Qt.MoveAction | Qt.CopyAction
        Drag.mimeData: ({ "application/x-phantom-dragitem": card.dragDescriptor })
        Drag.onDragFinished: {
            headerArea.outside = false
            headerArea.dragging = false
        }
        default property alias content: cardContent.data

        Layout.fillWidth: true; Layout.bottomMargin: 2
        color: theme.color.section.background; radius: theme.metric.spacingSmall
        implicitHeight: cardBody.implicitHeight + 16
        opacity: headerArea.dragging ? 0.6 : 1.0

        Rectangle {
            visible: card.dropAbove || card.dropBelow
            x: 4; width: parent.width - 8; height: 2; radius: 1
            y: card.dropAbove ? -3 : parent.height + 1
            color: theme.color.accent
        }

        ColumnLayout {
            id: cardBody
            anchors { left: parent.left; right: parent.right; top: parent.top; margins: 8 }
            spacing: 4

            Item {
                Layout.fillWidth: true
                implicitHeight: Math.max(18, header.implicitHeight)

                // Under the controls: a press on the bare header folds the
                // card, a drag reorders it, a right-click opens the menu.
                MouseArea {
                    id: headerArea
                    anchors.fill: parent
                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                    hoverEnabled: true
                    // The panel scrolls vertically, and would take the drag.
                    preventStealing: card.isComponent
                    property real pressY: 0
                    property bool dragging: false
                    property bool outside: false
                    onPressed: mouse => { pressY = mouse.y; dragging = false; outside = false }
                    onPositionChanged: mouse => {
                        if (!card.isComponent || card.cardLocked || !(mouse.buttons & Qt.LeftButton))
                            return
                        if (!dragging && Math.abs(mouse.y - pressY) > 4)
                            dragging = true
                        if (!dragging || outside)
                            return
                        var p = card.dragBounds ? mapToItem(card.dragBounds, mouse.x, mouse.y) : null
                        if (p && card.dragDescriptor !== ""
                                && (p.x < 0 || p.y < 0 || p.x > card.dragBounds.width
                                    || p.y > card.dragBounds.height)) {
                            // Leaving the panel: no longer a reorder.
                            card.dragCanceled()
                            outside = true
                            return
                        }
                        card.dragMoved(mapToItem(card.parent, mouse.x, mouse.y).y)
                    }
                    onReleased: mouse => {
                        if (dragging && !outside) {
                            dragging = false
                            card.dropped()
                        }
                    }
                    onCanceled: if (dragging) { dragging = false; card.dragCanceled() }
                    onClicked: mouse => {
                        if (mouse.button === Qt.RightButton) {
                            if (card.hasMenu)
                                card.menuRequested()
                        } else if (mouse.modifiers & Qt.AltModifier) {
                            propertyModel.setAllCardsCollapsed(!card.collapsed)
                        } else {
                            propertyModel.setCardCollapsed(card.cardKey, !card.collapsed)
                        }
                    }
                    cursorShape: dragging ? Qt.ClosedHandCursor : Qt.ArrowCursor
                }

                RowLayout {
                    id: header
                    anchors { left: parent.left; right: parent.right; verticalCenter: parent.verticalCenter }
                    spacing: 4
                    Image {
                        visible: card.cardKey !== ""
                        Layout.preferredWidth: 12; Layout.preferredHeight: 12
                        sourceSize.width: 12; sourceSize.height: 12; smooth: true
                        source: "image://phicon/" + (card.collapsed ? "chevron-right" : "chevron-down")
                                + "?color=" + encodeURIComponent(theme.color.textMuted)
                    }
                    PhCheckBox {
                        visible: card.isComponent
                        enabled: !propertyModel.headerLocked && !card.cardLocked
                        checked: card.cardEnabled
                        onToggled: card.enabledToggled(checked)
                        PhToolTip { text: "Enabled"; hovered: parent.hovered }
                    }
                    Text {
                        id: titleText
                        Layout.fillWidth: true
                        text: card.title; elide: Text.ElideRight
                        color: card.cardEnabled ? theme.color.syntax.type : theme.color.textDisabled
                        font.pixelSize: theme.font.size.normal; font.bold: true
                        PhToolTip {
                            text: card.toolTip
                            hovered: headerArea.containsMouse && !headerArea.dragging
                        }
                    }
                    // The component's own lock, inside the node's: while the
                    // node is locked this one shows that and cannot be undone
                    // here.
                    PhToolButton {
                        visible: card.hasLock
                        implicitWidth: 18; implicitHeight: 18
                        padding: 1
                        enabled: !propertyModel.headerLocked
                        toolTip: propertyModel.headerLocked ? "Locked with its node"
                                 : card.cardLocked ? "Unlock" : card.lockToolTip
                        onClicked: card.lockToggled()
                        contentItem: Image {
                            sourceSize.width: 14; sourceSize.height: 14; smooth: true
                            fillMode: Image.Pad
                            source: "image://phicon/"
                                    + (card.cardLocked || propertyModel.headerLocked ? "lock" : "lock-open")
                                    + "?color=" + encodeURIComponent(
                                        propertyModel.headerLocked ? theme.color.textDisabled
                                        : card.cardLocked ? theme.color.warning
                                                          : theme.color.textMuted)
                        }
                    }
                    PhToolButton {
                        visible: card.hasMenu
                        implicitWidth: 18; implicitHeight: 18
                        padding: 1
                        toolTip: card.isComponent ? "Component menu" : "Transform menu"
                        onClicked: card.menuRequested()
                        contentItem: Image {
                            sourceSize.width: 14; sourceSize.height: 14; smooth: true
                            fillMode: Image.Pad
                            source: "image://phicon/dots-vertical?color="
                                    + encodeURIComponent(theme.color.textMuted)
                        }
                    }
                }
            }

            ColumnLayout {
                id: cardContent
                visible: !card.collapsed
                Layout.fillWidth: true
                spacing: 4
            }
        }
    }

    // A card being dragged by its header: which list, which component, and
    // the component it would go in front of (-1: last; -2: nowhere yet).
    property bool dragIs2d: false
    property int dragFrom: -1
    property int dropBefore: -2
    function dragOver(repeater, is2d, from, y) {
        dragIs2d = is2d; dragFrom = from
        for (var i = 0; i < repeater.count; ++i) {
            var item = repeater.itemAt(i)
            if (item && y < item.y + item.height / 2) {
                dropBefore = item.compIndex
                return
            }
        }
        dropBefore = -1
    }
    function dropCard() {
        if (dragFrom >= 0 && dropBefore !== -2 && dropBefore !== dragFrom)
            propertyModel.moveComponent(dragFrom, dropBefore, dragIs2d)
        dragFrom = -1; dropBefore = -2
    }
    function cancelCardDrag() { dragFrom = -1; dropBefore = -2 }
    function dropMarkAbove(is2d, index) {
        return dragFrom >= 0 && dragIs2d === is2d && dropBefore === index
               && index !== dragFrom
    }
    function dropMarkBelow(is2d, repeater, index) {
        if (dragFrom < 0 || dragIs2d !== is2d || dropBefore !== -1)
            return false
        var last = repeater.itemAt(repeater.count - 1)
        return !!last && last.compIndex === index && index !== dragFrom
    }

    // The Transform card's rows take edits: neither the node nor its transform
    // is locked.
    readonly property bool transformEditable:
        !propertyModel.headerLocked && !propertyModel.headerTransformLocked

    // One label column for every row in the panel, so the values line up.
    readonly property PhLabelColumn labels: PhLabelColumn {
        availableWidth: propScroll.availableWidth - 16
        resizable: true
        chosenRatio: propertyModel.labelRatio
        onRatioChosen: ratio => propertyModel.labelRatio = ratio
    }

    // Port tints and the type -> role mapping live in PhPortPalette, shared
    // with the other panel that draws these ports.
    property PhPortPalette ports: PhPortPalette {}
    function normalizedDataType(port) { return ports.normalizedType(port) }
    function portColor(port) { return ports.colorFor(port) }

    // A script dropped anywhere on the panel becomes a component of whatever
    // is being looked at -- the same thing dropping it on the node's outliner
    // row does, reached from where the components already are.
    // Laid over the reference fields, so whatever it would not take goes on
    // to them (passThrough) rather than being refused here.
    PhDropZone {
        anchors.fill: parent
        z: 99
        passThrough: true
        accepts: (descriptor) => !!descriptor && propertyModel.canDropComponent(descriptor)
        acceptText: qsTr("Add as component")
        onItemDropped: (descriptor, drop) => propertyModel.dropComponent(descriptor)
    }

    // Opaque cover while no project is open.
    Rectangle {
        anchors.fill: parent
        z: 100
        visible: !editorState.projectOpen
        color: theme.color.surface
        Text { anchors.centerIn: parent; text: "No project open"
               color: theme.color.textDisabled
               font.pixelSize: theme.font.size.normal }
    }

    // Unity-style preview footer; zero-height when nothing previewable.
    PreviewArea {
        id: previewArea
        anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
    }

    PhScrollView {
        id: propScroll
        anchors { top: parent.top; left: parent.left; right: parent.right
                  bottom: previewArea.top }
        clip: true
        contentWidth: availableWidth
        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

        ColumnLayout {
            x: 8; y: 8
            width: propScroll.availableWidth - 16
            spacing: 4

        Text { visible: !propertyModel.hasHeader
               text: "No selection"; color: theme.color.textDisabled
               font.pixelSize: theme.font.size.normal }

        // ── Unified identity header ────────────────────────────────────────
        ColumnLayout {
            visible: propertyModel.hasHeader
            Layout.fillWidth: true
            spacing: 6

            // Breadcrumb: [icon] SceneName › TypeName
            RowLayout {
                Layout.fillWidth: true; spacing: 6
                Image {
                    visible: propertyModel.headerIcon !== ""
                    source: "image://phicon/" + propertyModel.headerIcon
                            + "?color=" + encodeURIComponent(propertyModel.headerColor)
                    sourceSize.width: 16; sourceSize.height: 16
                    width: 16; height: 16; smooth: true
                }
                Text {
                    Layout.fillWidth: true
                    text: (propertyModel.headerSceneName !== ""
                           ? propertyModel.headerSceneName + " > " : "")
                          + propertyModel.headerTypeName
                          // A multi-selection shows its active object.
                          + (propertyModel.selectionCount > 1
                             ? "  (" + propertyModel.selectionCount + " selected)" : "")
                    color: theme.color.text; font.pixelSize: theme.font.size.normal; font.bold: true
                    elide: Text.ElideRight
                }
                // Scene playback controls, shown only when the scene itself is
                // inspected (not a node / object / resource inside it).
                PhPlaybackBar {
                    visible: propertyModel.hasScene && !propertyModel.hasObject &&
                             !propertyModel.hasNode && !propertyModel.hasLayer &&
                             !propertyModel.hasResource
                    running: propertyModel.sceneRunning
                    paused: propertyModel.scenePaused
                    onPlayPauseClicked: propertyModel.sceneRunning
                                        ? propertyModel.pauseScene()
                                        : propertyModel.startScene()
                    onStopClicked: propertyModel.stopScene()
                    onStepClicked: propertyModel.stepScene()
                }
                PhBoolField {
                    visible: propertyModel.headerHasActive
                    enabled: !propertyModel.headerLocked
                    checked: propertyModel.headerActive
                    onToggled: propertyModel.headerActive = checked
                }
                // Edit-lock toggle. Always interactive so a locked object can
                // be unlocked from the inspector.
                Image {
                    visible: propertyModel.headerHasLock
                    Layout.preferredWidth: 16; Layout.preferredHeight: 16
                    sourceSize.width: 16; sourceSize.height: 16
                    smooth: true
                    source: "image://phicon/"
                            + (propertyModel.headerLocked ? "lock" : "lock-open")
                            + "?color=" + (propertyModel.headerLockInherited
                                ? "%23666666"
                                : (propertyModel.headerLocked
                                    ? "%23e0b050" : "%23999999"))
                    MouseArea {
                        anchors.fill: parent
                        // Inherited locks are cleared on the locking ancestor.
                        enabled: !propertyModel.headerLockInherited
                        cursorShape: Qt.PointingHandCursor
                        onClicked: propertyModel.headerLocked = !propertyModel.headerLocked
                    }
                }
            }

            // Name
            RowLayout {
                Layout.fillWidth: true; spacing: 6
                Text { text: "Name"; color: theme.color.textMuted
                       font.pixelSize: theme.font.size.normal; Layout.preferredWidth: 40 }
                PhTextField {
                    Layout.fillWidth: true
                    // Imperative sync (not a live text binding) so external
                    // property changes don't clobber in-progress typing. Once
                    // committed the model has the say again: a renamed file can
                    // come back as "Foo (1)" with the field still focused.
                    readonly property string modelName: propertyModel.headerName
                    property bool edited: false
                    onModelNameChanged: if (!activeFocus || !edited) text = modelName
                    onTextEdited: edited = true
                    Component.onCompleted: text = modelName
                    enabled: propertyModel.headerNameEditable
                    font.pixelSize: theme.font.size.medium; color: theme.color.textBright
                    leftPadding: 6; implicitHeight: 26
                    background: Rectangle { color: theme.color.field.backgroundFlat
                                            radius: theme.metric.radius }
                    onEditingFinished: {
                        edited = false
                        if (propertyModel.headerNameEditable)
                            propertyModel.headerName = text
                    }
                }
            }

            // Tag (nodes only)
            RowLayout {
                visible: propertyModel.headerHasTag
                Layout.fillWidth: true; spacing: 4
                Text { text: "Tag"; color: theme.color.textMuted
                       font.pixelSize: theme.font.size.normal; Layout.preferredWidth: 40 }
                PhTextField {
                    Layout.fillWidth: true
                    enabled: !propertyModel.headerLocked
                    readonly property string modelTag: propertyModel.headerTag
                    onModelTagChanged: if (!activeFocus) text = modelTag
                    Component.onCompleted: text = modelTag
                    font.pixelSize: theme.font.size.normal; color: theme.color.text
                    leftPadding: 4; implicitHeight: 24
                    background: Rectangle { color: theme.color.field.backgroundFlat
                                            radius: theme.metric.radiusSmall }
                    onEditingFinished: if (!propertyModel.headerLocked)
                                           propertyModel.headerTag = text
                }
            }

            Rectangle { Layout.fillWidth: true; Layout.topMargin: 2
                        implicitHeight: 1; color: theme.color.divider }
        }

        // ── Scene ─────────────────────────────────────────────────────────
        // Playback controls live in the header (top-right); scene properties
        // follow directly.

        Repeater {
            // Scene-level properties belong to the scene itself: only show them
            // when nothing more specific (node / object / resource) is selected.
            model: (propertyModel.hasScene && !propertyModel.hasObject &&
                    !propertyModel.hasNode && !propertyModel.hasLayer &&
                    !propertyModel.hasResource)
                   ? propertyModel.sceneProperties : []
            delegate: PropertyField {
                prop: modelData
                labelColumn: root.labels
                revisionKey: propertyModel.revision
                commit: (n, v) => propertyModel.setSceneProperty(n, v)
                editBegin: () => propertyModel.beginEdit()
                editEnd: () => propertyModel.endEdit()
            }
        }

        // ── Selected object (e.g. graph node) ──────────────────────────────

        // Inputs (graph-node input ports): name / type / live value, read-only.
        Rectangle { visible: propertyModel.hasObject && propertyModel.objectInputs.length > 0
            Layout.fillWidth: true; implicitHeight: 20; color: theme.color.section.background
            Text { anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter
                   leftPadding: 8; text: "Inputs"; color: theme.color.section.input
                   font.pixelSize: theme.font.size.normal; font.bold: true } }

        Repeater {
            model: propertyModel.hasObject ? propertyModel.objectInputs : []
            delegate: RowLayout {
                Layout.fillWidth: true; spacing: 6
                Rectangle {
                    Layout.preferredWidth: 10; Layout.preferredHeight: 10
                    radius: 5
                    color: root.portColor(modelData)
                    border.color: theme.color.background; border.width: 1
                }
                Text { text: root.humanizeName(modelData.name ?? ""); color: theme.color.text; font.pixelSize: theme.font.size.normal
                       Layout.preferredWidth: 70; elide: Text.ElideRight }
                Text { text: modelData.dataType ?? ""; color: theme.color.textFaint
                       font.pixelSize: theme.font.size.small }
                // Live value (refreshed each tick) falling back to the snapshot,
                // on one row in what is left of it; all of it on hover.
                Text { id: inputValue
                       readonly property string value:
                           String(propertyModel.objectPortValues[modelData.id] ?? modelData.value ?? "")
                       text: root.oneLine(value)
                       color: theme.color.syntax.value; font.pixelSize: theme.font.size.normal
                       horizontalAlignment: Text.AlignRight
                       maximumLineCount: 1; elide: Text.ElideRight
                       Layout.fillWidth: true
                       PhToolTip { when: inputValue.truncated; text: inputValue.value } }
            }
        }

        // Outputs (graph-node output ports): name / type / live value, read-only.
        Rectangle { visible: propertyModel.hasObject && propertyModel.objectOutputs.length > 0
            Layout.fillWidth: true; implicitHeight: 20; color: theme.color.section.background
            Text { anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter
                   leftPadding: 8; text: "Outputs"; color: theme.color.section.output
                   font.pixelSize: theme.font.size.normal; font.bold: true } }

        Repeater {
            model: propertyModel.hasObject ? propertyModel.objectOutputs : []
            delegate: RowLayout {
                Layout.fillWidth: true; spacing: 6
                Rectangle {
                    Layout.preferredWidth: 10; Layout.preferredHeight: 10
                    radius: 5
                    color: root.portColor(modelData)
                    border.color: theme.color.background; border.width: 1
                }
                Text { text: root.humanizeName(modelData.name ?? ""); color: theme.color.text; font.pixelSize: theme.font.size.normal
                       Layout.preferredWidth: 70; elide: Text.ElideRight }
                Text { text: modelData.dataType ?? ""; color: theme.color.textFaint
                       font.pixelSize: theme.font.size.small }
                // Live value (refreshed each tick) falling back to the snapshot,
                // on one row in what is left of it; all of it on hover.
                Text { id: outputValue
                       readonly property string value:
                           String(propertyModel.objectPortValues[modelData.id] ?? modelData.value ?? "")
                       text: root.oneLine(value)
                       color: theme.color.syntax.value; font.pixelSize: theme.font.size.normal
                       horizontalAlignment: Text.AlignRight
                       maximumLineCount: 1; elide: Text.ElideRight
                       Layout.fillWidth: true
                       PhToolTip { when: outputValue.truncated; text: outputValue.value } }
            }
        }

        PhErrorBanner {
            Layout.fillWidth: true; Layout.bottomMargin: 2
            text: propertyModel.hasObject ? propertyModel.objectError : ""
        }

        // Properties: the node's editable reflected parameters (the same set the
        // node editor shows inline), gathered here for full-width editing.
        Rectangle { visible: propertyModel.hasObject && propertyModel.objectProperties.length > 0
            Layout.fillWidth: true; implicitHeight: 20; color: theme.color.section.background
            Text { anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter
                   leftPadding: 8; text: "Properties"; color: theme.color.section.property
                   font.pixelSize: theme.font.size.normal; font.bold: true } }

        Repeater {
            model: propertyModel.hasObject ? propertyModel.objectProperties : []
            delegate: PropertyField {
                enabled: !propertyModel.headerLocked
                prop: modelData
                labelColumn: root.labels
                // Object rows have no per-node property revision; the object
                // snapshot counter drives imperative value re-sync instead.
                revisionKey: propertyModel.objectRevision
                commit: (n, v) => propertyModel.setObjectProperty(n, v)
                refCandidatesFor: t => propertyModel.getRefCandidates(t)
                commitRef: (n, id) => propertyModel.setObjectRefProperty(n, id)
                commitRefAsset: (n, p) => propertyModel.setObjectRefPropertyFromAsset(n, p)
                commitRefListElement: (n, i, id) => propertyModel.setObjectRefListElement(n, i, id)
                commitListElementValue: (n, i, v) => propertyModel.setObjectListElementValue(n, i, v)
                commitListElementKey: (n, i, k) => propertyModel.setObjectListElementKey(n, i, k)
                commitListAppend: (n) => propertyModel.appendObjectListElement(n)
                commitListRemove: (n, i) => propertyModel.removeObjectListElementAt(n, i)
                rowMenu: (n, editable) => propertyModel.showPropertyMenu("object", -1, false, n, editable)
                editBegin: () => propertyModel.beginEdit()
                editEnd: () => propertyModel.endEdit()
            }
        }

        // ── Resource ─────────────────────────────────────────────────────

        Rectangle {
            visible: propertyModel.hasScriptResource
            Layout.fillWidth: true
            implicitHeight: scriptTools.implicitHeight + 12
            color: theme.color.section.background
            radius: 4

            ColumnLayout {
                id: scriptTools
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: 6
                spacing: 6

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 6

                    Text {
                        text: "Script"
                        color: theme.color.syntax.value
                        font.pixelSize: theme.font.size.normal
                        font.bold: true
                    }

                    Item { Layout.fillWidth: true }

                    PhToolButton {
                        implicitWidth: 24
                        implicitHeight: 22
                        onClicked: propertyModel.runScriptResource()
                        contentItem: Image {
                            anchors.centerIn: parent
                            source: "image://phicon/player-play?color=%23cccccc"
                            sourceSize.width: 13
                            sourceSize.height: 13
                            width: 13
                            height: 13
                            smooth: true
                        }
                    }
                }

                TextEdit {
                    visible: propertyModel.scriptRunOutput.length > 0
                    Layout.fillWidth: true
                    Layout.preferredHeight: Math.min(120, Math.max(28, contentHeight + 8))
                    readOnly: true
                    selectByMouse: true
                    textFormat: TextEdit.PlainText
                    wrapMode: TextEdit.Wrap
                    text: propertyModel.scriptRunOutput
                    color: theme.color.text
                    font.pixelSize: theme.font.size.normal
                    font.family: "monospace"
                }

                TextEdit {
                    visible: propertyModel.scriptRunValue.length > 0
                    Layout.fillWidth: true
                    Layout.preferredHeight: Math.min(120, Math.max(28, contentHeight + 8))
                    readOnly: true
                    selectByMouse: true
                    textFormat: TextEdit.PlainText
                    wrapMode: TextEdit.Wrap
                    text: propertyModel.scriptRunValue
                    color: theme.color.syntax.value
                    font.pixelSize: theme.font.size.normal
                    font.family: "monospace"
                }

                TextEdit {
                    visible: propertyModel.scriptRunError.length > 0
                    Layout.fillWidth: true
                    Layout.preferredHeight: Math.min(120, Math.max(28, contentHeight + 8))
                    readOnly: true
                    selectByMouse: true
                    textFormat: TextEdit.PlainText
                    wrapMode: TextEdit.Wrap
                    text: propertyModel.scriptRunError
                    color: theme.color.errorSoft
                    font.pixelSize: theme.font.size.normal
                    font.family: "monospace"
                }
            }
        }

        Repeater {
            model: propertyModel.hasResource ? propertyModel.resourceProperties : []
            delegate: PropertyField {
                prop: modelData
                labelColumn: root.labels
                revisionKey: propertyModel.revision
                objectKey: propertyModel.resourceKey
                commit: root.resourceHooks.commit
                refCandidatesFor: root.resourceHooks.refCandidatesFor
                commitRef: root.resourceHooks.commitRef
                commitRefAsset: root.resourceHooks.commitRefAsset
                commitRefListElement: root.resourceHooks.commitRefListElement
                commitRefListAsset: root.resourceHooks.commitRefListAsset
                commitListElementValue: root.resourceHooks.commitListElementValue
                commitListElementKey: root.resourceHooks.commitListElementKey
                commitListAppend: root.resourceHooks.commitListAppend
                commitListRemove: root.resourceHooks.commitListRemove
                codeComplete: root.resourceHooks.codeComplete
                codeRun: root.resourceHooks.codeRun
                editBegin: root.resourceHooks.editBegin
                editEnd: root.resourceHooks.editEnd
                rowMenu: root.resourceHooks.rowMenu
            }
        }

        Flow {
            visible: propertyModel.hasResource && propertyModel.resourceActions.length > 0
            Layout.fillWidth: true
            spacing: theme.metric.spacingSmall
            Repeater {
                model: propertyModel.hasResource ? propertyModel.resourceActions : []
                delegate: PhButton {
                    required property var modelData
                    text: modelData.label
                    onClicked: propertyModel.runResourceAction(modelData.method)
                }
            }
        }

        // ── 2D Node ──────────────────────────────────────────────────────

        // Transform: a card like the components below, so the values line up.
        PropertyCard {
            visible: propertyModel.hasLayer
            title: "Transform"; cardKey: "Transform"
            hasMenu: true
            onMenuRequested: propertyModel.showTransformMenu(true)
            hasLock: true
            lockToolTip: "Lock the transform (the components stay editable)"
            cardLocked: propertyModel.headerTransformLocked
            onLockToggled: propertyModel.headerTransformLocked = !propertyModel.headerTransformLocked

            PhVec2Field {
                enabled: root.transformEditable
                label: "Position"; labelColumn: root.labels
                onLabelMenuRequested: propertyModel.showPropertyMenu("node", -1, true, "position", root.transformEditable); decimals: 1; step: 1.0
                syncKey: propertyModel.nodeKey2d; forceSyncKey: propertyModel.nodeKey2d
                vx: propertyModel.posX2d; vy: propertyModel.posY2d
                mixedX: !!propertyModel.mixed.posX2d; mixedY: !!propertyModel.mixed.posY2d
                onXCommit: v => propertyModel.posX2d = v
                onYCommit: v => propertyModel.posY2d = v
                onRelativeCommit: (key, e) => propertyModel.adjustTransform(key === "x" ? "posX2d" : "posY2d", e)
                onEditBegin: propertyModel.beginEdit(); onEditEnd: propertyModel.endEdit()
            }
            PhFloatField {
                enabled: root.transformEditable
                label: "Rotation"; labelColumn: root.labels
                onLabelMenuRequested: propertyModel.showPropertyMenu("node", -1, true, "rotation", root.transformEditable); decimals: 2; step: 1.0
                syncKey: propertyModel.nodeKey2d; forceSyncKey: propertyModel.nodeKey2d
                value: propertyModel.rot2d
                mixed: !!propertyModel.mixed.rot2d
                onCommit: v => propertyModel.rot2d = v
                onCommitRelative: e => propertyModel.adjustTransform("rot2d", e)
                onEditBegin: propertyModel.beginEdit(); onEditEnd: propertyModel.endEdit()
            }
            PhVec2Field {
                enabled: root.transformEditable
                label: "Scale"; labelColumn: root.labels
                onLabelMenuRequested: propertyModel.showPropertyMenu("node", -1, true, "scale", root.transformEditable); decimals: 3; step: 0.01
                syncKey: propertyModel.nodeKey2d; forceSyncKey: propertyModel.nodeKey2d
                vx: propertyModel.scaleX2d; vy: propertyModel.scaleY2d
                mixedX: !!propertyModel.mixed.scaleX2d; mixedY: !!propertyModel.mixed.scaleY2d
                onXCommit: v => propertyModel.scaleX2d = v
                onYCommit: v => propertyModel.scaleY2d = v
                onRelativeCommit: (key, e) => propertyModel.adjustTransform(key === "x" ? "scaleX2d" : "scaleY2d", e)
                onEditBegin: propertyModel.beginEdit(); onEditEnd: propertyModel.endEdit()
            }
            PhVec2Field {
                enabled: root.transformEditable
                label: "Size"; labelColumn: root.labels
                onLabelMenuRequested: propertyModel.showPropertyMenu("node", -1, true, "size", root.transformEditable); decimals: 1; step: 1.0
                syncKey: propertyModel.nodeKey2d; forceSyncKey: propertyModel.nodeKey2d
                vx: propertyModel.sizeW; vy: propertyModel.sizeH
                mixedX: !!propertyModel.mixed.sizeW; mixedY: !!propertyModel.mixed.sizeH
                onXCommit: v => propertyModel.sizeW = v
                onYCommit: v => propertyModel.sizeH = v
                onRelativeCommit: (key, e) => propertyModel.adjustTransform(key === "x" ? "sizeW" : "sizeH", e)
                onEditBegin: propertyModel.beginEdit(); onEditEnd: propertyModel.endEdit()
            }
            PhVec2Field {
                enabled: root.transformEditable
                label: "Pivot"; labelColumn: root.labels
                onLabelMenuRequested: propertyModel.showPropertyMenu("node", -1, true, "pivot", root.transformEditable); decimals: 3; step: 0.01
                syncKey: propertyModel.nodeKey2d; forceSyncKey: propertyModel.nodeKey2d
                vx: propertyModel.pivotX; vy: propertyModel.pivotY
                mixedX: !!propertyModel.mixed.pivotX; mixedY: !!propertyModel.mixed.pivotY
                onXCommit: v => propertyModel.pivotX = v
                onYCommit: v => propertyModel.pivotY = v
                onRelativeCommit: (key, e) => propertyModel.adjustTransform(key === "x" ? "pivotX" : "pivotY", e)
                onEditBegin: propertyModel.beginEdit(); onEditEnd: propertyModel.endEdit()
            }
            PhFloatField {
                enabled: root.transformEditable
                label: "Opacity"; labelColumn: root.labels
                onLabelMenuRequested: propertyModel.showPropertyMenu("node", -1, true, "opacity", root.transformEditable)
                slider: true; min: 0; max: 1; step: 0.01
                syncKey: propertyModel.nodeKey2d; forceSyncKey: propertyModel.nodeKey2d
                value: propertyModel.opacity2d
                mixed: !!propertyModel.mixed.opacity2d
                onCommit: v => propertyModel.opacity2d = v
                onCommitRelative: e => propertyModel.adjustTransform("opacity2d", e)
                onEditBegin: propertyModel.beginEdit(); onEditEnd: propertyModel.endEdit()
            }
        }

        Rectangle { visible: propertyModel.hasLayer; Layout.fillWidth: true; implicitHeight: 20; color: theme.color.section.background
            Text { anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter
                   leftPadding: 8; text: "Components"; color: theme.color.section.title
                   font.pixelSize: theme.font.size.normal; font.bold: true } }

        // With several selected, only the components every one of them has.
        PhLabel {
            visible: propertyModel.hasLayer && propertyModel.hiddenComponentCount > 0
            Layout.fillWidth: true; leftPadding: 8; rightPadding: 8
            wrapMode: Text.WordWrap; color: theme.color.textMuted
            font.pixelSize: theme.font.size.small
            text: propertyModel.hiddenComponentCount === 1
                  ? "1 component is not on every selected object"
                  : propertyModel.hiddenComponentCount + " components are not on every selected object"
        }

        Repeater {
            id: components2dRepeater
            model: propertyModel.hasLayer ? propertyModel.components2d : []
            delegate: PropertyCard {
                id: comp2dDelegate
                title: modelData.type ?? ""
                toolTip: modelData.description ?? ""
                cardKey: modelData.typeName ?? ""
                isComponent: true
                cardEnabled: modelData.enabled !== false
                cardLocked: modelData.locked === true
                readonly property int compIndex: modelData.index
                readonly property bool editable: !propertyModel.headerLocked && !cardLocked
                dropAbove: root.dropMarkAbove(true, compIndex)
                dropBelow: root.dropMarkBelow(true, components2dRepeater, compIndex)
                onEnabledToggled: on => propertyModel.setLayerComponentProperty(compIndex, "enabled", on)
                onLockToggled: propertyModel.setLayerComponentProperty(compIndex, "locked", !cardLocked)
                onMenuRequested: propertyModel.showComponentMenu(compIndex, true)
                dragBounds: root
                dragDescriptor: propertyModel.componentDrag(compIndex, true)
                onDragMoved: y => root.dragOver(components2dRepeater, true, compIndex, y)
                onDropped: root.dropCard()
                onDragCanceled: root.cancelCardDrag()

                    // The script this component runs, as for a 3D one.
                    RowLayout {
                        Layout.fillWidth: true
                        visible: (modelData.scriptClass ?? "") !== ""
                        spacing: 6
                        PhLabel {
                            text: (modelData.scriptClass ?? "")
                                  + (modelData.scriptEmbedded === true
                                     ? qsTr(" (embedded)") : "")
                            color: modelData.scriptMissing === true
                                   ? theme.color.error : theme.color.syntax.type
                            font.pixelSize: theme.font.size.tiny
                            elide: Text.ElideRight
                            Layout.fillWidth: true
                        }
                        PhToolButton {
                            visible: modelData.scriptEmbedded === true
                            text: qsTr("Edit")
                            font.pixelSize: theme.font.size.tiny
                            implicitHeight: 18
                            onClicked: propertyModel.editLayerComponentScript(
                                           comp2dDelegate.compIndex)
                        }
                        PhToolButton {
                            // The way back for a script whose file is gone: the
                            // values authored against it stay on the object.
                            text: qsTr("Reassign...")
                            font.pixelSize: theme.font.size.tiny
                            implicitHeight: 18
                            enabled: comp2dDelegate.editable
                            onClicked: propertyModel.reassignLayerComponentScript(
                                           comp2dDelegate.compIndex)
                        }
                        PhToolButton {
                            text: qsTr("Remove Script")
                            font.pixelSize: theme.font.size.tiny
                            implicitHeight: 18
                            enabled: comp2dDelegate.editable
                            onClicked: propertyModel.removeLayerComponentScript(
                                           comp2dDelegate.compIndex)
                        }
                    }
                    PhErrorBanner { Layout.fillWidth: true; text: modelData.error ?? "" }

                    Repeater {
                        model: modelData.properties ?? []
                        delegate: PropertyField {
                            enabled: comp2dDelegate.editable
                            prop: modelData
                            labelColumn: root.labels
                            revisionKey: propertyModel.revision
                            objectKey: propertyModel.nodeKey2d
                            commit: (n, v) => propertyModel.setLayerComponentProperty(comp2dDelegate.compIndex, n, v)
                            refCandidatesFor: t => propertyModel.getRefCandidates(t)
                            commitRef: (n, id) => propertyModel.setRefProperty2d(comp2dDelegate.compIndex, n, id)
                            commitRefAsset: (n, p) => propertyModel.setRefPropertyFromAsset2d(comp2dDelegate.compIndex, n, p)
                            rowMenu: (n, editable) => propertyModel.showPropertyMenu("component", comp2dDelegate.compIndex, true, n, editable)
                            editBegin: () => propertyModel.beginEdit()
                            editEnd: () => propertyModel.endEdit()
                        }
                    }
            }
        }

        PhButton {
            visible: propertyModel.hasLayer; text: "Add Component"
            enabled: !propertyModel.headerLocked
            Layout.fillWidth: true; font.pixelSize: theme.font.size.tiny; implicitHeight: 22
            onClicked: propertyModel.showAddComponentMenu2d()
        }

        // ── 3D Node ──────────────────────────────────────────────────────

        // Transform: a card like the components below, so the values line up.
        PropertyCard {
            visible: propertyModel.hasNode
            title: "Transform"; cardKey: "Transform"
            hasMenu: true
            onMenuRequested: propertyModel.showTransformMenu(false)
            hasLock: true
            lockToolTip: "Lock the transform (the components stay editable)"
            cardLocked: propertyModel.headerTransformLocked
            onLockToggled: propertyModel.headerTransformLocked = !propertyModel.headerTransformLocked

            // Position
            PhVec3Field {
                enabled: root.transformEditable
                label: "Position"; labelColumn: root.labels
                onLabelMenuRequested: propertyModel.showPropertyMenu("node", -1, false, "position", root.transformEditable)
                decimals: propertyModel.positionMeta.decimals ?? 3
                step:     propertyModel.positionMeta.step     ?? 0.01
                syncKey: propertyModel.revision
                forceSyncKey: propertyModel.nodeKey
                vx: propertyModel.posX; vy: propertyModel.posY; vz: propertyModel.posZ
                mixedX: !!propertyModel.mixed.posX; mixedY: !!propertyModel.mixed.posY; mixedZ: !!propertyModel.mixed.posZ
                onXCommit: v => propertyModel.posX = v
                onYCommit: v => propertyModel.posY = v
                onZCommit: v => propertyModel.posZ = v
                onRelativeCommit: (key, e) => propertyModel.adjustTransform("pos" + key.toUpperCase(), e)
                onEditBegin: propertyModel.beginEdit(); onEditEnd: propertyModel.endEdit() }

            // Rotation
            PhVec3Field {
                enabled: root.transformEditable
                label: "Rotation"; labelColumn: root.labels
                onLabelMenuRequested: propertyModel.showPropertyMenu("node", -1, false, "rotation", root.transformEditable)
                decimals: propertyModel.rotationMeta.decimals ?? 2
                step:     propertyModel.rotationMeta.step     ?? 0.1
                syncKey: propertyModel.revision
                forceSyncKey: propertyModel.nodeKey
                vx: propertyModel.rotX; vy: propertyModel.rotY; vz: propertyModel.rotZ
                mixedX: !!propertyModel.mixed.rotX; mixedY: !!propertyModel.mixed.rotY; mixedZ: !!propertyModel.mixed.rotZ
                onXCommit: v => propertyModel.rotX = v
                onYCommit: v => propertyModel.rotY = v
                onZCommit: v => propertyModel.rotZ = v
                onRelativeCommit: (key, e) => propertyModel.adjustTransform("rot" + key.toUpperCase(), e)
                onEditBegin: propertyModel.beginEdit(); onEditEnd: propertyModel.endEdit() }

            // Scale
            PhVec3Field {
                enabled: root.transformEditable
                label: "Scale"; labelColumn: root.labels
                onLabelMenuRequested: propertyModel.showPropertyMenu("node", -1, false, "scale", root.transformEditable)
                decimals: propertyModel.scaleMeta.decimals ?? 3
                step:     propertyModel.scaleMeta.step     ?? 0.01
                syncKey: propertyModel.revision
                forceSyncKey: propertyModel.nodeKey
                vx: propertyModel.scaleX; vy: propertyModel.scaleY; vz: propertyModel.scaleZ
                mixedX: !!propertyModel.mixed.scaleX; mixedY: !!propertyModel.mixed.scaleY; mixedZ: !!propertyModel.mixed.scaleZ
                onXCommit: v => propertyModel.scaleX = v
                onYCommit: v => propertyModel.scaleY = v
                onZCommit: v => propertyModel.scaleZ = v
                onRelativeCommit: (key, e) => propertyModel.adjustTransform("scale" + key.toUpperCase(), e)
                onEditBegin: propertyModel.beginEdit(); onEditEnd: propertyModel.endEdit() }
        }

        // Components header
        Rectangle { visible: propertyModel.hasNode; Layout.fillWidth: true; implicitHeight: 20; color: theme.color.section.background
            Text { anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter
                   leftPadding: 8; text: "Components"; color: theme.color.section.title
                   font.pixelSize: theme.font.size.normal; font.bold: true } }

        // With several selected, only the components every one of them has.
        PhLabel {
            visible: propertyModel.hasNode && propertyModel.hiddenComponentCount > 0
            Layout.fillWidth: true; leftPadding: 8; rightPadding: 8
            wrapMode: Text.WordWrap; color: theme.color.textMuted
            font.pixelSize: theme.font.size.small
            text: propertyModel.hiddenComponentCount === 1
                  ? "1 component is not on every selected object"
                  : propertyModel.hiddenComponentCount + " components are not on every selected object"
        }

        // Component list
        Repeater {
            id: componentsRepeater
            model: propertyModel.hasNode ? propertyModel.components : []
            delegate: PropertyCard {
                id: compDelegate
                title: modelData.type ?? ""
                toolTip: modelData.description ?? ""
                cardKey: modelData.typeName ?? ""
                isComponent: true
                cardEnabled: modelData.enabled !== false
                cardLocked: modelData.locked === true
                readonly property int compIndex: modelData.index
                readonly property bool editable: !propertyModel.headerLocked && !cardLocked
                dropAbove: root.dropMarkAbove(false, compIndex)
                dropBelow: root.dropMarkBelow(false, componentsRepeater, compIndex)
                onEnabledToggled: on => propertyModel.setComponentProperty(compIndex, "enabled", on)
                onLockToggled: propertyModel.setComponentProperty(compIndex, "locked", !cardLocked)
                onMenuRequested: propertyModel.showComponentMenu(compIndex, false)
                dragBounds: root
                dragDescriptor: propertyModel.componentDrag(compIndex, false)
                onDragMoved: y => root.dragOver(componentsRepeater, false, compIndex, y)
                onDropped: root.dropCard()
                onDragCanceled: root.cancelCardDrag()
                    PhErrorBanner { Layout.fillWidth: true; text: modelData.error ?? "" }

                    // The script this component runs, when it runs one. An
                    // embedded script has no asset row to follow, so this is
                    // the only way to reach its code.
                    RowLayout {
                        Layout.fillWidth: true
                        visible: (modelData.scriptClass ?? "") !== ""
                        spacing: 6
                        PhLabel {
                            text: (modelData.scriptClass ?? "")
                                  + (modelData.scriptEmbedded === true
                                     ? qsTr(" (embedded)") : "")
                            color: modelData.scriptMissing === true
                                   ? theme.color.error
                                   : theme.color.syntax.type
                            font.pixelSize: theme.font.size.tiny
                            elide: Text.ElideRight
                            Layout.fillWidth: true
                        }
                        PhToolButton {
                            visible: modelData.scriptEmbedded === true
                            text: qsTr("Edit")
                            font.pixelSize: theme.font.size.tiny
                            implicitHeight: 18
                            onClicked: propertyModel.editComponentScript(
                                           compDelegate.compIndex)
                        }
                        PhToolButton {
                            // The way back for a script whose file is gone: the
                            // values authored against it stay on the object.
                            text: qsTr("Reassign...")
                            font.pixelSize: theme.font.size.tiny
                            implicitHeight: 18
                            enabled: compDelegate.editable
                            onClicked: propertyModel.reassignComponentScript(
                                           compDelegate.compIndex)
                        }
                        PhToolButton {
                            text: qsTr("Remove Script")
                            font.pixelSize: theme.font.size.tiny
                            implicitHeight: 18
                            enabled: compDelegate.editable
                            onClicked: propertyModel.removeComponentScript(
                                           compDelegate.compIndex)
                        }
                    }

                    // Generic properties from reflection (incl. mesh ref +
                    // materials ref-list for MeshRenderer)
                    Repeater {
                        model: modelData.properties ?? []
                        delegate: PropertyField {
                            enabled: compDelegate.editable
                            prop: modelData
                            labelColumn: root.labels
                            revisionKey: propertyModel.revision
                            objectKey: propertyModel.nodeKey
                            commit: (n, v) => propertyModel.setComponentProperty(compDelegate.compIndex, n, v)
                            refCandidatesFor: t => propertyModel.getRefCandidates(t)
                            commitRef: (n, id) => propertyModel.setRefProperty(compDelegate.compIndex, n, id)
                            commitRefAsset: (n, p) => propertyModel.setRefPropertyFromAsset(compDelegate.compIndex, n, p)
                            commitRefListElement: (n, i, id) => propertyModel.setComponentRefListElement(compDelegate.compIndex, n, i, id)
                            commitRefListAsset: (n, i, p) => propertyModel.setComponentRefListElementFromAsset(compDelegate.compIndex, n, i, p)
                            commitListElementValue: (n, i, v) => propertyModel.setComponentListElementValue(compDelegate.compIndex, n, i, v)
                            commitListElementKey: (n, i, k) => propertyModel.setComponentListElementKey(compDelegate.compIndex, n, i, k)
                            commitListAppend: (n) => propertyModel.appendComponentListElement(compDelegate.compIndex, n)
                            commitListRemove: (n, i) => propertyModel.removeComponentListElementAt(compDelegate.compIndex, n, i)
                            rowMenu: (n, editable) => propertyModel.showPropertyMenu("component", compDelegate.compIndex, false, n, editable)
                            editBegin: () => propertyModel.beginEdit()
                            editEnd: () => propertyModel.endEdit()
                        }
                    }
            }
        }

        // Add Component button
        PhButton {
            visible: propertyModel.hasNode; text: "Add Component"
            enabled: !propertyModel.headerLocked
            Layout.fillWidth: true; font.pixelSize: theme.font.size.tiny; implicitHeight: 22
            onClicked: propertyModel.showAddComponentMenu()
        }

            Item { Layout.preferredHeight: 8 }
        }
    }
}
