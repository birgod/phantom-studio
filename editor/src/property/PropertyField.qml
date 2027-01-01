import QtQuick
import QtQuick.Controls
import PhantomEditor
import QtQuick.Layouts

// Single reflection-driven property editor row, shared by every inspectable
// object (scene / resource / 2D & 3D component). The host supplies the property
// descriptor and a `commit(name, value)` callback. The editor is resolved from
// the descriptor (typeName + meta + readonly) by `editorFor()` and only that
// one component is instantiated; the inline components capture this scope, so
// they read `prop` and call `doCommit` directly.
GridLayout {
    id: field

    // Property descriptor: {name, typeName, typeLabel, value, readonly, meta,
    // enumValues, options, refTypeName, valueName}.
    property var prop: ({})
    // One line per row, for a graph node's body: a narrower label, and the
    // editors that need several lines (a table, code, a matrix) give way to a
    // summary that says to edit the row in the property panel.
    property bool compact: false
    // The panel's shared label column. Without one the label keeps a fixed
    // width.
    property PhLabelColumn labelColumn: null
    // Keys driving imperative re-sync of value rows (revision + object identity).
    property var revisionKey: 0
    property var objectKey: 0
    // commit(name, value): apply an edited value. Required for editing.
    property var commit: function(name, value) {}
    // Edit-gesture boundaries (live apply between begin/end, one undo on end).
    property var editBegin: function() {}
    property var editEnd: function() {}

    // Optional resource-reference hooks; when null, refs render read-only.
    property var refCandidatesFor: null  // function(refTypeName) -> [{id,name}]
    property var commitRef: null         // function(name, objectId)
    property var commitRefAsset: null    // function(name, assetPath)
    // Optional: make an asset for a row that says it can (PhMeta::NewAsset)
    // and choose it -- function(name, typeName). Without it "New ..." is not
    // offered.
    property var commitNewAsset: null
    // Optional: function() -> [{tag, count}], those of the scene's nodes, for
    // the widget "tag". Without it a tag is typed.
    property var sceneTags: null
    // Optional reference-list element hooks (e.g. MeshRenderer.materials).
    property var commitRefListElement: null  // function(name, index, objectId)
    property var commitRefListAsset: null    // function(name, index, assetPath)
    // Optional list value + resize hooks (generic array properties).
    property var commitListElementValue: null  // function(name, index, value)
    property var commitListElementKey: null    // function(name, index, key)
    property var commitListAppend: null        // function(name, value): value may be undefined
    property var commitListRemove: null        // function(name, index)
    property var commitListMove: null          // function(name, from, to)
    // Optional: what offers the values a text can be written from
    // (PhPropertyModel's hole functions). Without it such a text is plain.
    property var holes: null
    // Optional: function(name) -> this row as it is now, for the choices it has
    // when they are shown. Without it they are those it was drawn with.
    property var rowNow: null
    // Optional code completion hook: function(name, code, cursor) -> items.
    property var codeComplete: null
    // Optional code execution hook: function(name, code).
    property var codeRun: null
    // Optional row menu, from a right-click on the label: function(name,
    // editable) -- Reset to Default, Copy Value, Paste Value.
    property var rowMenu: null
    // Optional: function(key, text) -- sets the expression of the property, or
    // of one number of it. Without it expressions are only shown.
    property var commitExpression: null
    // Optional: run one of a diagnostic's actions (a method of the object the
    // row is of). Without it the actions are not offered.
    property var runAction: null

    readonly property string pName: prop.name ?? ""
    // Friendly display name (PhNaming: "frameRate" -> "Frame Rate").
    readonly property string pLabel: naming.humanize(prop.label ?? pMeta.label ?? pName)
    readonly property PhNaming naming: PhNaming {}

    readonly property string pType: prop.typeName ?? ""
    readonly property string pTypeLabel: prop.typeLabel ?? pType
    readonly property bool pReadonly: prop.readonly ?? false
    readonly property var pMeta: prop.meta ?? {}
    readonly property var pEnumValues: prop.enumValues ?? []
    readonly property string pUnsupportedReason: prop.unsupportedReason ?? ""
    readonly property int pDecimals: pMeta.decimals !== undefined ? pMeta.decimals : 3
    readonly property real pStep: pMeta.step !== undefined ? pMeta.step : 0.01
    readonly property real pMin: pMeta.min !== undefined ? pMeta.min : -Infinity
    readonly property real pMax: pMeta.max !== undefined ? pMeta.max : Infinity
    readonly property bool pRefEditable: commitRef !== null && refCandidatesFor !== null
    // The formulas the value is worked out from while the scene plays
    // (PhObjectExpressions), and whether one of them has all of it now.
    readonly property var pExpressions: prop.expressions ?? []
    readonly property bool pDriven: pExpressions.some(e => e.part === "" && e.driving)
    // The selected objects disagree on this row; it shows the active one's.
    readonly property bool pMixed: prop.mixed ?? false
    // A vector's channels that disagree ({"y": true}), when the row says which:
    // the rest show as they are.
    readonly property var pMixedChannels: prop.mixedChannels ?? null
    function channelMixed(key) {
        return pMixedChannels ? pMixedChannels[key] === true : pMixed
    }

    // What is drawn on wants the panel's whole width: under its label.
    readonly property bool stacked: !compact && !pReadonly
                                    && (pType === "AnimationChannel" || pType === "Gradient"
                                        || pType === "FilterCurve")
    columns: stacked ? 1 : 2
    columnSpacing: 4; rowSpacing: theme.metric.spacingTiny
    Layout.fillWidth: true; Layout.minimumHeight: 24
    visible: pMeta.editorVisible !== false

    // Defer setters and gesture boundaries together, preserving their order.
    function doEditBegin() {
        var start = editBegin
        Qt.callLater(function() { start() })
    }
    function doCommit(value) {
        var n = pName
        var apply = commit
        Qt.callLater(function() { apply(n, value) })
    }
    // A relative edit of one vector channel (PhChannelField.commitRelative),
    // merged per channel on each selected object like an absolute one.
    function doCommitChannel(key, edit) {
        var m = {}
        m[key] = edit
        doCommit(m)
    }
    function doEditEnd() {
        // Close the gesture after its deferred final commit.
        var finish = editEnd
        Qt.callLater(function() { finish() })
    }
    function enumIndexFor(value) {
        for (var i = 0; i < pEnumValues.length; ++i)
            if (pEnumValues[i].value === value) return i
        return -1
    }
    function enumNameFor(value) {
        for (var i = 0; i < pEnumValues.length; ++i)
            if (pEnumValues[i].value === value) return pEnumValues[i].name
        return value !== undefined ? value.toString() : ""
    }

    function escapeHtml(text) {
        return String(text).replace(/&/g, "&amp;").replace(/</g, "&lt;")
                           .replace(/>/g, "&gt;")
    }

    // What the label's tooltip says: the property's description, then how the
    // engine names it and its reflected type -- the name a script or an AI
    // tool writes to, which the humanized label hides.
    function toolTipText() {
        // One member of a property that holds several by name.
        var path = pName.replace(/^member:([^\/]+)\//, "$1.")
        var signature = "<span style=\"color:" + theme.color.textFaint + "\">"
                + escapeHtml(path) + " : " + escapeHtml(pTypeLabel) + "</span>"
        var description = pMeta.description ?? ""
        var text = description !== "" ? escapeHtml(description) + "<br>" + signature
                                      : signature
        return pMixed ? text + "<br>" + qsTr("Differs among the selected objects")
                      : text
    }

    function editorFor() {
        if (pExpressions.length > 0)
            return compact ? expressionSummary : expressionEditor
        return plainEditorFor()
    }

    function plainEditorFor() {
        var editor = fullEditorFor()
        // Text of one line is typed on the node as well; once it has several,
        // a one-line field would lose them, so the panel edits it.
        if (compact && (editor === textAreaEditor || editor === phrasesEditor))
            return String(prop.value ?? "").indexOf("\n") < 0 ? stringEditor
                                                              : summaryEditor
        if (compact && (editor === listEditor || editor === codeEditor
                        || editor === matrixEditor || editor === curveEditor
                        || editor === gradientEditor || editor === filterEditor))
            return summaryEditor
        return editor
    }

    // A row drawn outside the editor (a test, a dialog with no `editor`) has
    // only the editor's own widgets.
    function pluginWidgetUrl() {
        return pMeta.widget && typeof editor !== "undefined"
                ? editor.widgetUrl(pMeta.widget) : ""
    }

    function choicesNow() {
        const row = (rowNow ? rowNow(pName) : prop) ?? {}
        return { options: row.options ?? [], labels: row.optionLabels ?? [] }
    }

    // The editor's own widgets for a string, by PhMeta::Widget name.
    readonly property var stringWidgets: ({
        "asset": assetEditor,
        "path": pathEditor,
        "serialPort": serialPortEditor,
        "audioOutputDevice": audioDeviceEditor,
        "audioInputDevice": audioDeviceEditor,
        "audioBus": audioBusEditor,
        "code": codeEditor,
        "multiline": textAreaEditor,
        "phrases": phrasesEditor,
        "tag": sceneTags ? tagEditor : stringEditor
    })

    function fullEditorFor() {
        if (pMeta.textTemplate && holes !== null && !pReadonly && !pMixed
                && pType === "string")
            return templateEditor
        // How a thing is doing reads the same whether or not it can be edited.
        if (pType === "Diagnostic")
            return diagnosticEditor
        if (pType === "ref")
            return pRefEditable ? refEditor : readonlyEditor
        if (pType === "list")
            return listEditor
        // Before the readonly branch: a secret must stay masked even when it
        // cannot be edited, and the readonly editor renders its value as text.
        if (pMeta.secret)
            return secretEditor
        if (pReadonly)
            return readonlyEditor
        // A widget a plugin's bundle gives ([extensions.editor] widgets),
        // for a value of any type.
        if (pluginWidgetUrl() !== "")
            return pluginWidgetEditor
        switch (pType) {
        case "bool": return boolEditor
        case "enum": return enumEditor
        case "int":
            if ((prop.options ?? []).length > 0)
                return intOptionsEditor
            return numberEditor
        case "float": case "double":
            return pMeta.widget === "tempo" && !compact ? tempoEditor : numberEditor
        case "string":
            return stringWidgets[pMeta.widget] ?? stringEditor
        case "stringOptions":
            return pMeta.widget === "editableOptions" ? editableOptionsEditor
                 : pMeta.widget === "asset" ? assetEditor : optionsEditor
        case "Color": return colorEditor
        case "AnimationChannel": return curveEditor
        case "Gradient": return gradientEditor
        case "FilterCurve": return filterEditor
        case "Vector2f": return vec2Editor
        case "Vector3f": return vec3Editor
        case "Vector4f": return vec4Editor
        case "Vector2i": return vec2iEditor
        case "Vector3i": return vec3iEditor
        case "Vector4i": return vec4iEditor
        case "Quaternionf": return quatEditor
        case "Matrix2f": case "Matrix3f": case "Matrix4f": return matrixEditor
        }
        return null
    }

    // Side length from the type's own name: "Matrix3f" is 3x3, and nothing
    // else has to be told.
    function matrixSize() {
        var digit = parseInt(pType.replace(/[^0-9]/g, ""), 10)
        return Number.isFinite(digit) && digit >= 2 && digit <= 4 ? digit : 4
    }

    function summaryText() {
        if (pType === "list") {
            // Counted the way the list editor counts its rows.
            var count = (prop.value ?? []).length
            return count + " element" + (count === 1 ? "" : "s")
        }
        if (pType === "string") {
            // The first line, and that there is more.
            var lines = String(prop.value ?? "").split("\n")
            return lines[0] + (lines.length > 1 ? " \u2026" : "")
        }
        return readonlyText()
    }

    function readonlyText() {
        var v = prop.value
        switch (pType) {
        case "bool": return v ? "true" : "false"
        case "enum": return enumNameFor(v)
        case "int": return (v ?? 0).toString()
        case "float": case "double": return Number(v ?? 0).toFixed(pDecimals)
        case "Vector2f": return "(" + (v?.x ?? 0).toFixed(3) + ", " + (v?.y ?? 0).toFixed(3) + ")"
        case "Vector3f": return "(" + (v?.x ?? 0).toFixed(3) + ", " + (v?.y ?? 0).toFixed(3) + ", "
                                      + (v?.z ?? 0).toFixed(3) + ")"
        case "Vector4f": return "(" + (v?.x ?? 0).toFixed(3) + ", " + (v?.y ?? 0).toFixed(3) + ", "
                                      + (v?.z ?? 0).toFixed(3) + ", " + (v?.w ?? 0).toFixed(3) + ")"
        case "Vector2i": return "(" + (v?.x ?? 0) + ", " + (v?.y ?? 0) + ")"
        case "Vector3i": return "(" + (v?.x ?? 0) + ", " + (v?.y ?? 0) + ", " + (v?.z ?? 0) + ")"
        case "Vector4i": return "(" + (v?.x ?? 0) + ", " + (v?.y ?? 0) + ", "
                                      + (v?.z ?? 0) + ", " + (v?.w ?? 0) + ")"
        case "Color": return "(" + (v?.r ?? 1).toFixed(2) + ", " + (v?.g ?? 1).toFixed(2) + ", "
                                   + (v?.b ?? 1).toFixed(2) + ", " + (v?.a ?? 1).toFixed(2) + ")"
        case "Quaternionf": return "(" + (v?.x ?? 0).toFixed(3) + ", " + (v?.y ?? 0).toFixed(3) + ", "
                                         + (v?.z ?? 0).toFixed(3) + ", " + (v?.w ?? 1).toFixed(3) + ")"
        // Read-only rows are one line, so the arrangement cannot be shown; the
        // diagonal is what tells one matrix from another at a glance.
        case "Matrix2f": case "Matrix3f": case "Matrix4f": {
            var side = field.matrixSize()
            var diagonal = []
            for (var i = 0; i < side; ++i)
                diagonal.push(Number(v?.["m" + i + i] ?? 0).toFixed(2))
            return "diag(" + diagonal.join(", ") + ")"
        }
        case "AnimationChannel": {
            var keys = (v?.keys ?? []).length
            return keys + (keys === 1 ? " key" : " keys")
        }
        case "Gradient": {
            var stops = (v?.stops ?? []).length
            return stops + (stops === 1 ? " stop" : " stops")
        }
        case "FilterCurve": {
            var filters = (v?.bands ?? []).length
            return filters + (filters === 1 ? " filter" : " filters")
        }
        case "ref": return prop.valueName ?? "None"
        case "list": return "(" + (prop.value ?? []).length + ")"
        }
        return v !== undefined && v !== null ? String(v) : ""
    }

    function reportLabel() {
        if (labelColumn)
            labelColumn.report(field, visible ? Math.ceil(labelText.implicitWidth) : 0)
    }
    onVisibleChanged: reportLabel()
    onLabelColumnChanged: reportLabel()
    Component.onCompleted: reportLabel()
    Component.onDestruction: if (labelColumn) labelColumn.forget(field)

    Text { id: labelText
           text: pLabel; color: theme.color.textMuted
           font.pixelSize: field.compact ? theme.font.size.small : theme.font.size.normal
           font.italic: field.pMixed
           Layout.preferredWidth: field.labelColumn ? field.labelColumn.width
                                                    : (field.compact ? 46 : 60)
           elide: Text.ElideRight
           onImplicitWidthChanged: field.reportLabel()
           PhToolTip { text: field.toolTipText() }
           MouseArea {
               anchors.fill: parent
               enabled: field.rowMenu !== null
               acceptedButtons: Qt.RightButton
               onClicked: field.rowMenu(field.pName, field.enabled && !field.pReadonly)
           }
           PhLabelColumnHandle { column: field.labelColumn } }
    Loader {
        Layout.fillWidth: true
        sourceComponent: field.editorFor()
    }

    // The value, and under it the formula of all of it or of each number that
    // has one.
    Component { id: expressionEditor
        ColumnLayout {
            spacing: 2
            Loader {
                Layout.fillWidth: true
                enabled: !field.pDriven
                sourceComponent: field.plainEditorFor()
            }
            Repeater {
                // Counted, not listed: what they come to changes as the scene
                // plays, and a list would make the fields anew under the hand.
                model: field.pExpressions.length
                delegate: ColumnLayout {
                    id: formula
                    required property int index
                    readonly property var entry: field.pExpressions[index] ?? ({})
                    readonly property string shown: entry.text ?? ""
                    readonly property string error: entry.error ?? ""
                    Layout.fillWidth: true; spacing: 0
                    RowLayout {
                        Layout.fillWidth: true; spacing: 4
                        Text {
                            text: (formula.entry.part ?? "") + (formula.entry.link ? " ↔" : " =")
                            color: theme.color.accent
                            font.pixelSize: theme.font.size.small
                        }
                        PhTextField {
                            id: formulaText
                            objectName: "expression"
                            Layout.fillWidth: true
                            text: formula.shown
                            readOnly: field.commitExpression === null || field.pReadonly
                            font.pixelSize: theme.font.size.small; color: theme.color.text
                            leftPadding: 3; implicitHeight: 24
                            background: Rectangle { color: theme.color.field.backgroundFlat; radius: theme.metric.radiusSmall }
                            // What Enter already sent, as in stringEditor.
                            property string sent: ""
                            onActiveFocusChanged: if (activeFocus) sent = formula.shown
                            onEditingFinished: {
                                if (readOnly || text === sent || text === formula.shown)
                                    return
                                sent = text
                                var apply = field.commitExpression
                                var key = formula.entry.key
                                var written = formula.entry.link && text.trim() !== "" && !text.includes("<->")
                                              ? "<-> " + text : text
                                Qt.callLater(function() { apply(key, written) })
                            }
                            // Typing cuts the binding above.
                            Connections {
                                target: formula
                                function onShownChanged() { formulaText.text = formula.shown }
                            }
                        }
                        Text {
                            visible: text !== "" && formula.error === "" && !formula.entry.link
                            text: formula.entry.result ?? ""
                            color: theme.color.textFaint
                            font.pixelSize: theme.font.size.small
                            Layout.maximumWidth: 110; elide: Text.ElideRight
                        }
                    }
                    Text {
                        objectName: "expressionError"
                        visible: formula.error !== ""
                        Layout.fillWidth: true
                        text: formula.error; color: theme.color.error
                        font.pixelSize: theme.font.size.small; wrapMode: Text.Wrap
                    }
                }
            }
        }
    }

    // On a graph node: that there is a formula, and what it is.
    Component { id: expressionSummary
        Text {
            id: summary
            readonly property string error:
                field.pExpressions.map(e => e.error).filter(e => e !== "")[0] ?? ""
            text: field.pExpressions.map(e => (e.part !== "" ? e.part + " " : "")
                                              + (e.link ? "↔ " : "= ") + e.text).join("   ")
            color: error !== "" ? theme.color.error : theme.color.accent
            font.pixelSize: theme.font.size.small
            verticalAlignment: Text.AlignVCenter; elide: Text.ElideRight
            PhToolTip { text: summary.error }
        }
    }

    Component { id: readonlyEditor
        // Wrapped in a panel, where a status or a path has to be read whole. A
        // compact row is one line high, however long its value.
        Text { text: field.readonlyText(); color: theme.color.textSubtle; font.pixelSize: theme.font.size.small
               verticalAlignment: Text.AlignVCenter
               wrapMode: field.compact ? Text.NoWrap : Text.Wrap
               elide: field.compact ? Text.ElideMiddle : Text.ElideNone
               // Say why it cannot be edited, when the reason is not obvious
               // from the value itself (an unsupported physics backend, say).
               PhToolTip { text: pUnsupportedReason } } }

    // A diagnostic (PhDiagnostic): how bad, the sentence, and the actions that
    // put it right.
    Component { id: diagnosticEditor
        RowLayout {
            id: diagnostic
            readonly property var d: prop.value ?? ({})
            readonly property string severity: d.severity ?? "Info"
            readonly property color tone:
                severity === "Error" ? theme.color.error
                : severity === "Warning" ? theme.color.warning
                : severity === "Ok" ? theme.color.success
                : theme.color.textSubtle
            spacing: 6
            PhIcon {
                Layout.alignment: Qt.AlignTop
                Layout.topMargin: 1
                name: diagnostic.severity === "Error" ? "circle-x"
                    : diagnostic.severity === "Warning" ? "alert-triangle"
                    : diagnostic.severity === "Ok" ? "circle-check"
                    : "info-circle"
                color: diagnostic.tone
                size: 14
            }
            Text {
                Layout.fillWidth: true
                text: diagnostic.d.message ?? ""
                color: diagnostic.severity === "Info" ? theme.color.textSubtle
                                                      : theme.color.text
                font.pixelSize: theme.font.size.small
                wrapMode: field.compact ? Text.NoWrap : Text.Wrap
                elide: field.compact ? Text.ElideRight : Text.ElideNone
                PhToolTip { text: diagnostic.d.message ?? "" }
            }
            Repeater {
                model: field.compact || !field.runAction ? []
                                                         : (diagnostic.d.actions ?? [])
                PhButton {
                    Layout.alignment: Qt.AlignTop
                    text: field.naming.humanize(modelData)
                    onClicked: field.runAction(modelData)
                }
            }
        } }

    // A compact row's stand-in for an editor that needs several lines.
    Component { id: summaryEditor
        Text { text: field.summaryText(); color: theme.color.textSubtle; font.pixelSize: theme.font.size.small
               verticalAlignment: Text.AlignVCenter; elide: Text.ElideRight
               PhToolTip { text: qsTr("Edit in the Properties panel") } } }

    Component { id: boolEditor
        PhBoolField {
            checked: prop.value === true
            onToggled: field.doCommit(checked)
        } }

    Component { id: enumEditor
        PhComboField {
            model: pEnumValues; textRole: "name"
            currentIndex: enumIndexFor(prop.value)
            onActivated: i => field.doCommit(pEnumValues[i].value)
            onEditBegin: field.doEditBegin()
            onEditEnd: field.doEditEnd()
        } }

    // Slider opt-in via widget meta + finite range.
    Component { id: numberEditor
        PhFloatField {
            integer: pType === "int"
            slider: pMeta.widget === "slider" && isFinite(pMin) && isFinite(pMax)
            decimals: pDecimals
            step: pMeta.step !== undefined ? pStep : (pType === "int" ? 1 : 0.01)
            min: pMin; max: pMax
            syncKey: field.revisionKey; forceSyncKey: field.objectKey
            value: Number(prop.value ?? 0)
            mixed: field.pMixed
            onCommit: v => field.doCommit(v)
            onCommitRelative: e => field.doCommit(e)
            onEditBegin: field.doEditBegin()
            onEditEnd: field.doEditEnd()
        } }

    // Tempo opt-in via widget meta; its source is how long it plays.
    Component { id: tempoEditor
        PhTempoField {
            decimals: pDecimals
            step: pMeta.step !== undefined ? pStep : 1
            min: pMin; max: pMax
            length: Number(prop.widgetSource ?? 0)
            syncKey: field.revisionKey; forceSyncKey: field.objectKey
            value: Number(prop.value ?? 0)
            mixed: field.pMixed
            onCommit: v => field.doCommit(v)
            onCommitRelative: e => field.doCommit(e)
            onEditBegin: field.doEditBegin()
            onEditEnd: field.doEditEnd()
        } }

    Component { id: stringEditor
        PhTextField {
            text: field.pMixed ? "" : (prop.value ?? "")
            placeholderText: field.pMixed ? "\u2014" : ""
            font.pixelSize: theme.font.size.small; color: theme.color.text; leftPadding: 3; implicitHeight: 24
            background: Rectangle { color: theme.color.field.backgroundFlat; radius: theme.metric.radiusSmall }
            // What Enter already sent. Focus leaving afterwards finishes the
            // edit again, and sending it twice would write back over whatever
            // changed the value since (a pin, an agent).
            property string sent: ""
            onActiveFocusChanged: if (activeFocus) sent = ""
            // Left empty, a mixed row stays as each object has it.
            onEditingFinished: {
                if ((field.pMixed && text === "") || text === sent
                        || (!field.pMixed && text === (prop.value ?? "")))
                    return
                sent = text
                field.doCommit(text)
            }
        } }

    Component { id: templateEditor
        TemplateField {
            Layout.fillWidth: true
            text: prop.value ?? ""
            name: field.pName
            holes: field.holes
            isMultiline: field.pMeta.widget === "multiline"
            revisionKey: field.revisionKey
            onCommit: t => field.doCommit(t)
        } }

    Component { id: textAreaEditor
        PhTextAreaField {
            Layout.fillWidth: true
            text: field.pMixed ? "" : (prop.value ?? "")
            placeholderText: field.pMixed ? "\u2014" : ""
            // Left empty, a mixed row stays as each object has it.
            onCommit: t => { if (!(field.pMixed && t === "")) field.doCommit(t) }
        } }

    // Phrases opt-in via widget meta; its source is whether they are used.
    Component { id: phrasesEditor
        PhPhrasesField {
            text: field.pMixed ? "" : (prop.value ?? "")
            placeholderText: field.pMixed ? "\u2014" : ""
            isMoved: prop.widgetSource === true
            onCommit: t => { if (!(field.pMixed && t === "")) field.doCommit(t) }
        } }

    // Credential (PhMeta::Secret). Masked, and the stored value is never put in
    // a tooltip or a readonly label.
    Component { id: secretEditor
        PhTextField {
            text: prop.value ?? ""
            echoMode: TextInput.Password
            readOnly: field.pReadonly
            placeholderText: qsTr("not set")
            font.pixelSize: theme.font.size.small; color: theme.color.text; leftPadding: 3; implicitHeight: 24
            background: Rectangle { color: theme.color.field.backgroundFlat; radius: theme.metric.radiusSmall }
            onEditingFinished: field.doCommit(text)
        } }

    // Path opt-in via widget meta (+ optional pathMode/pathFilter).
    // A plugin's widget: its root has `property var row` (this descriptor:
    // value, meta, readonly, options ...) and the signals commit(value),
    // editBegin() and editEnd().
    Component { id: pluginWidgetEditor
        Loader {
            id: pluginWidget
            Layout.fillWidth: true
            source: field.pluginWidgetUrl()
            onLoaded: item.row = Qt.binding(() => field.prop)
            Connections {
                target: pluginWidget.item
                ignoreUnknownSignals: true
                function onCommit(value) { field.doCommit(value) }
                function onEditBegin() { field.doEditBegin() }
                function onEditEnd() { field.doEditEnd() }
            }
        } }

    Component { id: pathEditor
        PhPathField {
            mode: pMeta.pathMode ?? "open"
            filter: pMeta.pathFilter ?? ""
            syncKey: field.revisionKey; forceSyncKey: field.objectKey
            value: prop.value ?? ""
            onCommit: p => field.doCommit(p)
        } }

    // Serial device path opt-in via widget meta (editable + live-port dropdown).
    Component { id: serialPortEditor
        PhSerialPortField {
            syncKey: field.revisionKey; forceSyncKey: field.objectKey
            value: prop.value ?? ""
            onCommit: p => field.doCommit(p)
        } }

    // Sound device opt-in via widget meta (device names, committing the id).
    Component { id: audioDeviceEditor
        PhAudioDeviceField {
            capture: pMeta.widget === "audioInputDevice"
            syncKey: field.revisionKey; forceSyncKey: field.objectKey
            value: prop.value ?? ""
            onCommit: d => field.doCommit(d)
            onEditBegin: field.doEditBegin()
            onEditEnd: field.doEditEnd()
        } }

    // Mix opt-in via widget meta (the project's buses, committing the name).
    Component { id: audioBusEditor
        PhAudioBusField {
            syncKey: field.revisionKey; forceSyncKey: field.objectKey
            value: prop.value ?? ""
            onCommit: b => field.doCommit(b)
            onEditBegin: field.doEditBegin()
            onEditEnd: field.doEditEnd()
        } }

    // The tag of the nodes that are meant, opt-in via widget meta.
    Component { id: tagEditor
        PhTagField {
            Layout.fillWidth: true
            isRow: true
            emptyText: qsTr("Any")
            warnsUnknown: true
            sceneTags: field.sceneTags
            syncKey: field.objectKey; revisionKey: field.revisionKey
            value: prop.value ?? ""
            mixed: field.pMixed
            onCommit: tag => field.doCommit(tag)
        } }

    // A number chosen from a list (PhMeta::OptionsMethod on an int property): a pin
    // of a header, say. The options are the numbers as text; what is committed
    // is the number again. A value not in the list shows as itself, so a pin
    // set before its device was there is not silently replaced.
    Component { id: intOptionsEditor
        PhComboField {
            readonly property var values: prop.options ?? []
            readonly property int index: values.indexOf(String(prop.value ?? ""))
            readonly property string unlisted: Number(prop.value ?? -1) < 0
                                               ? qsTr("(none)") : String(prop.value)
            model: index >= 0 ? (prop.optionLabels ?? values)
                              : (prop.optionLabels ?? values).concat([unlisted])
            currentIndex: index >= 0 ? index : values.length
            onActivated: i => { if (i < values.length) field.doCommit(Number(values[i])) }
            onEditBegin: field.doEditBegin()
            onEditEnd: field.doEditEnd()
        } }

    Component { id: optionsEditor
        PhComboField {
            readonly property var values: prop.options ?? []
            // An asset that can be made from here (PhMeta::NewAsset) is the
            // last choice: made, chosen and opened in one go.
            readonly property string newAsset: field.commitNewAsset !== null ? (pMeta.newAsset ?? "") : ""
            // Labels when the options carry their own (value\tlabel); the
            // value is still what is matched and committed.
            model: (prop.optionLabels ?? values).concat(newAsset !== "" ? [editor.newAssetLabel(newAsset)] : [])
            currentIndex: { var idx = values.indexOf(prop.value); return idx >= 0 ? idx : 0 }
            onActivated: i => {
                if (i < values.length) {
                    field.doCommit(values[i])
                    return
                }
                field.commitNewAsset(pName, newAsset)
            }
            onEditBegin: field.doEditBegin()
            onEditEnd: field.doEditEnd()
        } }

    // Choices that are suggestions, not the whole set (widget "editableOptions"
    // beside a PhMeta::OptionsMethod): the text stays editable.
    Component { id: editableOptionsEditor
        PhEditableOptionsField {
            syncKey: field.revisionKey; forceSyncKey: field.objectKey
            value: prop.value ?? ""
            options: prop.options ?? []
            labels: prop.optionLabels ?? []
            optionsNow: () => field.choicesNow()
            onCommit: v => field.doCommit(v)
        } }

    // An asset by its path (widget "asset" beside a PhMeta::OptionsMethod).
    Component { id: assetEditor
        PhAssetPathField {
            value: prop.value ?? ""
            options: prop.options ?? []
            labels: prop.optionLabels ?? []
            optionsNow: () => field.choicesNow()
            onCommit: v => field.doCommit(v)
        } }

    Component { id: codeEditor
        Rectangle {
            id: codeBox
            Layout.fillWidth: true
            implicitHeight: 160
            color: theme.color.field.background
            border.color: editor.activeFocus ? theme.color.focusRing : theme.color.field.border
            radius: 3

            readonly property string modelText: prop.value ?? ""
            readonly property string syncKey: field.revisionKey + ":" + field.objectKey
            property var completionItems: []
            property int completionIndex: -1

            function commitIfChanged() {
                if (editor.text !== modelText)
                    field.doCommit(editor.text)
            }

            function applyCompletion(item) {
                const start = Math.max(0, item.replacementStart)
                const end = Math.max(start, item.replacementEnd)
                editor.text = editor.text.slice(0, start) + item.text + editor.text.slice(end)
                editor.cursorPosition = start + item.text.length
                completionItems = []
                completionIndex = -1
                editor.forceActiveFocus()
            }

            function applySelectedCompletion() {
                if (completionItems.length === 0)
                    return false
                const index = Math.max(0, Math.min(completionIndex, completionItems.length - 1))
                applyCompletion(completionItems[index])
                return true
            }

            function moveCompletion(delta) {
                if (completionItems.length === 0)
                    return false
                completionIndex = (completionIndex + delta + completionItems.length) % completionItems.length
                completionPopup.positionCurrent()
                return true
            }

            function requestCompletion() {
                if (field.codeComplete === null)
                    return
                const items = field.codeComplete(field.pName, editor.text, editor.cursorPosition)
                if (items.length === 1) {
                    applyCompletion(items[0])
                    return
                }
                completionItems = items.slice(0, 12)
                completionIndex = completionItems.length > 0 ? 0 : -1
            }

            function runCode() {
                commitIfChanged()
                if (field.codeRun !== null)
                    field.codeRun(field.pName, editor.text)
            }

            onModelTextChanged: if (!editor.activeFocus) editor.text = modelText
            onSyncKeyChanged: if (!editor.activeFocus) editor.text = modelText
            Component.onCompleted: editor.text = modelText

            PhCompletionPopup {
                id: completionPopup
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.top
                items: codeBox.completionItems
                currentIndex: codeBox.completionIndex
                maximumHeight: 200
                applyCompletion: item => codeBox.applyCompletion(item)
                moveCurrentIndex: index => codeBox.completionIndex = index
            }

            PhScrollView {
                anchors.fill: parent
                anchors.margins: 1
                anchors.rightMargin: field.codeRun !== null ? 27 : 1
                clip: true

                PhTextArea {
                    id: editor
                    selectByMouse: true
                    textFormat: TextEdit.PlainText
                    wrapMode: TextEdit.NoWrap
                    color: theme.color.textStrong
                    selectionColor: theme.color.selection
                    selectedTextColor: theme.color.selectionText
                    font.pixelSize: theme.font.size.normal
                    font.family: "monospace"
                    leftPadding: 6
                    rightPadding: 6
                    topPadding: 5
                    bottomPadding: 5
                    background: Rectangle { color: "transparent" }

                    onActiveFocusChanged: if (!activeFocus) commitIfChanged()
                    Keys.onPressed: event => {
                        if ((event.modifiers & Qt.ControlModifier) && event.key === Qt.Key_Return) {
                            runCode()
                            event.accepted = true
                        } else if ((event.modifiers & Qt.ControlModifier) && event.key === Qt.Key_Space) {
                            requestCompletion()
                            event.accepted = true
                        } else if (event.key === Qt.Key_Down && completionItems.length > 0) {
                            moveCompletion(1)
                            event.accepted = true
                        } else if (event.key === Qt.Key_Up && completionItems.length > 0) {
                            moveCompletion(-1)
                            event.accepted = true
                        } else if ((event.key === Qt.Key_Return || event.key === Qt.Key_Enter)
                                   && completionItems.length > 0) {
                            applySelectedCompletion()
                            event.accepted = true
                        } else if (event.key === Qt.Key_Escape) {
                            if (completionItems.length > 0)
                                completionItems = []
                            else
                                text = modelText
                            completionIndex = -1
                            focus = false
                            event.accepted = true
                        } else if (event.key === Qt.Key_Tab) {
                            if (completionItems.length > 0)
                                applySelectedCompletion()
                            else
                                insert(cursorPosition, "    ")
                            event.accepted = true
                        }
                    }
                }
            }

            Rectangle {
                visible: field.codeRun !== null
                anchors.top: parent.top
                anchors.right: parent.right
                anchors.margins: 4
                width: 22
                height: 22
                radius: 3
                color: runMouse.pressed ? theme.color.control.flatPressed
                     : runMouse.containsMouse ? theme.color.control.flatHover : "transparent"
                PhIcon {
                    anchors.centerIn: parent
                    name: "player-play"
                    color: theme.color.iconActive
                    size: 12
                }
                MouseArea {
                    id: runMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: codeBox.runCode()
                }
            }
        } }

    Component { id: colorEditor
        PhColorField {
            syncKey: field.revisionKey; forceSyncKey: field.objectKey
            cr: prop.value?.r ?? 1; cg: prop.value?.g ?? 1
            cb: prop.value?.b ?? 1; ca: prop.value?.a ?? 1
            onCommit: (r, g, b, a) => field.doCommit({r: r, g: g, b: b, a: a})
            onEditBegin: field.doEditBegin()
            onEditEnd: field.doEditEnd()
        } }

    Component { id: curveEditor
        PhCurveField {
            min: field.pMin; max: field.pMax
            syncKey: field.revisionKey; forceSyncKey: field.objectKey
            keys: prop.value?.keys ?? []
            onCommit: keys => field.doCommit({keys: keys})
            onEditBegin: field.doEditBegin()
            onEditEnd: field.doEditEnd()
        } }

    Component { id: gradientEditor
        PhGradientField {
            syncKey: field.revisionKey; forceSyncKey: field.objectKey
            stops: prop.value?.stops ?? []
            onCommit: stops => field.doCommit({stops: stops})
            onEditBegin: field.doEditBegin()
            onEditEnd: field.doEditEnd()
        } }

    Component { id: filterEditor
        PhFilterField {
            syncKey: field.revisionKey; forceSyncKey: field.objectKey
            bands: prop.value?.bands ?? []
            onCommit: bands => field.doCommit({bands: bands})
            onEditBegin: field.doEditBegin()
            onEditEnd: field.doEditEnd()
        } }

    // Each channel commits only itself; the C++ side keeps the other channels
    // at the property's current live value, so a stale prop.value cannot reset
    // the unchanged axes.
    Component { id: vec2Editor
        PhVec2Field {
            mixedX: field.channelMixed("x"); mixedY: field.channelMixed("y")
            decimals: field.pDecimals; step: field.pStep
            syncKey: field.revisionKey; forceSyncKey: field.objectKey
            vx: prop.value?.x ?? 0; vy: prop.value?.y ?? 0
            onXCommit: nx => field.doCommit({x: nx})
            onYCommit: ny => field.doCommit({y: ny})
            onRelativeCommit: (key, e) => field.doCommitChannel(key, e)
            onEditBegin: field.doEditBegin()
            onEditEnd: field.doEditEnd()
        } }

    Component { id: vec3Editor
        PhVec3Field {
            mixedX: field.channelMixed("x"); mixedY: field.channelMixed("y")
            mixedZ: field.channelMixed("z")
            decimals: field.pDecimals; step: field.pStep
            syncKey: field.revisionKey; forceSyncKey: field.objectKey
            vx: prop.value?.x ?? 0; vy: prop.value?.y ?? 0; vz: prop.value?.z ?? 0
            onXCommit: nx => field.doCommit({x: nx})
            onYCommit: ny => field.doCommit({y: ny})
            onZCommit: nz => field.doCommit({z: nz})
            onRelativeCommit: (key, e) => field.doCommitChannel(key, e)
            onEditBegin: field.doEditBegin()
            onEditEnd: field.doEditEnd()
        } }

    // x/y/z/w, not Euler angles. A quaternion in a field is the value itself;
    // only a transform's rotation is worth showing as angles, and that has its
    // own row in the panel.
    Component { id: quatEditor
        PhVec4Field {
            mixed: field.pMixed
            syncKey: field.revisionKey; forceSyncKey: field.objectKey
            vx: prop.value?.x ?? 0; vy: prop.value?.y ?? 0
            vz: prop.value?.z ?? 0; vw: prop.value?.w ?? 1
            onXCommit: nx => field.doCommit({x: nx})
            onYCommit: ny => field.doCommit({y: ny})
            onZCommit: nz => field.doCommit({z: nz})
            onWCommit: nw => field.doCommit({w: nw})
            onRelativeCommit: (key, e) => field.doCommitChannel(key, e)
            onEditBegin: field.doEditBegin()
            onEditEnd: field.doEditEnd()
        }
    }

    Component { id: matrixEditor
        PhMatrixField {
            size: field.matrixSize()
            syncKey: field.revisionKey; forceSyncKey: field.objectKey
            cells: prop.value ?? ({})
            onCellCommit: (key, v) => { var m = {}; m[key] = v; field.doCommit(m) }
            onEditBegin: field.doEditBegin()
            onEditEnd: field.doEditEnd()
        }
    }

    Component { id: vec4Editor
        PhVec4Field {
            mixed: field.pMixed
            syncKey: field.revisionKey; forceSyncKey: field.objectKey
            vx: prop.value?.x ?? 0; vy: prop.value?.y ?? 0; vz: prop.value?.z ?? 0; vw: prop.value?.w ?? 0
            onXCommit: nx => field.doCommit({x: nx})
            onYCommit: ny => field.doCommit({y: ny})
            onZCommit: nz => field.doCommit({z: nz})
            onWCommit: nw => field.doCommit({w: nw})
            onRelativeCommit: (key, e) => field.doCommitChannel(key, e)
            onEditBegin: field.doEditBegin()
            onEditEnd: field.doEditEnd()
        } }

    // Integer vectors: reuse the float channel rows with whole-number display
    // and a unit step; commits are rounded so the int property stays exact.
    Component { id: vec2iEditor
        PhVec2Field {
            mixed: field.pMixed
            decimals: 0; step: 1
            syncKey: field.revisionKey; forceSyncKey: field.objectKey
            vx: prop.value?.x ?? 0; vy: prop.value?.y ?? 0
            onXCommit: nx => field.doCommit({x: Math.round(nx)})
            onYCommit: ny => field.doCommit({y: Math.round(ny)})
            onRelativeCommit: (key, e) => field.doCommitChannel(key, e)
            onEditBegin: field.doEditBegin()
            onEditEnd: field.doEditEnd()
        } }

    Component { id: vec3iEditor
        PhVec3Field {
            mixed: field.pMixed
            decimals: 0; step: 1
            syncKey: field.revisionKey; forceSyncKey: field.objectKey
            vx: prop.value?.x ?? 0; vy: prop.value?.y ?? 0; vz: prop.value?.z ?? 0
            onXCommit: nx => field.doCommit({x: Math.round(nx)})
            onYCommit: ny => field.doCommit({y: Math.round(ny)})
            onZCommit: nz => field.doCommit({z: Math.round(nz)})
            onRelativeCommit: (key, e) => field.doCommitChannel(key, e)
            onEditBegin: field.doEditBegin()
            onEditEnd: field.doEditEnd()
        } }

    Component { id: vec4iEditor
        PhVec4Field {
            mixed: field.pMixed
            decimals: 0; step: 1
            syncKey: field.revisionKey; forceSyncKey: field.objectKey
            vx: prop.value?.x ?? 0; vy: prop.value?.y ?? 0; vz: prop.value?.z ?? 0; vw: prop.value?.w ?? 0
            onXCommit: nx => field.doCommit({x: Math.round(nx)})
            onYCommit: ny => field.doCommit({y: Math.round(ny)})
            onZCommit: nz => field.doCommit({z: Math.round(nz)})
            onWCommit: nw => field.doCommit({w: Math.round(nw)})
            onRelativeCommit: (key, e) => field.doCommitChannel(key, e)
            onEditBegin: field.doEditBegin()
            onEditEnd: field.doEditEnd()
        } }

    // Resource reference: search dialog + asset drop (see PhObjectField).
    Component { id: refEditor
        PhObjectField {
            valueName: prop.valueName ?? "None"
            emptyName: prop.emptyName ?? ""
            currentId: prop.value ?? ""
            refTypeName: prop.refTypeName ?? ""
            // Still a reference field when it cannot be changed: the value has
            // to stay followable, which a line of text would not be.
            readOnly: field.pReadonly
            acceptDrops: field.commitRefAsset !== null
            // Fixed choices when the object says which fit (PhMeta::OptionsMethod);
            // otherwise everything of the reference's type.
            choiceIds: prop.candidateIds ?? null
            candidatesProvider: () => prop.candidates
                                      ?? field.refCandidatesFor(prop.refTypeName ?? "")
            onCommitId: id => field.commitRef(pName, id)
            onCommitAsset: path => field.commitRefAsset(pName, path)
            // One that can be made from here (PhMeta::NewAsset).
            readonly property string newAsset: field.commitNewAsset !== null ? (pMeta.newAsset ?? "") : ""
            newLabel: newAsset !== "" ? editor.newAssetLabel(newAsset) : ""
            onNewRequested: field.commitNewAsset(pName, newAsset)
        } }

    // List (sequential container): generic per-element editor with optional
    // add/remove. Element rows are object-reference slots (e.g. material slots /
    // render layers) or scalar fields, dispatched by prop.elementKind.
    Component { id: listEditor
        ListField {
            elementKind: prop.elementKind ?? ""
            refTypeName: prop.refTypeName ?? ""
            elements: prop.value ?? []
            keyed: prop.keyed === true
            keys: prop.keys ?? []
            commitElementKey: field.commitListElementKey !== null
                ? (i, k) => field.commitListElementKey(pName, i, k) : null
            resizable: prop.resizable === true
            meta: pMeta
            options: prop.options ?? []
            optionLabels: prop.optionLabels ?? []
            choicesNow: () => field.choicesNow()
            revisionKey: field.revisionKey; objectKey: field.objectKey
            refCandidatesFor: field.refCandidatesFor
            commitElementRef: field.commitRefListElement !== null
                ? (i, id) => field.commitRefListElement(pName, i, id) : null
            commitElementAsset: field.commitRefListAsset !== null
                ? (i, p) => field.commitRefListAsset(pName, i, p) : null
            commitElementValue: field.commitListElementValue !== null
                ? (i, v) => field.commitListElementValue(pName, i, v) : null
            appendElement: field.commitListAppend !== null
                ? v => field.commitListAppend(pName, v) : null
            removeElement: field.commitListRemove !== null
                ? (i) => field.commitListRemove(pName, i) : null
            moveElement: field.commitListMove !== null
                ? (from, to) => field.commitListMove(pName, from, to) : null
            editBegin: field.editBegin
            editEnd: field.editEnd
        } }
}
