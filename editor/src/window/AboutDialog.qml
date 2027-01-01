import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import PhantomEditor

// What this build is. The values come from PhVersion (stamped in by CMake), so
// nothing here spells out a name or a number -- except the credits, which are
// the editor's own and nobody else's to read.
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
    // Once asked for, the list stays as it was left.
    property bool licensesAskedFor: false
    onShowingLicensesChanged: if (showingLicenses) licensesAskedFor = true
    // Read once: each reading gathers them from the files again.
    readonly property var licenses: about.licenses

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

        PhLabel {
            Layout.alignment: Qt.AlignHCenter
            text: qsTr("Lead Developer: %1").arg("Naoto Kondo")
            color: theme.color.text
            font.pixelSize: theme.font.size.normal
        }

        PhLabel {
            Layout.alignment: Qt.AlignHCenter
            Layout.maximumWidth: parent.width
            text: about.copyright + "\n" + qsTr("Licensed under the Apache License 2.0")
            color: theme.color.textFaint
            font.pixelSize: theme.font.size.small
            wrapMode: Text.WordWrap
            horizontalAlignment: Text.AlignHCenter
        }

        Item { Layout.preferredHeight: 4 }

        RowLayout {
            Layout.alignment: Qt.AlignHCenter
            spacing: 8

            PhButton {
                // Hidden rather than disabled: a build that credits nothing
                // (no Conan, no plugin) has no list worth offering.
                visible: root.licenses.length > 0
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
    // The application's (licenses/index.toml beside it), then each plugin's
    // (the [[license]] tables of its bundle's manifest). Nothing is listed
    // here by hand: both are derived at build time, and a plugin installed
    // from a .phplugin brings its own.
    ColumnLayout {
        visible: root.showingLicenses
        anchors.fill: parent
        anchors.margins: 16
        spacing: 8

        PhLabel {
            text: qsTr("Third-Party Licenses")
            color: theme.color.textBright
            font.pixelSize: theme.font.size.medium
            font.bold: true
        }

        // A list view, which makes the rows in sight and no others, and those
        // only once asked for: all of them, made with the card, had the
        // window take over a second to open.
        ListView {
            id: licenseList
            objectName: "licenses"

            // By index, as a row scrolled out of sight is gone.
            property var expanded: ({})
            function toggle(index) {
                const next = Object.assign({}, expanded)
                next[index] = !next[index]
                expanded = next
            }

            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            spacing: 4
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: PhScrollBar {}

            // A heading row before each component; the index is the one
            // licenseText() takes.
            model: {
                const rows = []
                let seen = ""
                const shown = root.licensesAskedFor ? root.licenses : []
                shown.forEach((license, index) => {
                    if (license.component !== seen) {
                        seen = license.component
                        rows.push({ heading: seen, license: null, index: -1 })
                    }
                    rows.push({ heading: "", license: license, index: index })
                })
                return rows
            }

            delegate: ColumnLayout {
                id: entry

                required property var modelData
                readonly property var license: modelData.license
                readonly property bool expanded: licenseList.expanded[modelData.index] ?? false

                width: ListView.view.width
                spacing: 2

                PhLabel {
                    visible: entry.license === null
                    Layout.topMargin: 8
                    text: entry.modelData.heading
                    color: theme.color.textStrong
                    font.bold: true
                }

                // Every binding reads through `?.`: a heading has no licence,
                // and an invisible item's bindings are still evaluated.
                RowLayout {
                    visible: entry.license !== null
                    Layout.fillWidth: true
                    spacing: 6

                    PhLabel {
                        text: entry.license?.name ?? ""
                        color: theme.color.text
                    }

                    PhLabel {
                        visible: text !== ""
                        text: entry.license?.spdx ?? ""
                        color: theme.color.textFaint
                        font.pixelSize: theme.font.size.small
                    }

                    Item { Layout.fillWidth: true }

                    PhToolButton {
                        objectName: "show" + entry.modelData.index
                        visible: entry.license?.hasText ?? false
                        text: entry.expanded ? qsTr("Hide") : qsTr("Show")
                        onClicked: licenseList.toggle(entry.modelData.index)
                    }
                }

                Loader {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 200
                    active: entry.expanded
                    visible: active
                    sourceComponent: Flickable {
                        objectName: "text" + entry.modelData.index
                        clip: true
                        boundsBehavior: Flickable.StopAtBounds
                        ScrollBar.vertical: PhScrollBar {}

                        TextArea.flickable: PhTextArea {
                            readOnly: true
                            wrapMode: Text.WordWrap
                            font.family: theme.font.mono
                            font.pixelSize: theme.font.size.small
                            text: about.licenseText(entry.modelData.index)
                        }
                    }
                }

                Rectangle {
                    visible: entry.license !== null
                    Layout.fillWidth: true
                    implicitHeight: 1
                    color: theme.color.divider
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
