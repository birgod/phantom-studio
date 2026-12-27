import QtQuick
import QtQuick.Controls
import PhantomEditor
import QtQuick.Layouts

Rectangle {
    id: root
    color: theme.color.surface; clip: true
    enabled: editorState.projectOpen

    // Friendly display name, by the one rule every panel uses.
    readonly property PhNaming naming: PhNaming {}
    // A tool's rows or actions of one step ("": those of none).
    function inStep(list, step) {
        if (!propertyModel.hasProcedure)
            return step === "" ? list : []
        return list.filter(r => (r.step || "") === step)
    }

    component ResourceRow: PropertyField {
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
        commitListMove: root.resourceHooks.commitListMove
        codeComplete: root.resourceHooks.codeComplete
        codeRun: root.resourceHooks.codeRun
        editBegin: root.resourceHooks.editBegin
        editEnd: root.resourceHooks.editEnd
        rowMenu: root.resourceHooks.rowMenu
        runAction: root.resourceHooks.runAction
    }

    // The resource's rows of one step. Made anew for other rows only: a value
    // that moved would take the focus, and the key chosen on a curve, with it.
    component ResourceRows: Repeater {
        id: resourceRows
        property string step: ""
        readonly property var rows: propertyModel.hasResource
            ? root.inStep(propertyModel.resourceProperties, step) : []
        readonly property string shape: rows.length === 0 ? ""
            : [propertyModel.resourceKey].concat(rows.map(
                  p => p.name + ":" + p.typeName)).join("\n")
        onShapeChanged: model = rows.map((p, index) => index)
        delegate: ResourceRow {
            required property int modelData
            prop: resourceRows.rows[modelData] ?? ({})
        }
    }

    // A deferred commit can run after its row is gone (another resource was
    // chosen), where even `root` no longer resolves. The closures are created
    // here instead, where the scope outlives every row.
    readonly property var resourceHooks: ({
        commit: (n, v) => propertyModel.setResourceProperty(n, v),
        runAction: method => propertyModel.runResourceAction(method),
        refCandidatesFor: t => propertyModel.getRefCandidates(t),
        commitRef: (n, id) => propertyModel.setResourceRefProperty(n, id),
        commitRefAsset: (n, p) => propertyModel.setResourceRefPropertyFromAsset(n, p),
        commitRefListElement: (n, i, id) => propertyModel.setResourceRefListElement(n, i, id),
        commitRefListAsset: (n, i, p) => propertyModel.setResourceRefListElementFromAsset(n, i, p),
        commitListElementValue: (n, i, v) => propertyModel.setResourceListElementValue(n, i, v),
        commitListElementKey: (n, i, k) => propertyModel.setResourceListElementKey(n, i, k),
        commitListAppend: (n) => propertyModel.appendResourceListElement(n),
        commitListRemove: (n, i) => propertyModel.removeResourceListElementAt(n, i),
        commitListMove: (n, from, to) => propertyModel.moveResourceListElement(n, from, to),
        codeComplete: (n, code, cursor) => propertyModel.completeScriptResource(code, cursor),
        codeRun: (n, code) => n === "text" ? propertyModel.runScriptResourceWithCode(code)
                                           : propertyModel.runScriptResource(),
        editBegin: () => propertyModel.beginEdit(),
        editEnd: () => propertyModel.endEdit(),
        rowMenu: (n, editable) => propertyModel.showPropertyMenu("resource", -1, n, editable)
    })
    function humanizeName(s) { return naming.humanize(s) }
    // A value on one row: a reply from a model is paragraphs.
    function oneLine(v) { return String(v).replace(/\s*\n\s*/g, " ") }

    // A node's transform and each of its components, in one frame. One
    // definition, so the rows in every card start and end at the same x and
    // the values line up across them.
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
        // Stays where it is: a model's file has it there.
        property bool cardFixed: false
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
                        if (!card.isComponent || card.cardLocked || card.cardFixed || !(mouse.buttons & Qt.LeftButton))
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

    // A card being dragged by its header: which component, and the component
    // it would go in front of (-1: last; -2: nowhere yet).
    property int dragFrom: -1
    property int dropBefore: -2
    function dragOver(repeater, from, y) {
        dragFrom = from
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
            propertyModel.moveComponent(dragFrom, dropBefore)
        dragFrom = -1; dropBefore = -2
    }
    function cancelCardDrag() { dragFrom = -1; dropBefore = -2 }
    function dropMarkAbove(index) {
        return dragFrom >= 0 && dropBefore === index && index !== dragFrom
    }
    function dropMarkBelow(repeater, index) {
        if (dragFrom < 0 || dropBefore !== -1)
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

        // A knob is being learned for one of the rows: what to do, and a way
        // out of it.
        Rectangle {
            objectName: "learning"
            visible: propertyModel.learning !== ""
            Layout.fillWidth: true
            implicitHeight: learnRow.implicitHeight + 10
            color: theme.color.banner.infoBackground
            border.color: theme.color.banner.infoBorder
            border.width: 1
            radius: theme.metric.spacingSmall
            RowLayout {
                id: learnRow
                anchors { left: parent.left; right: parent.right; verticalCenter: parent.verticalCenter
                          leftMargin: 8; rightMargin: 6 }
                Text {
                    Layout.fillWidth: true
                    text: propertyModel.learning
                    wrapMode: Text.Wrap
                    color: theme.color.banner.infoText
                    font.pixelSize: theme.font.size.normal
                }
                PhButton {
                    text: qsTr("Cancel")
                    onClicked: propertyModel.stopLearning()
                }
            }
        }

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
                             !propertyModel.hasNode &&
                             !propertyModel.hasResource &&
                             propertyModel.scenePlays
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
                    !propertyModel.hasNode &&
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
            id: objectRows
            // Rows are made anew for other rows only: a value that moved would
            // take the focus from the field being typed in.
            readonly property string shape: propertyModel.hasObject
                ? [propertyModel.objectId].concat(propertyModel.objectProperties.map(
                      p => p.name + ":" + p.typeName)).join("\n") : ""
            onShapeChanged: model = shape === "" ? []
                : propertyModel.objectProperties.map((p, index) => index)
            delegate: PropertyField {
                required property int modelData
                enabled: !propertyModel.headerLocked
                prop: propertyModel.objectProperties[modelData] ?? ({})
                holes: propertyModel
                labelColumn: root.labels
                // Object rows have no per-node property revision; the object
                // snapshot counter drives imperative value re-sync instead.
                revisionKey: propertyModel.objectRevision
                commit: (n, v) => propertyModel.setObjectProperty(n, v)
                refCandidatesFor: t => propertyModel.getRefCandidates(t)
                commitRef: (n, id) => propertyModel.setObjectRefProperty(n, id)
                commitRefAsset: (n, p) => propertyModel.setObjectRefPropertyFromAsset(n, p)
                commitNewAsset: (n, t) => propertyModel.newObjectAsset(n, t)
                commitRefListElement: (n, i, id) => propertyModel.setObjectRefListElement(n, i, id)
                commitListElementValue: (n, i, v) => propertyModel.setObjectListElementValue(n, i, v)
                commitListElementKey: (n, i, k) => propertyModel.setObjectListElementKey(n, i, k)
                commitListAppend: (n) => propertyModel.appendObjectListElement(n)
                commitListRemove: (n, i) => propertyModel.removeObjectListElementAt(n, i)
                commitListMove: (n, from, to) => propertyModel.moveObjectListElement(n, from, to)
                rowMenu: (n, editable) => propertyModel.showPropertyMenu("object", -1, n, editable)
                commitExpression: (key, text) => propertyModel.setExpression("object", -1, key, text)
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

        // A tool's rows and actions that belong to no step stay above its steps.
        ResourceRows {}

        Flow {
            readonly property var actions: propertyModel.hasResource ? root.inStep(propertyModel.resourceActions, "") : []
            visible: actions.length > 0
            Layout.fillWidth: true
            spacing: theme.metric.spacingSmall
            Repeater {
                model: parent.actions
                delegate: PhButton {
                    required property var modelData
                    text: modelData.label
                    onClicked: propertyModel.runResourceAction(modelData.method)
                }
            }
        }

        // A tool's steps (PhProcedureResource), one card each.
        Repeater {
            id: stepCards
            readonly property var steps: propertyModel.hasProcedure ? propertyModel.procedureSteps : []
            readonly property var noStep: ({ name: "", title: "", help: "", state: "", commands: [] })
            readonly property string shape: steps.length === 0 ? ""
                : [propertyModel.resourceKey].concat(steps.map(s => s.name)).join("\n")
            onShapeChanged: model = steps.map((s, index) => index)
            delegate: PropertyCard {
                id: stepCard
                required property int modelData
                readonly property var step: stepCards.steps[modelData] ?? stepCards.noStep
                title: step.number + ". " + step.title + (step.state === "Done" ? "  \u2713" : "")
                toolTip: step.state === "NotReady" ? "Not yet: finish the steps above first" : step.help
                cardKey: "Procedure." + propertyModel.resourceTypeName + "." + step.name
                opacity: step.state === "NotReady" ? 0.55 : 1.0

                PhLabel {
                    visible: stepCard.step.help.length > 0
                    Layout.fillWidth: true
                    text: stepCard.step.help
                    wrapMode: Text.WordWrap
                    color: theme.color.textMuted
                }

                ResourceRows { step: stepCard.step.name }

                Flow {
                    readonly property var actions: root.inStep(propertyModel.resourceActions, stepCard.step.name)
                    visible: actions.length > 0
                    Layout.fillWidth: true
                    spacing: theme.metric.spacingSmall
                    Repeater {
                        model: parent.actions
                        delegate: PhButton {
                            required property var modelData
                            text: modelData.label
                            onClicked: propertyModel.runResourceAction(modelData.method)
                        }
                    }
                }

                // What the step's commands apply to, and the commands.
                PhComboField {
                    id: targetField
                    visible: stepCard.step.commands.length > 0
                    Layout.fillWidth: true
                    label: "Apply To"
                    labelColumn: root.labels
                    property var targets: stepCard.step.targets || []
                    model: targets.length > 0 ? targets : [{ id: "", label: "Nothing in an open scene to apply this to" }]
                    textRole: "label"
                    currentIndex: Math.max(0, targets.findIndex(t => t.id === stepCard.step.target))
                    onActivated: index => currentIndex = index
                    onOpened: targets = propertyModel.procedureTargets(stepCard.step.targetType)
                    readonly property string chosenId: targets.length > 0 && currentIndex >= 0 && currentIndex < targets.length ? targets[currentIndex].id : ""
                }

                Flow {
                    visible: stepCard.step.commands.length > 0
                    Layout.fillWidth: true
                    spacing: theme.metric.spacingSmall
                    Repeater {
                        model: stepCard.step.commands
                        delegate: PhButton {
                            required property var modelData
                            text: modelData.label
                            enabled: targetField.chosenId.length > 0 && stepCard.step.state !== "NotReady"
                            onClicked: propertyModel.runProcedureCommand(modelData.type, targetField.chosenId)
                        }
                    }
                }
            }
        }

        // ── Node (3D, layer, 2D) ─────────────────────────────────────────

        // Transform: a card like the components below, so the values line up.
        // Its rows are the node type's (PhMeta::TransformProperties), drawn like
        // any reflected row.
        PropertyCard {
            visible: propertyModel.hasNode
            title: "Transform"; cardKey: "Transform"
            hasMenu: true
            onMenuRequested: propertyModel.showTransformMenu()
            hasLock: true
            lockToolTip: "Lock the transform (the components stay editable)"
            cardLocked: propertyModel.headerTransformLocked
            onLockToggled: propertyModel.headerTransformLocked = !propertyModel.headerTransformLocked

            Repeater {
                model: propertyModel.hasNode ? propertyModel.transformRows : []
                delegate: PropertyField {
                    id: transformRow
                    readonly property string key: "node:" + modelData.name
                    property var changed: propertyModel.changedRow(key)
                    Connections {
                        target: propertyModel
                        function onRowChanged(key) {
                            if (key === transformRow.key)
                                transformRow.changed = propertyModel.changedRow(key)
                        }
                    }
                    enabled: root.transformEditable && modelData.decided !== true
                    prop: (modelData.expressions !== undefined
                           ? propertyModel.liveRows[key] : undefined)
                          ?? changed ?? modelData
                    labelColumn: root.labels
                    revisionKey: propertyModel.revision
                    objectKey: propertyModel.nodeKey
                    commit: (n, v) => propertyModel.setTransformProperty(n, v)
                    rowMenu: (n, editable) => propertyModel.showPropertyMenu("node", -1, n, editable && root.transformEditable)
                    commitExpression: (key, text) => propertyModel.setExpression("node", -1, key, text)
                    editBegin: () => propertyModel.beginEdit()
                    editEnd: () => propertyModel.endEdit()
                }
            }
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
                cardFixed: modelData.ofModel === true
                readonly property int compIndex: modelData.index
                readonly property bool editable: !propertyModel.headerLocked && !cardLocked
                dropAbove: root.dropMarkAbove(compIndex)
                dropBelow: root.dropMarkBelow(componentsRepeater, compIndex)
                onEnabledToggled: on => propertyModel.setComponentProperty(compIndex, "enabled", on)
                onLockToggled: propertyModel.setComponentProperty(compIndex, "locked", !cardLocked)
                onMenuRequested: propertyModel.showComponentMenu(compIndex)
                dragBounds: root
                dragDescriptor: propertyModel.componentDrag(compIndex)
                onDragMoved: y => root.dragOver(componentsRepeater, compIndex, y)
                onDropped: root.dropCard()
                onDragCanceled: root.cancelCardDrag()
                    PhErrorBanner { Layout.fillWidth: true; text: modelData.error ?? "" }

                    // The script this component runs, when it runs one.
                    RowLayout {
                        Layout.fillWidth: true
                        visible: (modelData.scriptClass ?? "") !== ""
                        spacing: 6
                        PhLabel {
                            text: modelData.scriptClass ?? ""
                            color: modelData.scriptMissing === true
                                   ? theme.color.error
                                   : theme.color.syntax.type
                            font.pixelSize: theme.font.size.tiny
                            elide: Text.ElideRight
                            Layout.fillWidth: true
                        }
                        PhToolButton {
                            visible: (modelData.scriptAsset ?? "") !== ""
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

                    Flow {
                        readonly property var actions: modelData.actions ?? []
                        visible: actions.length > 0
                        Layout.fillWidth: true
                        spacing: theme.metric.spacingSmall
                        Repeater {
                            model: parent.actions
                            delegate: PhButton {
                                required property var modelData
                                text: modelData.label
                                toolTip: modelData.toolTip
                                enabled: propertyModel.scenePlaying
                                onClicked: propertyModel.runComponentAction(compDelegate.compIndex, modelData.method)
                            }
                        }
                    }

                    // Generic properties from reflection (incl. mesh ref +
                    // materials ref-list for MeshRenderer)
                    Repeater {
                        model: modelData.properties ?? []
                        delegate: PropertyField {
                            id: componentRow
                            readonly property string key: compDelegate.compIndex + ":" + modelData.name
                            property var changed: propertyModel.changedRow(key)
                            Connections {
                                target: propertyModel
                                function onRowChanged(key) {
                                    if (key === componentRow.key)
                                        componentRow.changed = propertyModel.changedRow(key)
                                }
                            }
                            enabled: compDelegate.editable
                            prop: (modelData.readonly === true || modelData.moves === true
                                   || modelData.expressions !== undefined
                                   ? propertyModel.liveRows[key] : undefined)
                                  ?? changed ?? modelData
                            labelColumn: root.labels
                            revisionKey: propertyModel.revision
                            objectKey: propertyModel.nodeKey
                            commit: (n, v) => propertyModel.setComponentProperty(compDelegate.compIndex, n, v)
                            refCandidatesFor: t => propertyModel.getRefCandidates(t)
                            commitRef: (n, id) => propertyModel.setRefProperty(compDelegate.compIndex, n, id)
                            commitRefAsset: (n, p) => propertyModel.setRefPropertyFromAsset(compDelegate.compIndex, n, p)
                            commitNewAsset: (n, t) => propertyModel.newComponentAsset(compDelegate.compIndex, n, t)
                            commitRefListElement: (n, i, id) => propertyModel.setComponentRefListElement(compDelegate.compIndex, n, i, id)
                            commitRefListAsset: (n, i, p) => propertyModel.setComponentRefListElementFromAsset(compDelegate.compIndex, n, i, p)
                            commitListElementValue: (n, i, v) => propertyModel.setComponentListElementValue(compDelegate.compIndex, n, i, v)
                            commitListElementKey: (n, i, k) => propertyModel.setComponentListElementKey(compDelegate.compIndex, n, i, k)
                            commitListAppend: (n) => propertyModel.appendComponentListElement(compDelegate.compIndex, n)
                            commitListRemove: (n, i) => propertyModel.removeComponentListElementAt(compDelegate.compIndex, n, i)
                            commitListMove: (n, from, to) => propertyModel.moveComponentListElement(compDelegate.compIndex, n, from, to)
                            rowMenu: (n, editable) => propertyModel.showPropertyMenu("component", compDelegate.compIndex, n, editable)
                            commitExpression: (key, text) => propertyModel.setExpression("component", compDelegate.compIndex, key, text)
                            editBegin: () => propertyModel.beginEdit()
                            editEnd: () => propertyModel.endEdit()
                        }
                    }
            }
        }

        // Components the node keeps for plugins that are not loaded. Nothing
        // here can read them, so there is no card to edit: only what they are
        // and how to have them back.
        Repeater {
            model: propertyModel.hasNode ? propertyModel.absentComponents : []
            delegate: ColumnLayout {
                required property var modelData
                Layout.fillWidth: true
                Layout.leftMargin: 8; Layout.rightMargin: 8
                Layout.topMargin: 4
                spacing: 2
                PhLabel {
                    Layout.fillWidth: true
                    text: (modelData.plugin ?? "") !== ""
                          ? qsTr("%1 — missing plugin: %2").arg(modelData.type).arg(modelData.plugin)
                          : qsTr("%1 — missing plugin").arg(modelData.type)
                    font.bold: true
                    elide: Text.ElideRight
                    color: theme.color.textMuted
                }
                PhErrorBanner { Layout.fillWidth: true; text: modelData.message ?? "" }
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
