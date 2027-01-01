import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import PhantomEditor

// Generic editor for a sequential-container property (the "list" descriptor
// produced by PhPropertyModel). Renders one editable row per element, with
// optional add/remove when the list is resizable. Element rows dispatch on
// `elementKind`: "ref" reuses the object-reference slot (e.g. MeshRenderer
// materials = render layers); scalar kinds reuse the same field controls as
// PropertyField. The host supplies element commit + resize callbacks; when a
// callback is absent that affordance is hidden (read-only).
ColumnLayout {
    id: field

    // "ref" | "bool" | "int" | "float" | "string" | "Color" | "PhVector2f|3f|4f" | ""
    // "record": each element is an object of its own, given as the rows of its
    // properties. What is committed for one is {member, value}, or for a
    // reference {member, ref: id} or {member, asset: path}.
    property string elementKind: ""
    property string refTypeName: ""
    property var elements: []        // [{id,name}] for ref; raw values for scalars
    // A map is a list whose rows are named rather than numbered. `keys` runs
    // parallel to `elements`; renaming one is an edit of its own, because the
    // key is the address of the entry rather than a field in it.
    property bool keyed: false
    property var keys: []
    property bool resizable: false
    property var meta: ({})          // property meta (decimals/step/min/max/widget)
    // What a row of text is chosen from (PhMeta::OptionsMethod), and what each
    // is called; `choicesNow` is function() -> {options, labels} as they are now.
    property var options: []
    property var optionLabels: []
    property var choicesNow: () => ({ options: options, labels: optionLabels })
    property var revisionKey: 0
    property var objectKey: 0

    // Element + resize hooks (null hides the corresponding affordance).
    property var refCandidatesFor: null    // function(refTypeName) -> [{id,name}]
    property var commitElementRef: null     // function(index, objectId)
    property var commitElementAsset: null   // function(index, assetPath)
    property var commitElementValue: null   // function(index, value)
    property var commitElementKey: null     // function(index, key)
    property var appendElement: null        // function(value): undefined for a new, empty row
    property var removeElement: null        // function(index)
    property var moveElement: null          // function(from, to)
    property var editBegin: function() {}
    property var editEnd: function() {}

    readonly property int pDecimals: meta.decimals !== undefined ? meta.decimals : 3
    readonly property real pStep: meta.step !== undefined ? meta.step : 0.01
    readonly property real pMin: meta.min !== undefined ? meta.min : -Infinity
    readonly property real pMax: meta.max !== undefined ? meta.max : Infinity
    readonly property bool canAdd: resizable && appendElement !== null
    readonly property bool canRemove: resizable && removeElement !== null
    readonly property bool canMove: resizable && moveElement !== null && !keyed
                                    && (elements ?? []).length > 1

    spacing: 2

    // Deferred commits: never mutate the model mid-binding-evaluation.
    function doValue(i, v) { Qt.callLater(function() { if (field.commitElementValue) field.commitElementValue(i, v) }) }
    function doRef(i, id)  { Qt.callLater(function() { if (field.commitElementRef) field.commitElementRef(i, id) }) }
    function doAsset(i, p) { Qt.callLater(function() { if (field.commitElementAsset) field.commitElementAsset(i, p) }) }
    function doRemove(i)   { Qt.callLater(function() { if (field.removeElement) field.removeElement(i) }) }
    function doMove(i, to) { Qt.callLater(function() { if (field.moveElement) field.moveElement(i, to) }) }
    function doAppend(v)   { Qt.callLater(function() { if (field.appendElement) field.appendElement(v) }) }
    function doKey(i, k)   { Qt.callLater(function() { if (field.commitElementKey) field.commitElementKey(i, k) }) }

    // A row that is chosen is chosen first, and added with that in it: an empty
    // one would mean nothing to who reads the list.
    function addRow(anchor) {
        const isAsset = meta.widget === "asset"
        if (elementKind !== "string" || (!isAsset && options.length === 0)) {
            doAppend()
            return
        }
        const now = choicesNow()
        const free = now.options.map((value, i) => ({ id: value, name: now.labels[i] ?? value }))
                                .filter(one => !elements.includes(one.id))
        if (isAsset) {
            const chosen = editor.openDialog("qrc:/src/common/dialogs/ObjectSearchForm.qml", qsTr("Select Asset"),
                                             { candidates: free, currentId: "", offersNone: false })
            if (chosen.id)
                doAppend(chosen.id)
            return
        }
        const typed = meta.widget === "editableOptions" ? [qsTr("Other…")] : []
        const shown = free.map(one => one.name).concat(typed)
        if (shown.length === 0)
            return
        editor.showChoiceMenu(shown, -1, index => {
            if (index >= 0)
                field.doAppend(free[index]?.id)
        }, anchor)
    }

    // Up by one: any order is reached that way, with one button to a row.
    component MoveButton: PhToolButton {
        required property int from
        objectName: "moveUp"
        visible: field.canMove
        enabled: from > 0
        opacity: enabled ? 1 : 0.3
        iconName: "arrow-up"; icon.width: 12; icon.height: 12; padding: 0
        toolTip: qsTr("Move Up")
        implicitWidth: 18; implicitHeight: 18
        onClicked: field.doMove(from, from - 1)
    }

    Repeater {
        // Counted, not listed: an edit of one row makes a new list, and the
        // field being typed in is not to go with the old one.
        model: field.elementKind === "record" ? (field.elements ?? []).length : 0
        delegate: ColumnLayout {
            id: record
            required property int index
            readonly property var rows: field.elements?.[index] ?? []
            Layout.fillWidth: true
            spacing: 2

            RowLayout {
                Layout.fillWidth: true; spacing: 2
                Text {
                    text: (record.index + 1) + "."
                    color: theme.color.textFaint; font.pixelSize: theme.font.size.small
                }
                Rectangle {
                    Layout.fillWidth: true; Layout.leftMargin: 4
                    implicitHeight: 1; color: theme.color.field.backgroundFlat
                }
                MoveButton { from: record.index }
                PhToolButton {
                    objectName: "removeRow"
                    visible: field.canRemove
                    iconName: "x"; icon.width: 12; icon.height: 12; padding: 0
                    toolTip: qsTr("Remove")
                    implicitWidth: 18; implicitHeight: 18
                    onClicked: field.doRemove(record.index)
                }
            }
            Repeater {
                model: record.rows.length
                delegate: Loader {
                    id: member
                    required property int index
                    readonly property var row: record.rows[index] ?? ({})
                    Layout.fillWidth: true
                    Layout.leftMargin: 8
                    Layout.minimumHeight: 24
                    // By its file: a PropertyField has a ListField in it.
                    source: "PropertyField.qml"
                    onLoaded: {
                        const at = record.index
                        const list = field
                        item.prop = Qt.binding(() => member.row)
                        item.revisionKey = Qt.binding(() => list.revisionKey)
                        item.objectKey = Qt.binding(() => list.objectKey)
                        // PropertyField has put it off already, so that it
                        // comes before the end of its gesture.
                        item.commit = (n, v) => {
                            if (list.commitElementValue)
                                list.commitElementValue(at, {member: n, value: v})
                        }
                        item.refCandidatesFor = list.refCandidatesFor
                        item.commitRef = (n, id) => list.doValue(at, {member: n, ref: id})
                        item.commitRefAsset = (n, p) => list.doValue(at, {member: n, asset: p})
                        item.editBegin = () => list.editBegin()
                        item.editEnd = () => list.editEnd()
                    }
                }
            }
        }
    }

    Repeater {
        model: field.elementKind === "record" ? [] : field.elements ?? []
        delegate: RowLayout {
            id: row
            required property var modelData
            required property int index
            Layout.fillWidth: true
            spacing: 2

            function editorFor() {
                if (field.elementKind === "ref")
                    return field.commitElementRef !== null ? refRow : readonlyRow
                switch (field.elementKind) {
                case "bool": return boolRow
                case "int": case "float": return numberRow
                case "string": return textRowFor()
                case "Color": return colorRow
                case "Vector2f": return vec2Row
                case "Vector3f": return vec3Row
                case "Vector4f": return vec4Row
                }
                return readonlyRow
            }

            function textRowFor() {
                // A credential stays masked, whatever else is said of it.
                if (field.meta.secret === true)
                    return stringRow
                switch (field.meta.widget) {
                case "asset": return assetRow
                case "path": return pathRow
                case "serialPort": return serialPortRow
                }
                if (field.options.length === 0)
                    return stringRow
                return field.meta.widget === "editableOptions" ? editableOptionsRow : optionsRow
            }

            Text {
                visible: !field.keyed
                text: "[" + row.index + "]"; color: theme.color.textFaint; font.pixelSize: theme.font.size.small
                Layout.preferredWidth: 24; verticalAlignment: Text.AlignVCenter
            }
            PhTextField {
                visible: field.keyed
                enabled: field.commitElementKey !== null
                text: field.keys[row.index] ?? ""
                font.pixelSize: theme.font.size.small; color: theme.color.text
                leftPadding: 3; implicitHeight: 24
                Layout.preferredWidth: 72
                background: Rectangle { color: theme.color.field.backgroundFlat; radius: theme.metric.radiusSmall }
                onEditingFinished: field.doKey(row.index, text)
            }
            Loader {
                Layout.fillWidth: true
                sourceComponent: row.editorFor()
            }
            MoveButton { from: row.index }
            PhToolButton {
                visible: field.canRemove
                iconName: "x"; icon.width: 12; icon.height: 12; padding: 0
                toolTip: qsTr("Remove")
                implicitWidth: 18; implicitHeight: 18
                onClicked: field.doRemove(row.index)
            }

            Component { id: readonlyRow
                Text {
                    // A credential is never shown as text, editable or not.
                    text: field.meta.secret === true ? "••••••"
                          : field.elementKind === "ref"
                          ? (row.modelData?.name ?? "None")
                          : (row.modelData !== undefined && row.modelData !== null ? String(row.modelData) : "")
                    color: theme.color.textSubtle; font.pixelSize: theme.font.size.small
                    verticalAlignment: Text.AlignVCenter; elide: Text.ElideMiddle
                } }

            Component { id: refRow
                PhObjectField {
                    valueName: row.modelData?.name ?? "None"
                    currentId: row.modelData?.id ?? ""
                    refTypeName: field.refTypeName
                    acceptDrops: field.commitElementAsset !== null
                    candidatesProvider: () => field.refCandidatesFor(field.refTypeName)
                    onCommitId: id => field.doRef(row.index, id)
                    onCommitAsset: path => field.doAsset(row.index, path)
                } }

            Component { id: boolRow
                PhBoolField {
                    checked: row.modelData === true
                    onToggled: field.doValue(row.index, checked)
                } }

            Component { id: numberRow
                PhFloatField {
                    integer: field.elementKind === "int"
                    slider: field.meta.widget === "slider" && isFinite(field.pMin) && isFinite(field.pMax)
                    decimals: field.pDecimals
                    step: field.meta.step !== undefined ? field.pStep : (field.elementKind === "int" ? 1 : 0.01)
                    min: field.pMin; max: field.pMax
                    syncKey: field.revisionKey; forceSyncKey: field.objectKey
                    value: Number(row.modelData ?? 0)
                    onCommit: v => field.doValue(row.index, v)
                    onEditBegin: field.editBegin()
                    onEditEnd: field.editEnd()
                } }

            Component { id: stringRow
                PhTextField {
                    text: row.modelData ?? ""
                    // A credential stays masked in a list too: PhMeta::Secret
                    // is a property of the value, not of how it is laid out.
                    echoMode: field.meta.secret === true
                              ? TextInput.Password : TextInput.Normal
                    font.pixelSize: theme.font.size.small; color: theme.color.text; leftPadding: 3; implicitHeight: 24
                    background: Rectangle { color: theme.color.field.backgroundFlat; radius: theme.metric.radiusSmall }
                    onEditingFinished: field.doValue(row.index, text)
                } }

            Component { id: assetRow
                PhAssetPathField {
                    value: row.modelData ?? ""
                    options: field.options; labels: field.optionLabels
                    optionsNow: field.choicesNow
                    offersNone: false
                    onCommit: v => field.doValue(row.index, v)
                } }

            Component { id: pathRow
                PhPathField {
                    mode: field.meta.pathMode ?? "open"
                    filter: field.meta.pathFilter ?? ""
                    value: row.modelData ?? ""
                    onCommit: v => field.doValue(row.index, v)
                } }

            Component { id: serialPortRow
                PhSerialPortField {
                    value: row.modelData ?? ""
                    onCommit: v => field.doValue(row.index, v)
                } }

            Component { id: editableOptionsRow
                PhEditableOptionsField {
                    value: row.modelData ?? ""
                    options: field.options; labels: field.optionLabels
                    optionsNow: field.choicesNow
                    onCommit: v => field.doValue(row.index, v)
                } }

            // One that is not offered now (a plugin that is not installed) is
            // shown as it is, and stays until another is chosen.
            Component { id: optionsRow
                PhComboField {
                    readonly property int found: field.options.indexOf(row.modelData)
                    model: found >= 0 ? field.optionLabels
                                      : field.optionLabels.concat([row.modelData || qsTr("(none)")])
                    currentIndex: found >= 0 ? found : field.options.length
                    onActivated: i => { if (i < field.options.length) field.doValue(row.index, field.options[i]) }
                } }

            Component { id: colorRow
                PhColorField {
                    syncKey: field.revisionKey; forceSyncKey: field.objectKey
                    cr: row.modelData?.r ?? 1; cg: row.modelData?.g ?? 1
                    cb: row.modelData?.b ?? 1; ca: row.modelData?.a ?? 1
                    onCommit: (r, g, b, a) => field.doValue(row.index, {r: r, g: g, b: b, a: a})
                    onEditBegin: field.editBegin()
                    onEditEnd: field.editEnd()
                } }

            Component { id: vec2Row
                PhVec2Field {
                    syncKey: field.revisionKey; forceSyncKey: field.objectKey
                    vx: row.modelData?.x ?? 0; vy: row.modelData?.y ?? 0
                    onXCommit: nx => { var v = row.modelData ?? {}; field.doValue(row.index, {x: nx, y: v.y ?? 0}) }
                    onYCommit: ny => { var v = row.modelData ?? {}; field.doValue(row.index, {x: v.x ?? 0, y: ny}) }
                    onEditBegin: field.editBegin()
                    onEditEnd: field.editEnd()
                } }

            Component { id: vec3Row
                PhVec3Field {
                    syncKey: field.revisionKey; forceSyncKey: field.objectKey
                    vx: row.modelData?.x ?? 0; vy: row.modelData?.y ?? 0; vz: row.modelData?.z ?? 0
                    onXCommit: nx => { var v = row.modelData ?? {}; field.doValue(row.index, {x: nx, y: v.y ?? 0, z: v.z ?? 0}) }
                    onYCommit: ny => { var v = row.modelData ?? {}; field.doValue(row.index, {x: v.x ?? 0, y: ny, z: v.z ?? 0}) }
                    onZCommit: nz => { var v = row.modelData ?? {}; field.doValue(row.index, {x: v.x ?? 0, y: v.y ?? 0, z: nz}) }
                    onEditBegin: field.editBegin()
                    onEditEnd: field.editEnd()
                } }

            Component { id: vec4Row
                PhVec4Field {
                    syncKey: field.revisionKey; forceSyncKey: field.objectKey
                    vx: row.modelData?.x ?? 0; vy: row.modelData?.y ?? 0; vz: row.modelData?.z ?? 0; vw: row.modelData?.w ?? 0
                    onXCommit: nx => { var v = row.modelData ?? {}; field.doValue(row.index, {x: nx, y: v.y ?? 0, z: v.z ?? 0, w: v.w ?? 0}) }
                    onYCommit: ny => { var v = row.modelData ?? {}; field.doValue(row.index, {x: v.x ?? 0, y: ny, z: v.z ?? 0, w: v.w ?? 0}) }
                    onZCommit: nz => { var v = row.modelData ?? {}; field.doValue(row.index, {x: v.x ?? 0, y: v.y ?? 0, z: nz, w: v.w ?? 0}) }
                    onWCommit: nw => { var v = row.modelData ?? {}; field.doValue(row.index, {x: v.x ?? 0, y: v.y ?? 0, z: v.z ?? 0, w: nw}) }
                    onEditBegin: field.editBegin()
                    onEditEnd: field.editEnd()
                } }
        }
    }

    // Footer: element count + add affordance.
    RowLayout {
        Layout.fillWidth: true; spacing: 4
        Text {
            text: (field.elements ?? []).length + " element" + ((field.elements ?? []).length === 1 ? "" : "s")
            color: theme.color.textDisabled; font.pixelSize: theme.font.size.tiny
        }
        Item { Layout.fillWidth: true }
        PhToolButton {
            id: addButton
            objectName: "addRow"
            visible: field.canAdd
            iconName: "plus"; icon.width: 12; icon.height: 12; padding: 0; horizontalPadding: 4
            text: "Add"; font.pixelSize: theme.font.size.small
            implicitHeight: 18
            onClicked: field.addRow(addButton)
        }
    }
}
