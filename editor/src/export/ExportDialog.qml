import QtQuick
import QtQuick.Layouts
import PhantomEditor

// What the project is exported as, and where to.
Rectangle {
    id: root

    readonly property real labelWidth: 84

    color: theme.color.background

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 16
        spacing: 12

        PhScrollView {
            id: scroll
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            contentWidth: availableWidth

            ColumnLayout {
                width: scroll.availableWidth
                spacing: 6

                PhComboField {
                    label: qsTr("Export As"); labelWidth: root.labelWidth
                    model: [qsTr("Application"), qsTr("Folder")]
                    currentIndex: exporter.application ? 0 : 1
                    onActivated: index => exporter.setApplication(index === 0)
                }
                PhLabel {
                    Layout.fillWidth: true
                    Layout.leftMargin: root.labelWidth
                    text: exporter.application
                        ? qsTr("A program of its own, to give to someone. It has its own settings, and closing its window ends it.")
                        : qsTr("PhantomRuntime with the project beside it, to try and to look into.")
                    color: theme.color.textMuted
                    font.pixelSize: theme.font.size.small
                    wrapMode: Text.Wrap
                }

                PhComboField {
                    visible: exporter.launchCount < 2 && count > 0
                    label: qsTr("Starts With"); labelWidth: root.labelWidth
                    model: exporter.scenes
                    currentIndex: exporter.scene
                    onActivated: index => exporter.setScene(index)
                }
                PhLabel {
                    visible: text !== ""
                    Layout.fillWidth: true
                    Layout.leftMargin: root.labelWidth
                    text: exporter.launchCount > 1
                        ? qsTr("It starts with %1 scenes (Settings > Project > Scenes at Launch).").arg(exporter.launchCount)
                        : exporter.scenes.length === 0
                        ? qsTr("The project has no scene, so there is nothing for it to run.") : ""
                    color: theme.color.textMuted
                    font.pixelSize: theme.font.size.small
                    wrapMode: Text.Wrap
                }

                Heading {
                    visible: exporter.application
                    text: qsTr("Application")
                }
                TextRow {
                    visible: exporter.application
                    label: qsTr("Name")
                    value: exporter.name
                    onCommit: text => exporter.setName(text)
                }
                TextRow {
                    visible: exporter.application
                    label: qsTr("Version")
                    value: exporter.version
                    onCommit: text => exporter.setVersion(text)
                }
                TextRow {
                    visible: exporter.application
                    label: qsTr("Company")
                    value: exporter.company
                    onCommit: text => exporter.setCompany(text)
                }
                PhPathField {
                    visible: exporter.application
                    label: qsTr("Icon"); labelWidth: root.labelWidth
                    title: qsTr("Icon")
                    filter: qsTr("Pictures (*.png *.jpg *.jpeg *.webp *.bmp *.ico)")
                    value: exporter.icon
                    onCommit: path => exporter.setIcon(path)
                }
                PhCheckBox {
                    visible: exporter.application
                    Layout.leftMargin: root.labelWidth
                    text: qsTr("Begin with this computer's output and sound devices")
                    checked: exporter.carriesOutputs
                    onToggled: exporter.setCarriesOutputs(checked)
                }
                PhCheckBox {
                    visible: exporter.application
                    Layout.leftMargin: root.labelWidth
                    text: qsTr("Pack the project into one file")
                    checked: exporter.packs
                    onToggled: exporter.setPacks(checked)
                }
                PhComboField {
                    visible: exporter.application && exporter.packs
                    label: qsTr("Encryption"); labelWidth: root.labelWidth
                    // PhExportEncryption
                    model: [qsTr("None"), qsTr("Key in the Application"), qsTr("Key in a File")]
                    currentIndex: exporter.encryption
                    onActivated: index => exporter.setEncryption(index)
                }
                PhLabel {
                    visible: exporter.application && exporter.packs
                    Layout.fillWidth: true
                    Layout.leftMargin: root.labelWidth
                    text: [
                        qsTr("Tools made for it can take the project out of the file."),
                        qsTr("Runs anywhere as it is. Keeps out who looks into its files, not who takes the program apart."),
                        qsTr("Runs only where it is given the .phkey file written beside the folder. Nobody can read the project without that.")
                    ][exporter.encryption] + (exporter.encryption === 0 ? ""
                        : " " + qsTr("Movies and scripts stay as they are."))
                    color: theme.color.textMuted
                    font.pixelSize: theme.font.size.small
                    wrapMode: Text.Wrap
                }
                PhCheckBox {
                    visible: exporter.application && exporter.packs
                    Layout.leftMargin: root.labelWidth
                    text: qsTr("Compress the textures of 3D surfaces for the GPU")
                    checked: exporter.compressTextures
                    onToggled: exporter.setCompressTextures(checked)
                }
                PhCheckBox {
                    visible: exporter.application
                    Layout.leftMargin: root.labelWidth
                    text: qsTr("Let its outputs be set up on site (Ctrl+F10)")
                    checked: exporter.siteSetup
                    onToggled: exporter.setSiteSetup(checked)
                }
                PhCheckBox {
                    visible: exporter.application
                    Layout.leftMargin: root.labelWidth
                    text: qsTr("Allow remote management (MCP)")
                    checked: exporter.remoteManagement
                    onToggled: exporter.setRemoteManagement(checked)
                }

                PhCheckBox {
                    visible: exporter.application
                    Layout.leftMargin: root.labelWidth
                    text: Qt.platform.os === "windows" ? qsTr("Make an installer (needs NSIS)")
                        : Qt.platform.os === "osx" ? qsTr("Make a disk image (.dmg)")
                        : qsTr("Make an archive that installs it (.tar.gz)")
                    checked: exporter.installer
                    onToggled: exporter.setInstaller(checked)
                }
                PhCheckBox {
                    visible: exporter.application && Qt.platform.os !== "linux"
                    Layout.leftMargin: root.labelWidth
                    text: qsTr("Sign it (Settings > Export > Signing)")
                    checked: exporter.isSigned
                    onToggled: exporter.setSigned(checked)
                }

                Heading { text: qsTr("Destination") }
                PhPathField {
                    label: qsTr("Folder"); labelWidth: root.labelWidth
                    mode: "directory"
                    title: qsTr("Export To")
                    value: exporter.folder
                    onCommit: path => exporter.setFolder(path)
                }
            }
        }

        PhLabel {
            Layout.fillWidth: true
            visible: text !== ""
            text: exporter.problem
            color: theme.color.error
            wrapMode: Text.Wrap
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Item { Layout.fillWidth: true }
            PhButton { text: qsTr("Cancel"); onClicked: exporter.close() }
            PhButton {
                text: qsTr("Export")
                enabled: exporter.problem === ""
                onClicked: exporter.requestStart()
            }
        }
    }

    component Heading: PhLabel {
        Layout.topMargin: 8
        color: theme.color.textStrong
        font.bold: true
    }

    component TextRow: RowLayout {
        id: row
        property string label: ""
        property string value: ""
        signal commit(string text)

        onValueChanged: if (!field.activeFocus) field.text = value
        Layout.fillWidth: true
        spacing: 2
        PhLabel {
            Layout.preferredWidth: root.labelWidth
            text: row.label
            color: theme.color.textMuted
            font.pixelSize: theme.font.size.normal
        }
        PhTextField {
            id: field
            Layout.fillWidth: true
            implicitHeight: 24
            leftPadding: 3; rightPadding: 3
            font.pixelSize: theme.font.size.small
            Component.onCompleted: text = row.value
            // As it is typed: what is wrong with it is said at once, and
            // Export is there as soon as nothing is.
            onTextEdited: row.commit(text)
            onEditingFinished: text = row.value
        }
    }
}
