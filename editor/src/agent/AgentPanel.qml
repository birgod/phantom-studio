import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Rectangle {
    id: root

    color: "#1e1e1e"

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
        font.pixelSize: 12
        color: "#d4d4d4"
        height: contentHeight
    }

    component CopyButton: ToolButton {
        id: copyButton
        Layout.preferredWidth: 24
        Layout.preferredHeight: 24
        text: "Copy"
        font.pixelSize: 10
        ToolTip.visible: hovered
        ToolTip.text: "Copy"
        contentItem: Text {
            text: copyButton.text
            color: "#9da0a3"
            font.pixelSize: copyButton.font.pixelSize
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
        background: Rectangle {
            color: copyButton.hovered ? "#333333" : "transparent"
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
            color: "#252526"
            border.color: "#323232"

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 10
                anchors.rightMargin: 10
                spacing: 8

                ComboBox {
                    id: backendBox
                    Layout.preferredWidth: 132
                    Layout.preferredHeight: 24
                    font.pixelSize: 11
                    model: agentModel.backendNames
                    currentIndex: root.backendIndex(agentModel.backend)
                    onActivated: agentModel.backend = currentText
                }

                ComboBox {
                    id: modelBox
                    Layout.preferredWidth: 180
                    Layout.preferredHeight: 24
                    enabled: !agentModel.modelLoading && count > 0
                    font.pixelSize: 11
                    model: agentModel.modelNames
                    currentIndex: root.modelIndex(agentModel.model)
                    displayText: agentModel.model.length > 0 ? agentModel.model : "Default"
                    onActivated: agentModel.model = currentText
                    ToolTip.visible: hovered
                    ToolTip.text: agentModel.model.length > 0 ? agentModel.model : "CLI default"
                }

                ToolButton {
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
                        color: refreshModelsButton.enabled ? "#b4b8c2" : "#6a6a6a"
                        font.pixelSize: 11
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                    background: Rectangle {
                        color: refreshModelsButton.hovered ? "#333333" : "transparent"
                        border.color: "#3a3a3a"
                        radius: 4
                    }
                }

                CheckBox {
                    id: autoApproveBox
                    visible: !root.backendIsCli
                    checked: agentModel.autoApprove
                    onToggled: agentModel.autoApprove = checked
                    contentItem: Text {
                        text: "auto-approve"
                        color: "#9da0a3"
                        font.pixelSize: 11
                        leftPadding: autoApproveBox.indicator.width + 6
                        verticalAlignment: Text.AlignVCenter
                    }
                }

                Item { Layout.fillWidth: true }

                BusyIndicator {
                    running: agentModel.busy || agentModel.modelLoading
                    visible: running
                    implicitWidth: 22
                    implicitHeight: 22
                }

                ToolButton {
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
                        color: resetButton.enabled ? "#b4b8c2" : "#6a6a6a"
                        font.pixelSize: 11
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                    background: Rectangle {
                        color: resetButton.hovered ? "#333333" : "transparent"
                        border.color: "#3a3a3a"
                        radius: 4
                    }
                }
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: authContent.implicitHeight + 16
            visible: root.backendNeedsAuthUi && (!agentModel.authenticated || agentModel.awaitingLoginCode)
            color: "#3a2f1c"
            border.color: "#7a5b1e"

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
                        color: "#e9c46a"
                        font.pixelSize: 12
                    }
                    Button {
                        text: "Sign in"
                        font.pixelSize: 11
                        padding: 5
                        onClicked: agentModel.signIn()
                    }
                }

                Text {
                    visible: agentModel.awaitingLoginCode
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    text: "Authorize in your browser, then paste the code here:"
                    color: "#e9c46a"
                    font.pixelSize: 12
                }

                RowLayout {
                    visible: agentModel.awaitingLoginCode
                    Layout.fillWidth: true
                    spacing: 6

                    TextField {
                        id: codeField
                        Layout.fillWidth: true
                        Layout.preferredHeight: 24
                        font.pixelSize: 11
                        color: "#e6e6e6"
                        placeholderText: "Authorization code"
                        background: Rectangle {
                            color: "#3c3c3c"
                            border.color: "#4a4a4a"
                            radius: 4
                        }
                        onAccepted: {
                            agentModel.submitLoginCode(text)
                            text = ""
                        }
                    }

                    Button {
                        text: "Submit"
                        font.pixelSize: 11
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
                    color: "#0e639c"
                    radius: 7

                    CopyableText {
                        id: userText
                        anchors.centerIn: parent
                        width: parent.width - 20
                        text: model.body
                        color: "#ffffff"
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
                    color: "#252526"
                    border.color: "#3c3c3c"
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
                                ? (model.ok ? "#6a9955" : "#f48771")
                                : "#858585"
                            font.pixelSize: 10
                        }

                        Text {
                            text: model.body
                            color: "#9cdcfe"
                            font.pixelSize: 11
                            font.family: "monospace"
                        }
                    }
                }

                Rectangle {
                    visible: model.kind === "retrieval"
                    width: parent.width
                    height: retrievalCol.implicitHeight + 14
                    color: "#1c2a3a"
                    border.color: "#2b4a6b"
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
                            color: "#7fb0e0"
                            font.pixelSize: 10
                        }

                        CopyableText {
                            width: parent.width
                            text: model.body
                            color: "#9db8d4"
                            font.pixelSize: 11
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
                        color: "#f48771"
                    }

                    CopyButton {
                        onClicked: agentModel.copyText(model.body)
                    }
                }

                Rectangle {
                    visible: model.kind === "approval"
                    width: parent.width
                    height: approvalCol.implicitHeight + 14
                    color: "#3a2f1c"
                    border.color: "#7a5b1e"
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
                            color: "#e9c46a"
                            font.pixelSize: 12
                        }

                        CopyableText {
                            visible: !model.resolved
                            width: parent.width
                            text: model.args
                            color: "#9cdcfe"
                            font.pixelSize: 10
                            font.family: "monospace"
                        }

                        Row {
                            visible: !model.resolved
                            spacing: 6

                            Button {
                                text: "Approve"
                                font.pixelSize: 11
                                padding: 4
                                onClicked: {
                                    agentModel.approve()
                                    convo.setProperty(index, "accepted", true)
                                    convo.setProperty(index, "resolved", true)
                                }
                            }

                            Button {
                                text: "Reject"
                                font.pixelSize: 11
                                padding: 4
                                onClicked: {
                                    agentModel.reject()
                                    convo.setProperty(index, "resolved", true)
                                }
                            }
                        }

                        Text {
                            visible: model.resolved
                            font.pixelSize: 11
                            text: model.accepted ? "approved" : "rejected"
                            color: model.accepted ? "#6a9955" : "#f48771"
                        }
                    }
                }
            }
        }

        Rectangle {
            id: inputHost
            Layout.fillWidth: true
            Layout.preferredHeight: Math.max(60, input.implicitHeight + 18)
            color: "#252526"
            border.color: "#323232"

            RowLayout {
                anchors.fill: parent
                anchors.margins: 9
                spacing: 8

                TextArea {
                    id: input
                    Layout.fillWidth: true
                    Layout.preferredHeight: Math.min(96, Math.max(42, contentHeight + 16))
                    placeholderText: (root.backendNeedsAuthUi && !agentModel.authenticated)
                        ? "Sign in to start..." : "Ask the agent..."
                    color: "#e6e6e6"
                    font.pixelSize: 12
                    wrapMode: TextEdit.Wrap
                    enabled: !agentModel.busy && (!root.backendNeedsAuthUi || agentModel.authenticated)
                    background: Rectangle {
                        color: "#1e1e1e"
                        border.color: input.activeFocus ? "#4f8cc9" : "#3c3c3c"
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

                Button {
                    id: sendButton
                    Layout.preferredWidth: 64
                    Layout.preferredHeight: 34
                    enabled: input.text.trim().length > 0
                        && !agentModel.busy
                        && (!root.backendNeedsAuthUi || agentModel.authenticated)
                    text: "Send"
                    font.pixelSize: 12
                    onClicked: root.submitPrompt()
                }
            }
        }
    }
}
