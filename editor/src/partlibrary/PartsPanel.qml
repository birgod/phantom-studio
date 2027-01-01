import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import PhantomEditor

// The parts of the library, each with its picture: dragged into a scene they
// are the project's own.
Rectangle {
    id: root

    color: theme.color.background

    readonly property var chosen: {
        var all = partsModel.parts
        for (var i = 0; i < all.length; ++i)
            if (all[i].id === grid.chosenId)
                return all[i]
        return null
    }

    Rectangle {
        anchors.fill: parent
        z: 100
        visible: !editorState.projectOpen
        color: root.color
        PhLabel {
            anchors.centerIn: parent
            color: theme.color.textDisabled
            text: qsTr("No project open")
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 6
        spacing: 6

        PhTextField {
            objectName: "search"
            Layout.fillWidth: true
            placeholderText: qsTr("Search parts")
            text: partsModel.search
            onTextEdited: partsModel.search = text
        }

        // What several parts are for: one of them at a time.
        Flow {
            objectName: "tags"
            Layout.fillWidth: true
            visible: partsModel.tags.length > 0
            spacing: 4

            Repeater {
                model: partsModel.tags

                delegate: Rectangle {
                    id: chip

                    required property string modelData
                    readonly property bool isChosen: partsModel.tag === modelData

                    width: word.implicitWidth + 16
                    height: word.implicitHeight + 6
                    radius: height / 2
                    color: isChosen ? theme.color.selectionSoft
                         : press.containsMouse ? theme.color.rowHover
                         : theme.color.control.background
                    border.width: 1
                    border.color: isChosen ? theme.color.accent : "transparent"

                    PhLabel {
                        id: word
                        anchors.centerIn: parent
                        color: chip.isChosen ? theme.color.text : theme.color.textMuted
                        text: chip.modelData
                    }
                    MouseArea {
                        id: press
                        anchors.fill: parent
                        hoverEnabled: true
                        onClicked: partsModel.tag = chip.isChosen ? "" : chip.modelData
                    }
                }
            }
        }

        GridView {
            id: grid
            objectName: "grid"

            property string chosenId: ""
            readonly property int columns: Math.max(1, Math.floor(width / 132))

            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            model: partsModel.parts
            cellWidth: Math.floor(width / columns)
            cellHeight: Math.round((cellWidth - 16) * 0.62) + 34
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: PhScrollBar {}

            delegate: Item {
                id: tile

                required property var modelData
                readonly property bool isChosen: grid.chosenId === modelData.id
                property string dragDescriptor: ""
                property string dragPreview: ""

                width: grid.cellWidth
                height: grid.cellHeight

                Drag.active: mouse.isDragging
                Drag.dragType: Drag.Automatic
                Drag.supportedActions: Qt.CopyAction
                Drag.proposedAction: Qt.CopyAction
                Drag.mimeData: ({ "application/x-phantom-dragitem": tile.dragDescriptor })
                Drag.imageSource: tile.dragPreview
                Drag.hotSpot.x: -16
                Drag.hotSpot.y: -16
                Drag.onDragStarted: editor.beginDrag(tile.dragDescriptor)
                Drag.onDragFinished: editor.endDrag()

                Rectangle {
                    anchors.fill: parent
                    anchors.margins: 3
                    radius: theme.metric.radiusSmall
                    color: tile.isChosen ? theme.color.selectionSoft
                         : mouse.containsMouse ? theme.color.rowHover : "transparent"
                    border.width: 1
                    border.color: tile.isChosen ? theme.color.accent : "transparent"

                    Rectangle {
                        id: frame
                        x: 5; y: 5
                        width: parent.width - 10
                        height: parent.height - 32
                        radius: 2
                        color: theme.color.control.background

                        Image {
                            anchors.fill: parent
                            anchors.margins: 3
                            source: tile.modelData.picture
                            fillMode: Image.PreserveAspectFit
                            asynchronous: true
                            smooth: true
                            mipmap: true
                        }
                        PhLabel {
                            anchors.centerIn: parent
                            visible: String(tile.modelData.picture) === ""
                            color: theme.color.textFaint
                            text: qsTr("No picture")
                        }
                        PhLabel {
                            anchors { right: parent.right; top: parent.top; margins: 4 }
                            visible: tile.modelData.is3d
                            color: theme.color.textMuted
                            text: "3D"
                        }
                    }
                    PhLabel {
                        anchors { left: parent.left; right: parent.right
                                  bottom: parent.bottom; margins: 6 }
                        horizontalAlignment: Text.AlignHCenter
                        elide: Text.ElideRight
                        color: theme.color.text
                        text: tile.modelData.name
                    }
                }

                MouseArea {
                    id: mouse
                    property bool isDragging: false
                    property point pressedAt

                    anchors.fill: parent
                    hoverEnabled: true
                    preventStealing: true
                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                    onPressed: m => {
                        isDragging = false
                        pressedAt = Qt.point(m.x, m.y)
                        grid.chosenId = tile.modelData.id
                        if (m.button === Qt.RightButton)
                            partsModel.showContextMenu(tile.modelData.id)
                    }
                    onPositionChanged: m => {
                        if (isDragging || !(m.buttons & Qt.LeftButton)
                                || Math.hypot(m.x - pressedAt.x, m.y - pressedAt.y) < 8)
                            return
                        tile.dragDescriptor = editor.makeAssetDrag(tile.modelData.prefab, "")
                        tile.dragPreview = editor.dragPreview({
                            title: tile.modelData.name,
                            count: 1,
                            icon: "puzzle",
                            color: String(theme.color.accent),
                            thumbnail: ""
                        })
                        isDragging = true
                    }
                }
            }

            PhLabel {
                anchors.centerIn: parent
                width: parent.width - 24
                visible: grid.count === 0
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                color: theme.color.textMuted
                text: partsModel.empty
                      ? qsTr("No parts yet. \"Save to Library\" on a node in the Outliner makes one.")
                      : qsTr("No part fits \"%1\"").arg(partsModel.search)
            }
        }

        PhLabel {
            objectName: "about"
            Layout.fillWidth: true
            visible: root.chosen !== null && text !== ""
            wrapMode: Text.WordWrap
            maximumLineCount: 3
            elide: Text.ElideRight
            color: theme.color.textMuted
            text: root.chosen ? root.chosen.description : ""
        }
    }
}
