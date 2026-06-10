import QtQuick
import QtQuick.Controls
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
                text: "History"
                color: "#cccccc"
                font.pixelSize: 12
                font.bold: true
            }

            Item { Layout.fillWidth: true }

            ToolButton {
                text: "Undo"
                enabled: historyModel.canUndo
                implicitWidth: 44
                implicitHeight: 22
                onClicked: historyModel.undo()
                contentItem: Text {
                    text: parent.text
                    color: parent.enabled ? "#aaaaaa" : "#555555"
                    font.pixelSize: 10
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }
                background: Rectangle {
                    color: parent.hovered && parent.enabled ? "#3a3a3a" : "transparent"
                    radius: 3
                }
            }

            ToolButton {
                text: "Redo"
                enabled: historyModel.canRedo
                implicitWidth: 44
                implicitHeight: 22
                onClicked: historyModel.redo()
                contentItem: Text {
                    text: parent.text
                    color: parent.enabled ? "#aaaaaa" : "#555555"
                    font.pixelSize: 10
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }
                background: Rectangle {
                    color: parent.hovered && parent.enabled ? "#3a3a3a" : "transparent"
                    radius: 3
                }
            }
        }

        ListView {
            id: historyList
            Layout.fillWidth: true
            Layout.fillHeight: true
            model: historyModel
            clip: true
            spacing: 1

            onCountChanged: positionViewAtEnd()

            delegate: Rectangle {
                width: historyList.width
                height: 24
                color: {
                    if (!model.isApplied)
                        return "transparent"
                    return index % 2 === 0 ? "#252526" : "#2a2a2b"
                }
                border.color: index === historyModel.cursorPosition - 1 ? "#4ec9b0" : "transparent"
                border.width: 1
                radius: 2

                MouseArea {
                    anchors.fill: parent
                    onClicked: historyModel.navigateTo(index)
                    cursorShape: Qt.PointingHandCursor
                }

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 8
                    anchors.rightMargin: 6
                    spacing: 6

                    Rectangle {
                        width: 6
                        height: 6
                        radius: 3
                        color: model.isApplied ? "#4ec9b0" : "#555555"
                        visible: index === historyModel.cursorPosition - 1
                    }

                    Item {
                        width: 6
                        height: 6
                        visible: index !== historyModel.cursorPosition - 1
                    }

                    Text {
                        text: model.name
                        color: model.isApplied ? "#cccccc" : "#666666"
                        font.pixelSize: 11
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                    }
                }
            }

            ScrollBar.vertical: ScrollBar {}
        }
    }
}
