import QtQuick
import QtQuick.Controls

// A field for text that runs over several lines (the "multiline" widget: an
// agent's instructions, a Text node's text). It grows with what it holds up to
// maximumHeight and then scrolls, wrapping at its width. Enter starts a new
// line; the text is committed when focus leaves or on Ctrl+Enter, and Escape
// puts back what was there.
Rectangle {
    id: root

    // The value as the model has it; shown again whenever it changes while
    // the field is not being edited.
    property string text: ""
    property string placeholderText: ""
    property real minimumHeight: 52
    property real maximumHeight: 260

    // What is in the field, committed or not.
    readonly property alias current: area.text
    // Whether someone is typing in it.
    readonly property bool editing: area.activeFocus

    signal commit(string text)

    function startEditing() {
        area.forceActiveFocus()
        area.cursorPosition = area.length
    }

    function finish() {
        if (area.text !== root.text)
            root.commit(area.text)
    }

    implicitHeight: Math.max(minimumHeight,
                             Math.min(maximumHeight, area.implicitHeight + 2))
    color: theme.color.field.backgroundFlat
    radius: theme.metric.radiusSmall
    border.width: 1
    border.color: area.activeFocus ? theme.color.focusRing : "transparent"

    onTextChanged: if (!area.activeFocus) area.text = text
    Component.onCompleted: area.text = text

    // The text area fills the flickable (TextArea.flickable), so all of the
    // field takes the click and the view follows the cursor. Inside a
    // ScrollView it stayed one line tall, drawing the rest outside itself
    // where clicks did not reach it.
    Flickable {
        id: flick
        anchors.fill: parent
        anchors.margins: 1
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: PhScrollBar {}

        TextArea.flickable: PhTextArea {
            id: area
            selectByMouse: true
            textFormat: TextEdit.PlainText
            wrapMode: TextEdit.Wrap
            placeholderText: root.placeholderText
            color: theme.color.text
            selectionColor: theme.color.selection
            selectedTextColor: theme.color.selectionText
            font.pixelSize: theme.font.size.small
            leftPadding: 3
            rightPadding: 3
            topPadding: 4
            bottomPadding: 4
            background: Item {}

            onActiveFocusChanged: if (!activeFocus) root.finish()
            Keys.onPressed: event => {
                if ((event.modifiers & Qt.ControlModifier)
                        && (event.key === Qt.Key_Return || event.key === Qt.Key_Enter)) {
                    root.finish()
                    focus = false
                    event.accepted = true
                } else if (event.key === Qt.Key_Escape) {
                    text = root.text
                    focus = false
                    event.accepted = true
                }
            }
            // Right-click → native edit menu, as PhTextField has.
            onPressed: event => {
                if (event.button === Qt.RightButton)
                    editor.showEditMenu(area)
            }
        }
    }
}
