import QtQuick
import QtQuick.Controls
import "../common/controls"
import QtQuick.Layouts

// Single reflection-driven property editor row, shared by every inspectable
// object (scene / resource / 2D & 3D component). The host supplies the property
// descriptor and a `commit(name, value)` callback; widget selection is driven
// entirely by `prop.typeName`.
RowLayout {
    id: field

    // Property descriptor: {name, typeName, value, readonly, meta, enumValues,
    // options, refTypeName, valueName}.
    property var prop: ({})
    // Keys driving imperative re-sync of Vec rows (revision + object identity).
    property var revisionKey: 0
    property var objectKey: 0
    // commit(name, value): apply an edited value. Required for editing.
    property var commit: function(name, value) {}
    // Edit-gesture boundaries (live apply between begin/end, one undo on end).
    property var editBegin: function() {}
    property var editEnd: function() {}

    // Wheel coalescing for the numeric field.
    property bool _wheelActive: false
    Timer {
        id: wheelTimer; interval: 350
        onTriggered: { field.editEnd(); field._wheelActive = false }
    }
    function wheelStep(value) {
        if (!_wheelActive) { _wheelActive = true; field.editBegin() }
        field.doCommit(value); wheelTimer.restart()
    }
    // Optional resource-reference hooks; when null, refs render read-only.
    property var refCandidatesFor: null  // function(refTypeName) -> [{id,name}]
    property var commitRef: null         // function(name, objectId)
    property var commitRefAsset: null    // function(name, assetPath)

    readonly property string pName: prop.name ?? ""
    readonly property string pType: prop.typeName ?? ""
    readonly property bool pReadonly: prop.readonly ?? false
    readonly property var pMeta: prop.meta ?? {}
    readonly property var pEnumValues: prop.enumValues ?? []
    readonly property int pDecimals: pMeta.decimals !== undefined ? pMeta.decimals : 3
    readonly property real pStep: pMeta.step !== undefined ? pMeta.step : 0.01
    readonly property real pMin: pMeta.min !== undefined ? pMeta.min : -Infinity
    readonly property real pMax: pMeta.max !== undefined ? pMeta.max : Infinity

    Layout.fillWidth: true; spacing: 4; Layout.minimumHeight: 24
    visible: pMeta.editorVisible !== false

    // Defer the setter so it never runs mid-binding-evaluation.
    function doCommit(value) {
        var n = pName
        Qt.callLater(function() { field.commit(n, value) })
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

    Text { text: pName; color: "#777777"; font.pixelSize: 10; Layout.preferredWidth: 72 }

    // bool
    CheckBox {
        visible: pType === "bool" && !pReadonly
        checked: prop.value === true; implicitHeight: 20
        onToggled: field.doCommit(checked)
    }
    Text { visible: pType === "bool" && pReadonly
        text: prop.value ? "true" : "false"; color: "#888888"; font.pixelSize: 10 }

    // enum
    ComboBox {
        visible: pType === "enum" && !pReadonly
        Layout.fillWidth: true; model: pEnumValues; textRole: "name"; valueRole: "value"
        currentIndex: enumIndexFor(prop.value)
        font.pixelSize: 9; implicitHeight: 22
        onActivated: field.doCommit(currentValue)
    }
    Text { visible: pType === "enum" && pReadonly
        text: enumNameFor(prop.value); color: "#888888"; font.pixelSize: 10 }

    // float / double — slider variant (opt-in via widget meta + finite range)
    Slider {
        id: slider
        readonly property bool isSlider: (pType === "float" || pType === "double")
            && !pReadonly && pMeta.widget === "slider" && isFinite(pMin) && isFinite(pMax)
        visible: isSlider
        Layout.fillWidth: true; implicitHeight: 24; padding: 0
        from: pMin; to: pMax; stepSize: pStep
        property real _lastValue: prop.value ?? 0
        Binding {
            target: slider; property: "value"; value: prop.value
            when: !slider.pressed; restoreMode: Binding.RestoreNone
        }
        onMoved: { _lastValue = value; field.doCommit(value) }
        onPressedChanged: {
            if (pressed) field.editBegin()
            else { field.doCommit(_lastValue); field.editEnd() }
        }
        background: Rectangle {
            x: 0; y: (slider.availableHeight - height) / 2
            width: slider.availableWidth; height: 4; radius: 2; color: "#555555"
            Rectangle { width: slider.visualPosition * parent.width
                        height: parent.height; color: "#569cd6"; radius: 2 }
        }
        handle: Rectangle {
            x: slider.visualPosition * slider.availableWidth - width / 2
            y: (slider.availableHeight - height) / 2
            width: 12; height: 12; radius: 6
            color: slider.pressed ? "#cccccc" : "#aaaaaa"
        }
    }
    PhTextField {
        id: sliderField
        visible: slider.isSlider
        Layout.preferredWidth: 50
        font.pixelSize: 10; color: "#cccccc"; leftPadding: 3; implicitHeight: 24
        background: Rectangle { color: "#3c3c3c"; radius: 2 }
        Binding {
            target: sliderField; property: "text"
            value: Number(slider.value).toFixed(pDecimals); when: !sliderField.activeFocus
        }
        onEditingFinished: field.doCommit(Math.max(pMin, Math.min(pMax, parseFloat(text))))
    }

    // float / double / int — plain text field
    PhTextField {
        visible: (pType === "float" || pType === "double" || pType === "int")
                 && !pReadonly && pMeta.widget !== "slider"
        Layout.fillWidth: true
        text: pType === "int" ? (prop.value ?? 0).toString() : Number(prop.value ?? 0).toFixed(pDecimals)
        font.pixelSize: 10; color: "#cccccc"; leftPadding: 3; implicitHeight: 24
        background: Rectangle { color: "#3c3c3c"; radius: 2 }
        onActiveFocusChanged: activeFocus ? field.editBegin() : field.editEnd()
        onTextEdited: {
            var raw = pType === "int" ? parseInt(text) : parseFloat(text)
            if (Number.isFinite(raw)) field.doCommit(Math.max(pMin, Math.min(pMax, raw)))
        }
        onEditingFinished: {
            var raw = pType === "int" ? parseInt(text) : parseFloat(text)
            if (Number.isFinite(raw)) field.doCommit(Math.max(pMin, Math.min(pMax, raw)))
        }
        WheelHandler {
            enabled: pType === "float" || pType === "double"
            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
            onWheel: wheel => {
                var delta = wheel.angleDelta.y !== 0 ? wheel.angleDelta.y : wheel.pixelDelta.y
                if (delta === 0) return
                var s = (wheel.modifiers & Qt.ShiftModifier) ? pStep * 10 : pStep
                var v = Math.max(pMin, Math.min(pMax, (parseFloat(parent.text) || prop.value) + (delta / 120) * s))
                parent.text = v.toFixed(pDecimals); field.wheelStep(v); wheel.accepted = true
            }
        }
    }
    Text {
        visible: (pType === "float" || pType === "double" || pType === "int") && pReadonly
        text: pType === "int" ? (prop.value ?? 0).toString() : Number(prop.value ?? 0).toFixed(pDecimals)
        color: "#888888"; font.pixelSize: 10
    }

    // string
    PhTextField {
        visible: pType === "string" && !pReadonly
        // Guarded: every child binding evaluates regardless of type, so coerce
        // to a string to avoid assigning a Map/number when the prop isn't one.
        Layout.fillWidth: true; text: pType === "string" ? (prop.value ?? "") : ""
        font.pixelSize: 10; color: "#cccccc"; leftPadding: 3; implicitHeight: 24
        background: Rectangle { color: "#3c3c3c"; radius: 2 }
        onEditingFinished: field.doCommit(text)
    }
    Text { visible: pType === "string" && pReadonly
        text: pType === "string" ? (prop.value ?? "") : ""; color: "#888888"; font.pixelSize: 10; elide: Text.ElideMiddle }

    // stringOptions
    ComboBox {
        visible: pType === "stringOptions" && !pReadonly
        Layout.fillWidth: true; model: prop.options ?? []
        currentIndex: { var opts = prop.options ?? []; var idx = opts.indexOf(prop.value); return idx >= 0 ? idx : 0 }
        font.pixelSize: 9; implicitHeight: 22
        onActivated: field.doCommit(currentText)
    }
    Text { visible: pType === "stringOptions" && pReadonly
        text: pType === "stringOptions" ? (prop.value ?? "") : ""; color: "#888888"; font.pixelSize: 10; elide: Text.ElideMiddle }

    // PhColor
    RowLayout {
        visible: pType === "PhColor"; spacing: 2
        PhTextField { Layout.preferredWidth: 38; text: (prop.value?.r ?? 1).toFixed(2)
            font.pixelSize: 10; color: "#f44747"; leftPadding: 3; implicitHeight: 24
            background: Rectangle { color: "#3c3c3c"; radius: 2 }
            onEditingFinished: { var v = prop.value ?? {}
                field.doCommit({r: parseFloat(text), g: v.g ?? 1, b: v.b ?? 1, a: v.a ?? 1}) } }
        PhTextField { Layout.preferredWidth: 38; text: (prop.value?.g ?? 1).toFixed(2)
            font.pixelSize: 10; color: "#6a9955"; leftPadding: 3; implicitHeight: 24
            background: Rectangle { color: "#3c3c3c"; radius: 2 }
            onEditingFinished: { var v = prop.value ?? {}
                field.doCommit({r: v.r ?? 1, g: parseFloat(text), b: v.b ?? 1, a: v.a ?? 1}) } }
        PhTextField { Layout.preferredWidth: 38; text: (prop.value?.b ?? 1).toFixed(2)
            font.pixelSize: 10; color: "#569cd6"; leftPadding: 3; implicitHeight: 24
            background: Rectangle { color: "#3c3c3c"; radius: 2 }
            onEditingFinished: { var v = prop.value ?? {}
                field.doCommit({r: v.r ?? 1, g: v.g ?? 1, b: parseFloat(text), a: v.a ?? 1}) } }
    }

    // PhVector2f
    Vec2Field {
        visible: pType === "PhVector2f" && !pReadonly
        Layout.fillWidth: true; label: ""; decimals: 3
        syncKey: field.revisionKey; forceSyncKey: field.objectKey
        vx: prop.value?.x ?? 0; vy: prop.value?.y ?? 0
        onXCommit: nx => { var v = prop.value ?? {}; field.doCommit({x: nx, y: v.y ?? 0}) }
        onYCommit: ny => { var v = prop.value ?? {}; field.doCommit({x: v.x ?? 0, y: ny}) }
        onEditBegin: field.editBegin()
        onEditEnd: field.editEnd()
    }

    // PhVector3f
    Vec3Field {
        visible: pType === "PhVector3f" && !pReadonly
        Layout.fillWidth: true; label: ""; decimals: 3
        syncKey: field.revisionKey; forceSyncKey: field.objectKey
        vx: prop.value?.x ?? 0; vy: prop.value?.y ?? 0; vz: prop.value?.z ?? 0
        onXCommit: nx => { var v = prop.value ?? {}; field.doCommit({x: nx, y: v.y ?? 0, z: v.z ?? 0}) }
        onYCommit: ny => { var v = prop.value ?? {}; field.doCommit({x: v.x ?? 0, y: ny, z: v.z ?? 0}) }
        onZCommit: nz => { var v = prop.value ?? {}; field.doCommit({x: v.x ?? 0, y: v.y ?? 0, z: nz}) }
        onEditBegin: field.editBegin()
        onEditEnd: field.editEnd()
    }
    Text { visible: pType === "PhVector3f" && pReadonly
        text: "(" + (prop.value?.x ?? 0).toFixed(3) + ", " +
                    (prop.value?.y ?? 0).toFixed(3) + ", " +
                    (prop.value?.z ?? 0).toFixed(3) + ")"
        color: "#888888"; font.pixelSize: 10 }

    // ref — resource reference (candidate dropdown + asset drop). Editable only
    // when the host supplies the ref hooks; otherwise shown read-only.
    Item {
        id: refField
        visible: pType === "ref"
        Layout.fillWidth: true; implicitHeight: 24
        readonly property string refTypeName: prop.refTypeName ?? ""
        readonly property string curId: pType === "ref" ? (prop.value ?? "") : ""
        readonly property bool editable: field.commitRef !== null && field.refCandidatesFor !== null

        DropArea {
            anchors.fill: parent
            enabled: field.commitRefAsset !== null
            keys: ["application/x-phantom-asset-path"]
            onDropped: drop => {
                var path = drop.getDataAsString("application/x-phantom-asset-path")
                if (path) { field.commitRefAsset(pName, path); refCombo.rebuild() }
            }
        }
        ComboBox {
            id: refCombo
            anchors.fill: parent; visible: refField.editable
            implicitHeight: 22; font.pixelSize: 10; textRole: "name"
            property var candidates: []
            function rebuild() {
                var list = [{ id: "", name: "None" }]
                var cands = field.refCandidatesFor(refField.refTypeName)
                for (var i = 0; i < cands.length; ++i) list.push(cands[i])
                candidates = list; model = list
                var idx = 0
                for (var j = 0; j < list.length; ++j)
                    if (list[j].id === refField.curId) { idx = j; break }
                currentIndex = idx
            }
            Component.onCompleted: if (refField.editable) rebuild()
            onPressedChanged: if (pressed) rebuild()
            onActivated: field.commitRef(pName, candidates[currentIndex].id)
        }
        Text {
            anchors.fill: parent; visible: !refField.editable
            verticalAlignment: Text.AlignVCenter; leftPadding: 4
            text: prop.valueName ?? "None"; color: "#888888"; font.pixelSize: 10
            elide: Text.ElideMiddle
        }
    }
}
