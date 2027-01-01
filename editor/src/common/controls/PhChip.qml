import QtQuick

// A word in a rounded box that takes a click: one of a few to narrow a list
// down by, or a short value that is chosen rather than typed. As wide as its
// word; given less, the word is cut short.
Rectangle {
    id: chip

    property string text: ""
    property string iconName: ""
    property bool isChosen: false
    property color textColor: !enabled ? theme.color.textDisabled
                            : isChosen ? theme.color.text : theme.color.textMuted
    property color iconColor: textColor
    readonly property bool hovered: press.containsMouse
    readonly property bool truncated: word.truncated
    // Left of what is in it, and right of it.
    property real sidePadding: 8
    property real endPadding: sidePadding

    signal clicked()

    implicitWidth: sidePadding + endPadding + (iconName !== "" ? icon.width : 0)
                   + (text !== "" ? Math.ceil(word.implicitWidth) : 0)
                   + (iconName !== "" && text !== "" ? 4 : 0)
    implicitHeight: word.implicitHeight + 6
    radius: height / 2
    color: isChosen ? theme.color.selectionSoft
         : hovered ? theme.color.rowHover
         : theme.color.control.background
    border.width: 1
    border.color: isChosen ? theme.color.accent : "transparent"

    PhIcon {
        id: icon
        anchors { left: parent.left; leftMargin: chip.sidePadding
                  verticalCenter: parent.verticalCenter }
        visible: chip.iconName !== ""
        name: chip.iconName
        color: chip.iconColor
        size: 12
    }
    PhLabel {
        id: word
        anchors { left: chip.iconName !== "" ? icon.right : parent.left
                  leftMargin: chip.iconName !== "" ? 4 : chip.sidePadding
                  right: parent.right; rightMargin: chip.endPadding
                  verticalCenter: parent.verticalCenter }
        visible: chip.text !== ""
        color: chip.textColor
        elide: Text.ElideRight
        textFormat: Text.PlainText
        text: chip.text
    }
    MouseArea {
        id: press
        anchors.fill: parent
        hoverEnabled: true
        onClicked: chip.clicked()
    }
}
