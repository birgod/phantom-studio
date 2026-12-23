import QtQuick
import QtQuick.Layouts
import PhantomEditor
import "../property"

// Project and user settings.
//
// The list is grouped by storage scope first, because that is the question a
// person actually has about a setting: is this something the team shares, or
// something of mine? Sections and their rows come from reflection, so nothing
// in this file names a single setting.
Rectangle {
    id: root

    // One label column per page, so the values line up.
    readonly property PhLabelColumn labels: PhLabelColumn {
        availableWidth: body.availableWidth
        resizable: true
        chosenRatio: settingsModel.labelRatio
        onRatioChosen: ratio => settingsModel.labelRatio = ratio
    }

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
        //
        // Header, scrolling body, footer. Only the body scrolls, so the title
        // stays put and the footer button sits at the bottom of the pane
        // instead of drifting with the content.
        Rectangle {
            id: detail

            // "" for the usual reflected sections; a QML file for the ones a
            // property grid cannot express (PhMeta::SettingsPage).
            readonly property string pageSource:
                root.currentRow ? (root.currentRow.page ?? "") : ""

            Layout.fillWidth: true
            Layout.fillHeight: true
            color: theme.color.surface
            radius: theme.metric.radiusSmall

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 10
                spacing: 6

                PhLabel {
                    Layout.fillWidth: true
                    text: root.currentRow ? root.currentRow.title : ""
                    color: theme.color.textStrong
                    font.pixelSize: theme.font.size.medium
                    font.bold: true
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

                PhScrollView {
                    id: body

                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    // Without this the view sizes itself to the content and the
                    // content sizes itself to the view, and the whole column
                    // collapses to its implicit width against the left edge.
                    contentWidth: availableWidth

                    ColumnLayout {
                        width: body.availableWidth
                        spacing: 6

                        // A section that names its own page gets it here; every
                        // other one is generated from reflection, as always.
                        Loader {
                            Layout.fillWidth: true
                            // An inactive Loader keeps whatever height it last
                            // had, which would leave the page's worth of empty
                            // space above a reflected section's first row.
                            Layout.preferredHeight: active ? implicitHeight : 0
                            visible: active
                            active: detail.pageSource !== ""
                            source: detail.pageSource
                        }

                        Repeater {
                            model: detail.pageSource !== ""
                                   ? [] : settingsModel.properties

                            delegate: PropertyField {
                                Layout.fillWidth: true
                                prop: modelData
                                labelColumn: root.labels
                                revisionKey: settingsModel.revision
                                objectKey: settingsModel.currentSection
                                commit: function (name, value) {
                                    settingsModel.commit(name, value)
                                }
                                editBegin: () => settingsModel.beginEdit()
                                editEnd: () => settingsModel.endEdit()
                                commitListElementValue: (n, i, v) => settingsModel.setListElementValue(n, i, v)
                                commitListElementKey: (n, i, k) => settingsModel.setListElementKey(n, i, k)
                                commitListAppend: n => settingsModel.appendListElement(n)
                                commitListRemove: (n, i) => settingsModel.removeListElementAt(n, i)
                                commitListMove: (n, from, to) => settingsModel.moveListElement(n, from, to)
                            }
                        }

                        PhLabel {
                            Layout.fillWidth: true
                            visible: detail.pageSource === ""
                                     && settingsModel.properties.length === 0
                            color: theme.color.textFaint
                            text: qsTr("This section has no editable settings.")
                        }

                        Item { Layout.fillHeight: true }
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    // A custom page owns its own actions; there is no generated
                    // grid to reset.
                    visible: detail.pageSource === ""

                    PhButton {
                        text: qsTr("Reset to Defaults")
                        enabled: settingsModel.currentSection !== ""
                        onClicked: settingsModel.resetCurrentSection()
                    }

                    Item { Layout.fillWidth: true }
                }
            }
        }
    }

    Component.onCompleted: root.selectFirst()
}
