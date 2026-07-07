import QtQuick
import QtQuick.Controls
import "../common/controls"
import QtQuick.Layouts

Rectangle {
    id: root
    color: "#252526"; clip: true
    enabled: editorState.projectOpen

    // Friendly display name: split camelCase / letter-digit boundaries and
    // capitalize, e.g. "frameRate" -> "Frame Rate". Matches PropertyField.
    function humanizeName(s) {
        if (!s)
            return ""
        var out = s.replace(/([a-z])([A-Z])/g, "$1 $2")
                   .replace(/([A-Za-z])([0-9])/g, "$1 $2")
        return out.charAt(0).toUpperCase() + out.slice(1)
    }

    function normalizedDataType(port) {
        if (!port || !port.dataType)
            return "any"
        return ("" + port.dataType).toLowerCase()
    }

    function portColor(port) {
        if (!port)
            return "#6a6d75"
        if (port.kind === "exec")
            return "#f2c14e"

        var t = normalizedDataType(port)
        if (t === "number" || t === "float" || t === "double" || t === "int")
            return "#4fc1ff"
        if (t === "bool" || t === "boolean")
            return "#c586c0"
        if (t === "string" || t === "text" || t === "path")
            return "#6a9955"
        if (t.indexOf("image") >= 0)
            return "#d16dff"
        if (t.indexOf("texture") >= 0)
            return "#4ec9b0"
        if (t.indexOf("vec") >= 0 || t.indexOf("vector") >= 0)
            return "#9cdcfe"
        if (t.indexOf("object") >= 0 || t.indexOf("ref") >= 0)
            return "#b5cea8"
        if (t === "any")
            return "#8a8d94"
        return "#d7ba7d"
    }

    // Opaque cover while no project is open.
    Rectangle {
        anchors.fill: parent
        z: 100
        visible: !editorState.projectOpen
        color: "#252526"
        Text { anchors.centerIn: parent; text: "No project open"
               color: "#555555"; font.pixelSize: 11 }
    }

    // Unity-style preview footer; zero-height when nothing previewable.
    PreviewArea {
        id: previewArea
        anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
    }

    ScrollView {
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
               text: "No selection"; color: "#555555"; font.pixelSize: 11 }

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
                    color: "#cccccc"; font.pixelSize: 11; font.bold: true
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
                Text { text: "Name"; color: "#aaaaaa"; font.pixelSize: 11; Layout.preferredWidth: 40 }
                PhTextField {
                    Layout.fillWidth: true
                    // Imperative sync (not a live text binding) so external
                    // property changes don't clobber in-progress typing.
                    readonly property string modelName: propertyModel.headerName
                    onModelNameChanged: if (!activeFocus) text = modelName
                    Component.onCompleted: text = modelName
                    enabled: propertyModel.headerNameEditable
                    font.pixelSize: 12; color: "#ffffff"; leftPadding: 6; implicitHeight: 26
                    background: Rectangle { color: "#3c3c3c"; radius: 3 }
                    onEditingFinished: if (propertyModel.headerNameEditable)
                                           propertyModel.headerName = text
                }
            }

            // Tag (nodes only)
            RowLayout {
                visible: propertyModel.headerHasTag
                Layout.fillWidth: true; spacing: 4
                Text { text: "Tag"; color: "#aaaaaa"; font.pixelSize: 11; Layout.preferredWidth: 40 }
                PhTextField {
                    Layout.fillWidth: true
                    enabled: !propertyModel.headerLocked
                    readonly property string modelTag: propertyModel.headerTag
                    onModelTagChanged: if (!activeFocus) text = modelTag
                    Component.onCompleted: text = modelTag
                    font.pixelSize: 11; color: "#cccccc"; leftPadding: 4; implicitHeight: 24
                    background: Rectangle { color: "#3c3c3c"; radius: 2 }
                    onEditingFinished: if (!propertyModel.headerLocked)
                                           propertyModel.headerTag = text
                }
            }

            // Asset path (resources only)
            RowLayout {
                visible: propertyModel.headerHasAssetPath
                Layout.fillWidth: true; spacing: 4
                Text { text: "Path"; color: "#aaaaaa"; font.pixelSize: 11; Layout.preferredWidth: 40 }
                Text {
                    Layout.fillWidth: true; text: propertyModel.headerAssetPath
                    color: "#888888"; font.pixelSize: 10; elide: Text.ElideMiddle
                }
                PhToolButton {
                    implicitWidth: 20; implicitHeight: 20
                    onClicked: propertyModel.revealAssetPath()
                    contentItem: Image {
                        anchors.centerIn: parent
                        source: "image://phicon/external-link?color=%23999999"
                        sourceSize.width: 12; sourceSize.height: 12
                        width: 12; height: 12; smooth: true
                    }
                }
            }

            Rectangle { Layout.fillWidth: true; Layout.topMargin: 2
                        implicitHeight: 1; color: "#3c3c3c" }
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
                revisionKey: propertyModel.revision
                commit: (n, v) => propertyModel.setSceneProperty(n, v)
                editBegin: () => propertyModel.beginEdit()
                editEnd: () => propertyModel.endEdit()
            }
        }

        // ── Selected object (e.g. graph node) ──────────────────────────────

        // Inputs (graph-node input ports): name / type / live value, read-only.
        Rectangle { visible: propertyModel.hasObject && propertyModel.objectInputs.length > 0
            Layout.fillWidth: true; implicitHeight: 20; color: "#2d2d2d"
            Text { anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter
                   leftPadding: 8; text: "Inputs"; color: "#4ec9b0"; font.pixelSize: 11; font.bold: true } }

        Repeater {
            model: propertyModel.hasObject ? propertyModel.objectInputs : []
            delegate: RowLayout {
                Layout.fillWidth: true; spacing: 6
                Rectangle {
                    Layout.preferredWidth: 10; Layout.preferredHeight: 10
                    radius: 5
                    color: root.portColor(modelData)
                    border.color: "#1e1e1e"; border.width: 1
                }
                Text { text: root.humanizeName(modelData.name ?? ""); color: "#cccccc"; font.pixelSize: 11
                       Layout.preferredWidth: 70; elide: Text.ElideRight }
                Text { text: modelData.dataType ?? ""; color: "#808080"; font.pixelSize: 10 }
                Item { Layout.fillWidth: true }
                // Live value (refreshed each tick) falling back to the snapshot.
                Text { text: propertyModel.objectPortValues[modelData.id] ?? modelData.value ?? ""
                       color: "#9cdcfe"; font.pixelSize: 11
                       horizontalAlignment: Text.AlignRight; elide: Text.ElideLeft
                       Layout.maximumWidth: 110 }
            }
        }

        // Outputs (graph-node output ports): name / type / live value, read-only.
        Rectangle { visible: propertyModel.hasObject && propertyModel.objectOutputs.length > 0
            Layout.fillWidth: true; implicitHeight: 20; color: "#2d2d2d"
            Text { anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter
                   leftPadding: 8; text: "Outputs"; color: "#ce9178"; font.pixelSize: 11; font.bold: true } }

        Repeater {
            model: propertyModel.hasObject ? propertyModel.objectOutputs : []
            delegate: RowLayout {
                Layout.fillWidth: true; spacing: 6
                Rectangle {
                    Layout.preferredWidth: 10; Layout.preferredHeight: 10
                    radius: 5
                    color: root.portColor(modelData)
                    border.color: "#1e1e1e"; border.width: 1
                }
                Text { text: root.humanizeName(modelData.name ?? ""); color: "#cccccc"; font.pixelSize: 11
                       Layout.preferredWidth: 70; elide: Text.ElideRight }
                Text { text: modelData.dataType ?? ""; color: "#808080"; font.pixelSize: 10 }
                Item { Layout.fillWidth: true }
                // Live value (refreshed each tick) falling back to the snapshot.
                Text { text: propertyModel.objectPortValues[modelData.id] ?? modelData.value ?? ""
                       color: "#9cdcfe"; font.pixelSize: 11
                       horizontalAlignment: Text.AlignRight; elide: Text.ElideLeft
                       Layout.maximumWidth: 110 }
            }
        }

        // Properties: the node's editable reflected parameters (the same set the
        // node editor shows inline), gathered here for full-width editing.
        Rectangle { visible: propertyModel.hasObject && propertyModel.objectProperties.length > 0
            Layout.fillWidth: true; implicitHeight: 20; color: "#2d2d2d"
            Text { anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter
                   leftPadding: 8; text: "Properties"; color: "#c586c0"; font.pixelSize: 11; font.bold: true } }

        Repeater {
            model: propertyModel.hasObject ? propertyModel.objectProperties : []
            delegate: PropertyField {
                enabled: !propertyModel.headerLocked
                prop: modelData
                // Object rows have no per-node property revision; the object
                // snapshot counter drives imperative value re-sync instead.
                revisionKey: propertyModel.objectRevision
                commit: (n, v) => propertyModel.setObjectProperty(n, v)
                // Scene-object references (graph node target) are stored as a
                // bare id, so committing the chosen id is a plain string set.
                refCandidatesFor: t => propertyModel.getRefCandidates(t)
                commitRef: (n, id) => propertyModel.setObjectRefProperty(n, id)
                editBegin: () => propertyModel.beginEdit()
                editEnd: () => propertyModel.endEdit()
            }
        }

        // ── Resource ─────────────────────────────────────────────────────

        Rectangle {
            visible: propertyModel.hasScriptResource
            Layout.fillWidth: true
            implicitHeight: scriptTools.implicitHeight + 12
            color: "#2d2d2d"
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
                        color: "#9cdcfe"
                        font.pixelSize: 11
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
                    color: "#cccccc"
                    font.pixelSize: 11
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
                    color: "#9cdcfe"
                    font.pixelSize: 11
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
                    color: "#f48771"
                    font.pixelSize: 11
                    font.family: "monospace"
                }
            }
        }

        Repeater {
            model: propertyModel.hasResource ? propertyModel.resourceProperties : []
            delegate: PropertyField {
                prop: modelData
                revisionKey: propertyModel.revision
                objectKey: propertyModel.resourceKey
                commit: (n, v) => propertyModel.setResourceProperty(n, v)
                refCandidatesFor: t => propertyModel.getRefCandidates(t)
                commitRef: (n, id) => propertyModel.setResourceRefProperty(n, id)
                commitRefAsset: (n, p) => propertyModel.setResourceRefPropertyFromAsset(n, p)
                codeComplete: (n, code, cursor) => propertyModel.completeScriptResource(code, cursor)
                codeRun: (n, code) => n === "code" ? propertyModel.runScriptResourceWithCode(code)
                                                    : propertyModel.runScriptResource()
                editBegin: () => propertyModel.beginEdit()
                editEnd: () => propertyModel.endEdit()
            }
        }

        // ── 2D Node ──────────────────────────────────────────────────────

        Rectangle { visible: propertyModel.hasNode2d; Layout.fillWidth: true; implicitHeight: 20; color: "#2d2d2d"
            Text { anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter
                   leftPadding: 8; text: "Transform"; color: "#569cd6"; font.pixelSize: 11; font.bold: true } }

        PhVec2Field { visible: propertyModel.hasNode2d
            enabled: !propertyModel.headerLocked
            label: "Position"; decimals: 1; step: 1.0
            syncKey: propertyModel.nodeKey2d; forceSyncKey: propertyModel.nodeKey2d
            vx: propertyModel.posX2d; vy: propertyModel.posY2d
            onXCommit: v => propertyModel.posX2d = v
            onYCommit: v => propertyModel.posY2d = v
            onEditBegin: propertyModel.beginEdit(); onEditEnd: propertyModel.endEdit()
        }
        PhFloatField { visible: propertyModel.hasNode2d
            enabled: !propertyModel.headerLocked
            label: "Rotation"; decimals: 2; step: 1.0
            syncKey: propertyModel.nodeKey2d; forceSyncKey: propertyModel.nodeKey2d
            value: propertyModel.rot2d
            onCommit: v => propertyModel.rot2d = v
            onEditBegin: propertyModel.beginEdit(); onEditEnd: propertyModel.endEdit()
        }
        PhVec2Field { visible: propertyModel.hasNode2d
            enabled: !propertyModel.headerLocked
            label: "Scale"; decimals: 3; step: 0.01
            syncKey: propertyModel.nodeKey2d; forceSyncKey: propertyModel.nodeKey2d
            vx: propertyModel.scaleX2d; vy: propertyModel.scaleY2d
            onXCommit: v => propertyModel.scaleX2d = v
            onYCommit: v => propertyModel.scaleY2d = v
            onEditBegin: propertyModel.beginEdit(); onEditEnd: propertyModel.endEdit()
        }
        PhVec2Field { visible: propertyModel.hasNode2d
            enabled: !propertyModel.headerLocked
            label: "Size"; decimals: 1; step: 1.0
            syncKey: propertyModel.nodeKey2d; forceSyncKey: propertyModel.nodeKey2d
            vx: propertyModel.sizeW; vy: propertyModel.sizeH
            onXCommit: v => propertyModel.sizeW = v
            onYCommit: v => propertyModel.sizeH = v
            onEditBegin: propertyModel.beginEdit(); onEditEnd: propertyModel.endEdit()
        }
        PhVec2Field { visible: propertyModel.hasNode2d
            enabled: !propertyModel.headerLocked
            label: "Pivot"; decimals: 3; step: 0.01
            syncKey: propertyModel.nodeKey2d; forceSyncKey: propertyModel.nodeKey2d
            vx: propertyModel.pivotX; vy: propertyModel.pivotY
            onXCommit: v => propertyModel.pivotX = v
            onYCommit: v => propertyModel.pivotY = v
            onEditBegin: propertyModel.beginEdit(); onEditEnd: propertyModel.endEdit()
        }
        PhFloatField { visible: propertyModel.hasNode2d
            enabled: !propertyModel.headerLocked
            label: "Opacity"
            slider: true; min: 0; max: 1; step: 0.01
            syncKey: propertyModel.nodeKey2d; forceSyncKey: propertyModel.nodeKey2d
            value: propertyModel.opacity2d
            onCommit: v => propertyModel.opacity2d = v
            onEditBegin: propertyModel.beginEdit(); onEditEnd: propertyModel.endEdit()
        }
        Rectangle { visible: propertyModel.hasNode2d; Layout.fillWidth: true; implicitHeight: 20; color: "#2d2d2d"
            Text { anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter
                   leftPadding: 8; text: "Components"; color: "#569cd6"; font.pixelSize: 11; font.bold: true } }

        Repeater {
            model: propertyModel.hasNode2d ? propertyModel.components2d : []
            delegate: Rectangle {
                id: comp2dDelegate
                Layout.fillWidth: true; Layout.bottomMargin: 2
                color: "#2d2d2d"; radius: 4
                implicitHeight: c2dBody.implicitHeight + 16
                readonly property int compIndex: modelData.index
                ColumnLayout {
                    id: c2dBody
                    anchors { left: parent.left; right: parent.right; top: parent.top; margins: 8 }
                    spacing: 4
                    RowLayout {
                        Layout.fillWidth: true
                        Text { text: modelData.type ?? ""; color: "#dcdcaa"; font.pixelSize: 11; font.bold: true }
                        Item { Layout.fillWidth: true }
                        PhToolButton {
                            text: "x"; font.pixelSize: 8
                            implicitWidth: 18; implicitHeight: 18
                            enabled: !propertyModel.headerLocked
                            onClicked: propertyModel.removeComponent2dAt(modelData.index)
                        }
                    }

                    Repeater {
                        model: modelData.properties ?? []
                        delegate: PropertyField {
                            enabled: !propertyModel.headerLocked
                            prop: modelData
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
            Layout.fillWidth: true; font.pixelSize: 9; implicitHeight: 22
            onClicked: propertyModel.showAddComponentMenu2d()
        }

        // ── 3D Node ──────────────────────────────────────────────────────

        // Transform header
        Rectangle { visible: propertyModel.hasNode; Layout.fillWidth: true; implicitHeight: 20; color: "#2d2d2d"
            Text { anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter
                   leftPadding: 8; text: "Transform"; color: "#569cd6"; font.pixelSize: 11; font.bold: true } }

        // Position
        PhVec3Field { visible: propertyModel.hasNode
            enabled: !propertyModel.headerLocked
            label: "Position"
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
            label: "Rotation"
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
            label: "Scale"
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
        Rectangle { visible: propertyModel.hasNode; Layout.fillWidth: true; implicitHeight: 20; color: "#2d2d2d"
            Text { anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter
                   leftPadding: 8; text: "Components"; color: "#569cd6"; font.pixelSize: 11; font.bold: true } }

        // Component list
        Repeater {
            model: propertyModel.hasNode ? propertyModel.components : []
            delegate: Rectangle {
                id: compDelegate
                Layout.fillWidth: true; Layout.bottomMargin: 2
                color: "#2d2d2d"; radius: 4
                implicitHeight: cBody.implicitHeight + 16

                readonly property int compIndex: modelData.index

                ColumnLayout {
                    id: cBody
                    anchors { left: parent.left; right: parent.right; top: parent.top; margins: 8 }
                    spacing: 4
                    RowLayout {
                        Layout.fillWidth: true
                        Text { text: modelData.type ?? ""; color: "#dcdcaa"; font.pixelSize: 11; font.bold: true }
                        Item { Layout.fillWidth: true }
                        PhToolButton {
                            text: "x"; font.pixelSize: 8
                            implicitWidth: 18; implicitHeight: 18
                            enabled: !propertyModel.headerLocked
                            onClicked: propertyModel.removeComponentAt(modelData.index)
                        }
                    }
                    // Generic properties from reflection (incl. mesh ref +
                    // materials ref-list for MeshRenderer)
                    Repeater {
                        model: modelData.properties ?? []
                        delegate: PropertyField {
                            enabled: !propertyModel.headerLocked
                            prop: modelData
                            revisionKey: propertyModel.revision
                            objectKey: propertyModel.nodeKey
                            commit: (n, v) => propertyModel.setComponentProperty(compDelegate.compIndex, n, v)
                            refCandidatesFor: t => propertyModel.getRefCandidates(t)
                            commitRef: (n, id) => propertyModel.setRefProperty(compDelegate.compIndex, n, id)
                            commitRefAsset: (n, p) => propertyModel.setRefPropertyFromAsset(compDelegate.compIndex, n, p)
                            commitRefListElement: (n, i, id) => propertyModel.setComponentRefListElement(compDelegate.compIndex, n, i, id)
                            commitRefListAsset: (n, i, p) => propertyModel.setComponentRefListElementFromAsset(compDelegate.compIndex, n, i, p)
                            commitListElementValue: (n, i, v) => propertyModel.setComponentListElementValue(compDelegate.compIndex, n, i, v)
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
            Layout.fillWidth: true; font.pixelSize: 9; implicitHeight: 22
            onClicked: propertyModel.showAddComponentMenu()
        }

            Item { Layout.preferredHeight: 8 }
        }
    }
}
