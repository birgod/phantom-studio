import QtQuick
import QtQuick.Layouts
import "../common/controls"
import "../property"

// Project and user settings.
//
// The list is grouped by storage scope first, because that is the question a
// person actually has about a setting: is this something the team shares, or
// something of mine? Sections and their rows come from reflection, so nothing
// in this file names a single setting.
Rectangle {
    id: root

    color: theme.color.background

    // [{header, title, name, ...}] -- scope headings, category headings and
    // section rows flattened into one list so a single Repeater draws it.
    readonly property var sectionRows: {
        var rows = []
        var all = settingsModel.sections
        var scopes = [
            { id: "Project", title: qsTr("Project"),
              note: qsTr("shared with everyone working on this project") },
            { id: "User", title: qsTr("Preferences"),
              note: qsTr("yours only, never committed") }
        ]

        for (var s = 0; s < scopes.length; ++s) {
            var inScope = []
            for (var i = 0; i < all.length; ++i)
                if (all[i].scope === scopes[s].id)
                    inScope.push(all[i])
            if (inScope.length === 0)
                continue

            inScope.sort(function (a, b) {
                if (a.category !== b.category)
                    return a.category < b.category ? -1 : 1
                return a.title < b.title ? -1 : 1
            })

            rows.push({ kind: "scope", title: scopes[s].title,
                        note: scopes[s].note })
            var lastCategory = ""
            for (var k = 0; k < inScope.length; ++k) {
                if (inScope[k].category !== lastCategory) {
                    lastCategory = inScope[k].category
                    rows.push({ kind: "category", title: lastCategory })
                }
                rows.push({ kind: "section", title: inScope[k].title,
                            name: inScope[k].name })
            }
        }
        return rows
    }

    readonly property var currentRow: {
        var all = settingsModel.sections
        for (var i = 0; i < all.length; ++i)
            if (all[i].name === settingsModel.currentSection)
                return all[i]
        return null
    }

    function selectFirst() {
        for (var i = 0; i < sectionRows.length; ++i)
            if (sectionRows[i].kind === "section") {
                settingsModel.currentSection = sectionRows[i].name
                return
            }
    }

    RowLayout {
        anchors.fill: parent
        anchors.margins: 8
        spacing: 8

        // ── Sections ────────────────────────────────────────────────────────
        Rectangle {
            Layout.preferredWidth: 210
            Layout.fillHeight: true
            color: theme.color.surface
            radius: theme.metric.radiusSmall

            PhScrollView {
                anchors.fill: parent
                anchors.margins: 4
                clip: true

                ColumnLayout {
                    width: parent.width
                    spacing: 1

                    Repeater {
                        model: root.sectionRows

                        delegate: Item {
                            Layout.fillWidth: true
                            implicitHeight: modelData.kind === "scope"
                                            ? (index === 0 ? 30 : 40)
                                            : (modelData.kind === "category" ? 22 : 26)

                            ColumnLayout {
                                visible: modelData.kind === "scope"
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.bottom: parent.bottom
                                anchors.leftMargin: 6
                                spacing: 0

                                PhLabel {
                                    text: modelData.title
                                    color: theme.color.textStrong
                                    font.bold: true
                                }
                                PhLabel {
                                    Layout.fillWidth: true
                                    text: modelData.note ?? ""
                                    color: theme.color.textFaint
                                    font.pixelSize: theme.font.size.tiny
                                    elide: Text.ElideRight
                                }
                            }

                            PhLabel {
                                visible: modelData.kind === "category"
                                anchors.left: parent.left
                                anchors.leftMargin: 10
                                anchors.verticalCenter: parent.verticalCenter
                                text: modelData.title
                                color: theme.color.textFaint
                                font.pixelSize: theme.font.size.small
                            }

                            Rectangle {
                                visible: modelData.kind === "section"
                                anchors.fill: parent
                                radius: theme.metric.radiusSmall
                                color: settingsModel.currentSection === modelData.name
                                       ? theme.color.selection
                                       : (rowMouse.containsMouse ? theme.color.hover
                                                                 : "transparent")

                                PhLabel {
                                    anchors.left: parent.left
                                    anchors.leftMargin: 20
                                    anchors.verticalCenter: parent.verticalCenter
                                    text: modelData.title
                                    color: theme.color.text
                                }

                                MouseArea {
                                    id: rowMouse
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    onClicked: settingsModel.currentSection = modelData.name
                                }
                            }
                        }
                    }

                    Item { Layout.fillHeight: true }
                }
            }
        }

        // ── The selected section ────────────────────────────────────────────
        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            color: theme.color.surface
            radius: theme.metric.radiusSmall

            PhScrollView {
                anchors.fill: parent
                anchors.margins: 10
                clip: true

                ColumnLayout {
                    width: parent.width
                    spacing: 6

                    RowLayout {
                        Layout.fillWidth: true

                        PhLabel {
                            text: root.currentRow ? root.currentRow.title : ""
                            color: theme.color.textStrong
                            font.pixelSize: theme.font.size.medium
                            font.bold: true
                        }

                        Item { Layout.fillWidth: true }

                        PhButton {
                            text: qsTr("Reset to Defaults")
                            enabled: settingsModel.currentSection !== ""
                            onClicked: settingsModel.resetCurrentSection()
                        }
                    }

                    PhLabel {
                        Layout.fillWidth: true
                        visible: text !== ""
                        wrapMode: Text.WordWrap
                        color: theme.color.textMuted
                        font.pixelSize: theme.font.size.small
                        text: root.currentRow ? (root.currentRow.description ?? "") : ""
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: 1
                        color: theme.color.divider
                    }

                    Repeater {
                        model: settingsModel.properties

                        delegate: PropertyField {
                            Layout.fillWidth: true
                            prop: modelData
                            revisionKey: settingsModel.revision
                            objectKey: settingsModel.currentSection
                            commit: function (name, value) {
                                settingsModel.commit(name, value)
                            }
                        }
                    }

                    PhLabel {
                        Layout.fillWidth: true
                        visible: settingsModel.properties.length === 0
                        color: theme.color.textFaint
                        text: qsTr("This section has no editable settings.")
                    }

                    Item { Layout.fillHeight: true }
                }
            }
        }
    }

    Component.onCompleted: root.selectFirst()
}
