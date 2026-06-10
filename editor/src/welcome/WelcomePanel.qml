import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Center-area page shown while no project is open. Offers project creation,
// opening, and quick access to recent projects. Hidden once a project loads,
// leaving an empty viewport background behind the scene tabs.
Rectangle {
    id: root
    color: "#1a1a2e"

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
                Text {
                    text: "Phantom Studio"
                    color: "#f0f0f5"
                    font.pixelSize: 30
                    font.bold: true
                }
                Text {
                    text: "Open a project to begin."
                    color: "#8a8aa0"
                    font.pixelSize: 13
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
                    delegate: Button {
                        Layout.fillWidth: true
                        implicitHeight: 44
                        onClicked: index === 0 ? editorState.requestNewProject()
                                               : editorState.requestOpenProject()
                        background: Rectangle {
                            radius: 6
                            color: modelData.accent
                                ? (parent.hovered ? "#4f6ef0" : "#3d5cf5")
                                : (parent.hovered ? "#2c2c40" : "#24243a")
                            border.color: modelData.accent ? "transparent" : "#3a3a52"
                            border.width: 1
                        }
                        contentItem: Text {
                            text: modelData.label
                            color: "#f0f0f5"
                            font.pixelSize: 13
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
                    color: "#8a8aa0"
                    font.pixelSize: 11
                    font.bold: true
                }

                Repeater {
                    model: editorState.recentProjects
                    delegate: Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: 46
                        radius: 5
                        color: recentMouse.containsMouse ? "#24243a" : "transparent"

                        ColumnLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 12
                            anchors.rightMargin: 12
                            spacing: 1
                            Text {
                                text: modelData.name
                                color: "#e0e0ea"
                                font.pixelSize: 13
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                            }
                            Text {
                                text: modelData.path
                                color: "#6a6a80"
                                font.pixelSize: 10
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
