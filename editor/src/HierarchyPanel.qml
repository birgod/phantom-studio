import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Rectangle {
    color: "#252526"

    Connections {
        target: hierarchyModel
        function onSceneChanged() {
            selModel.clearCurrentIndex()
            propertyModel.setNodePointer(null)
        }
    }

    ColumnLayout {
        anchors.fill: parent; anchors.margins: 4; spacing: 4

        RowLayout {
            Layout.fillWidth: true
            Text { text: "Hierarchy"; color: "#cccccc"; font.pixelSize: 12; font.bold: true }
            Item { Layout.fillWidth: true }
            ToolButton { text: "+"; implicitWidth: 22; implicitHeight: 22
                onClicked: {
                    var idx = selModel.currentIndex.valid
                        ? selModel.currentIndex
                        : hierarchyModel.index(-1, -1)
                    var newIdx = hierarchyModel.addNode(idx, "Node")
                    if (newIdx.valid)
                        treeView.expand(treeView.rowAtIndex(idx))
                }
            }
            ToolButton { text: "-"; implicitWidth: 22; implicitHeight: 22
                onClicked: {
                    if (selModel.currentIndex.valid) {
                        hierarchyModel.removeNode(selModel.currentIndex)
                        propertyModel.setNodePointer(null)
                    }
                }
            }
        }

        TreeView {
            id: treeView
            Layout.fillWidth: true; Layout.fillHeight: true
            model: hierarchyModel; clip: true

            selectionModel: ItemSelectionModel {
                id: selModel
                model: hierarchyModel
            }

            delegate: TreeViewDelegate {
                implicitWidth: treeView.width
                implicitHeight: 22

                onClicked: {
                    var idx = treeView.index(row, 0)
                    selModel.setCurrentIndex(idx, ItemSelectionModel.ClearAndSelect)
                    hierarchyModel.selectNode(idx)
                }

                MouseArea {
                    anchors.fill: parent
                    acceptedButtons: Qt.RightButton
                    onClicked: (mouse) => {
                        var idx = treeView.index(row, 0)
                        selModel.setCurrentIndex(idx, ItemSelectionModel.ClearAndSelect)
                        hierarchyModel.selectNode(idx)
                        nodeContextMenu.targetIndex = idx
                        nodeContextMenu.popup()
                    }
                }

                contentItem: Text {
                    leftPadding: 4
                    text: model.nodeName ?? model.display ?? ""
                    color: model.active ? "#cccccc" : "#777777"
                    font.pixelSize: 12
                    verticalAlignment: Text.AlignVCenter
                }

                background: Rectangle {
                    color: selected ? "#094771" : (hovered ? "#2a2d2e" : "transparent")
                }
            }

            Menu {
                id: nodeContextMenu
                property var targetIndex

                MenuItem {
                    text: "Delete Node"
                    onTriggered: {
                        if (nodeContextMenu.targetIndex) {
                            hierarchyModel.selectNode(hierarchyModel.index(-1, -1))
                            hierarchyModel.removeNode(nodeContextMenu.targetIndex)
                        }
                    }
                }
            }
        }
    }
}
