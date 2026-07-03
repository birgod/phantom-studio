import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../common/controls"

Rectangle {
    id: root
    color: "#1e1e1e"
    property var completionItems: []

    function languageIndex(name) {
        const names = consoleModel.languages
        const index = names.indexOf(name)
        return index >= 0 ? index : 0
    }

    function submitCode() {
        const code = input.text
        if (code.trim().length === 0 || !consoleModel.ready)
            return
        consoleModel.submit(code)
        input.text = ""
        completionItems = []
    }

    function applyCompletion(item) {
        const start = Math.max(0, item.replacementStart)
        const end = Math.max(start, item.replacementEnd)
        input.text = input.text.slice(0, start) + item.text + input.text.slice(end)
        input.cursorPosition = start + item.text.length
        completionItems = []
        input.forceActiveFocus()
    }

    function requestCompletion() {
        if (!consoleModel.ready)
            return
        const items = consoleModel.complete(input.text, input.cursorPosition)
        if (items.length === 1) {
            applyCompletion(items[0])
            return
        }
        completionItems = items.slice(0, 12)
    }

    component IconButton: ToolButton {
        id: button
        property string iconName: ""
        property string tip: ""
        Layout.preferredWidth: 26
        Layout.preferredHeight: 24
        padding: 3
        ToolTip.visible: hovered && tip.length > 0
        ToolTip.text: tip
        contentItem: Image {
            source: "image://phicon/" + button.iconName + "?color="
                    + encodeURIComponent(button.enabled ? "#b4b8c2" : "#555555")
            sourceSize: Qt.size(14, 14)
            fillMode: Image.PreserveAspectFit
        }
        background: Rectangle {
            radius: 3
            color: button.down ? "#333333"
                 : button.hovered && button.enabled ? "#3a3a3a" : "transparent"
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 4
        spacing: 4

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 32
            color: "#252526"
            border.color: "#323232"

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 8
                anchors.rightMargin: 8
                spacing: 6

                Text {
                    text: "Console"
                    color: "#cccccc"
                    font.pixelSize: 12
                    font.bold: true
                }

                ComboBox {
                    id: languageBox
                    Layout.preferredWidth: 120
                    Layout.preferredHeight: 24
                    enabled: consoleModel.languages.length > 0
                    font.pixelSize: 11
                    model: consoleModel.languages
                    currentIndex: root.languageIndex(consoleModel.language)
                    onActivated: consoleModel.language = currentText
                }

                Rectangle {
                    Layout.preferredWidth: 7
                    Layout.preferredHeight: 7
                    radius: 4
                    color: consoleModel.ready ? "#4ec9b0" : "#f44747"
                }

                Item { Layout.fillWidth: true }

                IconButton {
                    iconName: "refresh"
                    tip: "Refresh languages"
                    onClicked: consoleModel.refreshLanguages()
                }

                IconButton {
                    iconName: "x"
                    tip: "Clear"
                    enabled: consoleModel.count > 0
                    onClicked: consoleModel.clear()
                }
            }
        }

        ListView {
            id: list
            Layout.fillWidth: true
            Layout.fillHeight: true
            model: consoleModel
            clip: true
            spacing: 4

            property bool followTail: true
            function syncFollow() { followTail = atYEnd }

            onMovementEnded: syncFollow()
            onContentYChanged: if (moving || vScroll.pressed) syncFollow()
            onCountChanged: if (followTail) Qt.callLater(positionViewAtEnd)
            Component.onCompleted: positionViewAtEnd()

            delegate: Rectangle {
                id: row
                width: list.width
                height: body.implicitHeight + 12
                radius: 4
                color: index % 2 === 0 ? "#252526" : "#232323"
                border.color: model.success ? "#2d3a32" : "#4a2b2b"

                ColumnLayout {
                    id: body
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: 6
                    spacing: 5

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 6

                        Text {
                            text: "#" + model.sequence
                            color: "#6a6a6a"
                            font.pixelSize: 10
                            font.family: "monospace"
                        }

                        Text {
                            text: model.language
                            color: "#9cdcfe"
                            font.pixelSize: 10
                            font.family: "monospace"
                        }

                        Rectangle {
                            Layout.preferredWidth: 6
                            Layout.preferredHeight: 6
                            radius: 3
                            color: model.success ? "#4ec9b0" : "#f44747"
                        }

                        Item { Layout.fillWidth: true }
                    }

                    TextEdit {
                        Layout.fillWidth: true
                        Layout.preferredHeight: contentHeight
                        text: ">>> " + model.input
                        readOnly: true
                        selectByMouse: true
                        textFormat: TextEdit.PlainText
                        wrapMode: TextEdit.Wrap
                        color: "#d4d4d4"
                        font.pixelSize: 11
                        font.family: "monospace"
                    }

                    TextEdit {
                        Layout.fillWidth: true
                        Layout.preferredHeight: contentHeight
                        visible: model.output.length > 0
                        text: model.output
                        readOnly: true
                        selectByMouse: true
                        textFormat: TextEdit.PlainText
                        wrapMode: TextEdit.Wrap
                        color: "#cccccc"
                        font.pixelSize: 11
                        font.family: "monospace"
                    }

                    TextEdit {
                        Layout.fillWidth: true
                        Layout.preferredHeight: contentHeight
                        visible: model.error.length > 0 || model.diagnostic.length > 0
                        text: (model.error.length > 0 ? model.error : "")
                              + (model.error.length > 0 && model.diagnostic.length > 0 ? "\n" : "")
                              + (model.diagnostic.length > 0 ? model.diagnostic : "")
                        readOnly: true
                        selectByMouse: true
                        textFormat: TextEdit.PlainText
                        wrapMode: TextEdit.Wrap
                        color: "#f48771"
                        font.pixelSize: 11
                        font.family: "monospace"
                    }
                }
            }

            ScrollBar.vertical: ScrollBar {
                id: vScroll
                onPressedChanged: if (!pressed) list.syncFollow()
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 118
            color: "#252526"
            border.color: input.activeFocus ? "#4ec9b0" : "#323232"
            radius: 4

            Rectangle {
                id: completionPopup
                visible: root.completionItems.length > 1
                z: 10
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.top
                anchors.margins: 6
                height: Math.min(180, completionList.contentHeight + 8)
                color: "#202020"
                border.color: "#3a3a3a"
                radius: 4

                ListView {
                    id: completionList
                    anchors.fill: parent
                    anchors.margins: 4
                    clip: true
                    model: root.completionItems

                    delegate: Rectangle {
                        width: completionList.width
                        height: 24
                        radius: 3
                        color: mouse.containsMouse ? "#333333" : "transparent"

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 6
                            anchors.rightMargin: 6
                            spacing: 8

                            Text {
                                Layout.fillWidth: true
                                text: modelData.display.length > 0 ? modelData.display : modelData.text
                                color: "#d4d4d4"
                                font.pixelSize: 11
                                font.family: "monospace"
                                elide: Text.ElideRight
                            }

                            Text {
                                text: modelData.kind
                                color: "#808080"
                                font.pixelSize: 10
                                visible: modelData.kind.length > 0
                            }
                        }

                        MouseArea {
                            id: mouse
                            anchors.fill: parent
                            hoverEnabled: true
                            onClicked: root.applyCompletion(modelData)
                        }
                    }
                }
            }

            RowLayout {
                anchors.fill: parent
                anchors.margins: 6
                spacing: 6

                ScrollView {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true

                    TextArea {
                        id: input
                        selectByMouse: true
                        textFormat: TextEdit.PlainText
                        wrapMode: TextEdit.Wrap
                        color: "#d4d4d4"
                        placeholderText: consoleModel.ready ? "print('hello')" : "No scripting language"
                        placeholderTextColor: "#666666"
                        font.pixelSize: 12
                        font.family: "monospace"
                        background: Rectangle { color: "transparent" }
                        Keys.onPressed: event => {
                            if ((event.modifiers & Qt.ControlModifier) && event.key === Qt.Key_Return) {
                                root.submitCode()
                                event.accepted = true
                            } else if (event.key === Qt.Key_Tab) {
                                root.requestCompletion()
                                event.accepted = true
                            } else if (event.key === Qt.Key_Escape && root.completionItems.length > 0) {
                                root.completionItems = []
                                event.accepted = true
                            }
                        }
                    }
                }

                IconButton {
                    iconName: "player-play"
                    tip: "Run"
                    enabled: consoleModel.ready && input.text.trim().length > 0
                    Layout.alignment: Qt.AlignBottom
                    onClicked: root.submitCode()
                }
            }
        }
    }
}
