import QtQuick
import QtQuick.Controls

// Editor radio button building block with consistent dark styling.
RadioButton {
    id: control
    padding: 0
    font.pixelSize: 11
    implicitHeight: 20

    indicator: Rectangle {
        implicitWidth: 14; implicitHeight: 14; radius: 7
        x: 0; y: (control.height - height) / 2
        color: "#3c3c3c"
        border.color: control.activeFocus ? "#4ec9b0" : "#555555"
        Rectangle {
            anchors.centerIn: parent
            width: 6; height: 6; radius: 3
            color: "#4ec9b0"
            visible: control.checked
        }
    }
    contentItem: Text {
        text: control.text
        color: control.enabled ? "#cccccc" : "#666666"
        font: control.font
        verticalAlignment: Text.AlignVCenter
        leftPadding: control.indicator.width + 5
    }
}
