import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../common/controls"

Rectangle {
    color: theme.color.background
    enabled: editorState.projectOpen

    // Opaque cover while no project is open.
    Rectangle {
        anchors.fill: parent
        z: 100
        visible: !editorState.projectOpen
        color: theme.color.background
        Text { anchors.centerIn: parent; text: "No project open"
               color: theme.color.textDisabled; font.pixelSize: theme.font.size.normal }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 4
        spacing: 4

        RowLayout {
            Layout.fillWidth: true

            Text {
                text: "History"
                color: theme.color.text
                font.pixelSize: theme.font.size.medium
                font.bold: true
            }

            Item { Layout.fillWidth: true }

            PhToolButton {
                text: "Undo"
                enabled: historyModel.canUndo
                implicitWidth: 44; implicitHeight: 22
                onClicked: historyModel.undo()
            }

            PhToolButton {
                text: "Redo"
                enabled: historyModel.canRedo
                implicitWidth: 44; implicitHeight: 22
                onClicked: historyModel.redo()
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
                    return index % 2 === 0 ? theme.color.surface : theme.color.rowStripe
                }
                border.color: index === historyModel.cursorPosition - 1 ? theme.color.accent : "transparent"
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
                        color: model.isApplied ? theme.color.accent : theme.color.textDisabled
                        visible: index === historyModel.cursorPosition - 1
                    }

                    Item {
                        width: 6
                        height: 6
                        visible: index !== historyModel.cursorPosition - 1
                    }

                    Text {
                        text: model.name
                        color: model.isApplied ? theme.color.text : theme.color.textDisabled
                        font.pixelSize: theme.font.size.normal
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                    }
                }
            }

            ScrollBar.vertical: PhScrollBar {}
        }
    }
}
