import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../common/controls"

// One row of the conversation: a message, a tool call, or a note.
Item {
    id: entry

    required property int index
    required property string kind
    required property string text
    required property string markdown
    required property var context
    required property var attachments
    required property string toolId
    required property string toolName
    required property string toolSummary
    required property string toolArgs
    required property string toolResult
    required property string toolStatus
    required property bool awaitingApproval

    readonly property int gutter: 12
    implicitHeight: loader.item ? loader.item.implicitHeight : 0

    Loader {
        id: loader
        x: entry.gutter
        width: entry.width - 2 * entry.gutter
        sourceComponent: entry.kind === "user" ? userMessage
                       : entry.kind === "assistant" ? assistantMessage
                       : entry.kind === "tool" || entry.kind === "retrieval" ? toolCard
                       : entry.kind === "error" ? errorMessage
                       : notice
    }

    component Icon: Image {
        property string name
        property color tint: theme.color.icon
        width: 14; height: 14
        sourceSize.width: 14; sourceSize.height: 14
        source: "image://phicon/" + name + "?color=" + encodeURIComponent(tint)
    }

    component MessageText: TextEdit {
        readOnly: true
        selectByMouse: true
        persistentSelection: true
        wrapMode: TextEdit.Wrap
        color: theme.color.textStrong
        selectionColor: theme.color.selection
        selectedTextColor: theme.color.selectionText
        font.pixelSize: theme.font.size.medium
        onLinkActivated: link => agentModel.openLink(link)
        HoverHandler {
            cursorShape: parent.hoveredLink.length > 0 ? Qt.PointingHandCursor : Qt.IBeamCursor
        }
    }

    component CodeText: TextEdit {
        readOnly: true
        selectByMouse: true
        wrapMode: TextEdit.WrapAnywhere
        textFormat: TextEdit.PlainText
        color: theme.color.textMuted
        selectionColor: theme.color.selection
        font.family: theme.font.mono
        font.pixelSize: theme.font.size.small
    }

    component Chip: Rectangle {
        id: chip
        property string label
        property string icon: "at"
        implicitWidth: chipRow.implicitWidth + 12
        implicitHeight: 20
        radius: theme.metric.radiusLarge
        color: theme.color.surfaceAlt
        border.color: theme.color.borderSubtle
        Row {
            id: chipRow
            anchors.centerIn: parent
            spacing: 4
            Icon { name: chip.icon; tint: theme.color.iconMuted; width: 12; height: 12; anchors.verticalCenter: parent.verticalCenter }
            PhLabel {
                text: chip.label
                color: theme.color.textMuted
                font.pixelSize: theme.font.size.small
                anchors.verticalCenter: parent.verticalCenter
            }
        }
    }

    Component {
        id: userMessage

        Item {
            implicitHeight: bubble.height

            Rectangle {
                id: bubble
                anchors.right: parent.right
                width: Math.min(parent.width * 0.85,
                                Math.max(chips.implicitWidth, userText.implicitWidth) + 20)
                height: column.implicitHeight + 16
                radius: theme.metric.radiusLarge
                color: theme.color.surfaceRaised

                Column {
                    id: column
                    anchors.fill: parent
                    anchors.margins: 8
                    anchors.leftMargin: 10
                    anchors.rightMargin: 10
                    spacing: 6

                    Flow {
                        id: chips
                        visible: entry.context.length > 0 || entry.attachments.length > 0
                        width: parent.width
                        spacing: 4
                        Repeater {
                            model: entry.context
                            Chip {
                                required property var modelData
                                label: modelData.name + (modelData.type ? " · " + modelData.type : "")
                            }
                        }
                        Repeater {
                            model: entry.attachments
                            Chip {
                                required property var modelData
                                icon: modelData.kind === "image" ? "photo"
                                    : modelData.kind === "asset" ? "package" : "file-text"
                                label: modelData.name
                            }
                        }
                    }

                    MessageText {
                        id: userText
                        width: parent.width
                        textFormat: TextEdit.PlainText
                        text: entry.text
                    }
                }
            }
        }
    }

    Component {
        id: assistantMessage

        Item {
            implicitHeight: body.implicitHeight
            HoverHandler { id: hover }

            MessageText {
                id: body
                width: parent.width - 26
                textFormat: TextEdit.MarkdownText
                text: entry.markdown
            }

            PhToolButton {
                visible: hover.hovered
                anchors.right: parent.right
                anchors.top: parent.top
                implicitWidth: 22; implicitHeight: 22
                ToolTip.visible: hovered
                ToolTip.text: "Copy"
                contentItem: Icon { name: "copy"; fillMode: Image.Pad }
                onClicked: agentModel.copyText(entry.text)
            }
        }
    }

    Component {
        id: toolCard

        Rectangle {
            id: card
            property bool expanded: entry.awaitingApproval
            readonly property bool isRetrieval: entry.kind === "retrieval"

            implicitHeight: cardColumn.implicitHeight
            radius: theme.metric.radiusLarge
            color: theme.color.surfaceAlt
            border.color: entry.awaitingApproval ? theme.color.banner.warningBorder : theme.color.borderSubtle
            clip: true

            Column {
                id: cardColumn
                width: parent.width

                // Header: status, tool, what it acts on
                Item {
                    width: parent.width
                    height: 28

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 8
                        anchors.rightMargin: 6
                        spacing: 6

                        Item {
                            Layout.preferredWidth: 14
                            Layout.preferredHeight: 14
                            PhBusyIndicator {
                                anchors.fill: parent
                                running: entry.toolStatus === "running" && !entry.awaitingApproval && !card.isRetrieval
                                visible: running
                            }
                            Icon {
                                visible: card.isRetrieval || entry.toolStatus !== "running" || entry.awaitingApproval
                                name: card.isRetrieval ? "file-text"
                                    : entry.awaitingApproval ? "alert-triangle"
                                    : entry.toolStatus === "succeeded" ? "check" : "x"
                                tint: card.isRetrieval ? theme.color.icon
                                    : entry.awaitingApproval ? theme.color.warning
                                    : entry.toolStatus === "succeeded" ? theme.color.success : theme.color.errorSoft
                            }
                        }

                        PhLabel {
                            text: card.isRetrieval ? "Retrieved context" : entry.toolName
                            font.family: card.isRetrieval ? theme.font.family : theme.font.mono
                            font.pixelSize: theme.font.size.normal
                            color: theme.color.text
                        }

                        PhLabel {
                            Layout.fillWidth: true
                            text: entry.toolSummary
                            elide: Text.ElideRight
                            color: theme.color.textSubtle
                            font.pixelSize: theme.font.size.small
                        }

                        Icon {
                            name: card.expanded ? "chevron-down" : "chevron-right"
                            tint: theme.color.iconMuted
                        }
                    }

                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: card.expanded = !card.expanded
                    }
                }

                // Details
                Column {
                    visible: card.expanded
                    width: parent.width
                    padding: 8
                    topPadding: 0
                    spacing: 6

                    PhLabel {
                        visible: entry.toolArgs.length > 0
                        text: "Input"
                        color: theme.color.textFaint
                        font.pixelSize: theme.font.size.small
                    }
                    CodeText {
                        visible: entry.toolArgs.length > 0
                        width: parent.width - 16
                        text: entry.toolArgs
                    }
                    PhLabel {
                        visible: entry.toolResult.length > 0 && !card.isRetrieval
                        text: entry.toolStatus === "failed" ? "Error" : "Result"
                        color: theme.color.textFaint
                        font.pixelSize: theme.font.size.small
                    }
                    CodeText {
                        visible: entry.toolResult.length > 0
                        width: parent.width - 16
                        text: entry.toolResult
                        color: entry.toolStatus === "failed" ? theme.color.errorSoft : theme.color.textMuted
                    }
                }

                // Approval
                Rectangle {
                    visible: entry.awaitingApproval
                    width: parent.width
                    height: approvalRow.implicitHeight + 16
                    color: theme.color.banner.warningBackground

                    RowLayout {
                        id: approvalRow
                        anchors.fill: parent
                        anchors.margins: 8
                        spacing: 6

                        PhLabel {
                            Layout.fillWidth: true
                            text: "Allow this tool to run?"
                            wrapMode: Text.Wrap
                            color: theme.color.banner.warningText
                        }
                        PhButton {
                            text: "Deny"
                            onClicked: agentModel.reject(entry.toolId)
                        }
                        PhButton {
                            text: "Always allow"
                            ToolTip.visible: hovered
                            ToolTip.text: "Allow " + entry.toolName + " for the rest of this session"
                            onClicked: agentModel.approve(entry.toolId, true)
                        }
                        PhButton {
                            text: "Allow"
                            highlighted: true
                            onClicked: agentModel.approve(entry.toolId, false)
                        }
                    }
                }
            }
        }
    }

    Component {
        id: errorMessage

        RowLayout {
            spacing: 6
            Icon {
                Layout.alignment: Qt.AlignTop
                Layout.topMargin: 2
                name: "alert-triangle"
                tint: theme.color.errorSoft
            }
            MessageText {
                Layout.fillWidth: true
                textFormat: TextEdit.PlainText
                text: entry.text
                color: theme.color.errorSoft
            }
            PhToolButton {
                Layout.alignment: Qt.AlignTop
                implicitWidth: 22; implicitHeight: 22
                ToolTip.visible: hovered
                ToolTip.text: "Copy"
                contentItem: Icon { name: "copy"; fillMode: Image.Pad }
                onClicked: agentModel.copyText(entry.text)
            }
        }
    }

    Component {
        id: notice

        RowLayout {
            spacing: 8
            Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: theme.color.borderSubtle }
            PhLabel {
                Layout.maximumWidth: entry.width * 0.7
                text: entry.text
                wrapMode: Text.Wrap
                horizontalAlignment: Text.AlignHCenter
                color: theme.color.textFaint
                font.pixelSize: theme.font.size.small
            }
            Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: theme.color.borderSubtle }
        }
    }
}
