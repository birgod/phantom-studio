import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Rectangle {
    id: root

    property bool expanded: false
    signal expand()
    signal collapse()

    // Collapsed: exactly the menu bar color so the bar disappears into it.
    // Expanded: panel look with a frame.
    color: root.expanded ? "#252526" : menuBarColor
    border.color: "#3c3c3c"
    border.width: root.expanded ? 1 : 0

    property bool backendIsCli: agentModel.backendIsCli
    property bool backendNeedsAuthUi: agentModel.backendNeedsAuthUi
    onExpandedChanged: if (expanded && backendNeedsAuthUi) agentModel.checkAuth()
    onBackendNeedsAuthUiChanged: if (backendNeedsAuthUi) agentModel.checkAuth()

    function backendIndex(name) {
        const names = agentModel.backendNames
        const index = names.indexOf(name)
        return index >= 0 ? index : 0
    }

    function openUp() {
        if (!root.expanded) {
            root.expanded = true
            root.expand()
        }
    }
    function closeDown() {
        root.expanded = false
        input.focus = false
        root.collapse()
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
        width: 22
        height: 22
        text: "⧉"
        font.pixelSize: 12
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
            color: copyButton.hovered ? "#3a3a3a" : "transparent"
            radius: 4
        }
    }

    Connections {
        target: agentModel
        function onUserMessage(t) { root.openUp(); convo.append({ "kind": "user", "body": t }); listView.positionViewAtEnd() }
        function onAssistantText(t) { convo.append({ "kind": "assistant", "body": t }); listView.positionViewAtEnd() }
        function onToolCall(name, args) { convo.append({ "kind": "tool", "body": name, "ok": true, "pending": true }); listView.positionViewAtEnd() }
        function onApprovalRequested(name, args) { root.openUp(); convo.append({ "kind": "approval", "body": name, "args": args, "resolved": false, "accepted": false }); listView.positionViewAtEnd() }
        function onToolResult(name, result, isError) { convo.append({ "kind": "toolresult", "body": name, "ok": !isError, "pending": false }); listView.positionViewAtEnd() }
        function onTurnError(m) { convo.append({ "kind": "error", "body": m }); listView.positionViewAtEnd() }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 4
        spacing: 6

        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: 22
            spacing: 6

            Text { text: "✨"; color: "#c8a6ff"; font.pixelSize: 13 }

            TextField {
                id: input
                Layout.fillWidth: true
                Layout.preferredHeight: 22
                placeholderText: (root.backendNeedsAuthUi && !agentModel.authenticated)
                    ? "Sign in to Claude to start…" : "Ask the agent to edit the scene…"
                color: "#e6e6e6"
                font.pixelSize: 12
                enabled: !agentModel.busy && (!root.backendNeedsAuthUi || agentModel.authenticated)
                background: Rectangle { color: "#3c3c3c"; border.color: "#4a4a4a"; radius: 4 }
                onActiveFocusChanged: if (activeFocus) root.openUp()
                onAccepted: {
                    if (text.trim().length > 0) {
                        agentModel.send(text)
                        text = ""
                    }
                }
                Keys.onEscapePressed: root.closeDown()
            }

            BusyIndicator {
                running: agentModel.busy
                visible: agentModel.busy
                implicitWidth: 20; implicitHeight: 20
            }

            ComboBox {
                id: backendBox
                visible: root.expanded
                Layout.preferredWidth: 116
                Layout.preferredHeight: 22
                font.pixelSize: 11
                model: agentModel.backendNames
                currentIndex: root.backendIndex(agentModel.backend)
                onActivated: agentModel.backend = currentText
            }

            CheckBox {
                id: autoApproveBox
                // Approval gate only applies to the in-engine API backends.
                visible: root.expanded && !root.backendIsCli
                checked: agentModel.autoApprove
                onToggled: agentModel.autoApprove = checked
                contentItem: Text { text: "auto-approve"; color: "#9da0a3"; font.pixelSize: 11
                    leftPadding: autoApproveBox.indicator.width + 4; verticalAlignment: Text.AlignVCenter }
            }

            ToolButton {
                id: closeButton
                visible: root.expanded
                onClicked: root.closeDown()
                contentItem: Text { text: "✕"; color: "#9da0a3"; font.pixelSize: 13; horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter }
                background: Rectangle { color: closeButton.hovered ? "#3a3a3a" : "transparent"; radius: 4 }
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: contentCol.implicitHeight + 16
            visible: root.expanded && root.backendNeedsAuthUi && (!agentModel.authenticated || agentModel.awaitingLoginCode)
            color: "#3a2f1c"; border.color: "#7a5b1e"; radius: 5
            ColumnLayout {
                id: contentCol
                anchors.left: parent.left; anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                anchors.margins: 8; spacing: 6

                RowLayout {
                    visible: !agentModel.awaitingLoginCode
                    Layout.fillWidth: true
                    Text {
                        Layout.fillWidth: true; wrapMode: Text.Wrap
                        text: "Claude Code is not signed in."
                        color: "#e9c46a"; font.pixelSize: 12
                    }
                    Button {
                        text: "Sign in to Claude"; font.pixelSize: 11; padding: 5
                        onClicked: agentModel.signIn()
                    }
                }

                Text {
                    visible: agentModel.awaitingLoginCode
                    Layout.fillWidth: true; wrapMode: Text.Wrap
                    text: "Authorize in your browser, then paste the code here:"
                    color: "#e9c46a"; font.pixelSize: 12
                }
                RowLayout {
                    visible: agentModel.awaitingLoginCode
                    Layout.fillWidth: true; spacing: 6
                    TextField {
                        id: codeField
                        Layout.fillWidth: true; Layout.preferredHeight: 24
                        font.pixelSize: 11; color: "#e6e6e6"
                        placeholderText: "Paste authorization code"
                        background: Rectangle { color: "#3c3c3c"; border.color: "#4a4a4a"; radius: 4 }
                        onAccepted: { agentModel.submitLoginCode(text); text = "" }
                    }
                    Button {
                        text: "Submit"; font.pixelSize: 11; padding: 5
                        onClicked: { agentModel.submitLoginCode(codeField.text); codeField.text = "" }
                    }
                }
            }
        }

        ListView {
            id: listView
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: root.expanded
            clip: true
            spacing: 8
            model: ListModel { id: convo }

            delegate: Column {
                width: ListView.view.width
                spacing: 2

                Rectangle {
                    visible: model.kind === "user"
                    anchors.right: parent.right
                    width: Math.min(implicitWidth, parent.width * 0.85)
                    implicitWidth: uText.implicitWidth + 18
                    height: uText.implicitHeight + 12
                    color: "#0e639c"
                    radius: 9
                    CopyableText { id: uText; anchors.centerIn: parent; width: parent.width - 18
                        text: model.body; color: "#ffffff" }
                }

                Row {
                    visible: model.kind === "assistant"
                    width: parent.width
                    spacing: 4
                    CopyableText {
                        width: parent.width - copyAssistant.width - parent.spacing
                        text: model.body
                    }
                    CopyButton {
                        id: copyAssistant
                        onClicked: agentModel.copyText(model.body)
                    }
                }

                Rectangle {
                    visible: model.kind === "tool" || model.kind === "toolresult"
                    width: row.implicitWidth + 16
                    height: 22
                    color: "#2d2d30"; border.color: "#3c3c3c"; radius: 5
                    Row {
                        id: row; anchors.verticalCenter: parent.verticalCenter; anchors.left: parent.left; anchors.leftMargin: 8; spacing: 6
                        Text { text: model.kind === "tool" ? "⚙" : (model.ok ? "✓" : "✗")
                            color: model.kind === "toolresult" ? (model.ok ? "#6a9955" : "#f48771") : "#858585"; font.pixelSize: 12 }
                        Text { text: model.body; color: "#9cdcfe"; font.pixelSize: 11; font.family: "monospace" }
                    }
                }

                Row {
                    visible: model.kind === "error"
                    width: parent.width
                    spacing: 4
                    CopyableText {
                        width: parent.width - copyError.width - parent.spacing
                        text: model.body
                        color: "#f48771"
                    }
                    CopyButton {
                        id: copyError
                        onClicked: agentModel.copyText(model.body)
                    }
                }

                Rectangle {
                    visible: model.kind === "approval"
                    width: parent.width
                    height: approvalCol.implicitHeight + 12
                    color: "#3a2f1c"; border.color: "#7a5b1e"; radius: 5
                    Column {
                        id: approvalCol
                        anchors.left: parent.left; anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.margins: 8; spacing: 4

                        Text { text: "⚠ Approve  " + model.body + " ?"; color: "#e9c46a"; font.pixelSize: 12 }
                        CopyableText { visible: !model.resolved; width: parent.width
                            text: model.args; color: "#9cdcfe"; font.pixelSize: 10; font.family: "monospace" }
                        Row {
                            visible: !model.resolved; spacing: 6
                            Button {
                                text: "Approve"; font.pixelSize: 11; padding: 4
                                onClicked: { agentModel.approve(); convo.setProperty(index, "accepted", true); convo.setProperty(index, "resolved", true) }
                            }
                            Button {
                                text: "Reject"; font.pixelSize: 11; padding: 4
                                onClicked: { agentModel.reject(); convo.setProperty(index, "resolved", true) }
                            }
                        }
                        Text { visible: model.resolved; font.pixelSize: 11
                            text: model.accepted ? "approved" : "rejected"
                            color: model.accepted ? "#6a9955" : "#f48771" }
                    }
                }
            }
        }
    }
}
