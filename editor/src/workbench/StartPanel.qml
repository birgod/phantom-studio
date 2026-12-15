import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import PhantomEditor

// Where the documents go, while none is open: a scene to make or to open, so
// that an empty project still says what to do next.
Rectangle {
    id: root
    color: theme.color.home.background

    Flickable {
        id: flick
        anchors.fill: parent
        contentHeight: page.height + 80
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: PhScrollBar {}

        ColumnLayout {
            id: page
            y: Math.max(40, (flick.height - height) / 2 - 20)
            x: (flick.width - width) / 2
            width: Math.min(flick.width - 48, 860)
            spacing: 24

            ColumnLayout {
                spacing: 4
                Text {
                    text: editorState.projectName
                    color: theme.color.home.title
                    font.pixelSize: theme.font.size.display
                    font.bold: true
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                }
                Text {
                    text: editorState.scenes.length > 0
                          ? qsTr("No scene is open. Open one of the project's, or make a new one.")
                          : qsTr("The project has no scene yet. Make one to start building.")
                    color: theme.color.home.subtitle
                    font.pixelSize: theme.font.size.large
                    wrapMode: Text.Wrap
                    Layout.fillWidth: true
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                visible: editorState.scenes.length > 0
                spacing: 6
                SectionTitle { text: qsTr("Open a Scene") }
                GridLayout {
                    Layout.fillWidth: true
                    columns: page.width > 560 ? 2 : 1
                    columnSpacing: 10
                    rowSpacing: 2
                    Repeater {
                        model: editorState.scenes
                        delegate: SceneRow {
                            required property var modelData
                            scene: modelData
                        }
                    }
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 10
                SectionTitle { text: qsTr("New Scene") }
                GridLayout {
                    Layout.fillWidth: true
                    // All in a row when they fit, else in even rows: never one
                    // left alone under three.
                    readonly property int fit: Math.max(1, Math.floor(page.width / 160))
                    columns: fit >= editorState.sceneTypes.length
                             ? Math.max(1, editorState.sceneTypes.length)
                             : Math.max(1, Math.min(fit, 2))
                    columnSpacing: 10
                    rowSpacing: 10
                    Repeater {
                        model: editorState.sceneTypes
                        delegate: SceneTypeCard {
                            required property var modelData
                            sceneType: modelData
                        }
                    }
                }
            }

            // The other ways in, for once this page is gone.
            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                Image {
                    Layout.alignment: Qt.AlignTop
                    sourceSize: Qt.size(16, 16)
                    source: "image://phicon/info-circle?color="
                            + encodeURIComponent(theme.color.home.itemSubtext)
                }
                Text {
                    Layout.fillWidth: true
                    text: qsTr("Scenes open from Assets with a double-click, and every new one starts there too. "
                               + "Drop models, images and video on Assets to bring them into the project.")
                    color: theme.color.home.itemSubtext
                    font.pixelSize: theme.font.size.normal
                    wrapMode: Text.Wrap
                }
            }
        }
    }

    component SectionTitle: Text {
        color: theme.color.home.heading
        font.pixelSize: theme.font.size.small
        font.bold: true
        font.capitalization: Font.AllUppercase
        font.letterSpacing: 1.2
    }

    // The type's own icon on a tile of its colour.
    component TypeIcon: Rectangle {
        property string icon
        property color tint
        property int size: 36
        implicitWidth: size
        implicitHeight: size
        radius: theme.metric.radiusLarge
        color: Qt.rgba(tint.r, tint.g, tint.b, 0.16)
        Image {
            anchors.centerIn: parent
            sourceSize: Qt.size(parent.size * 0.55, parent.size * 0.55)
            source: "image://phicon/" + parent.icon + "?color=" + encodeURIComponent(parent.tint)
        }
    }

    component SceneTypeCard: Rectangle {
        id: card
        property var sceneType
        Layout.fillWidth: true
        Layout.fillHeight: true
        Layout.preferredWidth: 1
        implicitHeight: Math.max(120, cardText.implicitHeight + 28)
        radius: theme.metric.radiusLarge
        color: cardMouse.containsMouse ? theme.color.home.secondaryHover
                                       : theme.color.home.secondary
        border.width: 1
        border.color: cardMouse.containsMouse ? theme.color.accent
                                              : theme.color.home.secondaryBorder

        ColumnLayout {
            id: cardText
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: 14
            spacing: 6
            TypeIcon {
                icon: card.sceneType.icon
                tint: card.sceneType.color.length > 0 ? card.sceneType.color
                                                      : theme.color.accent
            }
            Text {
                Layout.topMargin: 4
                text: card.sceneType.name
                color: theme.color.home.itemText
                font.pixelSize: theme.font.size.large
                font.bold: true
                elide: Text.ElideRight
                Layout.fillWidth: true
            }
            Text {
                text: card.sceneType.description
                visible: text.length > 0
                color: theme.color.home.itemSubtext
                font.pixelSize: theme.font.size.small
                wrapMode: Text.Wrap
                maximumLineCount: 3
                elide: Text.ElideRight
                Layout.fillWidth: true
            }
        }
        MouseArea {
            id: cardMouse
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: editorState.requestNewScene(card.sceneType.type, card.sceneType.starter)
        }
    }

    component SceneRow: Rectangle {
        id: row
        property var scene
        Layout.fillWidth: true
        Layout.preferredWidth: 1
        implicitHeight: 40
        radius: theme.metric.radiusLarge
        color: rowMouse.containsMouse ? theme.color.home.secondary : "transparent"

        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 8
            anchors.rightMargin: 8
            spacing: 10
            TypeIcon {
                size: 28
                icon: row.scene.icon
                tint: row.scene.color.length > 0 ? row.scene.color : theme.color.accent
            }
            Text {
                Layout.fillWidth: true
                text: row.scene.name
                color: theme.color.home.itemText
                font.pixelSize: theme.font.size.large
                elide: Text.ElideMiddle
            }
        }
        MouseArea {
            id: rowMouse
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: editorState.requestOpenScene(row.scene.path)
        }
    }
}
