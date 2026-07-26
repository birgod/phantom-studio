import QtQuick
import QtQuick.Controls

// Editor radio button building block.
RadioButton {
    id: control
    padding: 0
    font.pixelSize: theme.font.size.normal
    implicitHeight: theme.metric.rowHeight

    indicator: Rectangle {
        implicitWidth: 14; implicitHeight: 14; radius: 7
        x: 0; y: (control.height - height) / 2
        color: theme.color.control.background
        border.color: control.activeFocus ? theme.color.focusRing
                                          : theme.color.control.border
        Rectangle {
            anchors.centerIn: parent
            width: 6; height: 6; radius: 3
            color: theme.color.accent
            visible: control.checked
        }
    }
    contentItem: Text {
        text: control.text
        color: control.enabled ? theme.color.control.text
                               : theme.color.control.textDisabled
        font: control.font
        verticalAlignment: Text.AlignVCenter
        leftPadding: control.indicator.width + theme.metric.spacingSmall + 1
    }
}
