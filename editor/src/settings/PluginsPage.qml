import QtQuick
import QtQuick.Layouts
import "../common/controls"

// The Plugins settings section.
//
// Named by PhPluginSettings through PhMeta::SettingsPage, because a list of
// plugins is not a property grid: what a person needs here is the version, the
// state and -- above all -- the reason a plugin is not running. Every row comes
// from PhPluginServer's readonly PhPluginInfo; nothing is spelled out here.
ColumnLayout {
    id: root

    spacing: 8

    // Filter kept deliberately simple: id, name and category, matched as typed.
    property string filter: ""

    readonly property var rows: {
        var out = []
        var all = pluginModel.plugins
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
            text: qsTr("Restart to finish applying these changes. A plugin "
                     + "already loaded cannot be withdrawn from a running "
                     + "session.")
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
            text: qsTr("Open a project to change which plugins it loads. "
                     + "Per-machine overrides can be set here either way.")
        }
    }

    PhTextField {
        Layout.fillWidth: true
        placeholderText: qsTr("Filter plugins")
        onTextChanged: root.filter = text
    }

    Repeater {
        model: root.rows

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
                        visible: row.modelData.locallyOverridden
                        text: qsTr("this machine")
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

                    PhBoolField {
                        checked: row.modelData.enabled
                        enabled: pluginModel.projectOpen
                        onToggled: pluginModel.setEnabled(row.modelData.id,
                                                          checked)
                    }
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

                    Repeater {
                        model: row.modelData.licenses
                        delegate: PhLabel {
                            required property var modelData
                            text: qsTr("License: ") + modelData.name
                                  + (modelData.spdx !== ""
                                     ? " (" + modelData.spdx + ")" : "")
                            color: theme.color.textFaint
                            font.pixelSize: theme.font.size.small
                        }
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
                        spacing: 6

                        PhLabel {
                            text: qsTr("On this machine")
                            color: theme.color.textMuted
                            font.pixelSize: theme.font.size.small
                        }

                        PhButton {
                            text: qsTr("Follow project")
                            enabled: row.modelData.locallyOverridden
                            onClicked: pluginModel.setLocalOverride(
                                           row.modelData.id, 0)
                        }

                        PhButton {
                            text: qsTr("Force off")
                            onClicked: pluginModel.setLocalOverride(
                                           row.modelData.id, -1)
                        }

                        PhButton {
                            text: qsTr("Force on")
                            onClicked: pluginModel.setLocalOverride(
                                           row.modelData.id, 1)
                        }
                    }
                }
            }
        }
    }

    PhLabel {
        Layout.fillWidth: true
        visible: root.rows.length === 0
        color: theme.color.textFaint
        text: pluginModel.plugins.length === 0
              ? qsTr("No plugins found.")
              : qsTr("No plugin matches the filter.")
    }
}
