import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import PhantomEditor

// Home: the project open now, making a new one from a template, and opening
// one -- the recent ones a click away. Usable with no project open.
Rectangle {
    id: root
    color: theme.color.background

    // The template chosen for the next project: until someone chooses, the
    // first real one, so a newcomer starts from a scene rather than nothing.
    property string templateId: ""
    property bool templateChosen: false
    property string location: editorState.newProjectLocation
    readonly property string defaultName: qsTr("New Project")
    // The folder the last failure was about: the reason is shown until the
    // name or the place changes.
    property string failedTarget: ""

    function pickDefaultTemplate() {
        const list = editorState.templates
        if (templateChosen && list.some(t => t.id === templateId))
            return
        templateChosen = false
        templateId = list.length > 1 ? list[1].id : list.length > 0 ? list[0].id : ""
    }
    function chooseTemplate(id) {
        templateId = id
        templateChosen = true
    }
    function targetFolder() {
        const name = nameField.text.trim()
        if (location.length === 0 || name.length === 0)
            return ""
        const sep = location.endsWith("/") || location.endsWith("\\") ? "" : "/"
        return location + sep + name
    }
    function create() {
        if (targetFolder().length > 0)
            editorState.requestCreateProject(location, nameField.text.trim(), templateId)
    }

    Component.onCompleted: pickDefaultTemplate()
    Connections {
        target: editorState
        function onTemplatesChanged() { root.pickDefaultTemplate() }
        function onCreateErrorChanged() { root.failedTarget = root.targetFolder() }
        // Made (or switched to): the form starts over for the next one.
        function onProjectOpenChanged() { nameField.text = root.defaultName }
        function onNewProjectFormShown() {
            nameField.forceActiveFocus(Qt.OtherFocusReason)
            nameField.selectAll()
            flick.contentY = 0
        }
    }

    // A surface shaped like a pane of the generic workbench (which keeps a
    // pixel around itself for its outline).
    Rectangle {
        anchors.fill: parent
        anchors.margins: 1
        radius: theme.metric.panel.radius
        color: theme.color.home.background

        Flickable {
            id: flick
            anchors.fill: parent
            contentHeight: page.height + 96
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: PhScrollBar {}

            ColumnLayout {
                id: page
                y: 48
                x: (flick.width - width) / 2
                width: Math.min(flick.width - 64, 980)
                spacing: 28

                // Who we are, and what this page is for.
                RowLayout {
                    spacing: 16
                    Image {
                        source: "qrc:/branding/icon.svg"
                        sourceSize { width: 56; height: 56 }
                    }
                    ColumnLayout {
                        spacing: 2
                        Text {
                            text: "Phantom Studio"
                            color: theme.color.home.title
                            font.pixelSize: theme.font.size.display
                            font.bold: true
                        }
                        Text {
                            text: editorState.projectOpen
                                  ? qsTr("Pick up where you left off, or start something new.")
                                  : qsTr("Make a project from a template, or open one to begin.")
                            color: theme.color.home.subtitle
                            font.pixelSize: theme.font.size.large
                        }
                    }
                }

                // The project open now.
                Rectangle {
                    Layout.fillWidth: true
                    visible: editorState.projectOpen
                    implicitHeight: current.implicitHeight + 32
                    radius: theme.metric.panel.radius
                    color: theme.color.home.secondary
                    border.color: theme.color.home.secondaryBorder

                    // The edge of what is open, in the accent.
                    Rectangle {
                        x: 1
                        y: parent.radius
                        width: 3
                        height: parent.height - 2 * parent.radius
                        radius: 1.5
                        color: theme.color.accent
                    }

                    RowLayout {
                        id: current
                        anchors.fill: parent
                        anchors.margins: 16
                        anchors.leftMargin: 20
                        spacing: 12
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 2
                            Text {
                                text: editorState.projectName
                                color: theme.color.home.itemText
                                font.pixelSize: theme.font.size.huge
                                font.bold: true
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                            }
                            Text {
                                text: editorState.projectPath
                                color: theme.color.home.itemSubtext
                                font.pixelSize: theme.font.size.small
                                elide: Text.ElideMiddle
                                Layout.fillWidth: true
                            }
                        }
                        HomeButton {
                            text: qsTr("Continue Editing")
                            accent: true
                            onClicked: editorState.requestWorkbench("edit")
                        }
                        HomeButton {
                            text: qsTr("Close Project")
                            onClicked: editorState.requestCloseProject()
                        }
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 40

                    // A new project from a template.
                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.preferredWidth: 3
                        Layout.alignment: Qt.AlignTop
                        spacing: 12

                        SectionTitle { text: qsTr("New Project") }

                        GridLayout {
                            Layout.fillWidth: true
                            columns: 2
                            columnSpacing: 10
                            rowSpacing: 10
                            Repeater {
                                model: editorState.templates
                                delegate: TemplateCard {
                                    required property var modelData
                                    templateData: modelData
                                }
                            }
                        }

                        GridLayout {
                            Layout.fillWidth: true
                            Layout.topMargin: 6
                            columns: 2
                            columnSpacing: 12
                            rowSpacing: 8

                            FieldLabel { text: qsTr("Name") }
                            PhTextField {
                                id: nameField
                                Layout.fillWidth: true
                                implicitHeight: 28
                                font.pixelSize: theme.font.size.large
                                text: root.defaultName
                                onAccepted: root.create()
                            }

                            FieldLabel { text: qsTr("Location") }
                            PhPathField {
                                Layout.fillWidth: true
                                mode: "directory"
                                title: qsTr("Where to Make the Project")
                                value: root.location
                                onCommit: path => root.location = path
                            }

                            Item { implicitWidth: 1 }
                            Text {
                                Layout.fillWidth: true
                                text: root.targetFolder().length > 0
                                      ? qsTr("Makes the folder %1").arg(root.targetFolder())
                                      : qsTr("Give the project a name and a place.")
                                color: theme.color.home.itemSubtext
                                font.pixelSize: theme.font.size.small
                                elide: Text.ElideMiddle
                            }

                            Item { implicitWidth: 1; visible: errorText.visible }
                            Text {
                                id: errorText
                                Layout.fillWidth: true
                                visible: editorState.createError.length > 0
                                         && root.failedTarget === root.targetFolder()
                                text: editorState.createError
                                color: theme.color.error
                                font.pixelSize: theme.font.size.normal
                                wrapMode: Text.Wrap
                            }
                        }

                        HomeButton {
                            Layout.alignment: Qt.AlignRight
                            text: qsTr("Create Project")
                            accent: true
                            enabled: root.targetFolder().length > 0
                            onClicked: root.create()
                        }
                    }

                    // Opening one.
                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.preferredWidth: 2
                        Layout.alignment: Qt.AlignTop
                        spacing: 12

                        RowLayout {
                            Layout.fillWidth: true
                            SectionTitle { text: qsTr("Recent Projects"); Layout.fillWidth: true }
                            HomeButton {
                                text: qsTr("Open Project...")
                                onClicked: editorState.requestOpenProject()
                            }
                        }

                        Text {
                            visible: editorState.recentProjects.length === 0
                            text: qsTr("The projects you open are listed here.")
                            color: theme.color.home.itemSubtext
                            font.pixelSize: theme.font.size.normal
                        }

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 2
                            Repeater {
                                model: editorState.recentProjects
                                delegate: RecentRow {
                                    required property var modelData
                                    project: modelData
                                }
                            }
                        }
                    }
                }
            }
        }
}

    // As tall as the button beside the recent projects' title, so the two
    // columns start level.
    component SectionTitle: Text {
        Layout.preferredHeight: 32
        verticalAlignment: Text.AlignVCenter
        color: theme.color.home.heading
        font.pixelSize: theme.font.size.small
        font.bold: true
        font.capitalization: Font.AllUppercase
        font.letterSpacing: 1.2
    }

    component FieldLabel: Text {
        color: theme.color.home.subtitle
        font.pixelSize: theme.font.size.normal
        Layout.alignment: Qt.AlignVCenter
    }

    component HomeButton: PhButton {
        id: button
        property bool accent: false
        implicitHeight: 32
        horizontalPadding: 16
        background: Rectangle {
            radius: theme.metric.radiusLarge
            opacity: button.enabled ? 1 : 0.45
            color: button.accent
                   ? (button.hovered ? theme.color.home.actionHover : theme.color.home.action)
                   : (button.hovered ? theme.color.home.secondaryHover : theme.color.home.secondary)
            border.color: button.accent ? "transparent" : theme.color.home.secondaryBorder
            border.width: 1
        }
        contentItem: Text {
            text: button.text
            opacity: button.enabled ? 1 : 0.6
            color: button.accent ? theme.color.home.actionText : theme.color.home.itemText
            font.pixelSize: theme.font.size.large
            font.bold: button.accent
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
    }

    // A template to start from; choosing one picks it for Create.
    component TemplateCard: Rectangle {
        id: card
        property var templateData
        readonly property bool chosen: templateData.id === root.templateId
        Layout.fillWidth: true
        Layout.fillHeight: true
        Layout.preferredWidth: 1
        implicitHeight: Math.max(72, cardText.implicitHeight + 24)
        radius: theme.metric.radiusLarge
        color: cardMouse.containsMouse ? theme.color.home.secondaryHover
                                       : theme.color.home.secondary
        border.width: chosen ? 2 : 1
        border.color: chosen ? theme.color.accent : theme.color.home.secondaryBorder

        Rectangle {
            anchors.fill: parent
            radius: parent.radius
            visible: card.chosen
            color: theme.color.home.chosen
        }

        ColumnLayout {
            id: cardText
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            anchors.margins: 12
            spacing: 3
            Text {
                text: card.templateData.name
                color: theme.color.home.itemText
                font.pixelSize: theme.font.size.large
                font.bold: true
                elide: Text.ElideRight
                Layout.fillWidth: true
            }
            Text {
                text: qsTr("From %1").arg(card.templateData.plugin)
                visible: card.templateData.plugin.length > 0
                color: theme.color.home.subtitle
                font.pixelSize: theme.font.size.tiny
                Layout.fillWidth: true
            }
            Text {
                text: card.templateData.description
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
            onClicked: root.chooseTemplate(card.templateData.id)
            onDoubleClicked: { root.chooseTemplate(card.templateData.id); root.create() }
        }
    }

    // A project opened before. One that is gone is shown as such, to be
    // taken off the list.
    component RecentRow: Rectangle {
        id: row
        property var project
        Layout.fillWidth: true
        implicitHeight: 46
        radius: theme.metric.radiusLarge
        color: rowMouse.containsMouse && project.exists ? theme.color.home.secondary
                                                        : "transparent"

        MouseArea {
            id: rowMouse
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: row.project.exists ? Qt.PointingHandCursor : Qt.ArrowCursor
            // The one open now is already here: back to work in it.
            onClicked: if (row.project.path === editorState.projectPath)
                           editorState.requestWorkbench("edit")
                       else if (row.project.exists)
                           editorState.requestOpenRecent(row.project.path)
        }

        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 10
            anchors.rightMargin: 6
            spacing: 10
            Image {
                opacity: row.project.exists ? 1 : 0.5
                sourceSize: Qt.size(18, 18)
                source: "image://phicon/folder?color="
                        + encodeURIComponent(theme.color.home.itemSubtext)
            }
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 1
                opacity: row.project.exists ? 1 : 0.5
                Text {
                    text: row.project.exists ? row.project.name
                                             : qsTr("%1 (not found)").arg(row.project.name)
                    color: theme.color.home.itemText
                    font.pixelSize: theme.font.size.large
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                }
                Text {
                    text: row.project.path
                    color: theme.color.home.itemSubtext
                    font.pixelSize: theme.font.size.small
                    elide: Text.ElideMiddle
                    Layout.fillWidth: true
                }
            }
            PhToolButton {
                visible: rowMouse.containsMouse || hovered
                icon.source: "image://phicon/x?color=" + encodeURIComponent(theme.color.home.itemSubtext)
                icon.width: 12
                icon.height: 12
                toolTip: qsTr("Remove from the list")
                onClicked: editorState.requestForgetRecent(row.project.path)
            }
        }
    }
}
