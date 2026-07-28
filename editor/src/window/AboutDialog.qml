import QtQuick
import QtQuick.Layouts
import "../common/controls"

// What this build is. The values come from PhVersion (stamped in by CMake), so
// nothing here spells out a name or a number.
Rectangle {
    id: root

    // The card and the licence list are the same window, one at a time: a
    // second dialog for a list nobody opens twice would not earn its place.
    //
    // One size for both, rather than a size per page: the dialog is already on
    // screen when the page changes, and a QDialog does not re-lay-out because
    // the item inside it grew -- which left the licence list clipped until the
    // window was dragged. The card simply centres in the space.
    property bool showingLicenses: false

    color: theme.color.background

    ColumnLayout {
        visible: !root.showingLicenses
        anchors.centerIn: parent
        width: Math.min(parent.width - 48, 360)
        spacing: 10

        Image {
            Layout.alignment: Qt.AlignHCenter
            source: "qrc:/branding/icon.svg"
            sourceSize: Qt.size(96, 96)
            fillMode: Image.PreserveAspectFit
        }

        PhLabel {
            Layout.alignment: Qt.AlignHCenter
            text: about.name
            color: theme.color.textBright
            font.pixelSize: theme.font.size.large
            font.bold: true
        }

        // Version and commit together: one line, and the one line worth
        // pasting into a bug report.
        PhLabel {
            Layout.alignment: Qt.AlignHCenter
            text: about.buildStamp
            color: theme.color.textMuted
            font.pixelSize: theme.font.size.normal
            font.family: theme.font.mono

            TextEdit {
                id: copySource
                visible: false
                text: about.buildStamp
            }
            MouseArea {
                anchors.fill: parent
                cursorShape: Qt.PointingHandCursor
                onClicked: {
                    copySource.selectAll()
                    copySource.copy()
                    copiedHint.show()
                }
            }
        }

        PhLabel {
            id: copiedHint
            Layout.alignment: Qt.AlignHCenter
            text: qsTr("copied")
            color: theme.color.textFaint
            font.pixelSize: theme.font.size.tiny
            opacity: 0
            function show() { hintFade.restart() }
            SequentialAnimation {
                id: hintFade
                NumberAnimation { target: copiedHint; property: "opacity"; to: 1; duration: 80 }
                PauseAnimation { duration: 900 }
                NumberAnimation { target: copiedHint; property: "opacity"; to: 0; duration: 300 }
            }
        }

        Item { Layout.preferredHeight: 4 }

        RowLayout {
            Layout.alignment: Qt.AlignHCenter
            spacing: 8

            PhButton {
                // Hidden rather than disabled: with no plugin declaring one,
                // an empty list is not worth offering.
                visible: about.licenses.length > 0
                text: qsTr("Licenses")
                onClicked: root.showingLicenses = true
            }

            PhButton {
                text: qsTr("Close")
                onClicked: about.close()
            }
        }
    }

    // ── Licenses ────────────────────────────────────────────────────────────
    //
    // What the loaded plugins declare, theirs and their bundled libraries'.
    // Nothing is listed here by hand: a plugin is credited by declaring
    // [[license]] in its manifest.
    ColumnLayout {
        visible: root.showingLicenses
        anchors.fill: parent
        anchors.margins: 16
        spacing: 8

        PhLabel {
            text: qsTr("Plugin Licenses")
            color: theme.color.textBright
            font.pixelSize: theme.font.size.medium
            font.bold: true
        }

        PhScrollView {
            id: licenseView

            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            contentWidth: availableWidth

            ColumnLayout {
                width: licenseView.availableWidth
                spacing: 4

                Repeater {
                    model: about.licenses

                    delegate: ColumnLayout {
                        id: entry

                        required property var modelData
                        required property int index

                        property bool expanded: false

                        Layout.fillWidth: true
                        spacing: 2

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 6

                            PhLabel {
                                text: entry.modelData.name
                                color: theme.color.text
                            }

                            PhLabel {
                                visible: text !== ""
                                text: entry.modelData.spdx
                                color: theme.color.textFaint
                                font.pixelSize: theme.font.size.small
                            }

                            Item { Layout.fillWidth: true }

                            PhLabel {
                                text: entry.modelData.plugin
                                color: theme.color.textMuted
                                font.pixelSize: theme.font.size.small
                            }

                            PhToolButton {
                                visible: entry.modelData.hasText
                                text: entry.expanded ? qsTr("Hide") : qsTr("Show")
                                onClicked: entry.expanded = !entry.expanded
                            }
                        }

                        PhTextArea {
                            Layout.fillWidth: true
                            Layout.preferredHeight: 200
                            visible: entry.expanded
                            readOnly: true
                            wrapMode: Text.WordWrap
                            font.family: theme.font.mono
                            font.pixelSize: theme.font.size.small
                            text: entry.expanded ? about.licenseText(entry.index) : ""
                        }

                        Rectangle {
                            Layout.fillWidth: true
                            implicitHeight: 1
                            color: theme.color.divider
                        }
                    }
                }
            }
        }

        PhButton {
            Layout.alignment: Qt.AlignRight
            text: qsTr("Back")
            onClicked: root.showingLicenses = false
        }
    }
}
