import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../common/controls"

Rectangle {
    id: root
    color: theme.color.background
    property var completionItems: []
    property int completionIndex: -1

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
        completionIndex = -1
    }

    function cursorOnFirstLine() {
        return input.text.lastIndexOf("\n", Math.max(0, input.cursorPosition - 1)) < 0
    }

    function cursorOnLastLine() {
        return input.text.indexOf("\n", input.cursorPosition) < 0
    }

    function applyHistoryText(text) {
        input.text = text
        input.cursorPosition = input.text.length
    }

    function showPreviousHistory() {
        applyHistoryText(consoleModel.previousHistory(input.text))
    }

    function showNextHistory() {
        applyHistoryText(consoleModel.nextHistory(input.text))
    }

    function applyCompletion(item) {
        const start = Math.max(0, item.replacementStart)
        const end = Math.max(start, item.replacementEnd)
        input.text = input.text.slice(0, start) + item.text + input.text.slice(end)
        input.cursorPosition = start + item.text.length
        completionItems = []
        completionIndex = -1
        input.forceActiveFocus()
    }

    function applySelectedCompletion() {
        if (completionItems.length === 0)
            return false
        const index = Math.max(0, Math.min(completionIndex, completionItems.length - 1))
        applyCompletion(completionItems[index])
        return true
    }

    function moveCompletion(delta) {
        if (completionItems.length === 0)
            return false
        completionIndex = (completionIndex + delta + completionItems.length) % completionItems.length
        completionPopup.positionCurrent()
        return true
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
        completionIndex = completionItems.length > 0 ? 0 : -1
    }

    component IconButton: PhToolButton {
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
                    + encodeURIComponent(button.enabled ? theme.color.icon : theme.color.textDisabled)
            sourceSize: Qt.size(14, 14)
            fillMode: Image.PreserveAspectFit
        }
        background: Rectangle {
            radius: 3
            color: button.down ? theme.color.control.flatPressed
                 : button.hovered && button.enabled ? theme.color.control.flatHover : "transparent"
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 4
        spacing: 4

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 32
            color: theme.color.surface
            border.color: theme.color.borderSubtle

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 8
                anchors.rightMargin: 8
                spacing: 6

                Text {
                    text: "Console"
                    color: theme.color.text
                    font.pixelSize: theme.font.size.medium
                    font.bold: true
                }

                PhComboBox {
                    id: languageBox
                    Layout.preferredWidth: 120
                    Layout.preferredHeight: 24
                    enabled: consoleModel.languages.length > 0
                    font.pixelSize: theme.font.size.normal
                    model: consoleModel.languages
                    currentIndex: root.languageIndex(consoleModel.language)
                    onActivated: consoleModel.language = currentText
                }

                Rectangle {
                    Layout.preferredWidth: 7
                    Layout.preferredHeight: 7
                    radius: 4
                    color: consoleModel.ready ? theme.color.success : theme.color.error
                }

                Item { Layout.fillWidth: true }

                IconButton {
                    iconName: "refresh"
                    tip: "Refresh languages"
                    onClicked: consoleModel.refreshLanguages()
                }

                IconButton {
                    iconName: "reload"
                    tip: "Reset session"
                    enabled: consoleModel.ready
                    onClicked: {
                        completionItems = []
                        completionIndex = -1
                        input.text = ""
                        consoleModel.resetSession()
                    }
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
                color: index % 2 === 0 ? theme.color.surface : theme.color.surfaceAlt
                border.color: model.success ? theme.color.console.okBorder : theme.color.console.failBorder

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
                            color: theme.color.textDisabled
                            font.pixelSize: theme.font.size.small
                            font.family: "monospace"
                        }

                        Text {
                            text: model.language
                            color: theme.color.syntax.value
                            font.pixelSize: theme.font.size.small
                            font.family: "monospace"
                        }

                        Rectangle {
                            Layout.preferredWidth: 6
                            Layout.preferredHeight: 6
                            radius: 3
                            color: model.success ? theme.color.success : theme.color.error
                        }

                        Item { Layout.fillWidth: true }
                    }

                    TextEdit {
                        Layout.fillWidth: true
                        Layout.preferredHeight: contentHeight
                        text: consoleModel.prompt + model.input
                        readOnly: true
                        selectByMouse: true
                        textFormat: TextEdit.PlainText
                        wrapMode: TextEdit.Wrap
                        color: theme.color.textStrong
                        font.pixelSize: theme.font.size.normal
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
                        color: theme.color.text
                        font.pixelSize: theme.font.size.normal
                        font.family: "monospace"
                    }

                    TextEdit {
                        Layout.fillWidth: true
                        Layout.preferredHeight: contentHeight
                        visible: model.valueText.length > 0
                        text: model.valueText
                        readOnly: true
                        selectByMouse: true
                        textFormat: TextEdit.PlainText
                        wrapMode: TextEdit.Wrap
                        color: theme.color.syntax.value
                        font.pixelSize: theme.font.size.normal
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
                        color: theme.color.errorSoft
                        font.pixelSize: theme.font.size.normal
                        font.family: "monospace"
                    }
                }
            }

            ScrollBar.vertical: PhScrollBar {
                id: vScroll
                onPressedChanged: if (!pressed) list.syncFollow()
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 118
            color: theme.color.surface
            border.color: input.activeFocus ? theme.color.focusRing : theme.color.borderSubtle
            radius: 4

            PhCompletionPopup {
                id: completionPopup
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.top
                anchors.margins: 6
                items: root.completionItems
                currentIndex: root.completionIndex
                maximumHeight: 220
                applyCompletion: item => root.applyCompletion(item)
                moveCurrentIndex: index => root.completionIndex = index
            }

            RowLayout {
                anchors.fill: parent
                anchors.margins: 6
                spacing: 6

                Text {
                    Layout.alignment: Qt.AlignTop
                    text: consoleModel.prompt
                    color: theme.color.syntax.value
                    font.pixelSize: theme.font.size.medium
                    font.family: "monospace"
                }

                PhScrollView {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true

                    PhTextArea {
                        id: input
                        selectByMouse: true
                        textFormat: TextEdit.PlainText
                        wrapMode: TextEdit.Wrap
                        color: theme.color.textStrong
                        placeholderText: consoleModel.ready ? "PhEngine.describe_type('PhConsoleSession')" : "No scripting language"
                        placeholderTextColor: theme.color.placeholder
                        font.pixelSize: theme.font.size.medium
                        font.family: "monospace"
                        background: Rectangle { color: "transparent" }
                        Keys.onPressed: event => {
                            if ((event.modifiers & Qt.ControlModifier) && event.key === Qt.Key_Return) {
                                root.submitCode()
                                event.accepted = true
                            } else if (event.key === Qt.Key_Down && root.completionItems.length > 0) {
                                root.moveCompletion(1)
                                event.accepted = true
                            } else if (event.key === Qt.Key_Up && root.completionItems.length > 0) {
                                root.moveCompletion(-1)
                                event.accepted = true
                            } else if (event.key === Qt.Key_Up && root.cursorOnFirstLine()) {
                                root.showPreviousHistory()
                                event.accepted = true
                            } else if (event.key === Qt.Key_Down && root.cursorOnLastLine()) {
                                root.showNextHistory()
                                event.accepted = true
                            } else if ((event.key === Qt.Key_Return || event.key === Qt.Key_Enter)
                                       && root.completionItems.length > 0) {
                                root.applySelectedCompletion()
                                event.accepted = true
                            } else if (event.key === Qt.Key_Tab) {
                                if (root.completionItems.length > 0)
                                    root.applySelectedCompletion()
                                else
                                    root.requestCompletion()
                                event.accepted = true
                            } else if (event.key === Qt.Key_Escape && root.completionItems.length > 0) {
                                root.completionItems = []
                                root.completionIndex = -1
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
