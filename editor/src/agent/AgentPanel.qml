import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../common/controls"

Rectangle {
    id: root

    color: theme.color.background

    property bool backendIsCli: agentModel.backendIsCli
    property bool backendNeedsAuthUi: agentModel.backendNeedsAuthUi

    Component.onCompleted: {
        if (backendNeedsAuthUi)
            agentModel.checkAuth()
    }
    onBackendNeedsAuthUiChanged: if (backendNeedsAuthUi) agentModel.checkAuth()

    function backendIndex(name) {
        const names = agentModel.backendNames
        const index = names.indexOf(name)
        return index >= 0 ? index : 0
    }

    function modelIndex(name) {
        const names = agentModel.modelNames
        const index = names.indexOf(name)
        return index >= 0 ? index : -1
    }

    function submitPrompt() {
        const prompt = input.text.trim()
        if (prompt.length === 0 || agentModel.busy)
            return
        agentModel.send(prompt)
        input.text = ""
    }

    // Row index of the assistant bubble currently being streamed (-1 = none).
    property int streamingRow: -1

    function appendMessage(kind, body) {
        root.streamingRow = -1
        convo.append({ "kind": kind, "body": body })
        Qt.callLater(function() { listView.positionViewAtEnd() })
    }

    // Append a streamed delta into the current assistant bubble, creating it on
    // the first delta of a turn.
    function appendDelta(delta) {
        if (root.streamingRow < 0) {
            convo.append({ "kind": "assistant", "body": delta })
            root.streamingRow = convo.count - 1
        } else {
            convo.setProperty(root.streamingRow, "body",
                              convo.get(root.streamingRow).body + delta)
        }
        Qt.callLater(function() { listView.positionViewAtEnd() })
    }

    component CopyableText: TextEdit {
        readOnly: true
        selectByMouse: true
        selectByKeyboard: true
        persistentSelection: true
        textFormat: TextEdit.PlainText
        wrapMode: TextEdit.Wrap
        activeFocusOnPress: true
        cursorVisible: activeFocus
        font.pixelSize: theme.font.size.medium
        color: theme.color.textStrong
        height: contentHeight
    }

    component CopyButton: PhToolButton {
        id: copyButton
        Layout.preferredWidth: 24
        Layout.preferredHeight: 24
        text: "Copy"
        font.pixelSize: theme.font.size.small
        ToolTip.visible: hovered
        ToolTip.text: "Copy"
        contentItem: Text {
            text: copyButton.text
            color: theme.color.textMuted
            font.pixelSize: copyButton.font.pixelSize
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
        background: Rectangle {
            color: copyButton.hovered ? theme.color.control.flatPressed : "transparent"
            radius: 4
        }
    }

    Connections {
        target: agentModel
        function onUserMessage(t) { root.appendMessage("user", t) }
        function onAssistantText(t) { root.appendMessage("assistant", t) }
        function onAssistantDelta(t) { root.appendDelta(t) }
        function onRetrieval(hitsJson) {
            root.streamingRow = -1
            var lines = []
            try {
                var hits = JSON.parse(hitsJson)
                for (var i = 0; i < hits.length; ++i)
                    lines.push("• " + hits[i].text)
            } catch (e) {}
            convo.append({ "kind": "retrieval", "body": lines.join("\n"), "count": lines.length })
            Qt.callLater(function() { listView.positionViewAtEnd() })
        }
        function onToolCall(name, args) {
            root.streamingRow = -1
            convo.append({ "kind": "tool", "body": name, "ok": true, "pending": true })
            Qt.callLater(function() { listView.positionViewAtEnd() })
        }
        function onApprovalRequested(name, args) {
            convo.append({
                "kind": "approval",
                "body": name,
                "args": args,
                "resolved": false,
                "accepted": false
            })
            Qt.callLater(function() { listView.positionViewAtEnd() })
        }
        function onToolResult(name, result, isError) {
            convo.append({ "kind": "toolresult", "body": name, "ok": !isError, "pending": false })
            Qt.callLater(function() { listView.positionViewAtEnd() })
        }
        function onTurnError(m) { root.appendMessage("error", m) }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 34
            color: theme.color.surface
            border.color: theme.color.borderSubtle

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 10
                anchors.rightMargin: 10
                spacing: 8

                PhComboBox {
                    id: backendBox
                    Layout.preferredWidth: 132
                    Layout.preferredHeight: 24
                    font.pixelSize: theme.font.size.normal
                    model: agentModel.backendNames
                    currentIndex: root.backendIndex(agentModel.backend)
                    onActivated: agentModel.backend = currentText
                }

                PhComboBox {
                    id: modelBox
                    Layout.preferredWidth: 180
                    Layout.preferredHeight: 24
                    enabled: !agentModel.modelLoading && count > 0
                    font.pixelSize: theme.font.size.normal
                    model: agentModel.modelNames
                    currentIndex: root.modelIndex(agentModel.model)
                    displayText: agentModel.model.length > 0 ? agentModel.model : "Default"
                    onActivated: agentModel.model = currentText
                    ToolTip.visible: hovered
                    ToolTip.text: agentModel.model.length > 0 ? agentModel.model : "CLI default"
                }

                PhToolButton {
                    id: refreshModelsButton
                    Layout.preferredWidth: 52
                    Layout.preferredHeight: 24
                    enabled: !agentModel.modelLoading
                    text: "Reload"
                    ToolTip.visible: hovered
                    ToolTip.text: "Refresh models"
                    onClicked: agentModel.refreshModels()
                    contentItem: Text {
                        text: refreshModelsButton.text
                        color: refreshModelsButton.enabled ? theme.color.icon
                                                           : theme.color.textDisabled
                        font.pixelSize: theme.font.size.normal
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                    background: Rectangle {
                        color: refreshModelsButton.hovered ? theme.color.control.flatPressed
                                                           : "transparent"
                        border.color: theme.color.borderSubtle
                        radius: 4
                    }
                }

                PhCheckBox {
                    id: autoApproveBox
                    visible: !root.backendIsCli
                    checked: agentModel.autoApprove
                    onToggled: agentModel.autoApprove = checked
                    contentItem: Text {
                        text: "auto-approve"
                        color: theme.color.textMuted
                        font.pixelSize: theme.font.size.normal
                        leftPadding: autoApproveBox.indicator.width + 6
                        verticalAlignment: Text.AlignVCenter
                    }
                }

                Item { Layout.fillWidth: true }

                PhBusyIndicator {
                    running: agentModel.busy || agentModel.modelLoading
                    visible: running
                    implicitWidth: 22
                    implicitHeight: 22
                }

                PhToolButton {
                    id: resetButton
                    Layout.preferredWidth: 48
                    Layout.preferredHeight: 24
                    enabled: !agentModel.busy
                    text: "Reset"
                    ToolTip.visible: hovered
                    ToolTip.text: "Reset conversation"
                    onClicked: {
                        agentModel.reset()
                        convo.clear()
                    }
                    contentItem: Text {
                        text: resetButton.text
                        color: resetButton.enabled ? theme.color.icon
                                                   : theme.color.textDisabled
                        font.pixelSize: theme.font.size.normal
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                    background: Rectangle {
                        color: resetButton.hovered ? theme.color.control.flatPressed
                                                   : "transparent"
                        border.color: theme.color.borderSubtle
                        radius: 4
                    }
                }
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: authContent.implicitHeight + 16
            visible: root.backendNeedsAuthUi && (!agentModel.authenticated || agentModel.awaitingLoginCode)
            color: theme.color.banner.warningBackground
            border.color: theme.color.banner.warningBorder

            ColumnLayout {
                id: authContent
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                anchors.margins: 8
                spacing: 6

                RowLayout {
                    visible: !agentModel.awaitingLoginCode
                    Layout.fillWidth: true
                    Text {
                        Layout.fillWidth: true
                        wrapMode: Text.Wrap
                        text: "Claude Code is not signed in."
                        color: theme.color.banner.warningText
                        font.pixelSize: theme.font.size.medium
                    }
                    PhButton {
                        text: "Sign in"
                        font.pixelSize: theme.font.size.normal
                        padding: 5
                        onClicked: agentModel.signIn()
                    }
                }

                Text {
                    visible: agentModel.awaitingLoginCode
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    text: "Authorize in your browser, then paste the code here:"
                    color: theme.color.banner.warningText
                    font.pixelSize: theme.font.size.medium
                }

                RowLayout {
                    visible: agentModel.awaitingLoginCode
                    Layout.fillWidth: true
                    spacing: 6

                    PhTextField {
                        id: codeField
                        Layout.fillWidth: true
                        Layout.preferredHeight: 24
                        font.pixelSize: theme.font.size.normal
                        color: theme.color.textStrong
                        placeholderText: "Authorization code"
                        background: Rectangle {
                            color: theme.color.field.backgroundFlat
                            border.color: theme.color.border
                            radius: 4
                        }
                        onAccepted: {
                            agentModel.submitLoginCode(text)
                            text = ""
                        }
                    }

                    PhButton {
                        text: "Submit"
                        font.pixelSize: theme.font.size.normal
                        padding: 5
                        onClicked: {
                            agentModel.submitLoginCode(codeField.text)
                            codeField.text = ""
                        }
                    }
                }
            }
        }

        ListView {
            id: listView
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.margins: 10
            clip: true
            spacing: 9
            model: ListModel { id: convo }

            delegate: Column {
                width: ListView.view.width
                spacing: 3

                Rectangle {
                    visible: model.kind === "user"
                    anchors.right: parent.right
                    width: Math.min(parent.width * 0.8, Math.max(120, userText.contentWidth + 20))
                    height: userText.contentHeight + 12
                    color: theme.color.control.primary
                    radius: 7

                    CopyableText {
                        id: userText
                        anchors.centerIn: parent
                        width: parent.width - 20
                        text: model.body
                        color: theme.color.control.primaryText
                    }
                }

                RowLayout {
                    visible: model.kind === "assistant"
                    width: parent.width
                    spacing: 6

                    CopyableText {
                        Layout.fillWidth: true
                        text: model.body
                    }

                    CopyButton {
                        onClicked: agentModel.copyText(model.body)
                    }
                }

                Rectangle {
                    visible: model.kind === "tool" || model.kind === "toolresult"
                    width: toolRow.implicitWidth + 16
                    height: 24
                    color: theme.color.surface
                    border.color: theme.color.border
                    radius: 5

                    Row {
                        id: toolRow
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.left: parent.left
                        anchors.leftMargin: 8
                        spacing: 6

                        Text {
                            text: model.kind === "tool" ? "tool" : (model.ok ? "ok" : "error")
                            color: model.kind === "toolresult"
                                ? (model.ok ? theme.color.success : theme.color.errorSoft)
                                : theme.color.textSubtle
                            font.pixelSize: theme.font.size.small
                        }

                        Text {
                            text: model.body
                            color: theme.color.syntax.value
                            font.pixelSize: theme.font.size.normal
                            font.family: "monospace"
                        }
                    }
                }

                Rectangle {
                    visible: model.kind === "retrieval"
                    width: parent.width
                    height: retrievalCol.implicitHeight + 14
                    color: theme.color.banner.infoBackground
                    border.color: theme.color.banner.infoBorder
                    radius: 5

                    Column {
                        id: retrievalCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.margins: 8
                        spacing: 4

                        Text {
                            text: "context · " + model.count + " retrieved"
                            color: theme.color.banner.infoTitle
                            font.pixelSize: theme.font.size.small
                        }

                        CopyableText {
                            width: parent.width
                            text: model.body
                            color: theme.color.banner.infoText
                            font.pixelSize: theme.font.size.normal
                        }
                    }
                }

                RowLayout {
                    visible: model.kind === "error"
                    width: parent.width
                    spacing: 6

                    CopyableText {
                        Layout.fillWidth: true
                        text: model.body
                        color: theme.color.errorSoft
                    }

                    CopyButton {
                        onClicked: agentModel.copyText(model.body)
                    }
                }

                Rectangle {
                    visible: model.kind === "approval"
                    width: parent.width
                    height: approvalCol.implicitHeight + 14
                    color: theme.color.banner.warningBackground
                    border.color: theme.color.banner.warningBorder
                    radius: 5

                    Column {
                        id: approvalCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.margins: 8
                        spacing: 5

                        Text {
                            text: "Approve " + model.body + " ?"
                            color: theme.color.banner.warningText
                            font.pixelSize: theme.font.size.medium
                        }

                        CopyableText {
                            visible: !model.resolved
                            width: parent.width
                            text: model.args
                            color: theme.color.syntax.value
                            font.pixelSize: theme.font.size.small
                            font.family: "monospace"
                        }

                        Row {
                            visible: !model.resolved
                            spacing: 6

                            PhButton {
                                text: "Approve"
                                font.pixelSize: theme.font.size.normal
                                padding: 4
                                onClicked: {
                                    agentModel.approve()
                                    convo.setProperty(index, "accepted", true)
                                    convo.setProperty(index, "resolved", true)
                                }
                            }

                            PhButton {
                                text: "Reject"
                                font.pixelSize: theme.font.size.normal
                                padding: 4
                                onClicked: {
                                    agentModel.reject()
                                    convo.setProperty(index, "resolved", true)
                                }
                            }
                        }

                        Text {
                            visible: model.resolved
                            font.pixelSize: theme.font.size.normal
                            text: model.accepted ? "approved" : "rejected"
                            color: model.accepted ? theme.color.success : theme.color.errorSoft
                        }
                    }
                }
            }
        }

        Rectangle {
            id: inputHost
            Layout.fillWidth: true
            Layout.preferredHeight: Math.max(60, input.implicitHeight + 18)
            color: theme.color.surface
            border.color: theme.color.borderSubtle

            RowLayout {
                anchors.fill: parent
                anchors.margins: 9
                spacing: 8

                PhTextArea {
                    id: input
                    Layout.fillWidth: true
                    Layout.preferredHeight: Math.min(96, Math.max(42, contentHeight + 16))
                    placeholderText: (root.backendNeedsAuthUi && !agentModel.authenticated)
                        ? "Sign in to start..." : "Ask the agent..."
                    color: theme.color.textStrong
                    font.pixelSize: theme.font.size.medium
                    wrapMode: TextEdit.Wrap
                    enabled: !agentModel.busy && (!root.backendNeedsAuthUi || agentModel.authenticated)
                    background: Rectangle {
                        color: theme.color.field.background
                        border.color: input.activeFocus ? theme.color.focusRing
                                                        : theme.color.field.border
                        radius: 5
                    }
                    Keys.onPressed: function(event) {
                        if ((event.key === Qt.Key_Return || event.key === Qt.Key_Enter)
                                && !(event.modifiers & Qt.ShiftModifier)) {
                            root.submitPrompt()
                            event.accepted = true
                        }
                    }
                }

                PhButton {
                    id: sendButton
                    Layout.preferredWidth: 64
                    Layout.preferredHeight: 34
                    enabled: input.text.trim().length > 0
                        && !agentModel.busy
                        && (!root.backendNeedsAuthUi || agentModel.authenticated)
                    text: "Send"
                    font.pixelSize: theme.font.size.medium
                    onClicked: root.submitPrompt()
                }
            }
        }
    }
}
