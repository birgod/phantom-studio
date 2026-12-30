import QtQuick
import QtQuick.Controls
import PhantomEditor

// Where what a Text layer says is typed, beside the layer, which shows every
// letter as it comes. Enter begins another line; Esc, Ctrl+Enter and a click
// anywhere else are done with it.
Rectangle {
    id: root

    // The PhSceneCompositeView it is in, as large as this one's parent.
    required property var view

    readonly property rect at: view.writingRect
    readonly property real gap: 8

    visible: view.writing
    width: Math.min(Math.max(at.width, 240), 480, parent.width - gap * 2)
    height: Math.min(area.implicitHeight + 2, 160)
    // Below the layer, above it where there is no room, and always seen whole.
    x: Math.max(gap, Math.min(at.x, parent.width - width - gap))
    y: {
        const below = at.y + at.height + gap
        const above = at.y - height - gap
        const last = parent.height - height - gap
        return below <= last || above < gap ? Math.max(gap, Math.min(below, last)) : above
    }

    color: theme.color.field.background
    radius: theme.metric.radiusSmall
    border.width: 1
    border.color: theme.color.focusRing

    function finish() {
        view.finishWriting()
        view.forceActiveFocus()
    }

    Connections {
        target: root.view
        function onWritingStarted(text) {
            area.taking = true
            area.text = text
            area.taking = false
            area.forceActiveFocus()
            area.selectAll()
        }
    }

    Flickable {
        anchors.fill: parent
        anchors.margins: 1
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: PhScrollBar {}

        TextArea.flickable: PhTextArea {
            id: area
            objectName: "writtenText"
            property bool taking: false
            selectByMouse: true
            textFormat: TextEdit.PlainText
            wrapMode: TextEdit.Wrap
            color: theme.color.text
            selectionColor: theme.color.selection
            selectedTextColor: theme.color.selectionText
            font.pixelSize: theme.font.size.normal
            leftPadding: 6
            rightPadding: 6
            topPadding: 5
            bottomPadding: 5
            background: Item {}

            onTextChanged: if (!taking) root.view.writeText(text)
            onActiveFocusChanged: if (!activeFocus) root.view.finishWriting()
            Keys.onPressed: event => {
                const enter = event.key === Qt.Key_Return || event.key === Qt.Key_Enter
                if (event.key === Qt.Key_Escape
                        || (enter && (event.modifiers & Qt.ControlModifier))) {
                    root.finish()
                    event.accepted = true
                }
            }
            onPressed: event => {
                if (event.button === Qt.RightButton)
                    editor.showEditMenu(area)
            }
        }
    }
}
