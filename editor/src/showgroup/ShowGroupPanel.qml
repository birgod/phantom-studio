import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Phantom
import PhantomEditor

// The machines that play this show together, and how each of them is doing.
Rectangle {
    id: root
    color: theme.color.background

    readonly property var model: showGroupModel
    // What there is no room for goes: the address first, the name never.
    readonly property bool wide: width >= 720
    readonly property bool middling: width >= 440

    function levelColor(level) {
        return level === 2 ? theme.color.error
             : level === 1 ? theme.color.warning : theme.color.text
    }

    component Label: Text {
        color: theme.color.textMuted
        font.pixelSize: theme.font.size.small
        textFormat: Text.PlainText
        elide: Text.ElideRight
        verticalAlignment: Text.AlignVCenter
    }
    // One line of the list, or what stands above it.
    component Cells: RowLayout {
        id: cells
        property var row: ({})
        property bool heading: false
        anchors.fill: parent
        anchors.leftMargin: 8
        anchors.rightMargin: 8
        spacing: theme.metric.spacing

        Label {
            objectName: "name"
            Layout.preferredWidth: root.middling ? 130 : 100
            text: cells.heading ? qsTr("Machine")
                                : (cells.row.name || qsTr("No name"))
                                  + (cells.row.here ? qsTr(" (this one)") : "")
            color: cells.heading ? theme.color.textMuted : theme.color.text
        }
        Label {
            Layout.preferredWidth: 60
            visible: root.middling
            text: cells.heading ? qsTr("Role") : cells.row.role
        }
        Label {
            Layout.preferredWidth: 110
            visible: root.wide
            text: cells.heading ? qsTr("Address") : cells.row.address
        }
        Label {
            Layout.preferredWidth: 70
            horizontalAlignment: Text.AlignRight
            text: cells.heading ? qsTr("Clock") : cells.row.clock
            color: cells.heading ? theme.color.textMuted : theme.color.text
            HoverHandler { id: clockHover }
            PhToolTip {
                hovered: clockHover.hovered && !cells.heading && cells.row.clockTip !== ""
                text: cells.row.clockTip ?? ""
            }
        }
        Label {
            Layout.preferredWidth: 80
            visible: root.middling
            horizontalAlignment: Text.AlignRight
            text: cells.heading ? qsTr("Frames/s") : cells.row.rate
            color: cells.heading ? theme.color.textMuted : theme.color.text
        }
        Label {
            Layout.preferredWidth: 60
            visible: root.wide
            horizontalAlignment: Text.AlignRight
            text: cells.heading ? qsTr("Dropped") : cells.row.dropped
        }
        Label {
            objectName: "state"
            Layout.fillWidth: true
            Layout.minimumWidth: 40
            Layout.leftMargin: 8
            text: cells.heading ? qsTr("State") : cells.row.state
            color: cells.heading ? theme.color.textMuted
                                 : root.levelColor(cells.row.level ?? 0)
            HoverHandler { id: stateHover }
            PhToolTip {
                hovered: stateHover.hovered && parent.truncated
                text: parent.text
            }
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: theme.metric.spacingSmall
        spacing: theme.metric.spacingSmall

        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: 24
            Layout.leftMargin: 8
            spacing: theme.metric.spacing
            Label {
                objectName: "status"
                Layout.fillWidth: true
                text: root.model.status
                color: root.levelColor(root.model.level)
            }
            PhToolButton {
                objectName: "settings"
                text: qsTr("Settings")
                implicitWidth: 70; implicitHeight: 22
                toolTip: qsTr("What this machine is called, and whether it leads (Show Group)")
                onClicked: editorState.requestSettings("ShowGroupSettings")
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            color: theme.color.surface
            radius: theme.metric.radius
            clip: true

            Label {
                objectName: "empty"
                visible: !root.model.active
                anchors.centerIn: parent
                width: Math.min(520, parent.width - 24)
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.Wrap
                elide: Text.ElideNone
                color: theme.color.textDisabled
                text: qsTr("Several machines can play one show: they go by one clock, and each "
                           + "shows the outputs that name it. In the settings of each, give the "
                           + "machine a name and a role under Show Group, and all of them the "
                           + "same passphrase as the credential 'show-group'.")
            }

            Item {
                id: head
                visible: root.model.active
                width: parent.width
                height: theme.metric.rowHeight
                Cells { heading: true }
            }
            ListView {
                objectName: "machines"
                visible: root.model.active
                anchors.top: head.bottom
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                // By their number: a list anew each second would scroll back up.
                model: root.model.machines.length
                ScrollBar.vertical: ScrollBar {}
                delegate: Rectangle {
                    required property int index
                    width: ListView.view.width
                    height: theme.metric.rowHeight
                    color: index % 2 ? "transparent" : theme.color.background
                    Cells { row: root.model.machines[index] ?? ({}) }
                }
            }
        }
    }
}
