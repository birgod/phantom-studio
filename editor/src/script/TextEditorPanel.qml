import QtQuick
import QtQuick.Layouts
import Phantom
import PhantomEditor

// Editing surface for text and script assets. One panel per open document; the
// document itself is `textEditorModel`, set per instance from PhMainWindow.
Rectangle {
    id: root
    color: theme.color.background

    property var completionItems: []
    property int completionIndex: -1

    readonly property int indentWidth: 4

    // The first problem the analyser found, shown as one line. A full squiggle
    // overlay wants a real text-document model; this already tells the author
    // that something is wrong and where.
    readonly property string firstDiagnostic: {
        const list = textEditorModel.diagnostics
        if (!list || list.length === 0)
            return ""
        const d = list[0]
        return qsTr("Line %1: %2").arg(d.line + 1).arg(d.message)
    }
    readonly property bool firstDiagnosticIsError: {
        const list = textEditorModel.diagnostics
        return list && list.length > 0 && list[0].severity === 1
    }

    function applyCompletion(item) {
        const start = Math.max(0, item.replacementStart)
        const end = Math.max(start, item.replacementEnd)
        editor.text = editor.text.slice(0, start) + item.text + editor.text.slice(end)
        editor.cursorPosition = start + item.text.length
        completionItems = []
        completionIndex = -1
        editor.forceActiveFocus()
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
        const items = textEditorModel.complete(editor.text, editor.cursorPosition)
        if (items.length === 1) {
            applyCompletion(items[0])
            return
        }
        completionItems = items.slice(0, 12)
        completionIndex = completionItems.length > 0 ? 0 : -1
    }

    // 1-based. NoWrap makes every text line one visual row, so the row height
    // is exact without font metrics.
    function revealLine(line) {
        const lines = editor.text.split("\n")
        const target = Math.max(1, Math.min(line, lines.length))
        let offset = 0
        for (let i = 0; i < target - 1; ++i)
            offset += lines[i].length + 1
        editor.cursorPosition = offset
        editor.forceActiveFocus()

        const flick = scrollView.contentItem as Flickable
        if (!flick || editor.lineCount === 0)
            return
        const rowHeight = editor.contentHeight / editor.lineCount
        const y = editor.topPadding + (target - 1) * rowHeight
        const maxY = Math.max(0, flick.contentHeight - flick.height)
        flick.contentY = Math.max(0, Math.min(maxY, y - flick.height / 3))
    }

    Connections {
        target: textEditorModel
        // Deferred: a document opened for this request has not laid out yet.
        function onLineRevealRequested(line) { Qt.callLater(root.revealLine, line) }
    }

    function commit() {
        textEditorModel.text = editor.text
    }

    function save() {
        commit()
        textEditorModel.save()
    }

    function run() {
        commit()
        textEditorModel.run()
    }

    // As the document indents already: Go's own format is tabs.
    function insertIndent() {
        const tabs = /^\t/m.test(editor.text)
        editor.insert(editor.cursorPosition, tabs ? "\t" : " ".repeat(indentWidth))
    }

    // The model is the document: adopt its text unless the user is typing into
    // this view, which is also what makes an external reload show up.
    function syncFromModel() {
        if (!editor.activeFocus)
            editor.text = textEditorModel.text
    }

    Connections {
        target: textEditorModel
        function onTextChanged() { root.syncFromModel() }
        function onDocumentChanged() { editor.text = textEditorModel.text }
    }

    Component.onCompleted: editor.text = textEditorModel.text

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // ── Toolbar ──────────────────────────────────────────────────────
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: 28
            color: theme.color.surfaceRaised

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 8
                anchors.rightMargin: 4
                spacing: 6

                PhLabel {
                    text: textEditorModel.title + (textEditorModel.dirty ? " *" : "")
                    color: theme.color.textStrong
                }

                PhLabel {
                    visible: textEditorModel.language.length > 0
                    text: textEditorModel.language
                    color: theme.color.textMuted
                }

                Item { Layout.fillWidth: true }

                PhToolButton {
                    text: qsTr("Run")
                    visible: textEditorModel.runnable
                    enabled: textEditorModel.language.length > 0
                    onClicked: root.run()
                }

                PhToolButton {
                    text: qsTr("Reload")
                    onClicked: textEditorModel.reloadFromDisk()
                }

                PhToolButton {
                    text: qsTr("Save")
                    enabled: textEditorModel.dirty
                    onClicked: root.save()
                }
            }
        }

        // ── Diagnostics ──────────────────────────────────────────────────
        Rectangle {
            Layout.fillWidth: true
            visible: root.firstDiagnostic !== ""
            implicitHeight: diagnosticLabel.implicitHeight + 8
            color: theme.color.surfaceAlt

            PhLabel {
                id: diagnosticLabel
                anchors.fill: parent
                anchors.margins: 4
                text: root.firstDiagnostic
                wrapMode: Text.Wrap
                color: root.firstDiagnosticIsError ? theme.color.error
                                                   : theme.color.textMuted
            }
        }

        // ── Editor ───────────────────────────────────────────────────────
        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true

            PhCompletionPopup {
                id: completionPopup
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                z: 1
                items: root.completionItems
                currentIndex: root.completionIndex
                maximumHeight: 200
                applyCompletion: item => root.applyCompletion(item)
                moveCurrentIndex: index => root.completionIndex = index
            }

            PhScrollView {
                id: scrollView
                anchors.fill: parent
                clip: true

                Row {
                    spacing: 0

                    // Gutter. NoWrap means one text line is one visual line, so
                    // dividing the content height gives the exact row height
                    // without guessing at font metrics.
                    Column {
                        id: gutter
                        width: gutterMetrics.width + 16
                        topPadding: editor.topPadding

                        TextMetrics {
                            id: gutterMetrics
                            font: editor.font
                            text: String(Math.max(99, editor.lineCount))
                        }

                        Repeater {
                            model: editor.lineCount

                            PhLabel {
                                width: gutter.width - 8
                                height: editor.lineCount > 0
                                        ? editor.contentHeight / editor.lineCount : 0
                                horizontalAlignment: Text.AlignRight
                                verticalAlignment: Text.AlignVCenter
                                text: String(index + 1)
                                font: editor.font
                                color: theme.color.textMuted
                            }
                        }
                    }

                    PhTextArea {
                        id: editor
                        // Content width normally, but never narrower than the
                        // panel: an empty document must still be clickable.
                        width: Math.max(implicitWidth, root.width - gutter.width)
                        selectByMouse: true
                        textFormat: TextEdit.PlainText
                        wrapMode: TextEdit.NoWrap
                        color: theme.color.textStrong
                        selectionColor: theme.color.selection
                        selectedTextColor: theme.color.selectionText
                        font.pixelSize: theme.font.size.normal
                        font.family: theme.font.mono
                        tabStopDistance: root.indentWidth * editorMetrics.advanceWidth(" ")

                        FontMetrics {
                            id: editorMetrics
                            font: editor.font
                        }

                        PhCodeHighlighter {
                            textDocument: editor.textDocument
                            language: textEditorModel.language
                            keywordColor: theme.color.syntax.keyword
                            stringColor: theme.color.syntax.string
                            commentColor: theme.color.syntax.comment
                            numberColor: theme.color.syntax.number
                        }

                        onTextChanged: if (activeFocus) root.commit()

                        Keys.onPressed: (event) => {
                            if (event.key === Qt.Key_S && (event.modifiers & Qt.ControlModifier)) {
                                root.save()
                                event.accepted = true
                            } else if ((event.key === Qt.Key_Return || event.key === Qt.Key_Enter)
                                       && (event.modifiers & Qt.ControlModifier)) {
                                root.run()
                                event.accepted = true
                            } else if (event.key === Qt.Key_Space && (event.modifiers & Qt.ControlModifier)) {
                                root.requestCompletion()
                                event.accepted = true
                            } else if (event.key === Qt.Key_Tab && root.completionItems.length === 0) {
                                root.insertIndent()
                                event.accepted = true
                            } else if (event.key === Qt.Key_Escape) {
                                root.completionItems = []
                                root.completionIndex = -1
                                event.accepted = true
                            } else if (root.completionItems.length > 0) {
                                if (event.key === Qt.Key_Down)
                                    event.accepted = root.moveCompletion(1)
                                else if (event.key === Qt.Key_Up)
                                    event.accepted = root.moveCompletion(-1)
                                else if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter
                                         || event.key === Qt.Key_Tab)
                                    event.accepted = root.applySelectedCompletion()
                            }
                        }
                    }
                }
            }
        }

        // ── Status ───────────────────────────────────────────────────────
        Rectangle {
            Layout.fillWidth: true
            visible: textEditorModel.status.length > 0
            implicitHeight: statusLabel.implicitHeight + 8
            color: theme.color.surfaceRaised

            PhLabel {
                id: statusLabel
                anchors.fill: parent
                anchors.margins: 4
                text: textEditorModel.status
                wrapMode: Text.Wrap
                font.family: theme.font.mono
                color: textEditorModel.statusIsError ? theme.color.error : theme.color.textMuted
            }
        }
    }
}
