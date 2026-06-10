import QtQuick
import QtQuick.Controls

// Editor push button building block with consistent dark styling.
Button {
    id: control
    padding: 5
    font.pixelSize: 11

    contentItem: Text {
        text: control.text
        color: control.enabled ? "#cccccc" : "#666666"
        font: control.font
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }
    background: Rectangle {
        radius: 2
        color: control.down ? "#2d2d2d"
             : control.hovered && control.enabled ? "#454545" : "#3c3c3c"
        border.color: control.visualFocus ? "#4ec9b0" : "#555555"
    }
}
