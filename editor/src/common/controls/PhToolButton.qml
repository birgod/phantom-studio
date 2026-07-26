import QtQuick
import QtQuick.Controls

// Editor tool button building block: flat and compact, for small inline
// actions (panel toolbars, row buttons).
ToolButton {
    id: control
    padding: theme.metric.spacingSmall
    font.pixelSize: theme.font.size.small

    contentItem: Text {
        text: control.text
        color: control.enabled ? theme.color.control.flatText
                               : theme.color.control.textDisabled
        font: control.font
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
    }
    background: Rectangle {
        radius: theme.metric.radius
        color: control.down ? theme.color.control.flatPressed
             : control.hovered && control.enabled ? theme.color.control.flatHover
             : "transparent"
    }
}
