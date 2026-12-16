import QtQuick
import QtQuick.Controls
import PhantomEditor

// A chat with the graph shown, through one of its Chat Triggers: what someone
// at its Web Page would say and be answered, without a browser. The workflow
// has to be playing, as for the page.
Column {
    id: root

    // The PhGraphModel, and the Chat Trigger nodes of what the canvas shows
    // ({id, name}).
    property var model: null
    property var chats: []
    property bool open: false

    property int chosen: 0
    readonly property var chat: chats.length > 0 ? chats[Math.min(chosen, chats.length - 1)]
                                                 : null
    property string session: ""
    // The message waiting for its answer: its id, from askChat.
    property string waiting: ""

    spacing: 4
    visible: chats.length > 0

    function newSession() {
        session = "editor-" + Date.now().toString(36)
                  + Math.floor(Math.random() * 1e6).toString(36)
        waiting = ""
        messages.clear()
    }
    function send() {
        const text = input.text.trim()
        if (!text || !chat || waiting !== "")
            return
        if (session === "")
            newSession()
        messages.append({ role: "user", text: text })
        input.text = ""
        const id = model.askChat(chat.id, text, session)
        if (id === "") {
            messages.append({ role: "error", text: qsTr("The Chat Trigger is gone.") })
            return
        }
        waiting = id
        poll.restart()
    }

    onChatChanged: newSession()

    ListModel { id: messages }

    Timer {
        id: poll
        interval: 250
        repeat: true
        running: root.waiting !== ""
        onTriggered: {
            if (!root.chat) {
                root.waiting = ""
                return
            }
            const answer = root.model.chatAnswer(root.chat.id, root.waiting)
            if (answer.state === "waiting")
                return
            root.waiting = ""
            messages.append(answer.state === "answered"
                            ? { role: "assistant", text: answer.answer || "" }
                            : { role: "error", text: answer.error || qsTr("No answer.") })
            list.positionViewAtEnd()
        }
    }

    component Plate: Rectangle {
        radius: 4
        color: theme.color.graph.crumbBackground
        border.color: theme.color.graph.nodeBorder
        border.width: 1
    }

    // Opaque: the canvas would show through the conversation.
    Plate {
        anchors.right: parent.right
        visible: root.open
        color: theme.color.surfaceRaised
        width: 340
        height: 420

        Column {
            anchors.fill: parent
            anchors.margins: 8
            spacing: 6

            Row {
                id: heading
                width: parent.width
                spacing: 6
                PhComboBox {
                    width: parent.width - newButton.width - parent.spacing
                    visible: root.chats.length > 1
                    model: root.chats.map(c => c.name)
                    currentIndex: root.chosen
                    onActivated: i => root.chosen = i
                }
                Text {
                    width: parent.width - newButton.width - parent.spacing
                    visible: root.chats.length <= 1
                    anchors.verticalCenter: parent.verticalCenter
                    text: root.chat ? root.chat.name : ""
                    elide: Text.ElideRight
                    color: theme.color.textStrong
                    font.pixelSize: theme.font.size.medium
                }
                PhToolButton {
                    id: newButton
                    text: qsTr("New Chat")
                    toolTip: qsTr("Start over: a conversation of its own, with nothing remembered.")
                    onClicked: root.newSession()
                }
            }

            ListView {
                id: list
                width: parent.width
                height: parent.height - heading.height - entry.height - 2 * parent.spacing
                clip: true
                spacing: 6
                model: messages
                ScrollBar.vertical: PhScrollBar {}
                onCountChanged: positionViewAtEnd()

                delegate: Item {
                    id: row
                    required property string role
                    required property string text
                    width: ListView.view.width
                    height: bubble.height
                    Rectangle {
                        id: bubble
                        anchors.right: row.role === "user" ? parent.right : undefined
                        width: Math.min(row.width * 0.85, said.implicitWidth + 16)
                        height: said.implicitHeight + 10
                        radius: 6
                        color: row.role === "user" ? theme.color.selectionSoft
                                                   : theme.color.control
                        border.width: row.role === "error" ? 1 : 0
                        border.color: theme.color.error
                        TextEdit {
                            id: said
                            x: 8
                            y: 5
                            width: Math.min(row.width * 0.85 - 16, implicitWidth)
                            text: row.text
                            readOnly: true
                            selectByMouse: true
                            wrapMode: TextEdit.Wrap
                            color: row.role === "error" ? theme.color.error : theme.color.text
                            font.pixelSize: theme.font.size.normal
                        }
                    }
                }

                footer: Item {
                    width: ListView.view.width
                    height: root.waiting !== "" ? 28 : 0
                    PhBusyIndicator {
                        visible: root.waiting !== ""
                        running: visible
                        width: 22
                        height: 22
                        anchors.verticalCenter: parent.verticalCenter
                    }
                }
            }

            Row {
                id: entry
                width: parent.width
                spacing: 6
                PhTextField {
                    id: input
                    width: parent.width - sendButton.width - parent.spacing
                    placeholderText: qsTr("Message")
                    selectAllOnFocusClick: false
                    enabled: root.waiting === ""
                    onAccepted: root.send()
                }
                PhButton {
                    id: sendButton
                    text: qsTr("Send")
                    enabled: root.waiting === "" && input.text.trim() !== ""
                    onClicked: root.send()
                }
            }
        }
    }

    // The chip that opens it.
    Plate {
        anchors.right: parent.right
        height: 24
        width: chip.width + 16
        border.color: chipArea.containsMouse || root.open ? theme.color.accent
                                                          : theme.color.graph.nodeBorder
        Row {
            id: chip
            x: 8
            height: parent.height
            spacing: 6
            Image {
                anchors.verticalCenter: parent.verticalCenter
                sourceSize: Qt.size(13, 13)
                source: "image://phicon/message?color="
                        + encodeURIComponent(root.waiting !== "" ? theme.color.accent
                                                                 : theme.color.text)
            }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: qsTr("Chat")
                color: theme.color.graph.crumbCurrent
                font.pixelSize: theme.font.size.medium
            }
        }
        PhToolTip {
            hovered: chipArea.containsMouse
            when: !root.open
            text: qsTr("Talk to this workflow as its Chat Trigger's page would. Play it first.")
        }
        MouseArea {
            id: chipArea
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: root.open = !root.open
        }
    }
}
