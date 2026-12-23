import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import PhantomEditor

Rectangle {
    id: logPanel
    color: theme.color.background

    // Icon button for the toolbar. `lit` tints the icon; unlit dims it, so a
    // toggle's state reads without a pressed background.
    component IconButton: PhToolButton {
        id: button
        property string iconName
        property color iconColor: theme.color.iconActive
        property bool lit: true
        property int badge: -1

        implicitHeight: 24
        leftPadding: 5
        rightPadding: 5

        contentItem: Row {
            spacing: 4
            Image {
                anchors.verticalCenter: parent.verticalCenter
                width: 14; height: 14
                sourceSize.width: 14; sourceSize.height: 14
                smooth: true
                source: "image://phicon/" + button.iconName + "?color="
                        + encodeURIComponent(button.lit ? button.iconColor
                                                       : theme.color.textDisabled)
            }
            Text {
                visible: button.badge >= 0
                anchors.verticalCenter: parent.verticalCenter
                text: button.badge > 999 ? "999+" : button.badge
                color: button.lit ? theme.color.text : theme.color.textDisabled
                font.pixelSize: theme.font.size.small
            }
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 4
        spacing: 4

        RowLayout {
            Layout.fillWidth: true
            spacing: 2

            IconButton {
                iconName: "clear-all"
                toolTip: "Clear"
                onClicked: logModel.clear()
            }

            IconButton {
                iconName: "stack-2"
                checkable: true
                checked: logModel.collapse
                lit: checked
                toolTip: "Collapse identical entries"
                onToggled: logModel.collapse = checked
            }

            PhTextField {
                id: filterField
                Layout.fillWidth: true
                Layout.leftMargin: 4
                implicitHeight: 24
                placeholderText: logModel.filterRegex ? "Filter (regex)" : "Filter"
                rightPadding: 24
                color: logModel.filterValid ? theme.color.text : theme.color.error
                onTextChanged: logModel.filterText = text
                Keys.onEscapePressed: clear()

                Image {
                    anchors.right: parent.right
                    anchors.rightMargin: 6
                    anchors.verticalCenter: parent.verticalCenter
                    width: 14; height: 14
                    sourceSize.width: 14; sourceSize.height: 14
                    smooth: true
                    source: "image://phicon/search?color="
                            + encodeURIComponent(theme.color.textFaint)
                }
            }

            IconButton {
                iconName: "regex"
                checkable: true
                checked: logModel.filterRegex
                lit: checked
                toolTip: logModel.filterValid ? "Regular expression"
                                              : "Invalid regular expression"
                onToggled: logModel.filterRegex = checked
            }

            IconButton {
                Layout.rightMargin: 4
                iconName: "filter"
                iconColor: logModel.hiddenCategoryCount > 0 ? theme.color.accent
                                                            : theme.color.iconActive
                toolTip: logModel.hiddenCategoryCount > 0
                         ? "Categories (" + logModel.hiddenCategoryCount + " hidden)"
                         : "Categories"
                onClicked: logModel.showCategoryMenu()
            }

            IconButton {
                iconName: "info-circle"
                iconColor: theme.color.log.info
                lit: logModel.showInfo
                badge: logModel.infoCount
                toolTip: "Show messages"
                onClicked: logModel.showInfo = !logModel.showInfo
            }

            IconButton {
                iconName: "alert-triangle"
                iconColor: theme.color.log.warn
                lit: logModel.showWarnings
                badge: logModel.warningCount
                toolTip: "Show warnings"
                onClicked: logModel.showWarnings = !logModel.showWarnings
            }

            IconButton {
                iconName: "circle-x"
                iconColor: theme.color.log.error
                lit: logModel.showErrors
                badge: logModel.errorCount
                toolTip: "Show errors"
                onClicked: logModel.showErrors = !logModel.showErrors
            }
        }

        ListView {
            id: logList
            Layout.fillWidth: true
            Layout.fillHeight: true
            model: logModel
            clip: true
            spacing: 1
            activeFocusOnTab: true

            // Tail-follow: keep showing the newest entry while pinned to the
            // bottom; once the user scrolls up, stay there until they scroll
            // back down. followTail is only re-evaluated on user-driven motion
            // so appending new rows never breaks the user's chosen position.
            property bool followTail: true
            function syncFollow() { followTail = atYEnd }

            onMovementEnded: syncFollow()
            onContentYChanged: if (moving || vScroll.pressed) syncFollow()
            onCountChanged: if (followTail) Qt.callLater(positionViewAtEnd)
            Component.onCompleted: positionViewAtEnd()

            Keys.onPressed: event => {
                if (event.matches(StandardKey.Copy)) {
                    logModel.copySelection()
                    event.accepted = true
                } else if (event.matches(StandardKey.SelectAll)) {
                    logModel.selectAll()
                    event.accepted = true
                }
            }

            delegate: Rectangle {
                id: row
                required property int index
                required property string time
                required property string message
                required property string levelColor
                required property string category
                required property int repeat
                required property bool selected
                required property bool hasSource

                width: logList.width
                height: logText.implicitHeight + 6
                color: selected ? theme.color.selection
                     : index % 2 === 0 ? theme.color.background
                     : theme.color.rowStripeDark

                MouseArea {
                    anchors.fill: parent
                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                    onPressed: mouse => {
                        logList.forceActiveFocus()
                        if (mouse.button === Qt.RightButton)
                            logModel.showContextMenu(row.index)
                        else
                            logModel.select(row.index, mouse.modifiers)
                    }
                    onDoubleClicked: logModel.openSource(row.index)
                }

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 6
                    anchors.rightMargin: 6
                    anchors.topMargin: 3
                    anchors.bottomMargin: 3
                    spacing: 8

                    Text {
                        text: row.time
                        color: theme.color.textDisabled
                        font.pixelSize: theme.font.size.small
                        font.family: theme.font.mono
                        Layout.preferredWidth: 60
                        Layout.alignment: Qt.AlignTop
                    }

                    Text {
                        text: row.category
                        color: theme.color.textFaint
                        font.pixelSize: theme.font.size.small
                        elide: Text.ElideRight
                        Layout.preferredWidth: 68
                        Layout.alignment: Qt.AlignTop
                    }

                    Text {
                        id: logText
                        // The first line only: the detail pane shows the rest,
                        // and a traceback would otherwise fill the list.
                        text: row.message.split("\n")[0]
                        textFormat: Text.PlainText
                        color: row.levelColor
                        font.pixelSize: theme.font.size.normal
                        font.family: theme.font.mono
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                    }

                    // Occurrence count of a collapsed row.
                    Rectangle {
                        visible: row.repeat > 1
                        Layout.alignment: Qt.AlignTop
                        implicitWidth: Math.max(implicitHeight, repeatText.implicitWidth + 10)
                        implicitHeight: repeatText.implicitHeight + 2
                        radius: implicitHeight / 2
                        color: theme.color.control.background

                        Text {
                            id: repeatText
                            anchors.centerIn: parent
                            text: row.repeat
                            color: theme.color.text
                            font.pixelSize: theme.font.size.small
                        }
                    }
                }
            }

            ScrollBar.vertical: PhScrollBar {
                id: vScroll
                onPressedChanged: if (!pressed) logList.syncFollow()
            }
        }

        // Splitter between the list and the detail pane.
        Rectangle {
            visible: detail.visible
            Layout.fillWidth: true
            implicitHeight: 5
            color: splitterMouse.containsMouse || splitterMouse.pressed
                   ? theme.color.borderSubtle : "transparent"

            MouseArea {
                id: splitterMouse
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.SizeVerCursor
                property real startY
                property real startHeight
                onPressed: mouse => {
                    startY = mapToItem(logPanel, 0, mouse.y).y
                    startHeight = logModel.detailHeight
                }
                onPositionChanged: mouse => {
                    if (!pressed)
                        return
                    const y = mapToItem(logPanel, 0, mouse.y).y
                    logModel.detailHeight = Math.max(48, Math.min(logPanel.height - 120,
                                                                  startHeight - (y - startY)))
                }
            }
        }

        // The selected entry in full: every line, selectable, with its source.
        Rectangle {
            id: detail
            readonly property var entry: logModel.current
            // `current` is an empty map with nothing selected; every field read
            // from it is undefined then, which a bool property rejects.
            readonly property bool hasSource: entry.hasSource === true
            visible: entry.message !== undefined
            Layout.fillWidth: true
            Layout.preferredHeight: logModel.detailHeight
            color: theme.color.surfaceAlt
            radius: theme.metric.radius

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 6
                spacing: 4

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8

                    PhLabel {
                        text: detail.entry.time ?? ""
                        color: theme.color.textDisabled
                        font.family: theme.font.mono
                    }
                    PhLabel {
                        visible: text.length > 0
                        text: detail.entry.category ?? ""
                        color: theme.color.textFaint
                    }
                    PhLabel {
                        visible: (detail.entry.repeat ?? 1) > 1
                        text: "x" + (detail.entry.repeat ?? 1)
                        color: theme.color.textFaint
                    }

                    Item { Layout.fillWidth: true }

                    PhLabel {
                        id: sourceLink
                        visible: (detail.entry.file ?? "").length > 0
                        text: (detail.entry.fileName ?? "") + ":" + (detail.entry.line ?? 0)
                        color: detail.hasSource
                               ? (sourceMouse.containsMouse ? theme.color.accentHover
                                                            : theme.color.accent)
                               : theme.color.textDisabled
                        font.underline: detail.hasSource && sourceMouse.containsMouse
                        elide: Text.ElideLeft
                        Layout.maximumWidth: detail.width / 2
                        PhToolTip {
                            hovered: sourceMouse.containsMouse
                            text: detail.entry.file ?? ""
                        }

                        MouseArea {
                            id: sourceMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            enabled: detail.hasSource
                            cursorShape: Qt.PointingHandCursor
                            onClicked: logModel.openSource()
                        }
                    }
                }

                PhScrollView {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true

                    PhTextArea {
                        id: detailText
                        text: detail.entry.message ?? ""
                        readOnly: true
                        selectByMouse: true
                        textFormat: TextEdit.PlainText
                        wrapMode: TextEdit.Wrap
                        color: detail.entry.levelColor ?? theme.color.text
                        selectionColor: theme.color.selection
                        selectedTextColor: theme.color.selectionText
                        font.pixelSize: theme.font.size.normal
                        font.family: theme.font.mono
                        background: null
                        padding: 0

                        MouseArea {
                            anchors.fill: parent
                            acceptedButtons: Qt.RightButton
                            onClicked: editor.showEditMenu(detailText)
                        }
                    }
                }
            }
        }

        // The prompt: runs a line, answered in the list above. Only while the
        // project has a language that can.
        Rectangle {
            id: prompt
            objectName: "prompt"
            property var completions: []
            property int completionIndex: -1

            function dropCompletions() {
                completions = []
                completionIndex = -1
            }

            function run() {
                if (input.text.trim().length === 0)
                    return
                logPrompt.run(input.text)
                input.clear()
                // Whoever asks wants the answer, wherever the list was.
                logList.followTail = true
            }

            function show(line) {
                input.text = line
                input.cursorPosition = line.length
            }

            function apply(item) {
                input.remove(item.replacementStart, item.replacementEnd)
                input.insert(item.replacementStart, item.text)
                dropCompletions()
                input.forceActiveFocus()
            }

            // After a word only: with none there is nothing to complete, and
            // at the start of a further line Tab indents.
            function complete() {
                const before = input.text.slice(0, input.cursorPosition)
                if (!/[\w.]$/.test(before)) {
                    if (/\n[ \t]*$/.test(before))
                        input.insert(input.cursorPosition, "    ")
                    return
                }
                const items = logPrompt.complete(input.text, input.cursorPosition)
                if (items.length === 1) {
                    apply(items[0])
                    return
                }
                completions = items
                completionIndex = items.length > 0 ? 0 : -1
            }

            function moveCompletion(delta) {
                const count = completions.length
                completionIndex = (completionIndex + delta + count) % count
            }

            visible: logPrompt.languages.length > 0
            Layout.fillWidth: true
            // Grows with what is typed, up to a few lines.
            implicitHeight: Math.max(26, Math.min(input.implicitHeight, 110))
            color: theme.color.surface
            border.color: input.activeFocus ? theme.color.focusRing
                                            : theme.color.borderSubtle
            radius: theme.metric.radius

            PhCompletionPopup {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.top
                anchors.bottomMargin: 4
                items: prompt.completions
                currentIndex: prompt.completionIndex
                maximumHeight: Math.min(220, prompt.y - 8)
                applyCompletion: item => prompt.apply(item)
                moveCurrentIndex: index => prompt.completionIndex = index
            }

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 8
                spacing: 2

                Text {
                    Layout.alignment: Qt.AlignTop
                    Layout.topMargin: input.topPadding
                    text: ">>>"
                    color: theme.color.syntax.value
                    font: input.font
                }

                PhScrollView {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true

                    PhTextArea {
                        id: input
                        objectName: "promptInput"
                        textFormat: TextEdit.PlainText
                        wrapMode: TextEdit.Wrap
                        color: theme.color.textStrong
                        font.pixelSize: theme.font.size.normal
                        font.family: theme.font.mono
                        topPadding: 5
                        bottomPadding: 5
                        placeholderText: "Run " + logPrompt.language
                                         + "  (Tab completes, Shift+Enter adds a line)"
                        // What was offered was for the text as it stood.
                        onTextChanged: prompt.dropCompletions()

                        Keys.onPressed: event => {
                            const offered = prompt.completions.length > 0
                            const enter = event.key === Qt.Key_Return
                                          || event.key === Qt.Key_Enter
                            event.accepted = true
                            if (enter && (event.modifiers & Qt.ShiftModifier))
                                input.insert(input.cursorPosition, "\n")
                            else if (offered && (enter || event.key === Qt.Key_Tab))
                                prompt.apply(prompt.completions[prompt.completionIndex])
                            else if (enter)
                                prompt.run()
                            else if (event.key === Qt.Key_Tab)
                                prompt.complete()
                            else if (offered && event.key === Qt.Key_Escape)
                                prompt.dropCompletions()
                            else if (offered && event.key === Qt.Key_Down)
                                prompt.moveCompletion(1)
                            else if (offered && event.key === Qt.Key_Up)
                                prompt.moveCompletion(-1)
                            else if (event.key === Qt.Key_Up
                                     && input.text.lastIndexOf("\n", input.cursorPosition - 1) < 0)
                                prompt.show(logPrompt.previousHistory(input.text))
                            else if (event.key === Qt.Key_Down
                                     && input.text.indexOf("\n", input.cursorPosition) < 0)
                                prompt.show(logPrompt.nextHistory(input.text))
                            else
                                event.accepted = false
                        }

                        MouseArea {
                            anchors.fill: parent
                            acceptedButtons: Qt.RightButton
                            onClicked: editor.showEditMenu(input)
                        }
                    }
                }

                PhComboBox {
                    visible: logPrompt.languages.length > 1
                    Layout.preferredWidth: 100
                    Layout.preferredHeight: 22
                    Layout.rightMargin: 2
                    model: logPrompt.languages
                    currentIndex: logPrompt.languages.indexOf(logPrompt.language)
                    onActivated: logPrompt.language = currentText
                }
            }
        }
    }

    // Filtering or collapsing resets the model, which drops the scroll position.
    Connections {
        target: logModel
        function onModelReset() {
            if (logList.followTail)
                Qt.callLater(logList.positionViewAtEnd)
        }
    }
}
