import QtQuick
import QtQuick.Controls
import "../common/controls"
import QtQuick.Layouts

Rectangle {
    color: "#1e1e1e"
    enabled: editorState.projectOpen

    // Opaque cover while no project is open.
    Rectangle {
        anchors.fill: parent
        z: 100
        visible: !editorState.projectOpen
        color: "#1e1e1e"
        Text { anchors.centerIn: parent; text: "No project open"
               color: "#555555"; font.pixelSize: 11 }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 4
        spacing: 4

        RowLayout {
            Layout.fillWidth: true

            Text {
                text: "Outputs"
                color: "#cccccc"
                font.pixelSize: 12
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
                property bool expanded: false
                property var rowId: modelData.id
                function seed() {
                    cx = modelData.cropX; cy = modelData.cropY
                    cw = modelData.cropW; ch = modelData.cropH
                    dx = modelData.dstX; dy = modelData.dstY
                    dw = modelData.dstW; dh = modelData.dstH
                }
                function applyCrop() { outputModel.setCrop(modelData.id, cx, cy, cw, ch) }
                function applyDst() { outputModel.setDstRect(modelData.id, dx, dy, dw, dh) }
                onRowIdChanged: seed()
                Component.onCompleted: seed()

                width: list.width
                height: header.height + (expanded ? cropEditor.height + 6 : 0)
                color: index % 2 === 0 ? "#252526" : "#2a2a2b"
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
                            text: row.modelData.label
                            color: "#cccccc"
                            font.pixelSize: 11
                            elide: Text.ElideRight
                            Layout.fillWidth: true
                        }

                        PhToolButton {
                            text: row.expanded ? "Crop ▾" : "Crop ▸"
                            implicitWidth: 52; implicitHeight: 20
                            onClicked: row.expanded = !row.expanded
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
                            color: "#888888"; font.pixelSize: 10
                        }
                        PhFloatField {
                            label: "X"; value: row.dx; min: 0; max: 1
                            decimals: 3; step: 0.01
                            onCommit: (v) => { row.dx = v; row.applyDst() }
                        }
                        PhFloatField {
                            label: "Y"; value: row.dy; min: 0; max: 1
                            decimals: 3; step: 0.01
                            onCommit: (v) => { row.dy = v; row.applyDst() }
                        }
                        PhFloatField {
                            label: "W"; value: row.dw; min: 0; max: 1
                            decimals: 3; step: 0.01
                            onCommit: (v) => { row.dw = v; row.applyDst() }
                        }
                        PhFloatField {
                            label: "H"; value: row.dh; min: 0; max: 1
                            decimals: 3; step: 0.01
                            onCommit: (v) => { row.dh = v; row.applyDst() }
                        }

                        Text {
                            text: "Source crop (0..1)"
                            color: "#888888"; font.pixelSize: 10
                        }
                        PhFloatField {
                            label: "X"; value: row.cx; min: 0; max: 1
                            decimals: 3; step: 0.01
                            onCommit: (v) => { row.cx = v; row.applyCrop() }
                        }
                        PhFloatField {
                            label: "Y"; value: row.cy; min: 0; max: 1
                            decimals: 3; step: 0.01
                            onCommit: (v) => { row.cy = v; row.applyCrop() }
                        }
                        PhFloatField {
                            label: "W"; value: row.cw; min: 0; max: 1
                            decimals: 3; step: 0.01
                            onCommit: (v) => { row.cw = v; row.applyCrop() }
                        }
                        PhFloatField {
                            label: "H"; value: row.ch; min: 0; max: 1
                            decimals: 3; step: 0.01
                            onCommit: (v) => { row.ch = v; row.applyCrop() }
                        }
                    }
                }
            }

            Text {
                anchors.centerIn: parent
                visible: list.count === 0
                text: "No outputs.\nClick Add to send a canvas to a window."
                horizontalAlignment: Text.AlignHCenter
                color: "#555555"
                font.pixelSize: 11
            }

            ScrollBar.vertical: ScrollBar {}
        }
    }
}
