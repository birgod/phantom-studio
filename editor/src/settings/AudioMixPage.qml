import QtQuick
import QtQuick.Layouts
import "../common/controls"

// The Audio ▸ Mix settings section.
//
// Named by PhAudioMixSettings through PhMeta::SettingsPage. One row per bus the
// project has besides the master mix: what it is called -- which is what a
// source or an output device names -- how wide it is, how loud, and whether it
// is heard at the desk or only feeds an output.
//
// Which sound card the master mix comes out of is not here. That is true of one
// machine and lives in the Audio section above this one.
ColumnLayout {
    id: root

    spacing: 8

    readonly property var buses: audioMixModel.buses
    // Column widths shared by the header and every row.
    readonly property int channelsWidth: 90
    readonly property int gainWidth: 110
    readonly property int heardWidth: 70
    readonly property int removeWidth: 28

    // ── The master mix ──────────────────────────────────────────────────────
    RowLayout {
        Layout.fillWidth: true
        spacing: 8

        PhLabel {
            text: qsTr("Master")
            color: theme.color.textStrong
            font.bold: true
        }
        PhLabel {
            text: audioMixModel.masterChannels > 0
                  ? qsTr("%1 ch — as wide as the output device").arg(audioMixModel.masterChannels)
                  : ""
            color: theme.color.textFaint
            font.pixelSize: theme.font.size.small
        }
        Item { Layout.fillWidth: true }
        PhLabel { text: qsTr("Gain"); color: theme.color.textMuted }
        PhFloatField {
            Layout.preferredWidth: root.gainWidth
            Layout.fillWidth: false
            value: audioMixModel.masterGain
            min: 0; max: 4; step: 0.01; decimals: 2
            onCommit: v => audioMixModel.masterGain = v
        }
    }

    Rectangle {
        Layout.fillWidth: true
        visible: !audioMixModel.projectOpen
        implicitHeight: closedText.implicitHeight + 12
        radius: theme.metric.radiusSmall
        color: theme.color.hover

        PhLabel {
            id: closedText
            anchors.fill: parent
            anchors.margins: 6
            wrapMode: Text.WordWrap
            color: theme.color.textMuted
            text: qsTr("Open a project to define its buses. They are saved with "
                     + "the project, because what goes on which mix is part of "
                     + "the show.")
        }
    }

    // ── Column headings ─────────────────────────────────────────────────────
    RowLayout {
        Layout.fillWidth: true
        Layout.leftMargin: 6
        Layout.rightMargin: 6
        visible: root.buses.length > 0
        spacing: 8

        PhLabel { Layout.fillWidth: true; text: qsTr("Bus"); color: theme.color.textMuted
                  font.pixelSize: theme.font.size.small }
        PhLabel { Layout.preferredWidth: root.channelsWidth; text: qsTr("Channels")
                  color: theme.color.textMuted; font.pixelSize: theme.font.size.small }
        PhLabel { Layout.preferredWidth: root.gainWidth; text: qsTr("Gain")
                  color: theme.color.textMuted; font.pixelSize: theme.font.size.small }
        PhLabel { Layout.preferredWidth: root.heardWidth; text: qsTr("To master")
                  color: theme.color.textMuted; font.pixelSize: theme.font.size.small }
        Item { Layout.preferredWidth: root.removeWidth }
    }

    // ── One row per bus ─────────────────────────────────────────────────────
    Repeater {
        model: root.buses

        delegate: Rectangle {
            id: row

            required property var modelData
            required property int index

            Layout.fillWidth: true
            implicitHeight: rowLayout.implicitHeight + 8
            radius: theme.metric.radiusSmall
            color: rowHover.containsMouse ? theme.color.hover : "transparent"

            MouseArea {
                id: rowHover
                anchors.fill: parent
                hoverEnabled: true
                acceptedButtons: Qt.NoButton
            }

            RowLayout {
                id: rowLayout
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                anchors.leftMargin: 6
                anchors.rightMargin: 6
                spacing: 8

                // The name is committed when the field is left, not as it is
                // typed: every source that names this bus stops naming it the
                // moment the name changes, and half a word names nothing.
                PhTextField {
                    Layout.fillWidth: true
                    text: row.modelData.name
                    onEditingFinished: {
                        var i = row.index, name = text
                        Qt.callLater(function() { audioMixModel.renameBus(i, name) })
                    }
                }
                PhIntField {
                    Layout.preferredWidth: root.channelsWidth
                    Layout.fillWidth: false
                    value: row.modelData.channels
                    min: 0; max: 64
                    onCommit: v => audioMixModel.setChannels(row.index, v)
                }
                PhFloatField {
                    Layout.preferredWidth: root.gainWidth
                    Layout.fillWidth: false
                    value: row.modelData.gain
                    min: 0; max: 4; step: 0.01; decimals: 2
                    onCommit: v => audioMixModel.setGain(row.index, v)
                }
                Item {
                    Layout.preferredWidth: root.heardWidth
                    implicitHeight: heard.implicitHeight
                    PhBoolField {
                        id: heard
                        anchors.left: parent.left
                        anchors.verticalCenter: parent.verticalCenter
                        checked: row.modelData.toMaster
                        onToggled: audioMixModel.setToMaster(row.index, checked)
                    }
                }
                // Deferred: removing the bus rebuilds the rows, and this one
                // must not be destroyed inside its own click handler.
                PhToolButton {
                    Layout.preferredWidth: root.removeWidth
                    text: "×"; font.pixelSize: theme.font.size.normal
                    implicitWidth: 18; implicitHeight: 18
                    onClicked: {
                        var i = row.index
                        Qt.callLater(function() { audioMixModel.removeBus(i) })
                    }
                }
            }
        }
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: 8

        PhButton {
            enabled: audioMixModel.projectOpen
            text: qsTr("Add Bus")
            onClicked: audioMixModel.addBus()
        }
        Item { Layout.fillWidth: true }
    }

    PhLabel {
        Layout.fillWidth: true
        wrapMode: Text.WordWrap
        color: theme.color.textMuted
        font.pixelSize: theme.font.size.small
        text: qsTr("0 channels follows the master mix. A bus with “To master” off "
                 + "is not heard at the desk and only reaches the outputs that "
                 + "name it. A source or an output that names a bus not listed "
                 + "here goes to the master mix.")
    }
}
