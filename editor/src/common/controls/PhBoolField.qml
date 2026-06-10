import QtQuick
import QtQuick.Controls

// Editor bool building block: a compact toggle switch with consistent dark
// styling, replacing the default-styled CheckBox in editor panels. The switch
// sits at the right edge of the control, so give it fillWidth/width to
// right-align it in a row. Animations run only on user interaction (hovered),
// so value changes from selection switches or first show snap instantly.
Switch {
    id: control
    padding: 0
    implicitWidth: indicator.implicitWidth + (text.length > 0 ? contentItem.implicitWidth + 6 : 0)
    implicitHeight: 20

    indicator: Rectangle {
        implicitWidth: 30; implicitHeight: 14
        x: control.width - width; y: (control.height - height) / 2
        radius: height / 2
        color: control.checked ? "#4ec9b0" : "#3c3c3c"
        border.color: control.activeFocus ? "#4ec9b0" : "#555555"
        Behavior on color { enabled: control.hovered; ColorAnimation { duration: 100 } }
        Rectangle {
            x: control.checked ? parent.width - width - 2 : 2
            anchors.verticalCenter: parent.verticalCenter
            width: 10; height: 10; radius: 5
            color: control.checked ? "#1e1e1e" : "#aaaaaa"
            Behavior on x { enabled: control.hovered; NumberAnimation { duration: 100 } }
        }
    }

    contentItem: Text {
        text: control.text; color: "#cccccc"; font.pixelSize: 11
        verticalAlignment: Text.AlignVCenter
        rightPadding: control.indicator.width + (control.text.length > 0 ? 6 : 0)
    }
}
