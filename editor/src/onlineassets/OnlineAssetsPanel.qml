import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import PhantomEditor

// What an asset site offers, each with its picture. The chosen one is fetched
// in the size picked and is the project's from then on.
Rectangle {
    id: root

    color: theme.color.background

    readonly property var chosen: onlineAssetsModel.chosen
    readonly property bool isAnyChosen: chosen.id !== undefined
    readonly property var license: onlineAssetsModel.restrictedLicense
    // Its terms are shown, to be agreed to.
    property bool isAsking: false

    Connections {
        target: onlineAssetsModel
        function onSourcesChanged() { root.isAsking = false }
    }

    function kindLabel(kind) {
        switch (kind) {
        case "Model":       return qsTr("Models")
        case "Material":    return qsTr("Materials")
        case "Environment": return qsTr("Environments")
        default:            return qsTr("All")
        }
    }

    function sizeLabel(bytes) {
        return bytes >= 1e9 ? qsTr("%1 GB").arg((bytes / 1e9).toFixed(1))
             : bytes >= 1e6 ? qsTr("%1 MB").arg(Math.round(bytes / 1e6))
                            : qsTr("%1 KB").arg(Math.max(1, Math.round(bytes / 1e3)))
    }

    component Link: PhLabel {
        id: link
        property string url: ""
        color: hover.hovered && url !== "" ? theme.color.accent : theme.color.textMuted
        elide: Text.ElideRight
        HoverHandler {
            id: hover
            cursorShape: link.url !== "" ? Qt.PointingHandCursor : Qt.ArrowCursor
        }
        TapHandler {
            enabled: link.url !== ""
            onTapped: onlineAssetsModel.openLink(link.url)
        }
    }

    // Opaque cover while there is nothing to list.
    Rectangle {
        anchors.fill: parent
        z: 100
        visible: !editorState.projectOpen || onlineAssetsModel.sources.length === 0
        color: root.color
        PhLabel {
            objectName: "cover"
            anchors.centerIn: parent
            width: parent.width - 24
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            color: theme.color.textDisabled
            text: !editorState.projectOpen
                  ? qsTr("No project open")
                  : qsTr("No asset site is here. Turn on Online Assets in Settings > Plugins.")
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 6
        spacing: 6

        RowLayout {
            Layout.fillWidth: true
            spacing: 6

            PhComboBox {
                Layout.preferredWidth: 120
                Layout.preferredHeight: 24
                font.pixelSize: theme.font.size.normal
                visible: onlineAssetsModel.sources.length > 1
                model: onlineAssetsModel.sources
                currentIndex: onlineAssetsModel.sources.indexOf(onlineAssetsModel.source)
                onActivated: index => onlineAssetsModel.source = onlineAssetsModel.sources[index]
            }
            PhComboBox {
                objectName: "kind"
                Layout.preferredWidth: 110
                Layout.preferredHeight: 24
                font.pixelSize: theme.font.size.normal
                model: onlineAssetsModel.kinds.map(root.kindLabel)
                currentIndex: onlineAssetsModel.kinds.indexOf(onlineAssetsModel.kind)
                onActivated: index => onlineAssetsModel.kind = onlineAssetsModel.kinds[index]
            }
            PhTextField {
                objectName: "search"
                Layout.fillWidth: true
                placeholderText: qsTr("Search %1").arg(onlineAssetsModel.source)
                text: onlineAssetsModel.search
                onTextEdited: onlineAssetsModel.search = text
            }
            PhBusyIndicator {
                Layout.preferredWidth: 16
                Layout.preferredHeight: 16
                running: visible
                visible: onlineAssetsModel.state === "searching"
            }
        }

        // ── A licence to agree to before its assets are shown ───────────
        PhCheckBox {
            objectName: "withRestricted"
            // Its text goes on in a second line rather than out of the panel.
            Layout.fillWidth: true
            Component.onCompleted: contentItem.wrapMode = Text.WordWrap
            visible: root.license.name !== undefined
            text: qsTr("Show %1 assets too").arg(root.license.name ?? "")
            checked: onlineAssetsModel.withRestricted || root.isAsking
            onToggled: {
                if (onlineAssetsModel.withRestricted)
                    onlineAssetsModel.leaveRestrictedOut()
                else
                    root.isAsking = !root.isAsking
            }
        }
        Rectangle {
            id: terms
            objectName: "terms"
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: root.isAsking && root.license.name !== undefined
            radius: theme.metric.radiusSmall
            color: theme.color.control.background

            // The answer is in sight however small the panel is.
            PhScrollView {
                id: termsText
                anchors { left: parent.left; right: parent.right
                          top: parent.top; margins: 10 }
                height: Math.min(contentHeight, terms.height - answer.height - 30)
                contentWidth: availableWidth
                clip: true
                ColumnLayout {
                    width: termsText.availableWidth
                    spacing: 6
                    PhLabel {
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        color: theme.color.text
                        text: root.license.terms ?? ""
                    }
                    PhLabel {
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        visible: root.license.isProtected ?? false
                        color: theme.color.textMuted
                        text: qsTr("A project with one of them is exported only as an application that is packed and encrypted, and without remote management.")
                    }
                    PhLabel {
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        visible: root.license.isNonCommercial ?? false
                        color: theme.color.textMuted
                        text: qsTr("These models are marked NC, and exporting a project with one of them names it in a warning.")
                    }
                }
            }
            RowLayout {
                id: answer
                anchors { left: parent.left; right: parent.right
                          top: termsText.bottom; margins: 10 }
                spacing: 8
                Link {
                    Layout.fillWidth: true
                    color: theme.color.accent
                    text: qsTr("Read all of the terms (%1)").arg(root.license.version ?? "")
                    url: root.license.url ?? ""
                }
                PhButton {
                    text: qsTr("Cancel")
                    onClicked: root.isAsking = false
                }
                PhButton {
                    objectName: "agree"
                    text: qsTr("I Agree")
                    onClicked: {
                        onlineAssetsModel.agreeToLicense()
                        root.isAsking = false
                    }
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            visible: onlineAssetsModel.state === "failed"
            spacing: 6
            PhErrorBanner {
                Layout.fillWidth: true
                text: onlineAssetsModel.state === "failed" ? onlineAssetsModel.error : ""
            }
            PhButton {
                text: qsTr("Try Again")
                onClicked: onlineAssetsModel.refresh()
            }
        }

        GridView {
            id: grid
            objectName: "grid"
            visible: !terms.visible

            readonly property int columns: Math.max(1, Math.floor(width / 132))

            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            model: onlineAssetsModel
            cellWidth: Math.floor(width / columns)
            cellHeight: cellWidth - 16 + 34
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: PhScrollBar {}

            delegate: Item {
                id: tile

                required property string assetId
                required property string name
                required property string picture
                required property bool isProtected
                required property bool isNonCommercial
                readonly property bool isChosen: root.chosen.id === assetId

                width: grid.cellWidth
                height: grid.cellHeight

                Rectangle {
                    anchors.fill: parent
                    anchors.margins: 3
                    radius: theme.metric.radiusSmall
                    color: tile.isChosen ? theme.color.selectionSoft
                         : mouse.containsMouse ? theme.color.rowHover : "transparent"
                    border.width: 1
                    border.color: tile.isChosen ? theme.color.accent : "transparent"

                    Rectangle {
                        x: 5; y: 5
                        width: parent.width - 10
                        height: parent.height - 32
                        radius: 2
                        color: theme.color.control.background

                        Image {
                            objectName: "picture"
                            anchors.fill: parent
                            anchors.margins: 3
                            source: tile.picture
                            fillMode: Image.PreserveAspectFit
                            asynchronous: true
                            smooth: true
                            mipmap: true
                        }
                        Image {
                            objectName: "protected"
                            anchors { top: parent.top; right: parent.right; margins: 5 }
                            width: 14; height: 14
                            sourceSize: Qt.size(28, 28)
                            visible: tile.isProtected
                            source: "image://phicon/lock?color=%23e0b050"
                        }
                        Rectangle {
                            objectName: "nonCommercial"
                            anchors { top: parent.top; right: parent.right; margins: 5 }
                            width: nc.implicitWidth + 6; height: nc.implicitHeight + 2
                            radius: 2
                            visible: tile.isNonCommercial
                            color: "#e0b050"
                            PhLabel {
                                id: nc
                                anchors.centerIn: parent
                                color: "#202020"
                                font.pixelSize: theme.font.size.small
                                text: "NC"
                            }
                        }
                    }
                    PhLabel {
                        anchors { left: parent.left; right: parent.right
                                  bottom: parent.bottom; margins: 6 }
                        horizontalAlignment: Text.AlignHCenter
                        elide: Text.ElideRight
                        color: theme.color.text
                        text: tile.name
                    }
                }

                MouseArea {
                    id: mouse
                    anchors.fill: parent
                    hoverEnabled: true
                    onClicked: onlineAssetsModel.choose(tile.assetId)
                }
            }

            PhLabel {
                anchors.centerIn: parent
                width: parent.width - 24
                visible: grid.count === 0 && onlineAssetsModel.state === "ready"
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                color: theme.color.textMuted
                text: qsTr("Nothing fits \"%1\"").arg(onlineAssetsModel.search)
            }
        }

        PhErrorBanner {
            objectName: "fetchError"
            Layout.fillWidth: true
            text: onlineAssetsModel.fetchError
        }

        // ── The chosen one ──────────────────────────────────────────────
        RowLayout {
            Layout.fillWidth: true
            visible: root.isAnyChosen
            spacing: 6

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 0
                Link {
                    objectName: "chosenName"
                    Layout.fillWidth: true
                    color: theme.color.textStrong
                    text: root.isAnyChosen ? root.chosen.name : ""
                    url: root.isAnyChosen ? root.chosen.url : ""
                }
                Link {
                    objectName: "chosenOrigin"
                    Layout.fillWidth: true
                    text: !root.isAnyChosen ? ""
                          : root.chosen.authors !== ""
                            ? qsTr("%1, by %2").arg(root.chosen.license).arg(root.chosen.authors)
                            : root.chosen.license
                    url: root.isAnyChosen ? root.chosen.licenseUrl : ""
                }
                PhLabel {
                    objectName: "chosenProtected"
                    Layout.fillWidth: true
                    visible: root.isAnyChosen && root.chosen.isProtected
                    elide: Text.ElideRight
                    color: theme.color.textMuted
                    text: qsTr("Exported only packed and encrypted")
                }
                PhLabel {
                    objectName: "chosenNonCommercial"
                    Layout.fillWidth: true
                    visible: root.isAnyChosen && root.chosen.isNonCommercial
                    elide: Text.ElideRight
                    color: theme.color.textMuted
                    text: qsTr("Not for commercial use")
                }
            }
            PhComboBox {
                objectName: "variant"
                Layout.preferredWidth: 120
                Layout.preferredHeight: 24
                font.pixelSize: theme.font.size.normal
                enabled: count > 0
                model: onlineAssetsModel.variants.map(
                    each => each.name + "  " + root.sizeLabel(each.bytes))
                currentIndex: onlineAssetsModel.variant
                onActivated: index => onlineAssetsModel.variant = index
            }
            PhButton {
                objectName: "add"
                text: qsTr("Add to Project")
                enabled: onlineAssetsModel.variant >= 0 && onlineAssetsModel.fetching === ""
                onClicked: onlineAssetsModel.addToProject()
            }
        }

        RowLayout {
            Layout.fillWidth: true
            visible: onlineAssetsModel.fetching !== ""
            spacing: 6
            PhLabel {
                Layout.maximumWidth: root.width / 2
                elide: Text.ElideRight
                color: theme.color.textMuted
                text: qsTr("Fetching %1").arg(onlineAssetsModel.fetching)
            }
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 4
                radius: 2
                color: theme.color.control.background
                Rectangle {
                    width: parent.width * onlineAssetsModel.progress
                    height: parent.height
                    radius: 2
                    color: theme.color.accent
                }
            }
            PhButton {
                text: qsTr("Cancel")
                onClicked: onlineAssetsModel.cancelFetching()
            }
        }

        RowLayout {
            Layout.fillWidth: true
            PhLabel {
                Layout.fillWidth: true
                color: theme.color.textFaint
                text: onlineAssetsModel.state === "" ? ""
                      : (onlineAssetsModel.isTotalKnown ? qsTr("%1 assets")
                                                        : qsTr("%1 assets and more")).arg(onlineAssetsModel.total)
            }
            Link {
                objectName: "credit"
                visible: text !== ""
                text: onlineAssetsModel.credit
                url: onlineAssetsModel.website
            }
        }
    }
}
