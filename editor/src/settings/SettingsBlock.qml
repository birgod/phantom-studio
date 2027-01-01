import QtQuick
import QtQuick.Layouts
import PhantomEditor
import "../property"

// One settings section, as a block of the page it is on: what it is called,
// whose it is, and its rows -- or the page it has of its own
// (PhMeta::SettingsPage).
Rectangle {
    id: block

    // One of settingsModel.pages' sections. While searching it has `rows`, the
    // names of the properties found, and only those are drawn.
    required property var section
    property PhLabelColumn labelColumn: null

    readonly property string name: section.name
    readonly property var wanted: section.rows ?? null
    readonly property bool hasPage: section.page !== ""
    readonly property bool shared: section.scope === "Project"

    // Read again when the model says so, not at every change of any section.
    property var rows: []
    property int revision: 0
    function read() {
        if (hasPage)
            return
        var all = settingsModel.properties(name)
        rows = wanted ? all.filter(row => wanted.indexOf(row.name) >= 0) : all
        ++revision
    }
    Component.onCompleted: read()
    Connections {
        target: settingsModel
        function onSectionChanged(section) {
            if (section === block.name)
                block.read()
        }
    }

    objectName: "block:" + name
    implicitHeight: content.implicitHeight + 20
    color: theme.color.surface
    radius: theme.metric.radiusSmall

    ColumnLayout {
        id: content
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.margins: 10
        spacing: 6

        RowLayout {
            Layout.fillWidth: true
            Layout.minimumHeight: 24
            spacing: 8

            PhLabel {
                text: block.section.title
                color: theme.color.textStrong
                font.bold: true
            }

            // Whose it is: the question a person has about a setting before
            // changing it.
            Rectangle {
                implicitWidth: scopeText.implicitWidth + 12
                implicitHeight: scopeText.implicitHeight + 4
                radius: height / 2
                color: "transparent"
                border.width: 1
                border.color: theme.color.divider

                PhLabel {
                    id: scopeText
                    anchors.centerIn: parent
                    text: block.shared ? qsTr("Shared project") : qsTr("Only you")
                    color: theme.color.textMuted
                    font.pixelSize: theme.font.size.tiny
                }
                HoverHandler { id: scopeHover }
                PhToolTip {
                    hovered: scopeHover.hovered
                    text: block.shared
                          ? qsTr("Kept with the project: everyone working on it has the same")
                          : qsTr("Kept on this machine for you, never with a project")
                }
            }

            Item { Layout.fillWidth: true }

            // A page of its own has its own actions, and a search shows a part
            // of what this would reset.
            PhToolButton {
                objectName: "reset"
                visible: !block.hasPage && block.wanted === null && block.rows.length > 0
                text: qsTr("Reset")
                implicitHeight: 22
                toolTip: qsTr("Reset these settings to their defaults")
                onClicked: settingsModel.resetSection(block.name)
            }
        }

        PhLabel {
            Layout.fillWidth: true
            visible: text !== ""
            wrapMode: Text.WordWrap
            color: theme.color.textMuted
            font.pixelSize: theme.font.size.small
            text: block.section.description
        }

        Loader {
            Layout.fillWidth: true
            visible: active
            active: block.hasPage && block.wanted === null
            source: active ? block.section.page : ""
        }

        // What is set on a page of its own is not drawn among the results.
        PhButton {
            objectName: "open"
            visible: block.hasPage && block.wanted !== null
            text: qsTr("Open %1").arg(block.section.title)
            onClicked: settingsModel.showSection(block.name)
        }

        Repeater {
            // Counted, not listed: a list would make the rows anew at every
            // edit, and take the focus from the one Tab went to.
            model: block.rows.length

            delegate: ColumnLayout {
                id: row

                required property int index

                Layout.fillWidth: true
                spacing: 0

                PropertyField {
                    id: field
                    Layout.fillWidth: true
                    prop: block.rows[row.index] ?? ({})
                    labelColumn: block.labelColumn
                    revisionKey: block.revision
                    objectKey: pName
                    commit: (n, v) => settingsModel.commit(block.name, n, v)
                    rowNow: n => settingsModel.property(block.name, n)
                    editBegin: () => settingsModel.beginEdit()
                    editEnd: () => settingsModel.endEdit()
                    commitListElementValue: (n, i, v) => settingsModel.setListElementValue(block.name, n, i, v)
                    commitListElementKey: (n, i, k) => settingsModel.setListElementKey(block.name, n, i, k)
                    commitListAppend: (n, v) => settingsModel.appendListElement(block.name, n, v)
                    commitListRemove: (n, i) => settingsModel.removeListElementAt(block.name, n, i)
                    commitListMove: (n, from, to) => settingsModel.moveListElement(block.name, n, from, to)
                }

                // Often what the search found it by. On its page it is the
                // tooltip of the name.
                PhLabel {
                    Layout.fillWidth: true
                    Layout.bottomMargin: 4
                    visible: block.wanted !== null && text !== ""
                    text: field.pMeta.description ?? ""
                    color: theme.color.textFaint
                    font.pixelSize: theme.font.size.small
                    wrapMode: Text.WordWrap
                    maximumLineCount: 3
                    elide: Text.ElideRight
                }
            }
        }

        PhLabel {
            Layout.fillWidth: true
            visible: !block.hasPage && block.rows.length === 0
            color: theme.color.textFaint
            text: qsTr("There is nothing to set here.")
        }
    }
}
