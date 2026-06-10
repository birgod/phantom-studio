import QtQuick
import QtQuick.Controls

// Editor tool button building block: flat and compact, for small inline
// actions (panel toolbars, row buttons).
ToolButton {
    id: control
    padding: 4
    font.pixelSize: 10

    contentItem: Text {
        text: control.text
        color: control.enabled ? "#aaaaaa" : "#555555"
        font: control.font
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
    }
    background: Rectangle {
        radius: 3
        color: control.down ? "#333333"
             : control.hovered && control.enabled ? "#3a3a3a" : "transparent"
    }
}
