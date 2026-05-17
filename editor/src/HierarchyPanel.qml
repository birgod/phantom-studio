import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Rectangle {
    color: "#252526"

    ColumnLayout {
        anchors.fill: parent; anchors.margins: 4; spacing: 4

        RowLayout {
            Layout.fillWidth: true
            Text { text: "Hierarchy"; color: "#cccccc"; font.pixelSize: 12; font.bold: true }
            Item { Layout.fillWidth: true }
            ToolButton { text: "+"; implicitWidth: 22; implicitHeight: 22
                onClicked: {
                    var idx = hierarchyList.currentIndex >= 0
                        ? hierarchyModel.index(hierarchyList.currentIndex, 0)
                        : hierarchyModel.index(-1, -1)
                    hierarchyModel.addNode(idx, "Node")
                    hierarchyModel.refresh()
                }
            }
            ToolButton { text: "-"; implicitWidth: 22; implicitHeight: 22
                onClicked: {
                    if (hierarchyList.currentIndex >= 0) {
                        hierarchyModel.removeNode(hierarchyModel.index(hierarchyList.currentIndex, 0))
                        hierarchyList.currentIndex = -1
                        propertyModel.setNodePointer(null)
                    }
                }
            }
        }

        ListView {
            id: hierarchyList
            Layout.fillWidth: true; Layout.fillHeight: true
            model: hierarchyModel; clip: true; currentIndex: -1
            delegate: Rectangle {
                width: hierarchyList.width; height: 22
                color: hierarchyList.currentIndex === index ? "#094771"
                     : maH.containsMouse ? "#2a2d2e" : "transparent"
                Text {
                    anchors.verticalCenter: parent.verticalCenter; leftPadding: 8
                    text: model.nodeName ?? model.display ?? ""
                    color: model.active ? "#cccccc" : "#777777"; font.pixelSize: 12
                }
                MouseArea { id: maH; anchors.fill: parent; hoverEnabled: true
                    onClicked: {
                        hierarchyList.currentIndex = index
                        propertyModel.setNodePointer(
                            hierarchyModel.nodePointer(hierarchyModel.index(index, 0)))
                    }
                }
            }
        }
    }
}
