import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../common/controls"

// The routing table: which screens exist and what feeds each one.
//
// Deliberately a list. Placement, warp and edge blend are edited in the output
// scene's own viewport, where the engine draws them -- a picture drawn from a
// model that republishes whole rows cannot be dragged, and two earlier output
// panels died of exactly that. Here every change goes through a native menu.
Rectangle {
    color: theme.color.background
    enabled: editorState.projectOpen

    // Rows come from the runtimes' published directories, so they only need
    // re-reading while someone is looking. Hidden, this costs nothing.
    Timer {
        interval: 500
        repeat: true
        running: parent.visible && editorState.projectOpen
        onTriggered: routingModel.refresh()
    }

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
            spacing: 6

            Text {
                text: "Output"
                color: theme.color.text
                font.pixelSize: theme.font.size.medium
                font.bold: true
            }

            Text {
                text: routingModel.summary
                color: theme.color.textDisabled
                font.pixelSize: theme.font.size.normal
                elide: Text.ElideRight
                Layout.fillWidth: true
            }

            // The master switch. Opening a venue profile to look at it should
            // not have to light up the real projectors.
            PhBoolField {
                text: "Live"
                checked: routingModel.outputEnabled
                onToggled: routingModel.outputEnabled = checked
            }

            PhToolButton {
                text: "Add Screen"
                enabled: routingModel.hasOutputScene
                implicitWidth: 74; implicitHeight: 22
                onClicked: routingModel.addScreen()
            }
        }

        // Nothing to route into yet: say what to do rather than showing an
        // empty box with no affordance.
        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: !routingModel.hasOutputScene
            color: "transparent"
            Text {
                anchors.centerIn: parent
                width: parent.width - 32
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                text: "No output scene open.\n\nCreate one in the asset browser (New ▸ Output Scene) and open it. " +
                      "Whichever output scenes are open are the ones that go out."
                color: theme.color.textDisabled
                font.pixelSize: theme.font.size.normal
            }
        }

        ListView {
            id: routingList
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: routingModel.hasOutputScene
            model: routingModel
            clip: true
            spacing: 1

            delegate: Rectangle {
                width: routingList.width
                height: 26
                color: model.kind === "screen" ? theme.color.surface : "transparent"
                radius: 2

                MouseArea {
                    anchors.fill: parent
                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                    cursorShape: Qt.PointingHandCursor
                    onClicked: mouse => {
                        routingModel.selectRow(index)
                        if (mouse.button === Qt.RightButton)
                            routingModel.showRowMenu(index)
                    }
                }

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: model.kind === "screen" ? 8 : 24
                    anchors.rightMargin: 6
                    spacing: 6

                    // Lit when this screen has a target open, not merely when
                    // one is written down.
                    Rectangle {
                        Layout.preferredWidth: 6
                        Layout.preferredHeight: 6
                        radius: 3
                        visible: model.kind === "screen"
                        color: model.running ? theme.color.accent : theme.color.textDisabled
                    }

                    Text {
                        text: model.name
                        color: theme.color.text
                        font.pixelSize: theme.font.size.normal
                        font.bold: model.kind === "screen"
                        elide: Text.ElideRight
                        Layout.preferredWidth: 130
                    }

                    Text {
                        text: model.detail
                        color: theme.color.textDisabled
                        font.pixelSize: theme.font.size.normal
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                    }

                    Text {
                        text: model.status
                        color: theme.color.textDisabled
                        font.pixelSize: theme.font.size.normal
                        elide: Text.ElideRight
                        Layout.preferredWidth: 110
                        horizontalAlignment: Text.AlignRight
                    }

                    PhToolButton {
                        text: model.kind === "screen" ? "Display…" : "Source…"
                        implicitWidth: 62; implicitHeight: 20
                        onClicked: {
                            routingModel.selectRow(index)
                            if (model.kind === "screen")
                                routingModel.showDisplayMenu(index)
                            else
                                routingModel.showSourceMenu(index)
                        }
                    }
                }
            }

            ScrollBar.vertical: PhScrollBar {}
        }
    }
}
