import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../common/controls"

// Where a message is written: what is attached, the text, and how the agent
// is asked (provider, model, approval).
Rectangle {
    id: composer

    implicitHeight: column.implicitHeight + 12
    radius: theme.metric.radiusLarge
    color: theme.color.field.background
    border.color: input.activeFocus ? theme.color.focusRing : theme.color.field.border

    readonly property var approvalLabels: ["Ask before edits", "Edit automatically"]
    readonly property bool canSend: input.text.trim().length > 0 && !agentModel.busy

    function focusInput() { input.forceActiveFocus() }

    function submit() {
        if (!canSend)
            return
        agentModel.send(input.text)
        input.text = ""
    }

    // A flat dropdown that opens the editor's native menu.
    component Chooser: PhToolButton {
        id: chooser
        property string label
        property var options: []
        property int current: -1
        signal chosen(int index)

        implicitHeight: 22
        leftPadding: 6
        rightPadding: 4
        ToolTip.visible: hovered && ToolTip.text.length > 0
        ToolTip.delay: 500
        onClicked: editor.showChoiceMenu(options, current, function(index) {
            if (index >= 0) chooser.chosen(index)
        }, chooser)

        contentItem: Row {
            spacing: 2
            PhLabel {
                anchors.verticalCenter: parent.verticalCenter
                text: chooser.label
                color: chooser.enabled ? theme.color.textMuted : theme.color.textDisabled
                font.pixelSize: theme.font.size.small
                elide: Text.ElideRight
                width: Math.min(implicitWidth, 140)
            }
            Image {
                anchors.verticalCenter: parent.verticalCenter
                sourceSize.width: 12; sourceSize.height: 12
                source: "image://phicon/chevron-down?color=" + encodeURIComponent(theme.color.iconMuted)
            }
        }
    }

    ColumnLayout {
        id: column
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.margins: 6
        spacing: 4

        // Attached selection
        Rectangle {
            visible: agentModel.selectionChip.id !== undefined
            Layout.leftMargin: 2
            implicitWidth: chipRow.implicitWidth + 10
            implicitHeight: 20
            radius: theme.metric.radiusLarge
            color: theme.color.surfaceAlt
            border.color: theme.color.borderSubtle

            ToolTip.visible: chipHover.hovered
            ToolTip.delay: 500
            ToolTip.text: "Sent with your message so the agent knows what you mean"
            HoverHandler { id: chipHover }

            Row {
                id: chipRow
                anchors.verticalCenter: parent.verticalCenter
                x: 5
                spacing: 4

                Image {
                    anchors.verticalCenter: parent.verticalCenter
                    sourceSize.width: 12; sourceSize.height: 12
                    source: "image://phicon/at?color=" + encodeURIComponent(theme.color.iconMuted)
                }
                PhLabel {
                    anchors.verticalCenter: parent.verticalCenter
                    text: (agentModel.selectionChip.name || "")
                          + (agentModel.selectionChip.type ? " · " + agentModel.selectionChip.type : "")
                    color: theme.color.textMuted
                    font.pixelSize: theme.font.size.small
                }
                Image {
                    anchors.verticalCenter: parent.verticalCenter
                    sourceSize.width: 12; sourceSize.height: 12
                    source: "image://phicon/x?color=" + encodeURIComponent(
                                dismissArea.containsMouse ? theme.color.iconActive : theme.color.iconMuted)
                    MouseArea {
                        id: dismissArea
                        anchors.fill: parent
                        anchors.margins: -3
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: agentModel.dismissSelection()
                    }
                }
            }
        }

        PhScrollView {
            id: inputScroll
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(160, Math.max(38, input.implicitHeight))

            PhTextArea {
                id: input
                wrapMode: TextEdit.Wrap
                font.pixelSize: theme.font.size.medium
                color: theme.color.field.text
                placeholderText: agentModel.busy ? "Esc to stop" : "Ask the agent…  (Shift+Enter for a new line)"
                background: null
                leftPadding: 4
                rightPadding: 4

                Keys.onPressed: event => {
                    if ((event.key === Qt.Key_Return || event.key === Qt.Key_Enter)
                            && !(event.modifiers & Qt.ShiftModifier)) {
                        composer.submit()
                        event.accepted = true
                    } else if (event.key === Qt.Key_Escape && agentModel.busy) {
                        agentModel.cancel()
                        event.accepted = true
                    }
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 0

            Chooser {
                label: agentModel.backend.length > 0 ? agentModel.backend : "No provider"
                options: agentModel.backendNames
                current: agentModel.backendNames.indexOf(agentModel.backend)
                enabled: options.length > 0
                ToolTip.text: "Provider"
                onChosen: index => agentModel.backend = options[index]
            }

            Chooser {
                label: agentModel.modelLoading ? "Loading…"
                       : agentModel.model.length > 0 ? agentModel.model : "Default model"
                options: agentModel.modelNames
                current: agentModel.modelNames.indexOf(agentModel.model)
                enabled: !agentModel.modelLoading && options.length > 0
                ToolTip.text: "Model"
                onChosen: index => agentModel.model = options[index]
            }

            Chooser {
                label: composer.approvalLabels[agentModel.approval] || composer.approvalLabels[0]
                options: composer.approvalLabels
                current: agentModel.approval
                ToolTip.text: "Whether tools that change the project wait for your approval"
                onChosen: index => agentModel.approval = index
            }

            Item { Layout.fillWidth: true }

            PhLabel {
                visible: agentModel.contextTokens > 0
                Layout.rightMargin: 6
                text: agentModel.contextTokens >= 1000
                      ? (agentModel.contextTokens / 1000).toFixed(1) + "k tokens"
                      : agentModel.contextTokens + " tokens"
                color: theme.color.textFaint
                font.pixelSize: theme.font.size.small

                HoverHandler { id: tokensHover }
                ToolTip.visible: tokensHover.hovered
                ToolTip.delay: 500
                ToolTip.text: "Context the agent read for its last reply"
            }

            PhToolButton {
                id: sendButton
                implicitWidth: 26
                implicitHeight: 26
                enabled: agentModel.busy || composer.canSend
                ToolTip.visible: hovered
                ToolTip.delay: 500
                ToolTip.text: agentModel.busy ? "Stop (Esc)" : "Send (Enter)"
                onClicked: agentModel.busy ? agentModel.cancel() : composer.submit()

                background: Rectangle {
                    radius: width / 2
                    color: !sendButton.enabled ? theme.color.surfaceRaised
                         : sendButton.hovered ? theme.color.control.primaryHover
                         : theme.color.control.primary
                }
                contentItem: Image {
                    fillMode: Image.Pad
                    sourceSize.width: 14; sourceSize.height: 14
                    source: "image://phicon/" + (agentModel.busy ? "player-stop" : "arrow-up")
                            + "?color=" + encodeURIComponent(sendButton.enabled
                                  ? theme.color.control.primaryText : theme.color.textDisabled)
                }
            }
        }
    }
}
