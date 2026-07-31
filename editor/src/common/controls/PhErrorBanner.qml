import QtQuick

// An inline "this is broken, and here is why" strip, for an object that is
// still in the scene but not doing its job -- a script that does not compile,
// a class whose file was deleted.
//
// The message is the compiler's or the engine's own words and can run to
// several lines, so it is selectable: fixing the problem usually starts with
// pasting it somewhere. Invisible and zero-height when there is nothing wrong,
// so a caller can bind `text` unconditionally.
Rectangle {
    id: root

    property alias text: message.text

    visible: message.text.length > 0
    implicitHeight: visible ? message.implicitHeight + 12 : 0
    color: theme.color.banner.errorBackground
    border.color: theme.color.banner.errorBorder
    border.width: 1
    radius: theme.metric.spacingSmall

    TextEdit {
        id: message
        anchors { left: parent.left; right: parent.right; verticalCenter: parent.verticalCenter
                  leftMargin: 8; rightMargin: 8 }
        readOnly: true
        selectByMouse: true
        textFormat: TextEdit.PlainText
        wrapMode: TextEdit.Wrap
        color: theme.color.banner.errorText
        font.pixelSize: theme.font.size.normal
        font.family: "monospace"
    }
}
