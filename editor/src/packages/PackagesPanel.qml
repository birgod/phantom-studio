import QtQuick
import QtQuick.Layouts
import PhantomEditor

// The libraries the project's scripts use, one language at a time.
//
// Everything shown is PhScriptPackageServer's (through packagesModel): what
// the project lists, what its lock settled on, and what the language's tool is
// doing. Adding asks the index which versions there are, so a range is picked
// rather than guessed.
Rectangle {
    id: root

    color: theme.color.background

    function languageIndex(name) {
        return packagesModel.languages.indexOf(name)
    }

    function severityColor(severity) {
        switch (severity) {
        case "Ok":      return theme.color.success
        case "Warning": return theme.color.warning
        case "Error":   return theme.color.error
        default:        return theme.color.textMuted
        }
    }

    readonly property bool working: packagesModel.state === "Resolving"
                                    || packagesModel.state === "Installing"

    // Opaque cover while there is nothing to list.
    Rectangle {
        anchors.fill: parent
        z: 100
        visible: !packagesModel.projectOpen || packagesModel.languages.length === 0
        color: theme.color.background

        PhLabel {
            anchors.centerIn: parent
            width: parent.width - 24
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            color: theme.color.textDisabled
            text: !packagesModel.projectOpen
                  ? qsTr("No project open")
                  : qsTr("No script language that takes packages is loaded. "
                         + "Enable Python or DotNet in Settings > Plugins.")
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 6
        spacing: 6

        // ── Language and the whole list ──────────────────────────────────
        RowLayout {
            Layout.fillWidth: true
            spacing: 6

            PhComboBox {
                Layout.preferredWidth: 120
                Layout.preferredHeight: 24
                font.pixelSize: theme.font.size.normal
                model: packagesModel.languageLabels
                currentIndex: root.languageIndex(packagesModel.language)
                onActivated: index => packagesModel.language = packagesModel.languages[index]
            }

            PhBusyIndicator {
                Layout.preferredWidth: 16
                Layout.preferredHeight: 16
                running: root.working
                visible: root.working
            }

            PhLabel {
                Layout.fillWidth: true
                elide: Text.ElideRight
                color: root.severityColor(packagesModel.severity)
                text: packagesModel.message
            }

            PhButton {
                text: qsTr("Update")
                enabled: !root.working && packagesModel.packages.length > 0
                toolTip: qsTr("Work the versions out again within the ranges "
                              + "listed, and install them")
                onClicked: packagesModel.update()
            }
        }

        // ── Waiting for a person ────────────────────────────────────────
        Rectangle {
            Layout.fillWidth: true
            visible: packagesModel.state === "WaitingForApproval"
            implicitHeight: approval.implicitHeight + 12
            radius: theme.metric.radiusSmall
            color: theme.color.hover

            RowLayout {
                id: approval
                anchors.fill: parent
                anchors.margins: 6
                spacing: 8

                PhLabel {
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    color: theme.color.textStrong
                    text: qsTr("This project lists packages that are not "
                               + "installed on this machine. Installing "
                               + "downloads them and may run their build "
                               + "code: do it for a project you trust.")
                }

                PhButton {
                    text: qsTr("Install")
                    onClicked: packagesModel.approve()
                }
            }
        }

        Rectangle {
            Layout.fillWidth: true
            visible: packagesModel.state === "RestartNeeded"
            implicitHeight: restartText.implicitHeight + 12
            radius: theme.metric.radiusSmall
            color: theme.color.hover

            PhLabel {
                id: restartText
                anchors.fill: parent
                anchors.margins: 6
                wrapMode: Text.WordWrap
                color: theme.color.textStrong
                text: qsTr("Installed. Scripts still hold the versions they "
                           + "loaded: restart to use the new ones.")
            }
        }

        PhErrorBanner {
            Layout.fillWidth: true
            text: packagesModel.state === "Failed"
                  ? (packagesModel.output !== "" ? packagesModel.output
                                                 : packagesModel.message)
                  : ""
        }

        // ── Adding one ──────────────────────────────────────────────────
        RowLayout {
            Layout.fillWidth: true
            spacing: 6

            PhTextField {
                id: nameField
                Layout.fillWidth: true
                placeholderText: qsTr("Package name")
                onAccepted: packagesModel.lookUp(text)
                onTextChanged: versionBox.currentIndex = 0
            }

            PhButton {
                text: qsTr("Versions")
                enabled: nameField.text.trim() !== ""
                toolTip: qsTr("Ask the index which versions there are")
                onClicked: packagesModel.lookUp(nameField.text)
            }

            PhComboBox {
                id: versionBox
                Layout.preferredWidth: 130
                Layout.preferredHeight: 24
                font.pixelSize: theme.font.size.normal
                // The first is no range: the newest when it is locked.
                readonly property bool current:
                    packagesModel.lookupName === nameField.text.trim()
                model: [qsTr("Newest")].concat(current ? packagesModel.versions : [])
            }

            PhButton {
                text: qsTr("Add")
                enabled: nameField.text.trim() !== ""
                onClicked: {
                    var version = versionBox.currentIndex > 0 ? versionBox.currentText : ""
                    if (packagesModel.add(nameField.text, version)) {
                        nameField.text = ""
                        versionBox.currentIndex = 0
                    }
                }
            }
        }

        PhLabel {
            Layout.fillWidth: true
            visible: packagesModel.lookupState !== ""
                     && packagesModel.lookupName === nameField.text.trim()
            color: packagesModel.lookupState === "failed" ? theme.color.error
                                                          : theme.color.textMuted
            text: packagesModel.lookupState === "loading"
                  ? qsTr("Asking the index…")
                  : packagesModel.lookupState === "failed"
                    ? qsTr("The index has no package of that name, or could not be reached.")
                    : qsTr("%1 versions").arg(packagesModel.versions.length)
        }

        // ── What the project lists, and what came with it ───────────────
        PhScrollView {
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true

            ColumnLayout {
                width: root.width - 12
                spacing: 2

                PhLabel {
                    visible: packagesModel.packages.length === 0
                    color: theme.color.textMuted
                    text: qsTr("No packages. Add one by name above.")
                }

                Repeater {
                    model: packagesModel.packages

                    delegate: Rectangle {
                        id: row

                        required property var modelData

                        Layout.fillWidth: true
                        implicitHeight: 28
                        radius: theme.metric.radiusSmall
                        color: hover.hovered ? theme.color.hover : "transparent"

                        HoverHandler { id: hover }

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 6
                            anchors.rightMargin: 4
                            spacing: 8

                            PhLabel {
                                text: row.modelData.name
                                color: theme.color.textStrong
                            }

                            PhLabel {
                                color: theme.color.textMuted
                                text: row.modelData.source !== ""
                                      ? row.modelData.source
                                      : (row.modelData.version !== ""
                                         ? row.modelData.version : qsTr("newest"))
                            }

                            Item { Layout.fillWidth: true }

                            PhLabel {
                                visible: row.modelData.locked !== ""
                                color: theme.color.textMuted
                                text: row.modelData.locked
                                PhToolTip {
                                    text: qsTr("The version the lock settled on")
                                    hovered: lockedHover.hovered
                                }
                                HoverHandler { id: lockedHover }
                            }

                            PhToolButton {
                                text: qsTr("Remove")
                                implicitHeight: 22
                                toolTip: qsTr("Take it off the project's list")
                                onClicked: packagesModel.remove(row.modelData.name)
                            }
                        }
                    }
                }

                PhLabel {
                    Layout.topMargin: 8
                    visible: packagesModel.dependencies.length > 0
                    color: theme.color.textMuted
                    font.bold: true
                    text: qsTr("Brought in by these")
                }

                Repeater {
                    model: packagesModel.dependencies

                    delegate: RowLayout {
                        id: dependency

                        required property var modelData

                        Layout.fillWidth: true
                        Layout.leftMargin: 6
                        spacing: 8

                        PhLabel {
                            text: dependency.modelData.name
                            color: theme.color.textMuted
                        }

                        Item { Layout.fillWidth: true }

                        PhLabel {
                            text: dependency.modelData.version
                            color: theme.color.textFaint
                        }
                    }
                }
            }
        }
    }
}
