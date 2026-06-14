import QtQuick
import QtQuick.Controls

// Editor text field building block: consistent dark styling plus a native edit
// context menu (Cut/Copy/Paste/Select All) that replaces Qt Quick Controls'
// built-in QML popup. Style defaults can be overridden per instance.
TextField {
    id: control
    color: "#dddddd"
    placeholderTextColor: "#777777"
    selectByMouse: true
    font.pixelSize: 12
    // Optional left accent bar (e.g. axis/channel tint). When set, leave room
    // for it with `leftPadding: control.accentLeftPadding`.
    property color accentColor: "transparent"
    readonly property real accentLeftPadding: 9

    background: Rectangle {
        color: "#1e1e1e"
        border.color: "#3c3c3c"
        radius: 3
    }

    // Accent bar inside the left edge, shown only when a color is given.
    Rectangle {
        visible: control.accentColor.a > 0
        anchors.left: parent.left
        anchors.leftMargin: 2
        anchors.verticalCenter: parent.verticalCenter
        width: 3
        height: parent.height - 4
        radius: 1
        color: control.accentColor
    }

    // Focus ring drawn above the background so the highlight survives even when
    // `background` is overridden per instance (Name/Tag, numeric/color fields…).
    Rectangle {
        anchors.fill: parent
        color: "transparent"
        radius: control.background ? control.background.radius : 3
        border.color: "#4ec9b0"
        border.width: 1
        visible: control.activeFocus
    }

    // Right-click → native edit menu. Only RightButton is grabbed so left
    // clicks still reach the field for cursor placement / selection.
    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.RightButton
        onClicked: editor.showEditMenu(control)
    }
}
