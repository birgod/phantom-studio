import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../common/controls"

Rectangle {
    id: root
    color: theme.color.surface

    Component.onCompleted: if (agentModel.backendNeedsAuthUi) agentModel.checkAuth()

    readonly property bool signedOut: agentModel.backendNeedsAuthUi && !agentModel.authenticated

    function relativeTime(ms) {
        const minutes = Math.floor((Date.now() - ms) / 60000)
        if (minutes < 1) return "now"
        if (minutes < 60) return minutes + "m"
        const hours = Math.floor(minutes / 60)
        if (hours < 24) return hours + "h"
        const days = Math.floor(hours / 24)
        if (days < 30) return days + "d"
        return new Date(ms).toLocaleDateString()
    }

    function showHistory(anchor) {
        const sessions = agentModel.sessions
        const labels = []
        let current = -1
        for (let i = 0; i < sessions.length; ++i) {
            labels.push((sessions[i].title || "Untitled") + "   ·   " + relativeTime(sessions[i].updated))
            if (sessions[i].id === agentModel.sessionId)
                current = i
        }
        editor.showChoiceMenu(labels, current, function(index) {
            if (index >= 0)
                agentModel.openSession(sessions[index].id)
        }, anchor)
    }

    function showSessionMenu() {
        editor.showChoiceMenu(["Rename", "Delete Session"], -1, function(index) {
            if (index === 0)
                titleEditor.begin()
            else if (index === 1)
                agentModel.deleteSession(agentModel.sessionId)
        })
    }

    component IconButton: PhToolButton {
        id: iconButton
        property string iconName
        implicitWidth: 26
        implicitHeight: 26
        ToolTip.visible: hovered && ToolTip.text.length > 0
        ToolTip.delay: 500
        contentItem: Image {
            width: 16; height: 16
            sourceSize.width: 16; sourceSize.height: 16
            fillMode: Image.Pad
            source: "image://phicon/" + iconButton.iconName + "?color="
                    + encodeURIComponent(iconButton.enabled ? theme.color.icon : theme.color.textDisabled)
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // Session bar
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 34
            color: theme.color.surface

            Rectangle {
                anchors.bottom: parent.bottom
                width: parent.width; height: 1
                color: theme.color.separator
            }

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 10
                anchors.rightMargin: 4
                spacing: 2

                Item {
                    Layout.fillWidth: true
                    Layout.fillHeight: true

                    PhLabel {
                        id: titleLabel
                        visible: !titleEditor.visible
                        anchors.fill: parent
                        verticalAlignment: Text.AlignVCenter
                        elide: Text.ElideRight
                        text: agentModel.sessionTitle.length > 0 ? agentModel.sessionTitle : "New session"
                        color: agentModel.sessionTitle.length > 0 ? theme.color.textStrong : theme.color.textSubtle
                        font.pixelSize: theme.font.size.medium
                        font.bold: agentModel.sessionTitle.length > 0

                        MouseArea {
                            anchors.fill: parent
                            acceptedButtons: Qt.LeftButton | Qt.RightButton
                            onDoubleClicked: titleEditor.begin()
                            onClicked: mouse => { if (mouse.button === Qt.RightButton) root.showSessionMenu() }
                        }
                    }

                    PhTextField {
                        id: titleEditor
                        visible: false
                        anchors.verticalCenter: parent.verticalCenter
                        width: parent.width
                        font.pixelSize: theme.font.size.medium

                        function begin() {
                            text = agentModel.sessionTitle
                            visible = true
                            forceActiveFocus()
                            selectAll()
                        }
                        function finish(commit) {
                            if (!visible) return
                            visible = false
                            if (commit) agentModel.sessionTitle = text
                        }
                        onAccepted: finish(true)
                        onActiveFocusChanged: if (!activeFocus) finish(true)
                        Keys.onEscapePressed: finish(false)
                    }
                }

                PhBusyIndicator {
                    running: agentModel.busy
                    visible: running
                    implicitWidth: 18
                    implicitHeight: 18
                }

                IconButton {
                    id: historyButton
                    iconName: "history"
                    enabled: !agentModel.busy && agentModel.sessions.length > 0
                    ToolTip.text: "Session history"
                    onClicked: root.showHistory(historyButton)
                }

                IconButton {
                    iconName: "plus"
                    enabled: !agentModel.busy
                    ToolTip.text: "New session"
                    onClicked: {
                        agentModel.newSession()
                        composer.focusInput()
                    }
                }
            }
        }

        // Claude Code sign-in
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: authContent.implicitHeight + 16
            visible: root.signedOut || agentModel.awaitingLoginCode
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
                    PhLabel {
                        Layout.fillWidth: true
                        wrapMode: Text.Wrap
                        text: "Claude Code is not signed in."
                        color: theme.color.banner.warningText
                    }
                    PhButton {
                        text: "Sign in"
                        onClicked: agentModel.signIn()
                    }
                }

                PhLabel {
                    visible: agentModel.awaitingLoginCode
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    text: "Authorize in your browser, then paste the code here:"
                    color: theme.color.banner.warningText
                }

                RowLayout {
                    visible: agentModel.awaitingLoginCode
                    Layout.fillWidth: true
                    spacing: 6

                    PhTextField {
                        id: codeField
                        Layout.fillWidth: true
                        placeholderText: "Authorization code"
                        onAccepted: {
                            agentModel.submitLoginCode(text)
                            text = ""
                        }
                    }
                    PhButton {
                        text: "Submit"
                        onClicked: {
                            agentModel.submitLoginCode(codeField.text)
                            codeField.text = ""
                        }
                    }
                }
            }
        }

        // Conversation
        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true

            ListView {
                id: conversation
                anchors.fill: parent
                clip: true
                spacing: 10
                topMargin: 12
                bottomMargin: 12
                boundsBehavior: Flickable.StopAtBounds
                model: agentModel.transcript
                ScrollBar.vertical: PhScrollBar {}

                // Follow the conversation while the reader is at its end.
                property bool following: true
                onMovementEnded: following = atYEnd
                onContentHeightChanged: if (following) Qt.callLater(positionViewAtEnd)
                onCountChanged: if (following) Qt.callLater(positionViewAtEnd)

                header: Item {
                    width: conversation.width
                    height: notice.visible ? notice.height + 10 : 0

                    Rectangle {
                        id: notice
                        visible: !agentModel.remembersHistory && conversation.count > 0
                        x: 12
                        width: parent.width - 24
                        height: noticeText.implicitHeight + 12
                        radius: theme.metric.radiusLarge
                        color: theme.color.banner.infoBackground
                        border.color: theme.color.banner.infoBorder

                        PhLabel {
                            id: noticeText
                            anchors.fill: parent
                            anchors.margins: 6
                            wrapMode: Text.Wrap
                            color: theme.color.banner.infoText
                            text: "The agent has not seen the messages below. It keeps no history, or you changed provider."
                        }
                    }
                }

                delegate: AgentEntry {
                    width: conversation.width
                }
            }

            Column {
                visible: conversation.count === 0
                anchors.centerIn: parent
                width: Math.min(parent.width - 40, 320)
                spacing: 8

                Image {
                    anchors.horizontalCenter: parent.horizontalCenter
                    sourceSize.width: 32; sourceSize.height: 32
                    source: "image://phicon/message?color=" + encodeURIComponent(theme.color.iconMuted)
                }
                PhLabel {
                    width: parent.width
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                    text: "Ask the agent to inspect or change your scenes."
                    color: theme.color.textMuted
                    font.pixelSize: theme.font.size.medium
                }
                PhLabel {
                    width: parent.width
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                    text: "What you select in the editor is attached to your message."
                    color: theme.color.textFaint
                }
            }
        }

        // What the last turn changed can go back in one step, while its step is
        // still the one at the top of the history.
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: visible ? 30 : 0
            visible: agentModel.canUndoTurn
            color: theme.color.surfaceAlt

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 12
                anchors.rightMargin: 8
                spacing: 8

                PhLabel {
                    Layout.fillWidth: true
                    text: "This turn changed the project."
                    color: theme.color.textMuted
                    font.pixelSize: theme.font.size.small
                    elide: Text.ElideRight
                }
                PhButton {
                    text: "Undo this turn"
                    font.pixelSize: theme.font.size.small
                    padding: 4
                    onClicked: agentModel.undoTurn()
                }
            }
        }

        AgentComposer {
            id: composer
            Layout.fillWidth: true
            Layout.margins: 8
            Layout.topMargin: 0
            enabled: !root.signedOut
        }
    }
}
