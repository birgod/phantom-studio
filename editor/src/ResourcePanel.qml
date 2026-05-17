import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Rectangle {
    color: "#1e1e1e"

    ColumnLayout {
        anchors.fill: parent; anchors.margins: 4; spacing: 4

        RowLayout {
            Layout.fillWidth: true
            Text { text: "Resources"; color: "#cccccc"; font.pixelSize: 12; font.bold: true }
            Text { text: resourceModel.currentPath; color: "#555555"; font.pixelSize: 10
                   elide: Text.ElideLeft; Layout.fillWidth: true }
            ToolButton { text: "^"; implicitWidth: 22; implicitHeight: 22; onClicked: resourceModel.navigateUp() }
            ToolButton { text: "R"; implicitWidth: 22; implicitHeight: 22; onClicked: resourceModel.refresh() }
        }

        GridView {
            Layout.fillWidth: true; Layout.fillHeight: true
            model: resourceModel; cellWidth: 80; cellHeight: 68; clip: true
            delegate: Rectangle {
                width: 76; height: 64; color: rma.containsMouse ? "#2a2d2e" : "transparent"; radius: 3
                Column {
                    anchors.centerIn: parent; spacing: 3
                    Rectangle {
                        anchors.horizontalCenter: parent.horizontalCenter
                        width: 30; height: 20; radius: 3
                        color: model.isDirectory          ? "#569cd6"
                             : model.fileType === "model"   ? "#4ec9b0"
                             : model.fileType === "texture" ? "#ce9178"
                             : model.fileType === "scene"   ? "#dcdcaa"
                             : model.fileType === "shader"  ? "#c586c0" : "#666666"
                        Text { anchors.centerIn: parent
                               text: model.isDirectory       ? "DIR"
                                   : model.fileType === "model"   ? "MDL"
                                   : model.fileType === "texture" ? "TEX"
                                   : model.fileType === "scene"   ? "SCN"
                                   : model.fileType === "shader"  ? "SHD" : "FILE"
                               color: "#1e1e1e"; font.pixelSize: 8; font.bold: true }
                    }
                    Text { anchors.horizontalCenter: parent.horizontalCenter
                           width: 68; text: model.fileName
                           color: model.isLoaded ? "#4ec9b0" : "#999999"
                           font.pixelSize: 10; elide: Text.ElideMiddle
                           horizontalAlignment: Text.AlignHCenter }
                }
                MouseArea { id: rma; anchors.fill: parent; hoverEnabled: true
                    onDoubleClicked: {
                        if (model.isDirectory) {
                            resourceModel.navigateInto(index)
                        } else if (model.fileType === "model") {
                            hierarchyModel.addNodeWithMesh(model.filePath)
                        }
                    }
                }
            }
        }
    }
}
