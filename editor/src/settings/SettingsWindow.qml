import QtQuick
import QtQuick.Layouts
import PhantomEditor

// Project and user settings.
//
// The pages are by what the settings are about, each with its sections stacked
// as blocks (SettingsBlock), and after them the plugins: where they are turned
// on, and a page for each that has something to set. A search goes through all
// of them and puts what it finds in the place of the page.
//
// Pages, sections and their rows come from reflection (PhSettingsModel), so
// nothing in this file names a single setting.
Rectangle {
    id: root

    // One label column for all blocks, so the values line up.
    readonly property PhLabelColumn labels: PhLabelColumn {
        // Less the blocks' own margins.
        availableWidth: body.availableWidth - 20
        resizable: true
        chosenRatio: settingsModel.labelRatio
        onRatioChosen: ratio => settingsModel.labelRatio = ratio
    }
    readonly property bool searching: settingsModel.query.trim() !== ""

    color: theme.color.background

    function clearSearch() {
        find.text = ""
        settingsModel.query = ""
    }

    // Brings a block, or a page among the results, to the top of the view. Its
    // place is known only once what is above it has its height, so it is looked
    // for again while the page settles.
    property string sought: ""
    function seek(name) {
        sought = name
        settle.restart()
        Qt.callLater(goToSought)
    }
    function goToSought() {
        if (sought === "")
            return
        for (var i = 0; i < pageList.count; ++i) {
            var page = pageList.itemAt(i)
            var target = page && page.objectName === sought ? page
                         : page ? page.blockNamed(sought) : null
            if (!target)
                continue
            var view = body.contentItem
            var y = target.mapToItem(column, 0, 0).y
            // At the top already when it is the first.
            if (target === page.firstBlock)
                y = 0
            view.contentY = Math.max(0, Math.min(y, view.contentHeight - view.height))
            return
        }
    }
    Timer {
        id: settle
        interval: 300
        onTriggered: { root.goToSought(); root.sought = "" }
    }

    Connections {
        target: settingsModel
        function onSectionAsked(section) { root.seek("block:" + section) }
        function onCurrentPageChanged() { body.contentItem.contentY = 0 }
        function onQueryChanged() {
            body.contentItem.contentY = 0
            // Left from elsewhere: to go to a section found.
            if (settingsModel.query === "")
                find.text = ""
        }
    }

    Shortcut {
        sequences: [StandardKey.Find]
        onActivated: { find.forceActiveFocus(Qt.ShortcutFocusReason); find.selectAll() }
    }
    // Only while there is a search to leave; otherwise Escape closes the window.
    Shortcut {
        sequence: "Escape"
        enabled: find.text !== ""
        onActivated: root.clearSearch()
    }

    RowLayout {
        anchors.fill: parent
        anchors.margins: 8
        spacing: 8

        // ── Pages ───────────────────────────────────────────────────────────
        Rectangle {
            Layout.preferredWidth: 200
            Layout.fillHeight: true
            color: theme.color.surface
            radius: theme.metric.radiusSmall

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 4
                spacing: 4

                PhTextField {
                    id: find
                    objectName: "search"
                    Layout.fillWidth: true
                    placeholderText: qsTr("Search settings")
                    rightPadding: 24
                    onTextChanged: if (text === "") settingsModel.query = ""
                                   else typed.restart()

                    // A search draws every row it finds, which the next letter
                    // would throw away. One letter finds nearly all there is.
                    Timer {
                        id: typed
                        interval: find.text.trim().length < 2 ? 500 : 120
                        onTriggered: settingsModel.query = find.text
                    }

                    // In one place: what it is for, then how to leave it.
                    PhIcon {
                        objectName: "searchIcon"
                        visible: find.text === ""
                        anchors.right: parent.right
                        anchors.rightMargin: 6
                        anchors.verticalCenter: parent.verticalCenter
                        name: "search"
                        color: theme.color.iconMuted
                        size: 14
                    }
                    PhToolButton {
                        objectName: "clearSearch"
                        visible: find.text !== ""
                        anchors.right: parent.right
                        anchors.rightMargin: 2
                        anchors.verticalCenter: parent.verticalCenter
                        implicitWidth: 20; implicitHeight: 20
                        iconName: "x"
                        toolTip: qsTr("Clear the search (Esc)")
                        onClicked: root.clearSearch()
                    }
                }

                PhScrollView {
                    id: nav
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    contentWidth: availableWidth

                    ColumnLayout {
                        width: nav.availableWidth
                        spacing: 1

                        Repeater {
                            model: settingsModel.pages

                            delegate: ColumnLayout {
                                id: entry

                                required property var modelData
                                required property int index

                                readonly property int found: settingsModel.found[modelData.id] ?? 0
                                readonly property bool current:
                                    !root.searching && settingsModel.currentPage === modelData.id

                                Layout.fillWidth: true
                                spacing: 1

                                PhLabel {
                                    Layout.leftMargin: 8
                                    Layout.topMargin: 12
                                    Layout.bottomMargin: 2
                                    visible: entry.modelData.ofPlugins
                                             && (entry.index === 0
                                                 || !settingsModel.pages[entry.index - 1].ofPlugins)
                                    text: qsTr("PLUGINS")
                                    color: theme.color.textFaint
                                    font.pixelSize: theme.font.size.tiny
                                    font.bold: true
                                }

                                Rectangle {
                                    objectName: "page:" + entry.modelData.id
                                    Layout.fillWidth: true
                                    implicitHeight: 26
                                    radius: theme.metric.radiusSmall
                                    color: entry.current
                                           ? theme.color.selection
                                           : (entryMouse.containsMouse ? theme.color.hover
                                                                       : "transparent")
                                    // Nothing found on it.
                                    opacity: root.searching && entry.found === 0 ? 0.4 : 1

                                    PhLabel {
                                        anchors.left: parent.left
                                        anchors.right: count.left
                                        anchors.leftMargin: 8
                                        anchors.rightMargin: 4
                                        anchors.verticalCenter: parent.verticalCenter
                                        text: entry.modelData.title
                                        color: theme.color.text
                                        elide: Text.ElideRight
                                    }

                                    PhLabel {
                                        id: count
                                        anchors.right: parent.right
                                        anchors.rightMargin: 8
                                        anchors.verticalCenter: parent.verticalCenter
                                        text: entry.found > 0 ? entry.found : ""
                                        color: theme.color.textMuted
                                        font.pixelSize: theme.font.size.small
                                    }

                                    MouseArea {
                                        id: entryMouse
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        // Among the results to the page's own;
                                        // otherwise to the page.
                                        onClicked: {
                                            if (root.searching && entry.found > 0) {
                                                root.seek("shown:" + entry.modelData.id)
                                                return
                                            }
                                            root.clearSearch()
                                            settingsModel.currentPage = entry.modelData.id
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }

        // ── The page, or what the search found ──────────────────────────────
        PhScrollView {
            id: body
            objectName: "body"

            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            // Without this the view sizes itself to the content and the
            // content sizes itself to the view, and the whole column
            // collapses to its implicit width against the left edge.
            contentWidth: availableWidth

            ColumnLayout {
                id: column
                width: body.availableWidth
                spacing: 16
                onImplicitHeightChanged: if (root.sought !== "") Qt.callLater(root.goToSought)

                Repeater {
                    id: pageList
                    model: settingsModel.shown

                    delegate: ColumnLayout {
                        id: page

                        required property var modelData

                        readonly property Item firstBlock: blocks.count > 0 ? blocks.itemAt(0) : null
                        function blockNamed(name) {
                            for (var i = 0; i < blocks.count; ++i)
                                if (blocks.itemAt(i)?.objectName === name)
                                    return blocks.itemAt(i)
                            return null
                        }

                        objectName: "shown:" + modelData.id
                        Layout.fillWidth: true
                        spacing: 8

                        PhLabel {
                            Layout.leftMargin: 2
                            Layout.topMargin: 4
                            text: page.modelData.title
                            color: theme.color.textStrong
                            font.pixelSize: theme.font.size.medium
                            font.bold: true
                        }

                        Repeater {
                            id: blocks
                            model: page.modelData.sections

                            delegate: SettingsBlock {
                                required property var modelData
                                section: modelData
                                labelColumn: root.labels
                                Layout.fillWidth: true
                            }
                        }

                        // Plugins with something to set about the same.
                        Flow {
                            Layout.fillWidth: true
                            Layout.leftMargin: 2
                            visible: page.modelData.related.length > 0
                            spacing: 10

                            PhLabel {
                                text: qsTr("Plugins with their own settings:")
                                color: theme.color.textFaint
                                font.pixelSize: theme.font.size.small
                            }
                            Repeater {
                                model: page.modelData.related
                                delegate: PhLink {
                                    required property var modelData
                                    objectName: "related:" + modelData.id
                                    text: modelData.title
                                    url: modelData.id
                                    font.pixelSize: theme.font.size.small
                                    onOpened: id => settingsModel.currentPage = id
                                }
                            }
                        }
                    }
                }

                PhLabel {
                    objectName: "nothingFound"
                    Layout.fillWidth: true
                    Layout.topMargin: 24
                    visible: root.searching && settingsModel.shown.length === 0
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.WordWrap
                    color: theme.color.textFaint
                    text: qsTr("No setting matches “%1”.").arg(settingsModel.query.trim())
                }
            }
        }
    }
}
