import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Rectangle {
    color: "#1e1e1e"

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 4
        spacing: 4

        RowLayout {
            Layout.fillWidth: true

            Text {
                text: "Log"
                color: "#cccccc"
                font.pixelSize: 12
                font.bold: true
            }

            Item { Layout.fillWidth: true }

            ToolButton {
                text: "Clear"
                implicitWidth: 44
                implicitHeight: 22
                onClicked: logModel.clear()
                contentItem: Text {
                    text: parent.text
                    color: "#aaaaaa"
                    font.pixelSize: 10
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }
                background: Rectangle {
                    color: parent.hovered ? "#3a3a3a" : "transparent"
                    radius: 3
                }
            }
        }

        ListView {
            id: logList
            Layout.fillWidth: true
            Layout.fillHeight: true
            model: logModel
            clip: true
            spacing: 1

            onCountChanged: {
                if (atYEnd || count <= 1)
                    positionViewAtEnd()
            }

            delegate: Rectangle {
                width: logList.width
                height: logText.implicitHeight + 6
                color: index % 2 === 0 ? "#1e1e1e" : "#232323"

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 6
                    anchors.rightMargin: 6
                    anchors.topMargin: 3
                    anchors.bottomMargin: 3
                    spacing: 8

                    Text {
                        text: model.time
                        color: "#555555"
                        font.pixelSize: 10
                        font.family: "monospace"
                        Layout.preferredWidth: 60
                    }

                    Text {
                        id: logText
                        text: model.message
                        color: model.levelColor
                        font.pixelSize: 11
                        font.family: "monospace"
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }
                }
            }

            ScrollBar.vertical: ScrollBar {}
        }
    }
}
