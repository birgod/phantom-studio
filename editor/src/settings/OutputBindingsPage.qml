import QtQuick
import QtQuick.Layouts
import PhantomEditor

// The Outputs block of the Output & Show settings.
//
// Named by PhOutputBindings through PhMeta::SettingsPage, because casting a
// venue is not a property grid. What a person needs while rigging is one row
// per **output device the project defines** and where each lands right now --
// including the device nobody has said anything about, which is exactly the one
// about to come up on the primary display.
//
// ⚠️ How a device presents is not edited here. Which screen, fullscreen, how
// large: those belong to the show, live on the device asset, and the property
// panel already renders them from reflection for any device kind. This page
// edits the one thing that is true of this computer alone -- which piece of
// hardware fills each role.
ColumnLayout {
    id: root

    spacing: 8

    readonly property var devices: outputBindingModel.devices

    // ── The master switch ───────────────────────────────────────────────────
    RowLayout {
        Layout.fillWidth: true
        spacing: 8

        PhLabel {
            text: qsTr("Send outputs from this machine")
            color: theme.color.textStrong
        }
        Item { Layout.fillWidth: true }
        PhBoolField {
            checked: outputBindingModel.outputEnabled
            onToggled: outputBindingModel.outputEnabled = checked
        }
    }

    PhLabel {
        Layout.fillWidth: true
        wrapMode: Text.WordWrap
        color: theme.color.textMuted
        font.pixelSize: theme.font.size.small
        text: qsTr("Off closes the windows rather than freezing the last frame "
                 + "in them. Per machine, like everything on this page.")
    }

    Rectangle {
        Layout.fillWidth: true
        visible: !outputBindingModel.projectOpen || root.devices.length === 0
        implicitHeight: emptyText.implicitHeight + 12
        radius: theme.metric.radiusSmall
        color: theme.color.hover

        PhLabel {
            id: emptyText
            anchors.fill: parent
            anchors.margins: 6
            wrapMode: Text.WordWrap
            color: theme.color.textMuted
            text: !outputBindingModel.projectOpen
                  ? qsTr("Open a project to see the output devices it defines.")
                  : qsTr("This project defines no output devices yet. Add one "
                       + "from the asset browser (New ▸ Output), then add an "
                       + "Output component to a canvas and point it there.")
        }
    }

    // ── One row per device ──────────────────────────────────────────────────
    Repeater {
        model: root.devices

        delegate: Rectangle {
            id: row

            required property var modelData
            required property int index

            Layout.fillWidth: true
            implicitHeight: rowLayout.implicitHeight + 12
            radius: theme.metric.radiusSmall
            color: rowHover.containsMouse ? theme.color.hover : "transparent"

            MouseArea {
                id: rowHover
                anchors.fill: parent
                hoverEnabled: true
                acceptedButtons: Qt.NoButton
            }

            ColumnLayout {
                id: rowLayout
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: 6
                spacing: 4

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8

                    PhLabel {
                        text: row.modelData.name
                        color: theme.color.textStrong
                        font.bold: true
                    }
                    PhLabel {
                        text: row.modelData.typeName
                        color: theme.color.textFaint
                        font.pixelSize: theme.font.size.small
                    }
                    Item { Layout.fillWidth: true }
                    // Only shown once this machine has said something, so a
                    // fresh project reads as "nothing has been patched" rather
                    // than as a page full of buttons that undo nothing.
                    PhButton {
                        visible: row.modelData.patched
                        text: qsTr("Reset")
                        onClicked: outputBindingModel.clearBinding(row.modelData.id)
                    }
                }

                // A device that addresses hardware or an endpoint is patched to
                // one here. A device that takes over a screen chooses that
                // screen on the asset, because a screen is a show decision.
                RowLayout {
                    visible: !row.modelData.occupiesDisplay
                    Layout.fillWidth: true
                    spacing: 8

                    PhLabel {
                        text: qsTr("Device")
                        color: theme.color.textMuted
                    }
                    PhTextField {
                        Layout.fillWidth: true
                        text: row.modelData.deviceId
                        placeholderText: qsTr("First one found")
                        onEditingFinished: outputBindingModel.setDeviceId(
                            row.modelData.id, text)
                    }
                }

                // Where it actually lands right now. A projector that is not
                // plugged in reads as the primary display, and saying so here
                // is the difference between a fault and a mystery.
                PhLabel {
                    visible: row.modelData.occupiesDisplay
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    color: theme.color.textFaint
                    font.pixelSize: theme.font.size.small
                    text: row.modelData.displayLabel !== ""
                          ? qsTr("Goes to %1 — chosen on the device asset.")
                                .arg(row.modelData.displayLabel)
                          : qsTr("No screen resolved — chosen on the device "
                               + "asset.")
                }
            }
        }
    }
}
