import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../common/controls"

// What the centre shows while no document is docked there: project creation,
// opening and the recent projects while none is open, an empty surface
// otherwise.
Rectangle {
    id: root
    // The page is a surface on what lies between the panels, shaped like the
    // panes around it (which keep a pixel around themselves for their outline).
    color: theme.color.background

    Rectangle {
        anchors.fill: parent
        anchors.margins: 1
        radius: theme.metric.panel.radius
        color: theme.color.welcome.background
    }

    // Welcome content only while no project is open; otherwise this acts as a
    // plain empty viewport background for the center dock area.
    Item {
        anchors.centerIn: parent
        width: Math.min(parent.width - 80, 520)
        height: childrenRect.height
        visible: !editorState.projectOpen

        ColumnLayout {
            width: parent.width
            spacing: 28

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 6
                Image {
                    source: "qrc:/branding/icon.svg"
                    sourceSize { width: 96; height: 96 }
                    Layout.bottomMargin: 6
                }
                Text {
                    text: "Phantom Studio"
                    color: theme.color.welcome.title
                    font.pixelSize: theme.font.size.display
                    font.bold: true
                }
                Text {
                    text: "Open a project to begin."
                    color: theme.color.welcome.subtitle
                    font.pixelSize: theme.font.size.large
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 12

                Repeater {
                    model: [
                        { label: "New Project", accent: true,  icon: "cube" },
                        { label: "Open Project", accent: false, icon: "search" }
                    ]
                    delegate: PhButton {
                        Layout.fillWidth: true
                        implicitHeight: 44
                        onClicked: index === 0 ? editorState.requestNewProject()
                                               : editorState.requestOpenProject()
                        background: Rectangle {
                            radius: 6
                            color: modelData.accent
                                ? (parent.hovered ? theme.color.welcome.actionHover
                                                : theme.color.welcome.action)
                                : (parent.hovered ? theme.color.welcome.secondaryHover
                                                : theme.color.welcome.secondary)
                            border.color: modelData.accent ? "transparent" : theme.color.welcome.secondaryBorder
                            border.width: 1
                        }
                        contentItem: Text {
                            text: modelData.label
                            color: theme.color.welcome.actionText
                            font.pixelSize: theme.font.size.large
                            font.bold: modelData.accent
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                    }
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 8
                visible: editorState.recentProjects.length > 0

                Text {
                    text: "Recent Projects"
                    color: theme.color.welcome.subtitle
                    font.pixelSize: theme.font.size.normal
                    font.bold: true
                }

                Repeater {
                    model: editorState.recentProjects
                    delegate: Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: 46
                        radius: 5
                        color: recentMouse.containsMouse ? theme.color.welcome.secondary : "transparent"

                        ColumnLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 12
                            anchors.rightMargin: 12
                            spacing: 1
                            Text {
                                text: modelData.name
                                color: theme.color.welcome.itemText
                                font.pixelSize: theme.font.size.large
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                            }
                            Text {
                                text: modelData.path
                                color: theme.color.welcome.itemSubtext
                                font.pixelSize: theme.font.size.small
                                elide: Text.ElideMiddle
                                Layout.fillWidth: true
                            }
                        }

                        MouseArea {
                            id: recentMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: editorState.requestOpenRecent(modelData.path)
                        }
                    }
                }
            }
        }
    }
}
