import QtQuick
import QtQuick.Controls
import "../common/controls"
import QtQuick.Layouts

Rectangle {
    id: panel
    color: theme.color.background
    enabled: editorState.projectOpen

    // Expansion state kept by output id so it survives delegate rebuilds (the
    // polling refresh reassigns the model, recreating rows).
    property var expandedSet: ({})
    function setExpanded(id, on) {
        var s = Object.assign({}, expandedSet)
        if (on) s[id] = true; else delete s[id]
        expandedSet = s
    }

    // Opaque cover while no project is open.
    Rectangle {
        anchors.fill: parent
        z: 100
        visible: !editorState.projectOpen
        color: theme.color.background
        Text { anchors.centerIn: parent; text: "No project open"
               color: theme.color.textDisabled; font.pixelSize: theme.font.size.normal }
    }

    // Slider numeric row for output params. While dragging the handle or typing,
    // disable the ListView flick so the panel scroll never steals the edit.
    component OutSlider: PhFloatField {
        slider: true
        decimals: 3; step: 0.01
        onEditBegin: { list.interactive = false; outputModel.beginEdit() }
        onEditEnd: { list.interactive = true; outputModel.endEdit() }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 4
        spacing: 4

        RowLayout {
            Layout.fillWidth: true

            Text {
                text: "Outputs"
                color: theme.color.text
                font.pixelSize: theme.font.size.medium
                font.bold: true
            }

            Item { Layout.fillWidth: true }

            PhToolButton {
                text: "Add"
                implicitWidth: 44; implicitHeight: 22
                onClicked: outputModel.showAddMenu()
            }
        }

        ListView {
            id: list
            Layout.fillWidth: true
            Layout.fillHeight: true
            model: outputModel.outputs
            clip: true
            spacing: 1

            delegate: Rectangle {
                id: row
                required property var modelData
                required property int index
                // Local crop/placement state (0..1), seeded from the model and
                // pushed live on edit so the 500ms refresh never clobbers an
                // in-progress edit.
                property real cx: 0
                property real cy: 0
                property real cw: 1
                property real ch: 1
                property real dx: 0
                property real dy: 0
                property real dw: 1
                property real dh: 1
                // Edge blend: per-edge width (0..1, 0 = off) + ramp gamma.
                property real bl: 0
                property real br: 0
                property real bt: 0
                property real bb: 0
                property real bgl: 2.2
                property real bgr: 2.2
                property real bgt: 2.2
                property real bgb: 2.2
                property bool expanded: panel.expandedSet[modelData.id] === true
                property var rowId: modelData.id
                function seed() {
                    cx = modelData.cropX; cy = modelData.cropY
                    cw = modelData.cropW; ch = modelData.cropH
                    dx = modelData.dstX; dy = modelData.dstY
                    dw = modelData.dstW; dh = modelData.dstH
                    bl = modelData.blendL; br = modelData.blendR
                    bt = modelData.blendT; bb = modelData.blendB
                    bgl = modelData.blendGammaL; bgr = modelData.blendGammaR
                    bgt = modelData.blendGammaT; bgb = modelData.blendGammaB
                }
                function applyCrop() { outputModel.setCrop(modelData.id, cx, cy, cw, ch) }
                function applyDst() { outputModel.setDstRect(modelData.id, dx, dy, dw, dh) }
                function applyBlend() { outputModel.setBlend(modelData.id, bl, br, bt, bb, bgl, bgr, bgt, bgb) }
                onRowIdChanged: seed()
                Component.onCompleted: seed()

                width: list.width
                height: header.height + (expanded ? cropEditor.height + 6 : 0)
                color: index % 2 === 0 ? theme.color.surface : theme.color.rowStripe
                radius: 2

                Column {
                    anchors.fill: parent
                    anchors.leftMargin: 8
                    anchors.rightMargin: 4
                    spacing: 4

                    RowLayout {
                        id: header
                        width: parent.width
                        height: 26
                        spacing: 6

                        Text {
                            text: row.modelData.name
                            color: theme.color.text
                            font.pixelSize: theme.font.size.normal
                            elide: Text.ElideRight
                        }

                        Text {
                            text: row.modelData.label
                            color: theme.color.textDisabled
                            font.pixelSize: theme.font.size.small
                            elide: Text.ElideRight
                            Layout.fillWidth: true
                        }

                        // An output whose scene is closed is waiting, not
                        // broken -- the row says which.
                        Text {
                            text: row.modelData.status
                            color: row.modelData.live ? theme.color.text
                                                      : theme.color.textDisabled
                            font.pixelSize: theme.font.size.small
                        }

                        PhToolButton {
                            text: row.expanded ? "Edit ▾" : "Edit ▸"
                            implicitWidth: 52; implicitHeight: 20
                            onClicked: panel.setExpanded(row.modelData.id, !row.expanded)
                        }

                        PhToolButton {
                            text: "✕"
                            implicitWidth: 22; implicitHeight: 20
                            onClicked: outputModel.removeOutput(row.modelData.id)
                        }
                    }

                    ColumnLayout {
                        id: cropEditor
                        width: parent.width - 4
                        visible: row.expanded
                        spacing: 2

                        Text {
                            text: "Placement in window (0..1)"
                            color: theme.color.textSubtle; font.pixelSize: theme.font.size.small
                        }
                        OutSlider {
                            label: "X"; value: row.dx; min: 0; max: 1
                            onCommit: (v) => { row.dx = v; row.applyDst() }
                        }
                        OutSlider {
                            label: "Y"; value: row.dy; min: 0; max: 1
                            onCommit: (v) => { row.dy = v; row.applyDst() }
                        }
                        OutSlider {
                            label: "W"; value: row.dw; min: 0; max: 1
                            onCommit: (v) => { row.dw = v; row.applyDst() }
                        }
                        OutSlider {
                            label: "H"; value: row.dh; min: 0; max: 1
                            onCommit: (v) => { row.dh = v; row.applyDst() }
                        }

                        Text {
                            text: "Source crop (0..1)"
                            color: theme.color.textSubtle; font.pixelSize: theme.font.size.small
                        }
                        OutSlider {
                            label: "X"; value: row.cx; min: 0; max: 1
                            onCommit: (v) => { row.cx = v; row.applyCrop() }
                        }
                        OutSlider {
                            label: "Y"; value: row.cy; min: 0; max: 1
                            onCommit: (v) => { row.cy = v; row.applyCrop() }
                        }
                        OutSlider {
                            label: "W"; value: row.cw; min: 0; max: 1
                            onCommit: (v) => { row.cw = v; row.applyCrop() }
                        }
                        OutSlider {
                            label: "H"; value: row.ch; min: 0; max: 1
                            onCommit: (v) => { row.ch = v; row.applyCrop() }
                        }

                        Text {
                            text: "Edge blend width (0..1, 0 = off)"
                            color: theme.color.textSubtle; font.pixelSize: theme.font.size.small
                        }
                        OutSlider {
                            label: "L"; value: row.bl; min: 0; max: 1
                            onCommit: (v) => { row.bl = v; row.applyBlend() }
                        }
                        OutSlider {
                            label: "R"; value: row.br; min: 0; max: 1
                            onCommit: (v) => { row.br = v; row.applyBlend() }
                        }
                        OutSlider {
                            label: "T"; value: row.bt; min: 0; max: 1
                            onCommit: (v) => { row.bt = v; row.applyBlend() }
                        }
                        OutSlider {
                            label: "B"; value: row.bb; min: 0; max: 1
                            onCommit: (v) => { row.bb = v; row.applyBlend() }
                        }

                        Text {
                            text: "Edge blend gamma"
                            color: theme.color.textSubtle; font.pixelSize: theme.font.size.small
                        }
                        OutSlider {
                            label: "L"; value: row.bgl; min: 0.1; max: 4
                            decimals: 2; step: 0.1
                            onCommit: (v) => { row.bgl = v; row.applyBlend() }
                        }
                        OutSlider {
                            label: "R"; value: row.bgr; min: 0.1; max: 4
                            decimals: 2; step: 0.1
                            onCommit: (v) => { row.bgr = v; row.applyBlend() }
                        }
                        OutSlider {
                            label: "T"; value: row.bgt; min: 0.1; max: 4
                            decimals: 2; step: 0.1
                            onCommit: (v) => { row.bgt = v; row.applyBlend() }
                        }
                        OutSlider {
                            label: "B"; value: row.bgb; min: 0.1; max: 4
                            decimals: 2; step: 0.1
                            onCommit: (v) => { row.bgb = v; row.applyBlend() }
                        }
                    }
                }
            }

            Text {
                anchors.centerIn: parent
                visible: list.count === 0
                text: "No outputs.\nClick Add to send a canvas to a window."
                horizontalAlignment: Text.AlignHCenter
                color: theme.color.textDisabled
                font.pixelSize: theme.font.size.normal
            }

            ScrollBar.vertical: PhScrollBar {}
        }
    }
}
