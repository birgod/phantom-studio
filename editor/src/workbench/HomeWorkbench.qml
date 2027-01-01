import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import PhantomEditor

// Home: the project open now, making a new one from a template, and opening
// one -- the recent ones a click away. Usable with no project open.
Rectangle {
    id: root
    color: theme.color.background

    // The template chosen for the next project. None to begin with: what Home
    // points at is the project opened last (focusLatestProject).
    property string templateId: ""
    property bool templateChosen: false
    property string location: editorState.newProjectLocation
    readonly property string defaultName: qsTr("New Project")
    // The folder the last failure was about: the reason is shown until the
    // name or the place changes.
    property string failedTarget: ""

    // The form is being filled in: until someone chooses, from the first real
    // template, so a newcomer starts from a scene rather than nothing.
    function startForm() {
        const list = editorState.templates
        if (!templateChosen && list.length > 0)
            chooseTemplate(list[Math.min(1, list.length - 1)].id)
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
        if (templateChosen && targetFolder().length > 0)
            editorState.requestCreateProject(location, nameField.text.trim(), templateId)
    }

    // The keyboard goes to the project opened last that is still there, a
    // press of Enter away; to nothing when there is none.
    function focusLatestProject() {
        nameField.focus = false
        focusProject(0, 1)
    }
    // The first project from `index` on, in steps of `step`, that can be opened.
    function focusProject(index, step) {
        for (let i = index; i >= 0 && i < recentRows.count; i += step) {
            const row = recentRows.itemAt(i)
            if (row && row.project.exists) {
                row.focus = true
                return row
            }
        }
        return null
    }
    // To the next one up or down, scrolled to where it can be seen.
    function stepProject(index, step) {
        const row = focusProject(index + step, step)
        if (!row)
            return
        const top = row.mapToItem(flick.contentItem, 0, 0).y
        if (top < flick.contentY)
            flick.contentY = top
        else if (top + row.height > flick.contentY + flick.height)
            flick.contentY = top + row.height - flick.height
    }

    // Later, once the rows are those of the new list.
    Component.onCompleted: Qt.callLater(focusLatestProject)
    Connections {
        target: editorState
        function onRecentProjectsChanged() { Qt.callLater(root.focusLatestProject) }
        function onTemplatesChanged() {
            if (root.templateChosen
                && !editorState.templates.some(t => t.id === root.templateId)) {
                root.templateChosen = false
                root.startForm()
            }
        }
        function onCreateErrorChanged() { root.failedTarget = root.targetFolder() }
        // Made (or switched to, or closed): the page starts over.
        function onProjectOpenChanged() {
            nameField.text = root.defaultName
            root.templateChosen = false
            Qt.callLater(root.focusLatestProject)
        }
        function onNewProjectFormShown() {
            root.startForm()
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
                            onClicked: editorState.requestDockWorkbench()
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
                                objectName: "nameField"
                                Layout.fillWidth: true
                                implicitHeight: 28
                                font.pixelSize: theme.font.size.large
                                text: root.defaultName
                                onActiveFocusChanged: if (activeFocus) root.startForm()
                                onAccepted: root.create()
                            }

                            FieldLabel { text: qsTr("Location") }
                            PhPathField {
                                Layout.fillWidth: true
                                mode: "directory"
                                title: qsTr("Where to Make the Project")
                                value: root.location
                                onCommit: path => { root.location = path; root.startForm() }
                            }

                            Item { implicitWidth: 1 }
                            Text {
                                Layout.fillWidth: true
                                text: root.targetFolder().length === 0
                                      ? qsTr("Give the project a name and a place.")
                                      : !root.templateChosen
                                        ? qsTr("Choose a template to start from.")
                                        : qsTr("Makes the folder %1").arg(root.targetFolder())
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
                            objectName: "createButton"
                            Layout.alignment: Qt.AlignRight
                            text: qsTr("Create Project")
                            accent: true
                            enabled: root.templateChosen && root.targetFolder().length > 0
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
                                id: recentRows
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
        readonly property bool chosen: root.templateChosen
                                       && templateData.id === root.templateId
        objectName: "template:" + templateData.id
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
            // Taking the keyboard along, so that only one thing looks chosen.
            onClicked: {
                card.forceActiveFocus(Qt.MouseFocusReason)
                root.chooseTemplate(card.templateData.id)
            }
            onDoubleClicked: { root.chooseTemplate(card.templateData.id); root.create() }
        }
    }

    // A project opened before. One that is gone is shown as such, to be
    // taken off the list.
    component RecentRow: Rectangle {
        id: row
        property var project
        required property int index
        objectName: "recent" + index
        Layout.fillWidth: true
        implicitHeight: 46
        radius: theme.metric.radiusLarge
        color: activeFocus ? theme.color.home.chosen
             : rowMouse.containsMouse && project.exists ? theme.color.home.secondary
                                                        : "transparent"
        border.width: activeFocus ? 2 : 0
        border.color: theme.color.accent

        function open() {
            // The one open now is already here: back to work in it.
            if (project.path === editorState.projectPath)
                editorState.requestDockWorkbench()
            else if (project.exists)
                editorState.requestOpenRecent(project.path)
        }

        activeFocusOnTab: project.exists
        Keys.onReturnPressed: open()
        Keys.onEnterPressed: open()
        Keys.onUpPressed: root.stepProject(index, -1)
        Keys.onDownPressed: root.stepProject(index, 1)

        MouseArea {
            id: rowMouse
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: row.project.exists ? Qt.PointingHandCursor : Qt.ArrowCursor
            onClicked: row.open()
        }

        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 10
            anchors.rightMargin: 6
            spacing: 10
            PhIcon {
                opacity: row.project.exists ? 1 : 0.5
                name: "folder"
                color: theme.color.home.itemSubtext
                size: 18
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
                iconName: "x"
                icon.color: theme.color.home.itemSubtext
                icon.width: 12
                icon.height: 12
                toolTip: qsTr("Remove from the list")
                onClicked: editorState.requestForgetRecent(row.project.path)
            }
        }
    }
}
