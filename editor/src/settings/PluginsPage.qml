import QtQuick
import QtQuick.Layouts
import PhantomEditor

// The Manage Plugins page of the settings.
//
// Named by PhPluginSettings through PhMeta::SettingsPage, because a list of
// plugins is not a property grid: what a person needs here is the version, the
// state and -- above all -- the reason a plugin is not running. Every row comes
// from PhPluginServer's readonly PhPluginInfo; nothing is spelled out here.
//
// Two tabs: the plugins that are here, and where more come from. What a plugin
// has to set is on a page of its own, which its row leads to.
ColumnLayout {
    id: root

    spacing: 8

    property bool getting: false

    // Filter kept deliberately simple: id, name and category, matched as typed.
    property string filter: ""

    readonly property var rows: root.matching(pluginModel.plugins)
    // What the release offers, under the same filter.
    readonly property var offers: root.matching(pluginModel.available)

    function matching(all) {
        var out = []
        var needle = root.filter.toLowerCase()
        for (var i = 0; i < all.length; ++i) {
            var plugin = all[i]
            if (needle !== ""
                && plugin.name.toLowerCase().indexOf(needle) < 0
                && plugin.id.toLowerCase().indexOf(needle) < 0
                && plugin.category.toLowerCase().indexOf(needle) < 0)
                continue
            out.push(plugin)
        }
        return out
    }

    function isPluginFile(url) {
        return String(url).toLowerCase().endsWith(".phplugin")
    }

    function megabytes(bytes) {
        return (bytes / (1024 * 1024)).toFixed(1) + " MB"
    }

    // The page with a plugin's settings, or "" for one that has none (now).
    function settingsPageOf(id) {
        var page = settingsModel.pages.find(each => each.plugin === id)
        return page ? page.id : ""
    }

    // The list lives on the release, so it is read when it is asked for.
    onGettingChanged: if (getting && pluginModel.catalogState === "")
                          pluginModel.fetchAvailable()

    function stateColor(plugin) {
        switch (plugin.state) {
        case "Active":       return theme.color.success
        case "Loaded":       return theme.color.textMuted
        case "Disabled":     return theme.color.textFaint
        case "Incompatible":
        case "Failed":       return theme.color.error
        // Unsupported and Unresolved: nothing is broken, this build just
        // cannot run it.
        default:             return theme.color.warning
        }
    }

    // ── A change that takes effect as the project opens again ───────────────
    // What is open may be made of a plugin's code, so one turned off goes when
    // nothing of the project is left: as it is opened again.
    Rectangle {
        Layout.fillWidth: true
        visible: pluginModel.reopenRequired && pluginModel.projectOpen
        implicitHeight: reopenRow.implicitHeight + 12
        radius: theme.metric.radiusSmall
        color: theme.color.hover

        RowLayout {
            id: reopenRow
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            anchors.margins: 6
            spacing: 8

            PhLabel {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                color: theme.color.textStrong
                text: qsTr("The plugins turned off are unloaded when the "
                         + "project is opened again.")
            }

            PhButton {
                text: qsTr("Reopen Project")
                onClicked: editor.reopenProject()
            }
        }
    }

    // ── A change that cannot take effect until the next start ───────────────
    Rectangle {
        Layout.fillWidth: true
        visible: pluginModel.restartRequired
        implicitHeight: restartText.implicitHeight + 12
        radius: theme.metric.radiusSmall
        color: theme.color.hover

        PhLabel {
            id: restartText
            anchors.fill: parent
            anchors.margins: 6
            wrapMode: Text.WordWrap
            color: theme.color.textStrong
            text: qsTr("Restart to finish applying these changes. A scripting "
                     + "runtime cannot leave a running session, and a new "
                     + "version of a plugin replaces the old one as it starts.")
        }
    }

    Rectangle {
        Layout.fillWidth: true
        visible: !pluginModel.projectOpen
        implicitHeight: noProjectText.implicitHeight + 12
        radius: theme.metric.radiusSmall
        color: theme.color.hover

        PhLabel {
            id: noProjectText
            anchors.fill: parent
            anchors.margins: 6
            wrapMode: Text.WordWrap
            color: theme.color.textMuted
            text: qsTr("Open a project to choose the plugins it uses. What "
                     + "this machine keeps off can be set here either way.")
        }
    }

    // ── The outcome of the last install ─────────────────────────────────────
    Rectangle {
        Layout.fillWidth: true
        visible: pluginModel.installMessage !== ""
        implicitHeight: installText.implicitHeight + 12
        radius: theme.metric.radiusSmall
        color: theme.color.hover

        PhLabel {
            id: installText
            anchors.fill: parent
            anchors.margins: 6
            wrapMode: Text.WordWrap
            color: pluginModel.installFailed ? theme.color.error
                                             : theme.color.textStrong
            text: pluginModel.installMessage
        }
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: 4

        PhToolButton {
            objectName: "installedTab"
            text: qsTr("Installed")
            checkable: true
            autoExclusive: true
            checked: true
            implicitHeight: 24
        }
        PhToolButton {
            objectName: "getTab"
            text: qsTr("Get Plugins")
            checkable: true
            autoExclusive: true
            implicitHeight: 24
            onCheckedChanged: root.getting = checked
        }

        PhTextField {
            Layout.fillWidth: true
            Layout.leftMargin: 8
            placeholderText: qsTr("Filter plugins")
            rightPadding: 24
            onTextChanged: root.filter = text

            PhIcon {
                anchors.right: parent.right
                anchors.rightMargin: 6
                anchors.verticalCenter: parent.verticalCenter
                name: "search"
                color: theme.color.iconMuted
                size: 14
            }
        }
    }

    Repeater {
        model: root.getting ? [] : root.rows

        delegate: Rectangle {
            id: row

            required property var modelData
            required property int index

            property bool expanded: false

            Layout.fillWidth: true
            implicitHeight: rowLayout.implicitHeight + 12
            radius: theme.metric.radiusSmall
            color: rowHover.containsMouse || row.expanded ? theme.color.hover
                                                          : "transparent"

            MouseArea {
                id: rowHover
                anchors.fill: parent
                hoverEnabled: true
                onClicked: row.expanded = !row.expanded
            }

            ColumnLayout {
                id: rowLayout
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: 6
                spacing: 2

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8

                    Image {
                        visible: row.modelData.icon !== ""
                        source: row.modelData.icon
                        sourceSize.width: 20
                        sourceSize.height: 20
                        fillMode: Image.PreserveAspectFit
                    }

                    PhLabel {
                        text: row.modelData.name
                        color: theme.color.textStrong
                        font.bold: true
                    }

                    PhLabel {
                        text: row.modelData.version
                        color: theme.color.textFaint
                        font.pixelSize: theme.font.size.small
                    }

                    PhLabel {
                        visible: row.modelData.state !== "Active"
                        text: row.modelData.state
                        color: root.stateColor(row.modelData)
                        font.pixelSize: theme.font.size.small
                    }

                    PhLabel {
                        visible: row.modelData.keptOffHere
                        text: qsTr("kept off here")
                        color: theme.color.textFaint
                        font.pixelSize: theme.font.size.tiny
                    }

                    Item { Layout.fillWidth: true }

                    // Held back because the process died loading it. Offered
                    // here rather than retried automatically: the same crash
                    // twice in a row helps nobody.
                    PhButton {
                        visible: row.modelData.quarantined
                        text: qsTr("Try again")
                        onClicked: pluginModel.clearQuarantine(row.modelData.id)
                    }

                    PhToolButton {
                        objectName: "settingsOf:" + row.modelData.id
                        readonly property string page: root.settingsPageOf(row.modelData.id)
                        visible: page !== ""
                        text: qsTr("Settings")
                        implicitHeight: 22
                        toolTip: qsTr("What %1 has to set").arg(row.modelData.name)
                        onClicked: settingsModel.currentPage = page
                    }

                    // Whether the project uses it. One a plugin it uses needs
                    // comes with that one, so it is not the project's to turn
                    // off.
                    PhBoolField {
                        checked: row.modelData.enabled
                        enabled: pluginModel.projectOpen
                                 && row.modelData.neededBy.length === 0
                        onToggled: pluginModel.setEnabled(row.modelData.id,
                                                          checked)
                    }
                }

                PhLabel {
                    Layout.fillWidth: true
                    visible: row.modelData.neededBy.length > 0
                    text: qsTr("Used because %1 needs it")
                          .arg(row.modelData.neededBy.join(", "))
                    color: theme.color.textMuted
                    font.pixelSize: theme.font.size.small
                    wrapMode: Text.WordWrap
                }

                PhLabel {
                    Layout.fillWidth: true
                    visible: row.modelData.reopenRequired
                             || row.modelData.restartRequired
                    text: row.modelData.reopenRequired
                          ? qsTr("Turned off: unloaded when the project is opened again")
                          : row.modelData.enabled
                            ? qsTr("A new version takes its place on the next start")
                            : qsTr("Turned off: runs until the next start")
                    color: theme.color.warning
                    font.pixelSize: theme.font.size.small
                    wrapMode: Text.WordWrap
                }

                PhLabel {
                    Layout.fillWidth: true
                    visible: row.modelData.enabled
                             && !row.modelData.versionFits
                    text: qsTr("The project needs %1")
                          .arg(row.modelData.projectVersion)
                    color: theme.color.warning
                    font.pixelSize: theme.font.size.small
                    wrapMode: Text.WordWrap
                }

                // The reason, when there is one. This is the whole point of the
                // page: a plugin never fails silently.
                PhLabel {
                    Layout.fillWidth: true
                    visible: row.modelData.statusMessage !== ""
                             && row.modelData.state !== "Disabled"
                    text: row.modelData.statusMessage
                    color: root.stateColor(row.modelData)
                    font.pixelSize: theme.font.size.small
                    wrapMode: Text.WordWrap
                }

                PhLabel {
                    Layout.fillWidth: true
                    visible: row.modelData.description !== ""
                    text: row.modelData.description
                    color: theme.color.textMuted
                    font.pixelSize: theme.font.size.small
                    wrapMode: Text.WordWrap
                    elide: row.expanded ? Text.ElideNone : Text.ElideRight
                    maximumLineCount: row.expanded ? 100 : 1
                }

                // ── Details ────────────────────────────────────────────────
                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.topMargin: 4
                    visible: row.expanded
                    spacing: 2

                    PhLabel {
                        visible: row.modelData.author !== ""
                        text: qsTr("Author: ") + row.modelData.author
                        color: theme.color.textFaint
                        font.pixelSize: theme.font.size.small
                    }

                    PhLabel {
                        visible: row.modelData.depends.length > 0
                        text: qsTr("Requires: ")
                              + row.modelData.depends.join(", ")
                        color: theme.color.textFaint
                        font.pixelSize: theme.font.size.small
                    }

                    // Everything the bundle carries, derived when it was made:
                    // one line, wrapped, as a plugin can carry dozens. The
                    // texts are in Help > About > Licenses.
                    PhLabel {
                        Layout.fillWidth: true
                        visible: row.modelData.licenses.length > 0
                        text: qsTr("Licenses: ")
                              + row.modelData.licenses.map(function (license) {
                                  return license.spdx !== ""
                                         ? license.name + " (" + license.spdx + ")"
                                         : license.name
                              }).join(", ")
                        color: theme.color.textFaint
                        font.pixelSize: theme.font.size.small
                        wrapMode: Text.WordWrap
                    }

                    // Derived from the type registry as the plugin loaded, so
                    // this is what it really contributes -- and what a scene
                    // using one of these types depends on.
                    PhLabel {
                        Layout.fillWidth: true
                        visible: row.modelData.providedTypes.length > 0
                        text: qsTr("Provides: ")
                              + row.modelData.providedTypes.join(", ")
                        color: theme.color.textFaint
                        font.pixelSize: theme.font.size.small
                        wrapMode: Text.WordWrap
                    }

                    PhLabel {
                        Layout.fillWidth: true
                        text: row.modelData.bundleDir
                        color: theme.color.textFaint
                        font.pixelSize: theme.font.size.tiny
                        elide: Text.ElideMiddle
                    }

                    RowLayout {
                        Layout.topMargin: 4
                        visible: pluginModel.projectOpen && row.modelData.enabled
                        spacing: 6

                        PhLabel {
                            text: qsTr("Version the project needs")
                            color: theme.color.textMuted
                            font.pixelSize: theme.font.size.small
                        }

                        PhTextField {
                            Layout.preferredWidth: 160
                            placeholderText: qsTr("Any, or >=%1")
                                             .arg(row.modelData.version)
                            text: row.modelData.projectVersion
                            onEditingFinished: pluginModel.setProjectVersion(
                                                   row.modelData.id, text)
                        }
                    }

                    RowLayout {
                        Layout.topMargin: 4
                        spacing: 6

                        PhLabel {
                            text: qsTr("On this machine")
                            color: theme.color.textMuted
                            font.pixelSize: theme.font.size.small
                        }

                        // For hardware or a toolchain this machine does not
                        // have: the project keeps using it everywhere else.
                        PhButton {
                            text: row.modelData.keptOffHere
                                  ? qsTr("Allow on this machine")
                                  : qsTr("Keep off on this machine")
                            onClicked: pluginModel.setKeptOffHere(
                                           row.modelData.id,
                                           !row.modelData.keptOffHere)
                        }
                    }
                }
            }
        }
    }

    PhLabel {
        Layout.fillWidth: true
        visible: !root.getting && root.rows.length === 0
        color: theme.color.textFaint
        text: pluginModel.plugins.length === 0
              ? qsTr("No plugins found.")
              : qsTr("No plugin matches the search.")
    }

    // ── What the release offers ─────────────────────────────────────────────
    RowLayout {
        Layout.fillWidth: true
        visible: root.getting
        spacing: 8

        PhLabel {
            text: pluginModel.catalogState === "loading"
                  ? qsTr("Reading the release…")
                  : qsTr("Plugins released with this version")
            color: theme.color.textFaint
            font.pixelSize: theme.font.size.small
        }

        Item { Layout.fillWidth: true }

        PhButton {
            text: qsTr("Refresh")
            enabled: pluginModel.catalogState !== "loading"
            onClicked: pluginModel.fetchAvailable()
        }
    }

    // Why there is no list, or -- with one -- why it is not offered.
    PhLabel {
        Layout.fillWidth: true
        visible: root.getting && pluginModel.catalogMessage !== ""
                 && pluginModel.catalogState !== "loading"
        text: pluginModel.catalogMessage
        color: pluginModel.catalogState === "failed" || !pluginModel.catalogSameBuild
               ? theme.color.warning : theme.color.textMuted
        font.pixelSize: theme.font.size.small
        wrapMode: Text.WordWrap
    }

    Repeater {
        model: root.getting ? root.offers : []

        delegate: Rectangle {
            id: offer

            required property var modelData

            readonly property bool current:
                modelData.installedVersion === modelData.version
            readonly property bool downloading:
                pluginModel.installing === modelData.id

            Layout.fillWidth: true
            implicitHeight: offerLayout.implicitHeight + 12
            radius: theme.metric.radiusSmall
            color: offerHover.hovered ? theme.color.hover : "transparent"

            HoverHandler { id: offerHover }

            ColumnLayout {
                id: offerLayout
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: 6
                spacing: 2

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8

                    PhLabel {
                        text: offer.modelData.name
                        color: theme.color.textStrong
                        font.bold: true
                    }

                    PhLabel {
                        text: offer.modelData.version
                        color: theme.color.textFaint
                        font.pixelSize: theme.font.size.small
                    }

                    PhLabel {
                        text: root.megabytes(offer.modelData.size)
                        color: theme.color.textFaint
                        font.pixelSize: theme.font.size.tiny
                    }

                    Item { Layout.fillWidth: true }

                    PhLabel {
                        visible: offer.current && !offer.downloading
                        text: qsTr("Installed")
                        color: theme.color.success
                        font.pixelSize: theme.font.size.small
                    }

                    PhLabel {
                        visible: offer.downloading
                        text: pluginModel.installProgress < 0
                              ? qsTr("Downloading…")
                              : qsTr("Downloading %1%").arg(
                                    Math.round(pluginModel.installProgress * 100))
                        color: theme.color.textMuted
                        font.pixelSize: theme.font.size.small
                    }

                    PhButton {
                        visible: offer.downloading
                        text: qsTr("Cancel")
                        onClicked: pluginModel.cancelInstall()
                    }

                    PhButton {
                        visible: !offer.current && !offer.downloading
                        text: offer.modelData.installedVersion === ""
                              ? qsTr("Install") : qsTr("Update")
                        enabled: pluginModel.catalogSameBuild
                                 && pluginModel.installing === ""
                        onClicked: pluginModel.installAvailable(offer.modelData.id)
                    }
                }

                PhLabel {
                    Layout.fillWidth: true
                    visible: offer.modelData.description !== ""
                    text: offer.modelData.description
                    color: theme.color.textMuted
                    font.pixelSize: theme.font.size.small
                    wrapMode: Text.WordWrap
                }
            }
        }
    }

    PhLabel {
        Layout.fillWidth: true
        visible: root.getting && pluginModel.catalogState === "ready"
                 && root.offers.length === 0
        color: theme.color.textFaint
        text: pluginModel.available.length === 0
              ? qsTr("The release offers no plugins for this platform.")
              : qsTr("No plugin matches the search.")
    }

    // ── A .phplugin from disk ───────────────────────────────────────────────
    Item {
        Layout.fillWidth: true
        Layout.topMargin: 8
        visible: root.getting
        implicitHeight: fileRow.implicitHeight + 24

        Rectangle {
            anchors.fill: parent
            radius: theme.metric.radiusSmall
            color: "transparent"
            border.width: 1
            border.color: theme.color.divider
        }

        RowLayout {
            id: fileRow
            anchors.centerIn: parent
            spacing: 8

            PhLabel {
                text: qsTr("Drop a .phplugin here, or")
                color: theme.color.textMuted
            }

            PhButton {
                text: qsTr("Choose File…")
                enabled: pluginModel.installing === ""
                onClicked: {
                    var path = editor.pickPath("open", qsTr("Install Plugin"),
                                               qsTr("Plugins (*.phplugin)"))
                    if (path !== "")
                        pluginModel.installFile(path)
                }
            }
        }

        PhDropZone {
            anchors.fill: parent
            keys: ["text/uri-list"]
            radius: theme.metric.radiusSmall
            acceptText: qsTr("Install")
            rejectText: qsTr("Not a .phplugin")
            accepts: (descriptor, drag) => drag !== null && drag.hasUrls
                                           && drag.urls.length === 1
                                           && root.isPluginFile(drag.urls[0])
                                           && pluginModel.installing === ""
            onItemDropped: (descriptor, drop) =>
                pluginModel.installFile(String(drop.urls[0]))
        }
    }
}
