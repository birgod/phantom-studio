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
                required property var modelData
                required property int index
                width: list.width
                height: 26
                color: index % 2 === 0 ? "#252526" : "#2a2a2b"
                radius: 2

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 8
                    anchors.rightMargin: 4
                    spacing: 6

                    Text {
                        text: modelData.label
                        color: "#cccccc"
                        font.pixelSize: 11
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                    }

                    PhToolButton {
                        text: "✕"
                        implicitWidth: 22; implicitHeight: 20
                        onClicked: outputModel.removeOutput(modelData.id)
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
