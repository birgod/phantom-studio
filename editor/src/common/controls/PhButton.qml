import QtQuick
import QtQuick.Controls

// Editor push button building block. All colours and metrics come from the
// active theme (see PhTheme / editor/themes/*.toml).
Button {
    id: control
    padding: theme.metric.spacingSmall + 1
    font.pixelSize: theme.font.size.normal

    contentItem: Text {
        text: control.text
        color: control.enabled ? theme.color.control.text
                               : theme.color.control.textDisabled
        font: control.font
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }
    background: Rectangle {
        radius: theme.metric.radiusSmall
        color: control.down ? theme.color.control.pressed
             : control.hovered && control.enabled ? theme.color.control.hover
             : theme.color.control.background
        border.color: control.visualFocus ? theme.color.focusRing
                                          : theme.color.control.border
    }
}
