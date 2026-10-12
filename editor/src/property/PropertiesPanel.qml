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
        codeComplete: (n, code, cursor) => propertyModel.completeScriptResource(code, cursor),
        codeRun: (n, code) => n === "text" ? propertyModel.runScriptResourceWithCode(code)
                                           : propertyModel.runScriptResource(),
        editBegin: () => propertyModel.beginEdit(),
        editEnd: () => propertyModel.endEdit()
    })
    function humanizeName(s) { return naming.humanize(s) }

    // One label column for every row in the panel, so the values line up.
    readonly property PhLabelColumn labels: PhLabelColumn {
        availableWidth: propScroll.availableWidth - 16
    }

    // Port tints and the type -> role mapping live in PhPortPalette, shared
    // with the other panel that draws these ports.
    property PhPortPalette ports: PhPortPalette {}
    function normalizedDataType(port) { return ports.normalizedType(port) }
    function portColor(port) { return ports.colorFor(port) }

    // A script dropped anywhere on the panel becomes a component of whatever
    // is being looked at -- the same thing dropping it on the node's outliner
    // row does, reached from where the components already are.
    DropArea {
        anchors.fill: parent
        z: 99
        keys: [editor.dragKey]
        property bool acceptable: false

        onEntered: (drag) => {
            var desc = drag.getDataAsString(editor.dragKey)
            acceptable = !!desc && propertyModel.canDropComponent(desc)
            if (!acceptable)
                drag.accepted = false
        }
        onExited: acceptable = false
        onDropped: (drop) => {
            acceptable = false
            var desc = drop.getDataAsString(editor.dragKey)
            if (!desc || !propertyModel.dropComponent(desc))
                return
            drop.accept()
        }

        Rectangle {
            anchors.fill: parent
            visible: parent.containsDrag && parent.acceptable
            color: theme.color.accent
            opacity: 0.10
            border.color: theme.color.accent
            border.width: 1
        }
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
                    color: theme.color.text; font.pixelSize: theme.font.size.normal; font.bold: true
                    elide: Text.ElideRight
                }
                // Scene playback controls, shown only when the scene itself is
                // inspected (not a node / object / resource inside it).
                PhPlaybackBar {
                    visible: propertyModel.hasScene && !propertyModel.hasObject &&
                             !propertyModel.hasNode && !propertyModel.hasNode2d &&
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
                    // property changes don't clobber in-progress typing.
                    readonly property string modelName: propertyModel.headerName
                    onModelNameChanged: if (!activeFocus) text = modelName
                    Component.onCompleted: text = modelName
                    enabled: propertyModel.headerNameEditable
                    font.pixelSize: theme.font.size.medium; color: theme.color.textBright
                    leftPadding: 6; implicitHeight: 26
                    background: Rectangle { color: theme.color.field.backgroundFlat
                                            radius: theme.metric.radius }
                    onEditingFinished: if (propertyModel.headerNameEditable)
                                           propertyModel.headerName = text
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
                    !propertyModel.hasNode && !propertyModel.hasNode2d &&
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
                Item { Layout.fillWidth: true }
                // Live value (refreshed each tick) falling back to the snapshot.
                Text { text: propertyModel.objectPortValues[modelData.id] ?? modelData.value ?? ""
                       color: theme.color.syntax.value; font.pixelSize: theme.font.size.normal
                       horizontalAlignment: Text.AlignRight; elide: Text.ElideLeft
                       Layout.maximumWidth: 110 }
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
                Item { Layout.fillWidth: true }
                // Live value (refreshed each tick) falling back to the snapshot.
                Text { text: propertyModel.objectPortValues[modelData.id] ?? modelData.value ?? ""
                       color: theme.color.syntax.value; font.pixelSize: theme.font.size.normal
                       horizontalAlignment: Text.AlignRight; elide: Text.ElideLeft
                       Layout.maximumWidth: 110 }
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
                codeComplete: root.resourceHooks.codeComplete
                codeRun: root.resourceHooks.codeRun
                editBegin: root.resourceHooks.editBegin
                editEnd: root.resourceHooks.editEnd
            }
        }

        // ── 2D Node ──────────────────────────────────────────────────────

        Rectangle { visible: propertyModel.hasNode2d; Layout.fillWidth: true; implicitHeight: 20; color: theme.color.section.background
            Text { anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter
                   leftPadding: 8; text: "Transform"; color: theme.color.section.title
                   font.pixelSize: theme.font.size.normal; font.bold: true } }

        PhVec2Field { visible: propertyModel.hasNode2d
            enabled: !propertyModel.headerLocked
            label: "Position"; labelWidth: root.labels.width; decimals: 1; step: 1.0
            syncKey: propertyModel.nodeKey2d; forceSyncKey: propertyModel.nodeKey2d
            vx: propertyModel.posX2d; vy: propertyModel.posY2d
            onXCommit: v => propertyModel.posX2d = v
            onYCommit: v => propertyModel.posY2d = v
            onEditBegin: propertyModel.beginEdit(); onEditEnd: propertyModel.endEdit()
        }
        PhFloatField { visible: propertyModel.hasNode2d
            enabled: !propertyModel.headerLocked
            label: "Rotation"; labelWidth: root.labels.width; decimals: 2; step: 1.0
            syncKey: propertyModel.nodeKey2d; forceSyncKey: propertyModel.nodeKey2d
            value: propertyModel.rot2d
            onCommit: v => propertyModel.rot2d = v
            onEditBegin: propertyModel.beginEdit(); onEditEnd: propertyModel.endEdit()
        }
        PhVec2Field { visible: propertyModel.hasNode2d
            enabled: !propertyModel.headerLocked
            label: "Scale"; labelWidth: root.labels.width; decimals: 3; step: 0.01
            syncKey: propertyModel.nodeKey2d; forceSyncKey: propertyModel.nodeKey2d
            vx: propertyModel.scaleX2d; vy: propertyModel.scaleY2d
            onXCommit: v => propertyModel.scaleX2d = v
            onYCommit: v => propertyModel.scaleY2d = v
            onEditBegin: propertyModel.beginEdit(); onEditEnd: propertyModel.endEdit()
        }
        PhVec2Field { visible: propertyModel.hasNode2d
            enabled: !propertyModel.headerLocked
            label: "Size"; labelWidth: root.labels.width; decimals: 1; step: 1.0
            syncKey: propertyModel.nodeKey2d; forceSyncKey: propertyModel.nodeKey2d
            vx: propertyModel.sizeW; vy: propertyModel.sizeH
            onXCommit: v => propertyModel.sizeW = v
            onYCommit: v => propertyModel.sizeH = v
            onEditBegin: propertyModel.beginEdit(); onEditEnd: propertyModel.endEdit()
        }
        PhVec2Field { visible: propertyModel.hasNode2d
            enabled: !propertyModel.headerLocked
            label: "Pivot"; labelWidth: root.labels.width; decimals: 3; step: 0.01
            syncKey: propertyModel.nodeKey2d; forceSyncKey: propertyModel.nodeKey2d
            vx: propertyModel.pivotX; vy: propertyModel.pivotY
            onXCommit: v => propertyModel.pivotX = v
            onYCommit: v => propertyModel.pivotY = v
            onEditBegin: propertyModel.beginEdit(); onEditEnd: propertyModel.endEdit()
        }
        PhFloatField { visible: propertyModel.hasNode2d
            enabled: !propertyModel.headerLocked
            label: "Opacity"; labelWidth: root.labels.width
            slider: true; min: 0; max: 1; step: 0.01
            syncKey: propertyModel.nodeKey2d; forceSyncKey: propertyModel.nodeKey2d
            value: propertyModel.opacity2d
            onCommit: v => propertyModel.opacity2d = v
            onEditBegin: propertyModel.beginEdit(); onEditEnd: propertyModel.endEdit()
        }
        Rectangle { visible: propertyModel.hasNode2d; Layout.fillWidth: true; implicitHeight: 20; color: theme.color.section.background
            Text { anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter
                   leftPadding: 8; text: "Components"; color: theme.color.section.title
                   font.pixelSize: theme.font.size.normal; font.bold: true } }

        Repeater {
            model: propertyModel.hasNode2d ? propertyModel.components2d : []
            delegate: Rectangle {
                id: comp2dDelegate
                Layout.fillWidth: true; Layout.bottomMargin: 2
                color: theme.color.section.background; radius: theme.metric.spacingSmall
                implicitHeight: c2dBody.implicitHeight + 16
                readonly property int compIndex: modelData.index
                ColumnLayout {
                    id: c2dBody
                    anchors { left: parent.left; right: parent.right; top: parent.top; margins: 8 }
                    spacing: 4
                    RowLayout {
                        Layout.fillWidth: true
                        Text { text: modelData.type ?? ""; color: theme.color.syntax.type
                                font.pixelSize: theme.font.size.normal; font.bold: true }
                        Item { Layout.fillWidth: true }
                        PhToolButton {
                            text: "x"; font.pixelSize: theme.font.size.tiny - 1
                            implicitWidth: 18; implicitHeight: 18
                            enabled: !propertyModel.headerLocked
                            onClicked: propertyModel.removeComponent2dAt(modelData.index)
                        }
                    }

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
                            onClicked: propertyModel.editComponent2dScript(
                                           comp2dDelegate.compIndex)
                        }
                        PhToolButton {
                            // The way back for a script whose file is gone: the
                            // values authored against it stay on the object.
                            text: qsTr("Reassign...")
                            font.pixelSize: theme.font.size.tiny
                            implicitHeight: 18
                            enabled: !propertyModel.headerLocked
                            onClicked: propertyModel.reassignComponent2dScript(
                                           comp2dDelegate.compIndex)
                        }
                        PhToolButton {
                            text: qsTr("Remove Script")
                            font.pixelSize: theme.font.size.tiny
                            implicitHeight: 18
                            enabled: !propertyModel.headerLocked
                            onClicked: propertyModel.removeComponent2dScript(
                                           comp2dDelegate.compIndex)
                        }
                    }
                    PhErrorBanner { Layout.fillWidth: true; text: modelData.error ?? "" }

                    Repeater {
                        model: modelData.properties ?? []
                        delegate: PropertyField {
                            enabled: !propertyModel.headerLocked
                            prop: modelData
                            labelColumn: root.labels
                            revisionKey: propertyModel.revision
                            objectKey: propertyModel.nodeKey2d
                            commit: (n, v) => propertyModel.setComponent2dProperty(comp2dDelegate.compIndex, n, v)
                            refCandidatesFor: t => propertyModel.getRefCandidates(t)
                            commitRef: (n, id) => propertyModel.setRefProperty2d(comp2dDelegate.compIndex, n, id)
                            commitRefAsset: (n, p) => propertyModel.setRefPropertyFromAsset2d(comp2dDelegate.compIndex, n, p)
                            editBegin: () => propertyModel.beginEdit()
                            editEnd: () => propertyModel.endEdit()
                        }
                    }
                }
            }
        }

        PhButton {
            visible: propertyModel.hasNode2d; text: "Add Component"
            enabled: !propertyModel.headerLocked
            Layout.fillWidth: true; font.pixelSize: theme.font.size.tiny; implicitHeight: 22
            onClicked: propertyModel.showAddComponentMenu2d()
        }

        // ── 3D Node ──────────────────────────────────────────────────────

        // Transform header
        Rectangle { visible: propertyModel.hasNode; Layout.fillWidth: true; implicitHeight: 20; color: theme.color.section.background
            Text { anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter
                   leftPadding: 8; text: "Transform"; color: theme.color.section.title
                   font.pixelSize: theme.font.size.normal; font.bold: true } }

        // Position
        PhVec3Field { visible: propertyModel.hasNode
            enabled: !propertyModel.headerLocked
            label: "Position"; labelWidth: root.labels.width
            decimals: propertyModel.positionMeta.decimals ?? 3
            step:     propertyModel.positionMeta.step     ?? 0.1
            syncKey: propertyModel.revision
            forceSyncKey: propertyModel.nodeKey
            vx: propertyModel.posX; vy: propertyModel.posY; vz: propertyModel.posZ
            onXCommit: v => propertyModel.posX = v
            onYCommit: v => propertyModel.posY = v
            onZCommit: v => propertyModel.posZ = v
            onEditBegin: propertyModel.beginEdit(); onEditEnd: propertyModel.endEdit() }

        // Rotation
        PhVec3Field { visible: propertyModel.hasNode
            enabled: !propertyModel.headerLocked
            label: "Rotation"; labelWidth: root.labels.width
            decimals: propertyModel.rotationMeta.decimals ?? 2
            step:     propertyModel.rotationMeta.step     ?? 1.0
            syncKey: propertyModel.revision
            forceSyncKey: propertyModel.nodeKey
            vx: propertyModel.rotX; vy: propertyModel.rotY; vz: propertyModel.rotZ
            onXCommit: v => propertyModel.rotX = v
            onYCommit: v => propertyModel.rotY = v
            onZCommit: v => propertyModel.rotZ = v
            onEditBegin: propertyModel.beginEdit(); onEditEnd: propertyModel.endEdit() }

        // Scale
        PhVec3Field { visible: propertyModel.hasNode
            enabled: !propertyModel.headerLocked
            label: "Scale"; labelWidth: root.labels.width
            decimals: propertyModel.scaleMeta.decimals ?? 3
            step:     propertyModel.scaleMeta.step     ?? 0.01
            syncKey: propertyModel.revision
            forceSyncKey: propertyModel.nodeKey
            vx: propertyModel.scaleX; vy: propertyModel.scaleY; vz: propertyModel.scaleZ
            onXCommit: v => propertyModel.scaleX = v
            onYCommit: v => propertyModel.scaleY = v
            onZCommit: v => propertyModel.scaleZ = v
            onEditBegin: propertyModel.beginEdit(); onEditEnd: propertyModel.endEdit() }

        // Components header
        Rectangle { visible: propertyModel.hasNode; Layout.fillWidth: true; implicitHeight: 20; color: theme.color.section.background
            Text { anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter
                   leftPadding: 8; text: "Components"; color: theme.color.section.title
                   font.pixelSize: theme.font.size.normal; font.bold: true } }

        // Component list
        Repeater {
            model: propertyModel.hasNode ? propertyModel.components : []
            delegate: Rectangle {
                id: compDelegate
                Layout.fillWidth: true; Layout.bottomMargin: 2
                color: theme.color.section.background; radius: theme.metric.spacingSmall
                implicitHeight: cBody.implicitHeight + 16

                readonly property int compIndex: modelData.index

                ColumnLayout {
                    id: cBody
                    anchors { left: parent.left; right: parent.right; top: parent.top; margins: 8 }
                    spacing: 4
                    RowLayout {
                        Layout.fillWidth: true
                        Text { text: modelData.type ?? ""; color: theme.color.syntax.type
                                font.pixelSize: theme.font.size.normal; font.bold: true }
                        Item { Layout.fillWidth: true }
                        PhToolButton {
                            text: "x"; font.pixelSize: theme.font.size.tiny - 1
                            implicitWidth: 18; implicitHeight: 18
                            enabled: !propertyModel.headerLocked
                            onClicked: propertyModel.removeComponentAt(modelData.index)
                        }
                    }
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
                            enabled: !propertyModel.headerLocked
                            onClicked: propertyModel.reassignComponentScript(
                                           compDelegate.compIndex)
                        }
                        PhToolButton {
                            text: qsTr("Remove Script")
                            font.pixelSize: theme.font.size.tiny
                            implicitHeight: 18
                            enabled: !propertyModel.headerLocked
                            onClicked: propertyModel.removeComponentScript(
                                           compDelegate.compIndex)
                        }
                    }

                    // Generic properties from reflection (incl. mesh ref +
                    // materials ref-list for MeshRenderer)
                    Repeater {
                        model: modelData.properties ?? []
                        delegate: PropertyField {
                            enabled: !propertyModel.headerLocked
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
                            editBegin: () => propertyModel.beginEdit()
                            editEnd: () => propertyModel.endEdit()
                        }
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
