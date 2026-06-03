import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Rectangle {
    color: "#252526"; clip: true

    // Reusable XY row (2D)
    component Vec2Row: RowLayout {
        property string label: ""
        property real vx: 0; property real vy: 0
        property int decimals: 3
        property real step: 0.01
        property var syncKey: null
        property var forceSyncKey: null
        signal xCommit(real v)
        signal yCommit(real v)

        onVxChanged: if (!xField2.activeFocus) xField2.text = vx.toFixed(decimals)
        onVyChanged: if (!yField2.activeFocus) yField2.text = vy.toFixed(decimals)
        onDecimalsChanged: syncText()
        onSyncKeyChanged: syncText()
        onForceSyncKeyChanged: syncText(true)

        function syncText(force) {
            if (force || !xField2.activeFocus) xField2.text = formattedValue(vx)
            if (force || !yField2.activeFocus) yField2.text = formattedValue(vy)
        }
        function formattedValue(value) {
            var normalized = Math.abs(value) < Math.pow(10, -decimals) * 0.5 ? 0 : value
            return normalized.toFixed(decimals)
        }
        function parsedValue(field, fallback) {
            var value = parseFloat(field.text)
            return Number.isFinite(value) ? value : fallback
        }

        Layout.fillWidth: true; spacing: 2
        Text { text: label; color: "#aaaaaa"; font.pixelSize: 11; Layout.preferredWidth: 60 }
        Rectangle { width: 3; height: 20; color: "#f44747"; radius: 1 }
        TextField {
            id: xField2; Layout.fillWidth: true
            font.pixelSize: 10; color: "#cccccc"; leftPadding: 3; implicitHeight: 24
            background: Rectangle { color: "#3c3c3c"; radius: 2 }
            Component.onCompleted: text = formattedValue(vx)
            onEditingFinished: {
                var v = parseFloat(text); if (Number.isFinite(v)) { text = formattedValue(v); xCommit(v) }
            }
            WheelHandler {
                acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                onWheel: wheel => {
                    var delta = wheel.angleDelta.y !== 0 ? wheel.angleDelta.y : wheel.pixelDelta.y
                    if (delta === 0) return
                    var s = (wheel.modifiers & Qt.ShiftModifier) ? step * 10 : step
                    var v = parsedValue(xField2, vx) + (delta / 120) * s
                    xField2.text = formattedValue(v); xCommit(v); wheel.accepted = true
                }
            }
        }
        Rectangle { width: 3; height: 20; color: "#6a9955"; radius: 1 }
        TextField {
            id: yField2; Layout.fillWidth: true
            font.pixelSize: 10; color: "#cccccc"; leftPadding: 3; implicitHeight: 24
            background: Rectangle { color: "#3c3c3c"; radius: 2 }
            Component.onCompleted: text = formattedValue(vy)
            onEditingFinished: {
                var v = parseFloat(text); if (Number.isFinite(v)) { text = formattedValue(v); yCommit(v) }
            }
            WheelHandler {
                acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                onWheel: wheel => {
                    var delta = wheel.angleDelta.y !== 0 ? wheel.angleDelta.y : wheel.pixelDelta.y
                    if (delta === 0) return
                    var s = (wheel.modifiers & Qt.ShiftModifier) ? step * 10 : step
                    var v = parsedValue(yField2, vy) + (delta / 120) * s
                    yField2.text = formattedValue(v); yCommit(v); wheel.accepted = true
                }
            }
        }
    }

    // Reusable single-float row (same sync model as Vec2Row to avoid stale text
    // when switching nodes: text is updated imperatively, never via a binding
    // that breaks on edit).
    component FloatRow: RowLayout {
        property string label: ""
        property real value: 0
        property int decimals: 2
        property real step: 1.0
        property var syncKey: null
        property var forceSyncKey: null
        signal commit(real v)

        onValueChanged: if (!field.activeFocus) field.text = formattedValue(value)
        onDecimalsChanged: syncText()
        onSyncKeyChanged: syncText()
        onForceSyncKeyChanged: syncText(true)

        function syncText(force) {
            if (force || !field.activeFocus) field.text = formattedValue(value)
        }
        function formattedValue(v) {
            var n = Math.abs(v) < Math.pow(10, -decimals) * 0.5 ? 0 : v
            return n.toFixed(decimals)
        }
        function parsedValue(fallback) {
            var v = parseFloat(field.text)
            return Number.isFinite(v) ? v : fallback
        }

        Layout.fillWidth: true; spacing: 2
        Text { text: label; color: "#aaaaaa"; font.pixelSize: 11; Layout.preferredWidth: 60 }
        TextField {
            id: field; Layout.fillWidth: true
            font.pixelSize: 10; color: "#cccccc"; leftPadding: 3; implicitHeight: 24
            background: Rectangle { color: "#3c3c3c"; radius: 2 }
            Component.onCompleted: text = formattedValue(value)
            onEditingFinished: {
                var v = parseFloat(text); if (Number.isFinite(v)) { text = formattedValue(v); commit(v) }
            }
            WheelHandler {
                acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                onWheel: wheel => {
                    var delta = wheel.angleDelta.y !== 0 ? wheel.angleDelta.y : wheel.pixelDelta.y
                    if (delta === 0) return
                    var s = (wheel.modifiers & Qt.ShiftModifier) ? step * 10 : step
                    var v = parsedValue(value) + (delta / 120) * s
                    field.text = formattedValue(v); commit(v); wheel.accepted = true
                }
            }
        }
    }

    // Reusable XYZ row
    component Vec3Row: RowLayout {
        property string label: ""
        property real vx: 0; property real vy: 0; property real vz: 0
        property int decimals: 3
        property real step: 0.01
        property var syncKey: null
        property var forceSyncKey: null
        signal xCommit(real v)
        signal yCommit(real v)
        signal zCommit(real v)

        // Sync text when value changes externally (node switch, wheel, etc.)
        onVxChanged: if (!xField.activeFocus) xField.text = vx.toFixed(decimals)
        onVyChanged: if (!yField.activeFocus) yField.text = vy.toFixed(decimals)
        onVzChanged: if (!zField.activeFocus) zField.text = vz.toFixed(decimals)
        onDecimalsChanged: syncText()
        onSyncKeyChanged: syncText()
        onForceSyncKeyChanged: syncText(true)

        function syncText(force) {
            if (force || !xField.activeFocus) xField.text = formattedValue(vx)
            if (force || !yField.activeFocus) yField.text = formattedValue(vy)
            if (force || !zField.activeFocus) zField.text = formattedValue(vz)
        }

        function formattedValue(value) {
            var normalized = Math.abs(value) < Math.pow(10, -decimals) * 0.5 ? 0 : value
            return normalized.toFixed(decimals)
        }

        function parsedValue(field, fallback) {
            var value = parseFloat(field.text)
            return Number.isFinite(value) ? value : fallback
        }

        Layout.fillWidth: true; spacing: 2
        Text { text: label; color: "#aaaaaa"; font.pixelSize: 11; Layout.preferredWidth: 60 }
        Rectangle { width: 3; height: 20; color: "#f44747"; radius: 1 }
        TextField {
            id: xField; Layout.fillWidth: true
            font.pixelSize: 10; color: "#cccccc"; leftPadding: 3; implicitHeight: 24
            background: Rectangle { color: "#3c3c3c"; radius: 2 }
            Component.onCompleted: text = formattedValue(vx)
            onEditingFinished: {
                var v = parseFloat(text); if (Number.isFinite(v)) { text = formattedValue(v); xCommit(v) }
            }
            WheelHandler {
                acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                onWheel: wheel => {
                    var delta = wheel.angleDelta.y !== 0 ? wheel.angleDelta.y : wheel.pixelDelta.y
                    if (delta === 0) return
                    var s = (wheel.modifiers & Qt.ShiftModifier) ? step * 10 : step
                    var v = parsedValue(xField, vx) + (delta / 120) * s
                    xField.text = formattedValue(v); xCommit(v); wheel.accepted = true
                }
            }
        }
        Rectangle { width: 3; height: 20; color: "#6a9955"; radius: 1 }
        TextField {
            id: yField; Layout.fillWidth: true
            font.pixelSize: 10; color: "#cccccc"; leftPadding: 3; implicitHeight: 24
            background: Rectangle { color: "#3c3c3c"; radius: 2 }
            Component.onCompleted: text = formattedValue(vy)
            onEditingFinished: {
                var v = parseFloat(text); if (Number.isFinite(v)) { text = formattedValue(v); yCommit(v) }
            }
            WheelHandler {
                acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                onWheel: wheel => {
                    var delta = wheel.angleDelta.y !== 0 ? wheel.angleDelta.y : wheel.pixelDelta.y
                    if (delta === 0) return
                    var s = (wheel.modifiers & Qt.ShiftModifier) ? step * 10 : step
                    var v = parsedValue(yField, vy) + (delta / 120) * s
                    yField.text = formattedValue(v); yCommit(v); wheel.accepted = true
                }
            }
        }
        Rectangle { width: 3; height: 20; color: "#569cd6"; radius: 1 }
        TextField {
            id: zField; Layout.fillWidth: true
            font.pixelSize: 10; color: "#cccccc"; leftPadding: 3; implicitHeight: 24
            background: Rectangle { color: "#3c3c3c"; radius: 2 }
            Component.onCompleted: text = formattedValue(vz)
            onEditingFinished: {
                var v = parseFloat(text); if (Number.isFinite(v)) { text = formattedValue(v); zCommit(v) }
            }
            WheelHandler {
                acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                onWheel: wheel => {
                    var delta = wheel.angleDelta.y !== 0 ? wheel.angleDelta.y : wheel.pixelDelta.y
                    if (delta === 0) return
                    var s = (wheel.modifiers & Qt.ShiftModifier) ? step * 10 : step
                    var v = parsedValue(zField, vz) + (delta / 120) * s
                    zField.text = formattedValue(v); zCommit(v); wheel.accepted = true
                }
            }
        }
    }

    ColumnLayout {
        anchors { left: parent.left; right: parent.right; top: parent.top }
        anchors.margins: 8
        spacing: 4

        Text { text: propertyModel.hasNode2d ? propertyModel.name2d
                   : propertyModel.hasNode ? propertyModel.name
                   : propertyModel.hasResource ? propertyModel.resourceName
                   : propertyModel.hasScene ? propertyModel.sceneName : "Properties"
               color: "#cccccc"; font.pixelSize: 12; font.bold: true }

        Text { visible: !propertyModel.hasNode && !propertyModel.hasNode2d && !propertyModel.hasResource && !propertyModel.hasScene
               text: "No selection"; color: "#555555"; font.pixelSize: 11 }

        // ── Scene ─────────────────────────────────────────────────────────

        Rectangle { visible: propertyModel.hasScene; Layout.fillWidth: true; implicitHeight: 20; color: "#2d2d2d"
            Text { anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter
                   leftPadding: 8; text: "Scene"; color: "#4ec9b0"; font.pixelSize: 11; font.bold: true } }

        Repeater {
            model: propertyModel.hasScene ? propertyModel.sceneProperties : []
            delegate: RowLayout {
                Layout.fillWidth: true; spacing: 4; Layout.minimumHeight: 24
                readonly property string pName: modelData.name
                readonly property string pType: modelData.typeName
                readonly property bool pReadonly: modelData.readonly
                readonly property var pMeta: modelData.meta ?? {}
                visible: pMeta.editorVisible !== false

                Text { text: pName; color: "#777777"; font.pixelSize: 10; Layout.preferredWidth: 72 }
                CheckBox {
                    visible: pType === "bool" && !pReadonly
                    checked: modelData.value === true; implicitHeight: 20
                    onToggled: { var n=pName; var v=checked; Qt.callLater(function() { propertyModel.setSceneProperty(n, v) }) }
                }
                Text { visible: pType === "bool" && pReadonly
                    text: modelData.value ? "true" : "false"; color: "#888888"; font.pixelSize: 10 }
                TextField {
                    visible: pType === "string" && !pReadonly
                    Layout.fillWidth: true; text: modelData.value ?? ""
                    font.pixelSize: 10; color: "#cccccc"; leftPadding: 3; implicitHeight: 24
                    background: Rectangle { color: "#3c3c3c"; radius: 2 }
                    onEditingFinished: { var n=pName; var s=text; Qt.callLater(function() { propertyModel.setSceneProperty(n, s) }) }
                }
            }
        }

        // ── Resource ─────────────────────────────────────────────────────

        Rectangle { visible: propertyModel.hasResource; Layout.fillWidth: true; implicitHeight: 20; color: "#2d2d2d"
            Text { anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter
                   leftPadding: 8; text: propertyModel.resourceTypeName; color: "#4ec9b0"; font.pixelSize: 11; font.bold: true } }

        Repeater {
            model: propertyModel.hasResource ? propertyModel.resourceProperties : []
            delegate: RowLayout {
                Layout.fillWidth: true; spacing: 4; Layout.minimumHeight: 24
                readonly property string pName: modelData.name
                readonly property string pType: modelData.typeName
                readonly property bool pReadonly: modelData.readonly
                readonly property var pMeta: modelData.meta ?? {}
                readonly property var pEnumValues: modelData.enumValues ?? []
                readonly property int pDecimals: pMeta.decimals !== undefined ? pMeta.decimals : 3
                readonly property real pStep: pMeta.step !== undefined ? pMeta.step : 0.01
                readonly property real pMin: pMeta.min !== undefined ? pMeta.min : -Infinity
                readonly property real pMax: pMeta.max !== undefined ? pMeta.max : Infinity
                visible: pMeta.editorVisible !== false

                function enumIndexFor(value) {
                    for (var i = 0; i < pEnumValues.length; ++i)
                        if (pEnumValues[i].value === value)
                            return i
                    return -1
                }

                function enumNameFor(value) {
                    for (var i = 0; i < pEnumValues.length; ++i)
                        if (pEnumValues[i].value === value)
                            return pEnumValues[i].name
                    return value !== undefined ? value.toString() : ""
                }

                Text { text: pName; color: "#777777"; font.pixelSize: 10; Layout.preferredWidth: 72 }
                CheckBox {
                    visible: pType === "bool" && !pReadonly
                    checked: modelData.value === true; implicitHeight: 20
                    onToggled: { var n=pName; var v=checked; Qt.callLater(function() { propertyModel.setResourceProperty(n, v) }) }
                }
                Text { visible: pType === "bool" && pReadonly
                    text: modelData.value ? "true" : "false"; color: "#888888"; font.pixelSize: 10 }
                ComboBox {
                    visible: pType === "enum" && !pReadonly
                    Layout.fillWidth: true; model: pEnumValues; textRole: "name"; valueRole: "value"
                    currentIndex: enumIndexFor(modelData.value)
                    font.pixelSize: 9; implicitHeight: 22
                    onActivated: { var n=pName; var v=currentValue; Qt.callLater(function() { propertyModel.setResourceProperty(n, v) }) }
                }
                Text { visible: pType === "enum" && pReadonly
                    text: enumNameFor(modelData.value); color: "#888888"; font.pixelSize: 10 }
                TextField {
                    visible: (pType === "float" || pType === "double" || pType === "int") && !pReadonly
                    Layout.fillWidth: true
                    text: pType === "int" ? modelData.value.toString() : Number(modelData.value).toFixed(pDecimals)
                    font.pixelSize: 10; color: "#cccccc"; leftPadding: 3; implicitHeight: 24
                    background: Rectangle { color: "#3c3c3c"; radius: 2 }
                    onEditingFinished: {
                        var n=pName; var t=pType; var s=text; var mn=pMin; var mx=pMax
                        Qt.callLater(function() {
                            var raw = t === "int" ? parseInt(s) : parseFloat(s)
                            propertyModel.setResourceProperty(n, Math.max(mn, Math.min(mx, raw)))
                        })
                    }
                    WheelHandler {
                        enabled: pType === "float" || pType === "double"
                        acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                        onWheel: wheel => {
                            var delta = wheel.angleDelta.y !== 0 ? wheel.angleDelta.y : wheel.pixelDelta.y
                            if (delta === 0) return
                            var s = (wheel.modifiers & Qt.ShiftModifier) ? pStep * 10 : pStep
                            var v = Math.max(pMin, Math.min(pMax, (parseFloat(parent.text) || modelData.value) + (delta / 120) * s))
                            parent.text = v.toFixed(pDecimals)
                            var n = pName
                            Qt.callLater(function() { propertyModel.setResourceProperty(n, v) })
                            wheel.accepted = true
                        }
                    }
                }
                Text { visible: (pType === "float" || pType === "double" || pType === "int") && pReadonly
                    text: pType === "int" ? modelData.value.toString() : Number(modelData.value).toFixed(pDecimals)
                    color: "#888888"; font.pixelSize: 10 }
                TextField {
                    visible: pType === "string" && !pReadonly
                    Layout.fillWidth: true; text: modelData.value ?? ""
                    font.pixelSize: 10; color: "#cccccc"; leftPadding: 3; implicitHeight: 24
                    background: Rectangle { color: "#3c3c3c"; radius: 2 }
                    onEditingFinished: { var n=pName; var s=text; Qt.callLater(function() { propertyModel.setResourceProperty(n, s) }) }
                }
                Text { visible: pType === "string" && pReadonly
                    text: modelData.value ?? ""; color: "#888888"; font.pixelSize: 10; elide: Text.ElideMiddle }
                ComboBox {
                    visible: pType === "stringOptions" && !pReadonly
                    Layout.fillWidth: true; model: modelData.options ?? []
                    currentIndex: { var opts = modelData.options ?? []; var idx = opts.indexOf(modelData.value); return idx >= 0 ? idx : 0 }
                    font.pixelSize: 9; implicitHeight: 22
                    onActivated: { var n=pName; var v=currentText; Qt.callLater(function() { propertyModel.setResourceProperty(n, v) }) }
                }
                Text { visible: pType === "stringOptions" && pReadonly
                    text: modelData.value ?? ""; color: "#888888"; font.pixelSize: 10; elide: Text.ElideMiddle }
                RowLayout {
                    visible: pType === "PhColor"; spacing: 2
                    TextField { Layout.preferredWidth: 38; text: (modelData.value?.r ?? 1).toFixed(2)
                        font.pixelSize: 10; color: "#f44747"; leftPadding: 3; implicitHeight: 24
                        background: Rectangle { color: "#3c3c3c"; radius: 2 }
                        onEditingFinished: { var n=pName; var v=modelData.value??{}; var nr=parseFloat(text)
                            Qt.callLater(function() { propertyModel.setResourceProperty(n, ({r:nr,g:v.g??1,b:v.b??1,a:v.a??1})) }) } }
                    TextField { Layout.preferredWidth: 38; text: (modelData.value?.g ?? 1).toFixed(2)
                        font.pixelSize: 10; color: "#6a9955"; leftPadding: 3; implicitHeight: 24
                        background: Rectangle { color: "#3c3c3c"; radius: 2 }
                        onEditingFinished: { var n=pName; var v=modelData.value??{}; var ng=parseFloat(text)
                            Qt.callLater(function() { propertyModel.setResourceProperty(n, ({r:v.r??1,g:ng,b:v.b??1,a:v.a??1})) }) } }
                    TextField { Layout.preferredWidth: 38; text: (modelData.value?.b ?? 1).toFixed(2)
                        font.pixelSize: 10; color: "#569cd6"; leftPadding: 3; implicitHeight: 24
                        background: Rectangle { color: "#3c3c3c"; radius: 2 }
                        onEditingFinished: { var n=pName; var v=modelData.value??{}; var nb=parseFloat(text)
                            Qt.callLater(function() { propertyModel.setResourceProperty(n, ({r:v.r??1,g:v.g??1,b:nb,a:v.a??1})) }) } }
                }
                Vec2Row {
                    visible: pType === "PhVector2f" && !pReadonly
                    Layout.fillWidth: true; label: ""; decimals: 3
                    syncKey: propertyModel.revision; forceSyncKey: propertyModel.resourceKey
                    vx: modelData.value?.x ?? 0; vy: modelData.value?.y ?? 0
                    onXCommit: nx => { var n=pName; var v=modelData.value??{}; Qt.callLater(function(){ propertyModel.setResourceProperty(n,({x:nx,y:v.y??0})) }) }
                    onYCommit: ny => { var n=pName; var v=modelData.value??{}; Qt.callLater(function(){ propertyModel.setResourceProperty(n,({x:v.x??0,y:ny})) }) }
                }
                Vec3Row {
                    visible: pType === "PhVector3f" && !pReadonly
                    Layout.fillWidth: true; label: ""; decimals: 3
                    syncKey: propertyModel.revision; forceSyncKey: propertyModel.resourceKey
                    vx: modelData.value?.x ?? 0; vy: modelData.value?.y ?? 0; vz: modelData.value?.z ?? 0
                    onXCommit: nx => { var n=pName; var v=modelData.value??{}; Qt.callLater(function(){ propertyModel.setResourceProperty(n,({x:nx,y:v.y??0,z:v.z??0})) }) }
                    onYCommit: ny => { var n=pName; var v=modelData.value??{}; Qt.callLater(function(){ propertyModel.setResourceProperty(n,({x:v.x??0,y:ny,z:v.z??0})) }) }
                    onZCommit: nz => { var n=pName; var v=modelData.value??{}; Qt.callLater(function(){ propertyModel.setResourceProperty(n,({x:v.x??0,y:v.y??0,z:nz})) }) }
                }
            }
        }

        // ── 2D Node ──────────────────────────────────────────────────────

        RowLayout { visible: propertyModel.hasNode2d; Layout.fillWidth: true
            Text { text: "Active"; color: "#aaaaaa"; font.pixelSize: 11; Layout.preferredWidth: 64 }
            CheckBox { checked: propertyModel.active2d; onToggled: propertyModel.active2d = checked; implicitHeight: 20 }
        }
        RowLayout { visible: propertyModel.hasNode2d; Layout.fillWidth: true; spacing: 4
            Text { text: "Tag"; color: "#aaaaaa"; font.pixelSize: 11; Layout.preferredWidth: 64 }
            TextField { Layout.fillWidth: true; text: propertyModel.tag2d
                font.pixelSize: 11; color: "#cccccc"; leftPadding: 4; implicitHeight: 24
                background: Rectangle { color: "#3c3c3c"; radius: 2 }
                onEditingFinished: propertyModel.tag2d = text }
        }

        Rectangle { visible: propertyModel.hasNode2d; Layout.fillWidth: true; implicitHeight: 20; color: "#2d2d2d"
            Text { anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter
                   leftPadding: 8; text: "Transform 2D"; color: "#569cd6"; font.pixelSize: 11; font.bold: true } }

        Vec2Row { visible: propertyModel.hasNode2d
            label: "Position"; decimals: 1; step: 1.0
            syncKey: propertyModel.nodeKey2d; forceSyncKey: propertyModel.nodeKey2d
            vx: propertyModel.posX2d; vy: propertyModel.posY2d
            onXCommit: v => propertyModel.posX2d = v
            onYCommit: v => propertyModel.posY2d = v
        }
        FloatRow { visible: propertyModel.hasNode2d
            label: "Rotation"; decimals: 2; step: 1.0
            syncKey: propertyModel.nodeKey2d; forceSyncKey: propertyModel.nodeKey2d
            value: propertyModel.rot2d
            onCommit: v => propertyModel.rot2d = v
        }
        Vec2Row { visible: propertyModel.hasNode2d
            label: "Scale"; decimals: 3; step: 0.01
            syncKey: propertyModel.nodeKey2d; forceSyncKey: propertyModel.nodeKey2d
            vx: propertyModel.scaleX2d; vy: propertyModel.scaleY2d
            onXCommit: v => propertyModel.scaleX2d = v
            onYCommit: v => propertyModel.scaleY2d = v
        }
        Vec2Row { visible: propertyModel.hasNode2d
            label: "Size"; decimals: 1; step: 1.0
            syncKey: propertyModel.nodeKey2d; forceSyncKey: propertyModel.nodeKey2d
            vx: propertyModel.sizeW; vy: propertyModel.sizeH
            onXCommit: v => propertyModel.sizeW = v
            onYCommit: v => propertyModel.sizeH = v
        }
        Vec2Row { visible: propertyModel.hasNode2d
            label: "Pivot"; decimals: 3; step: 0.01
            syncKey: propertyModel.nodeKey2d; forceSyncKey: propertyModel.nodeKey2d
            vx: propertyModel.pivotX; vy: propertyModel.pivotY
            onXCommit: v => propertyModel.pivotX = v
            onYCommit: v => propertyModel.pivotY = v
        }
        RowLayout { visible: propertyModel.hasNode2d; Layout.fillWidth: true; spacing: 2
            Text { text: "Opacity"; color: "#aaaaaa"; font.pixelSize: 11; Layout.preferredWidth: 60 }
            Slider {
                id: opacitySlider; Layout.fillWidth: true; implicitHeight: 24; padding: 0
                from: 0; to: 1; stepSize: 0.01; value: propertyModel.opacity2d
                onMoved: propertyModel.opacity2d = value
                background: Rectangle {
                    x: 0; y: (opacitySlider.availableHeight - height) / 2
                    width: opacitySlider.availableWidth; height: 4; radius: 2; color: "#555555"
                    Rectangle { width: opacitySlider.visualPosition * parent.width
                                height: parent.height; color: "#569cd6"; radius: 2 }
                }
                handle: Rectangle {
                    x: opacitySlider.visualPosition * opacitySlider.availableWidth - width / 2
                    y: (opacitySlider.availableHeight - height) / 2
                    width: 12; height: 12; radius: 6
                    color: opacitySlider.pressed ? "#cccccc" : "#aaaaaa"
                }
            }
            TextField { Layout.preferredWidth: 42
                text: propertyModel.opacity2d.toFixed(2)
                font.pixelSize: 10; color: "#cccccc"; leftPadding: 3; implicitHeight: 24
                background: Rectangle { color: "#3c3c3c"; radius: 2 }
                onEditingFinished: { var v = parseFloat(text); if (Number.isFinite(v)) propertyModel.opacity2d = Math.max(0, Math.min(1, v)) }
                WheelHandler {
                    acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                    onWheel: wheel => {
                        var delta = wheel.angleDelta.y !== 0 ? wheel.angleDelta.y : wheel.pixelDelta.y
                        if (delta === 0) return
                        var s = (wheel.modifiers & Qt.ShiftModifier) ? 0.1 : 0.01
                        var v = Math.max(0, Math.min(1, (parseFloat(parent.text) || propertyModel.opacity2d) + (delta / 120) * s))
                        parent.text = v.toFixed(2); propertyModel.opacity2d = v; wheel.accepted = true
                    }
                }
            }
        }
        RowLayout { visible: propertyModel.hasNode2d; Layout.fillWidth: true; spacing: 2
            Text { text: "Z-Order"; color: "#aaaaaa"; font.pixelSize: 11; Layout.preferredWidth: 60 }
            TextField { Layout.fillWidth: true
                text: propertyModel.zOrder2d.toString()
                font.pixelSize: 10; color: "#cccccc"; leftPadding: 3; implicitHeight: 24
                background: Rectangle { color: "#3c3c3c"; radius: 2 }
                onEditingFinished: { var v = parseInt(text); if (Number.isFinite(v)) propertyModel.zOrder2d = v }
                WheelHandler {
                    acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                    onWheel: wheel => {
                        var delta = wheel.angleDelta.y !== 0 ? wheel.angleDelta.y : wheel.pixelDelta.y
                        if (delta === 0) return
                        var v = parseInt(parent.text) + (delta > 0 ? 1 : -1)
                        parent.text = v.toString(); propertyModel.zOrder2d = v; wheel.accepted = true
                    }
                }
            }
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
                        ToolButton {
                            id: rmComp2d
                            text: ""; implicitWidth: 18; implicitHeight: 18
                            contentItem: Text { text: "x"; color: "#cccccc"; font.pixelSize: 8
                                horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter }
                            onClicked: propertyModel.removeComponent2dAt(modelData.index)
                        }
                    }

                    // SpriteRenderer: Texture drop slot
                    RowLayout {
                        visible: modelData.type === "PhSpriteRendererComponent2d"
                        Layout.fillWidth: true; spacing: 4
                        Text { text: "Texture"; color: "#777777"; font.pixelSize: 10; Layout.preferredWidth: 72 }
                        Item {
                            Layout.fillWidth: true; implicitHeight: 24
                            Rectangle {
                                anchors.fill: parent; radius: 2
                                color: textureDrop.containsDrag ? "#1a3a4a" : "#3c3c3c"
                                border.color: textureDrop.containsDrag ? "#4ec9b0" : "transparent"
                                border.width: 1
                                Text {
                                    anchors { left: parent.left; right: parent.right
                                              leftMargin: 4; verticalCenter: parent.verticalCenter }
                                    text: modelData.textureName ?? "None"
                                    color: (modelData.textureName && modelData.textureName !== "None") ? "#cccccc" : "#666666"
                                    font.pixelSize: 10; elide: Text.ElideMiddle
                                }
                                DropArea {
                                    id: textureDrop
                                    anchors.fill: parent
                                    keys: ["application/x-phantom-asset-path"]
                                    onDropped: {
                                        var path = drop.getDataAsString("application/x-phantom-asset-path")
                                        if (path)
                                            propertyModel.setSpriteTexture2dFromAsset(comp2dDelegate.compIndex, path)
                                    }
                                }
                            }
                        }
                    }

                    Repeater {
                        model: modelData.properties ?? []
                        delegate: RowLayout {
                            Layout.fillWidth: true; spacing: 4; Layout.minimumHeight: 24
                            readonly property string pName:    modelData.name
                            readonly property string pType:    modelData.typeName
                            readonly property bool pReadonly:  modelData.readonly
                            readonly property var pMeta:       modelData.meta ?? {}
                            readonly property var pEnumValues: modelData.enumValues ?? []
                            readonly property int pDecimals:   pMeta.decimals !== undefined ? pMeta.decimals : 3
                            readonly property real pStep:      pMeta.step !== undefined ? pMeta.step : 0.01
                            readonly property real pMin:       pMeta.min !== undefined ? pMeta.min : -Infinity
                            readonly property real pMax:       pMeta.max !== undefined ? pMeta.max : Infinity
                            visible: pMeta.editorVisible !== false
                            Text { text: pName; color: "#777777"; font.pixelSize: 10; Layout.preferredWidth: 72 }
                            CheckBox {
                                visible: pType === "bool" && !pReadonly
                                checked: modelData.value === true; implicitHeight: 20
                                onToggled: {
                                    var n = pName; var v = checked; var ci = comp2dDelegate.compIndex
                                    Qt.callLater(function() { propertyModel.setComponent2dProperty(ci, n, v) })
                                }
                            }
                            ComboBox {
                                visible: pType === "enum" && !pReadonly
                                Layout.fillWidth: true; model: pEnumValues; textRole: "name"; valueRole: "value"
                                currentIndex: { for (var i=0;i<pEnumValues.length;++i) if (pEnumValues[i].value===modelData.value) return i; return -1 }
                                font.pixelSize: 9; implicitHeight: 22
                                onActivated: { var n=pName; var ci=comp2dDelegate.compIndex; var v=currentValue
                                    Qt.callLater(function() { propertyModel.setComponent2dProperty(ci, n, v) }) }
                            }
                            ComboBox {
                                visible: pType === "stringOptions" && !pReadonly
                                Layout.fillWidth: true; model: modelData.options ?? []
                                currentIndex: { var opts=modelData.options??[]; var idx=opts.indexOf(modelData.value); return idx>=0?idx:0 }
                                font.pixelSize: 9; implicitHeight: 22
                                onActivated: { var n=pName; var ci=comp2dDelegate.compIndex; var v=currentText
                                    Qt.callLater(function() { propertyModel.setComponent2dProperty(ci, n, v) }) }
                            }
                            Text { visible: pType === "stringOptions" && pReadonly
                                text: modelData.value ?? ""; color: "#888888"; font.pixelSize: 10; elide: Text.ElideMiddle }
                            TextField {
                                visible: (pType === "float" || pType === "double" || pType === "int") && !pReadonly
                                Layout.fillWidth: true
                                text: pType === "int" ? modelData.value.toString() : Number(modelData.value).toFixed(pDecimals)
                                font.pixelSize: 10; color: "#cccccc"; leftPadding: 3; implicitHeight: 24
                                background: Rectangle { color: "#3c3c3c"; radius: 2 }
                                onEditingFinished: {
                                    var n=pName; var t=pType; var s=text; var ci=comp2dDelegate.compIndex; var mn=pMin; var mx=pMax
                                    Qt.callLater(function() {
                                        var raw = t==="int" ? parseInt(s) : parseFloat(s)
                                        propertyModel.setComponent2dProperty(ci, n, Math.max(mn, Math.min(mx, raw)))
                                    })
                                }
                                WheelHandler {
                                    enabled: pType === "float" || pType === "double"
                                    acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                                    onWheel: wheel => {
                                        var delta = wheel.angleDelta.y !== 0 ? wheel.angleDelta.y : wheel.pixelDelta.y
                                        if (delta === 0) return
                                        var s = (wheel.modifiers & Qt.ShiftModifier) ? pStep*10 : pStep
                                        var v = Math.max(pMin, Math.min(pMax, (parseFloat(parent.text)||modelData.value) + (delta/120)*s))
                                        parent.text = v.toFixed(pDecimals)
                                        var n=pName; var ci=comp2dDelegate.compIndex
                                        Qt.callLater(function() { propertyModel.setComponent2dProperty(ci, n, v) })
                                        wheel.accepted = true
                                    }
                                }
                            }
                            RowLayout {
                                visible: pType === "PhColor"; spacing: 2
                                TextField { Layout.preferredWidth: 38; text: (modelData.value?.r??1).toFixed(2)
                                    font.pixelSize: 10; color: "#f44747"; leftPadding: 3; implicitHeight: 24
                                    background: Rectangle { color: "#3c3c3c"; radius: 2 }
                                    onEditingFinished: { var n=pName; var ci=comp2dDelegate.compIndex; var v=modelData.value??{}; var nr=parseFloat(text)
                                        Qt.callLater(function() { propertyModel.setComponent2dProperty(ci, n, ({r:nr,g:v.g??1,b:v.b??1,a:v.a??1})) }) }
                                }
                                TextField { Layout.preferredWidth: 38; text: (modelData.value?.g??1).toFixed(2)
                                    font.pixelSize: 10; color: "#6a9955"; leftPadding: 3; implicitHeight: 24
                                    background: Rectangle { color: "#3c3c3c"; radius: 2 }
                                    onEditingFinished: { var n=pName; var ci=comp2dDelegate.compIndex; var v=modelData.value??{}; var ng=parseFloat(text)
                                        Qt.callLater(function() { propertyModel.setComponent2dProperty(ci, n, ({r:v.r??1,g:ng,b:v.b??1,a:v.a??1})) }) }
                                }
                                TextField { Layout.preferredWidth: 38; text: (modelData.value?.b??1).toFixed(2)
                                    font.pixelSize: 10; color: "#569cd6"; leftPadding: 3; implicitHeight: 24
                                    background: Rectangle { color: "#3c3c3c"; radius: 2 }
                                    onEditingFinished: { var n=pName; var ci=comp2dDelegate.compIndex; var v=modelData.value??{}; var nb=parseFloat(text)
                                        Qt.callLater(function() { propertyModel.setComponent2dProperty(ci, n, ({r:v.r??1,g:v.g??1,b:nb,a:v.a??1})) }) }
                                }
                            }
                        }
                    }
                }
            }
        }

        Button {
            id: addComp2dButton
            visible: propertyModel.hasNode2d; text: ""; Layout.fillWidth: true; font.pixelSize: 9; implicitHeight: 22
            contentItem: Text { text: "Add Component"; color: "#cccccc"; font.pixelSize: 9
                horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter }
            onClicked: addComp2dMenu.popup()
            Menu {
                id: addComp2dMenu
                Repeater {
                    model: propertyModel.componentTypes2d
                    MenuItem {
                        id: addComp2dItem; property string labelText: modelData
                        text: ""; font.pixelSize: 9; implicitHeight: 22
                        contentItem: Text { text: addComp2dItem.labelText; color: "#cccccc"; font.pixelSize: 9
                            verticalAlignment: Text.AlignVCenter; elide: Text.ElideRight }
                        onTriggered: propertyModel.addComponent2d(labelText)
                    }
                }
            }
        }

        // ── 3D Node ──────────────────────────────────────────────────────

        // Active
        RowLayout { visible: propertyModel.hasNode; Layout.fillWidth: true
            Text { text: "Active"; color: "#aaaaaa"; font.pixelSize: 11; Layout.preferredWidth: 64 }
            CheckBox { checked: propertyModel.active; onToggled: propertyModel.active = checked; implicitHeight: 20 }
        }

        // Tag
        RowLayout { visible: propertyModel.hasNode; Layout.fillWidth: true; spacing: 4
            Text { text: "Tag"; color: "#aaaaaa"; font.pixelSize: 11; Layout.preferredWidth: 64 }
            TextField { Layout.fillWidth: true; text: propertyModel.tag
                font.pixelSize: 11; color: "#cccccc"; leftPadding: 4; implicitHeight: 24
                background: Rectangle { color: "#3c3c3c"; radius: 2 }
                onEditingFinished: propertyModel.tag = text }
        }

        // Transform header
        Rectangle { visible: propertyModel.hasNode; Layout.fillWidth: true; implicitHeight: 20; color: "#2d2d2d"
            Text { anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter
                   leftPadding: 8; text: "Transform"; color: "#569cd6"; font.pixelSize: 11; font.bold: true } }

        // Position
        Vec3Row { visible: propertyModel.hasNode
            label: "Position"
            decimals: propertyModel.positionMeta.decimals ?? 3
            step:     propertyModel.positionMeta.step     ?? 0.1
            syncKey: propertyModel.revision
            forceSyncKey: propertyModel.nodeKey
            vx: propertyModel.posX; vy: propertyModel.posY; vz: propertyModel.posZ
            onXCommit: v => propertyModel.posX = v
            onYCommit: v => propertyModel.posY = v
            onZCommit: v => propertyModel.posZ = v }

        // Rotation
        Vec3Row { visible: propertyModel.hasNode
            label: "Rotation"
            decimals: propertyModel.rotationMeta.decimals ?? 2
            step:     propertyModel.rotationMeta.step     ?? 1.0
            syncKey: propertyModel.revision
            forceSyncKey: propertyModel.nodeKey
            vx: propertyModel.rotX; vy: propertyModel.rotY; vz: propertyModel.rotZ
            onXCommit: v => propertyModel.rotX = v
            onYCommit: v => propertyModel.rotY = v
            onZCommit: v => propertyModel.rotZ = v }

        // Scale
        Vec3Row { visible: propertyModel.hasNode
            label: "Scale"
            decimals: propertyModel.scaleMeta.decimals ?? 3
            step:     propertyModel.scaleMeta.step     ?? 0.01
            syncKey: propertyModel.revision
            forceSyncKey: propertyModel.nodeKey
            vx: propertyModel.scaleX; vy: propertyModel.scaleY; vz: propertyModel.scaleZ
            onXCommit: v => propertyModel.scaleX = v
            onYCommit: v => propertyModel.scaleY = v
            onZCommit: v => propertyModel.scaleZ = v }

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
                        ToolButton {
                            id: removeComponentButton
                            property string labelText: "x"
                            text: ""; implicitWidth: 18; implicitHeight: 18; font.pixelSize: 8
                            contentItem: Text {
                                text: removeComponentButton.labelText
                                color: "#cccccc"
                                font.pixelSize: 8
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }
                            onClicked: propertyModel.removeComponentAt(modelData.index)
                        }
                    }
                    // MeshRenderer: Mesh + Materials
                    ColumnLayout {
                        visible: modelData.type === "PhMeshRendererComponent3d"
                        Layout.fillWidth: true; spacing: 4

                        // Mesh slot
                        RowLayout {
                            Layout.fillWidth: true; spacing: 4
                            Text { text: "Mesh"; color: "#777777"; font.pixelSize: 10; Layout.preferredWidth: 72 }
                            Item {
                                Layout.fillWidth: true; implicitHeight: 24
                                Rectangle {
                                    anchors.fill: parent; radius: 2
                                    color: meshDrop.containsDrag ? "#1a3a4a" : "#3c3c3c"
                                    border.color: meshDrop.containsDrag ? "#4ec9b0" : "transparent"
                                    border.width: 1
                                    Text {
                                        anchors { left: parent.left; right: parent.right
                                                  leftMargin: 4; verticalCenter: parent.verticalCenter }
                                        text: modelData.meshName ?? "None"
                                        color: (modelData.meshName && modelData.meshName !== "None") ? "#cccccc" : "#666666"
                                        font.pixelSize: 10; elide: Text.ElideMiddle
                                    }
                                    DropArea {
                                        id: meshDrop
                                        anchors.fill: parent
                                        keys: ["application/x-phantom-scene-container-path"]
                                        onDropped: {
                                            var path = drop.getDataAsString("application/x-phantom-scene-container-path")
                                            if (path)
                                                propertyModel.setMeshFromAsset(compIndex, path)
                                        }
                                    }
                                }
                            }
                        }

                        // Materials header
                        Text {
                            visible: (modelData.materialSlots ?? []).length > 0
                            text: "Materials"; color: "#aaaaaa"; font.pixelSize: 10; font.bold: true
                        }

                        // Material slot list
                        Repeater {
                            model: modelData.materialSlots ?? []
                            delegate: RowLayout {
                                Layout.fillWidth: true; spacing: 4
                                Text {
                                    text: "[" + modelData.index + "] " + modelData.slotName
                                    color: "#777777"; font.pixelSize: 10
                                    Layout.preferredWidth: 72; elide: Text.ElideRight
                                }
                                Item {
                                    Layout.fillWidth: true; implicitHeight: 20
                                    Rectangle {
                                        anchors.fill: parent; radius: 2; color: "#3c3c3c"
                                        Text {
                                            anchors { left: parent.left; right: parent.right
                                                      leftMargin: 4; verticalCenter: parent.verticalCenter }
                                            text: modelData.materialName ?? "None"
                                            color: (modelData.materialName && modelData.materialName !== "None") ? "#cccccc" : "#666666"
                                            font.pixelSize: 10; elide: Text.ElideMiddle
                                        }
                                    }
                                }
                            }
                        }
                    }

                    // Generic properties from reflection
                    Repeater {
                        model: modelData.properties ?? []
                        delegate: RowLayout {
                            Layout.fillWidth: true; spacing: 4
                            Layout.minimumHeight: 24
                            readonly property string pName:     modelData.name
                            readonly property string pType:     modelData.typeName
                            readonly property bool   pReadonly: modelData.readonly
                            readonly property int    compIndex: compDelegate.compIndex
                            readonly property var    pMeta:     modelData.meta ?? {}
                            readonly property var    pEnumValues: modelData.enumValues ?? []
                            readonly property int    pDecimals: pMeta.decimals !== undefined ? pMeta.decimals : 3
                            readonly property real   pStep:     pMeta.step     !== undefined ? pMeta.step     : 0.01
                            readonly property real   pMin:      pMeta.min      !== undefined ? pMeta.min      : -Infinity
                            readonly property real   pMax:      pMeta.max      !== undefined ? pMeta.max      :  Infinity

                            visible: pMeta.editorVisible !== false

                            function enumIndexFor(value) {
                                for (var i = 0; i < pEnumValues.length; ++i) {
                                    if (pEnumValues[i].value === value)
                                        return i
                                }
                                return -1
                            }

                            function enumNameFor(value) {
                                for (var i = 0; i < pEnumValues.length; ++i) {
                                    if (pEnumValues[i].value === value)
                                        return pEnumValues[i].name
                                }
                                return value !== undefined ? value.toString() : ""
                            }

                            Text { text: pName; color: "#777777"; font.pixelSize: 10; Layout.preferredWidth: 72 }

                            // bool
                            CheckBox {
                                visible: pType === "bool" && !pReadonly
                                checked: modelData.value === true; implicitHeight: 20
                                onToggled: {
                                    var n = pName; var v = checked; var ci = compIndex
                                    Qt.callLater(function() { propertyModel.setComponentProperty(ci, n, v) })
                                }
                            }
                            Text { visible: pType === "bool" && pReadonly
                                text: modelData.value ? "true" : "false"; color: "#888888"; font.pixelSize: 10 }

                            // enum
                            ComboBox {
                                visible: pType === "enum" && !pReadonly
                                Layout.fillWidth: true
                                model: pEnumValues
                                textRole: "name"
                                valueRole: "value"
                                currentIndex: enumIndexFor(modelData.value)
                                font.pixelSize: 9
                                implicitHeight: 22
                                onActivated: {
                                    var n = pName; var ci = compIndex; var v = currentValue
                                    Qt.callLater(function() {
                                        propertyModel.setComponentProperty(ci, n, v)
                                    })
                                }
                            }
                            Text {
                                visible: pType === "enum" && pReadonly
                                text: enumNameFor(modelData.value)
                                color: "#888888"; font.pixelSize: 10
                            }

                            // float / double — slider variant
                            Slider {
                                id: compSlider
                                readonly property bool isSlider: (pType === "float" || pType === "double") && !pReadonly && pMeta.widget === "slider" && isFinite(pMin) && isFinite(pMax)
                                visible: isSlider
                                Layout.fillWidth: true
                                implicitHeight: 24
                                padding: 0
                                from: pMin; to: pMax; stepSize: pStep

                                property real _lastValue: modelData.value

                                Binding {
                                    target: compSlider; property: "value"
                                    value: modelData.value; when: !compSlider.pressed
                                    restoreMode: Binding.RestoreNone
                                }

                                onMoved: _lastValue = value

                                onPressedChanged: {
                                    if (!pressed) {
                                        var n = pName; var ci = compIndex; var v = _lastValue
                                        propertyModel.setComponentProperty(ci, n, v)
                                    }
                                }

                                background: Rectangle {
                                    x: 0; y: (compSlider.availableHeight - height) / 2
                                    width: compSlider.availableWidth; height: 4; radius: 2
                                    color: "#555555"
                                    Rectangle {
                                        width: compSlider.visualPosition * parent.width
                                        height: parent.height; color: "#569cd6"; radius: 2
                                    }
                                }
                                handle: Rectangle {
                                    x: compSlider.visualPosition * compSlider.availableWidth - width / 2
                                    y: (compSlider.availableHeight - height) / 2
                                    width: 12; height: 12; radius: 6
                                    color: compSlider.pressed ? "#cccccc" : "#aaaaaa"
                                }

                            }
                            TextField {
                                id: compSliderField
                                visible: compSlider.isSlider
                                Layout.preferredWidth: 50
                                font.pixelSize: 10; color: "#cccccc"; leftPadding: 3; implicitHeight: 24
                                background: Rectangle { color: "#3c3c3c"; radius: 2 }

                                Binding {
                                    target: compSliderField; property: "text"
                                    value: Number(compSlider.value).toFixed(pDecimals)
                                    when: !compSliderField.activeFocus
                                }

                                onEditingFinished: {
                                    var n = pName; var ci = compIndex; var mn = pMin; var mx = pMax; var s = text
                                    Qt.callLater(function() {
                                        propertyModel.setComponentProperty(ci, n, Math.max(mn, Math.min(mx, parseFloat(s))))
                                    })
                                }
                                WheelHandler {
                                    acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                                    onWheel: wheel => {
                                        var delta = wheel.angleDelta.y !== 0 ? wheel.angleDelta.y : wheel.pixelDelta.y
                                        if (delta === 0) return
                                        var s = (wheel.modifiers & Qt.ShiftModifier) ? pStep * 10 : pStep
                                        var v = Math.max(pMin, Math.min(pMax, (parseFloat(parent.text) || modelData.value) + (delta / 120) * s))
                                        parent.text = v.toFixed(pDecimals)
                                        var n = pName; var ci = compIndex
                                        Qt.callLater(function() { propertyModel.setComponentProperty(ci, n, v) })
                                        wheel.accepted = true
                                    }
                                }
                            }

                            // float / double / int — plain text field
                            TextField {
                                visible: (pType === "float" || pType === "double" || pType === "int") && !pReadonly && pMeta.widget !== "slider"
                                Layout.fillWidth: true
                                text: pType === "int" ? modelData.value.toString() : Number(modelData.value).toFixed(pDecimals)
                                font.pixelSize: 10; color: "#cccccc"; leftPadding: 3; implicitHeight: 24
                                background: Rectangle { color: "#3c3c3c"; radius: 2 }
                                onEditingFinished: {
                                    var n = pName; var t = pType; var s = text; var ci = compIndex
                                    var mn = pMin; var mx = pMax
                                    Qt.callLater(function() {
                                        var raw = t === "int" ? parseInt(s) : parseFloat(s)
                                        propertyModel.setComponentProperty(ci, n, Math.max(mn, Math.min(mx, raw)))
                                    })
                                }
                                WheelHandler {
                                    enabled: pType === "float" || pType === "double"
                                    acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                                    onWheel: wheel => {
                                        var delta = wheel.angleDelta.y !== 0 ? wheel.angleDelta.y : wheel.pixelDelta.y
                                        if (delta === 0) return
                                        var s = (wheel.modifiers & Qt.ShiftModifier) ? pStep * 10 : pStep
                                        var v = Math.max(pMin, Math.min(pMax, (parseFloat(parent.text) || modelData.value) + (delta / 120) * s))
                                        parent.text = v.toFixed(pDecimals)
                                        var n = pName; var ci = compIndex
                                        Qt.callLater(function() { propertyModel.setComponentProperty(ci, n, v) })
                                        wheel.accepted = true
                                    }
                                }
                            }
                            Text {
                                visible: (pType === "float" || pType === "double" || pType === "int") && pReadonly
                                text: pType === "int" ? modelData.value.toString() : Number(modelData.value).toFixed(pDecimals)
                                color: "#888888"; font.pixelSize: 10
                            }

                            // PhColor
                            // PhColor
                            RowLayout {
                                visible: pType === "PhColor"; spacing: 2
                                TextField { Layout.preferredWidth: 38
                                    text: (modelData.value?.r ?? 1).toFixed(2)
                                    font.pixelSize: 10; color: "#f44747"; leftPadding: 3; implicitHeight: 24
                                    background: Rectangle { color: "#3c3c3c"; radius: 2 }
                                    onEditingFinished: {
                                        var n = pName; var ci = compIndex; var v = modelData.value ?? {}
                                        var nr = parseFloat(text)
                                        Qt.callLater(function() {
                                            propertyModel.setComponentProperty(ci, n, ({r:nr,g:v.g??1,b:v.b??1,a:v.a??1}))
                                        })
                                    }
                                }
                                TextField { Layout.preferredWidth: 38
                                    text: (modelData.value?.g ?? 1).toFixed(2)
                                    font.pixelSize: 10; color: "#6a9955"; leftPadding: 3; implicitHeight: 24
                                    background: Rectangle { color: "#3c3c3c"; radius: 2 }
                                    onEditingFinished: {
                                        var n = pName; var ci = compIndex; var v = modelData.value ?? {}
                                        var ng = parseFloat(text)
                                        Qt.callLater(function() {
                                            propertyModel.setComponentProperty(ci, n, ({r:v.r??1,g:ng,b:v.b??1,a:v.a??1}))
                                        })
                                    }
                                }
                                TextField { Layout.preferredWidth: 38
                                    text: (modelData.value?.b ?? 1).toFixed(2)
                                    font.pixelSize: 10; color: "#569cd6"; leftPadding: 3; implicitHeight: 24
                                    background: Rectangle { color: "#3c3c3c"; radius: 2 }
                                    onEditingFinished: {
                                        var n = pName; var ci = compIndex; var v = modelData.value ?? {}
                                        var nb = parseFloat(text)
                                        Qt.callLater(function() {
                                            propertyModel.setComponentProperty(ci, n, ({r:v.r??1,g:v.g??1,b:nb,a:v.a??1}))
                                        })
                                    }
                                }
                            }
                            // PhVector3f
                            Vec3Row {
                                visible: pType === "PhVector3f" && !pReadonly
                                Layout.fillWidth: true
                                label: ""; decimals: 3
                                syncKey: propertyModel.revision
                                forceSyncKey: propertyModel.nodeKey
                                vx: modelData.value?.x ?? 0
                                vy: modelData.value?.y ?? 0
                                vz: modelData.value?.z ?? 0
                                onXCommit: nx => { var n=pName; var ci=compIndex; var v=modelData.value??{}
                                    Qt.callLater(function(){ propertyModel.setComponentProperty(ci,n,({x:nx,y:v.y??0,z:v.z??0})) }) }
                                onYCommit: ny => { var n=pName; var ci=compIndex; var v=modelData.value??{}
                                    Qt.callLater(function(){ propertyModel.setComponentProperty(ci,n,({x:v.x??0,y:ny,z:v.z??0})) }) }
                                onZCommit: nz => { var n=pName; var ci=compIndex; var v=modelData.value??{}
                                    Qt.callLater(function(){ propertyModel.setComponentProperty(ci,n,({x:v.x??0,y:v.y??0,z:nz})) }) }
                            }
                            Text { visible: pType === "PhVector3f" && pReadonly
                                text: "(" + (modelData.value?.x??0).toFixed(3) + ", " +
                                            (modelData.value?.y??0).toFixed(3) + ", " +
                                            (modelData.value?.z??0).toFixed(3) + ")"
                                color: "#888888"; font.pixelSize: 10 }

                            // ref — resource reference (candidate dropdown + asset drop)
                            Item {
                                id: refField
                                visible: pType === "ref"
                                Layout.fillWidth: true; implicitHeight: 24
                                readonly property string refTypeName: modelData.refTypeName ?? ""
                                readonly property string curId: modelData.value ?? ""

                                DropArea {
                                    anchors.fill: parent
                                    keys: ["application/x-phantom-asset-path"]
                                    onDropped: {
                                        var path = drop.getDataAsString("application/x-phantom-asset-path")
                                        if (path) {
                                            propertyModel.setRefPropertyFromAsset(compIndex, pName, path)
                                            refCombo.rebuild()
                                        }
                                    }
                                }

                                ComboBox {
                                    id: refCombo
                                    anchors.fill: parent
                                    implicitHeight: 22; font.pixelSize: 10
                                    textRole: "name"
                                    property var candidates: []
                                    function rebuild() {
                                        var list = [{ id: "", name: "None" }]
                                        var cands = propertyModel.getRefCandidates(refField.refTypeName)
                                        for (var i = 0; i < cands.length; ++i)
                                            list.push(cands[i])
                                        candidates = list
                                        model = list
                                        var idx = 0
                                        for (var j = 0; j < list.length; ++j)
                                            if (list[j].id === refField.curId) { idx = j; break }
                                        currentIndex = idx
                                    }
                                    Component.onCompleted: rebuild()
                                    onPressedChanged: if (pressed) rebuild()
                                    onActivated: propertyModel.setRefProperty(
                                        compIndex, pName, candidates[currentIndex].id)
                                }
                            }
                        }
                    }
                }
            }
        }

        // Add Component button
        Button {
            id: addComponentButton
            property string labelText: "Add Component"
            visible: propertyModel.hasNode
            text: ""
            Layout.fillWidth: true; font.pixelSize: 9; implicitHeight: 22
            contentItem: Text {
                text: addComponentButton.labelText
                color: "#cccccc"
                font.pixelSize: 9
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
            }

            onClicked: addComponentMenu.popup()

            Menu {
                id: addComponentMenu
                Repeater {
                    model: propertyModel.componentTypes
                    MenuItem {
                        id: addComponentMenuItem
                        property string labelText: modelData
                        text: ""
                        font.pixelSize: 9
                        implicitHeight: 22
                        contentItem: Text {
                            text: addComponentMenuItem.labelText
                            color: "#cccccc"
                            font.pixelSize: 9
                            verticalAlignment: Text.AlignVCenter
                            elide: Text.ElideRight
                        }
                        onTriggered: propertyModel.addComponent(labelText)
                    }
                }
            }
        }

        Item { Layout.fillHeight: true }
    }
}
