import QtQuick
import QtQuick.Controls

// Editor bool building block: a compact toggle switch, replacing the
// default-styled CheckBox in editor panels. The switch sits at the right edge
// of the control, so give it fillWidth/width to right-align it in a row.
// Animations run only on user interaction (hovered), so value changes from
// selection switches or first show snap instantly — and they are skipped
// entirely when the theme turns animations off (low-power targets).
Switch {
    id: control
    padding: 0
    implicitWidth: indicator.implicitWidth
                 + (text.length > 0 ? contentItem.implicitWidth + theme.metric.spacing : 0)
    implicitHeight: theme.metric.rowHeight

    readonly property bool _animate: control.hovered && theme.animations

    indicator: Rectangle {
        implicitWidth: 30; implicitHeight: 14
        x: control.width - width; y: (control.height - height) / 2
        radius: height / 2
        color: control.checked ? theme.color.accent
                               : theme.color.control.background
        border.color: control.activeFocus ? theme.color.focusRing
                                          : theme.color.control.border
        Behavior on color { enabled: control._animate; ColorAnimation { duration: 100 } }
        Rectangle {
            x: control.checked ? parent.width - width - 2 : 2
            anchors.verticalCenter: parent.verticalCenter
            width: 10; height: 10; radius: 5
            color: control.checked ? theme.color.textOnAccent
                                   : theme.color.textMuted
            Behavior on x { enabled: control._animate; NumberAnimation { duration: 100 } }
        }
    }

    contentItem: Text {
        text: control.text
        color: theme.color.control.text
        font.pixelSize: theme.font.size.normal
        verticalAlignment: Text.AlignVCenter
        rightPadding: control.indicator.width
                    + (control.text.length > 0 ? theme.metric.spacing : 0)
    }

    // Switch inherits AbstractButton's full-control hit area. Some callers
    // stretch this control across a property row to keep the indicator aligned
    // right, so absorb presses in that extra area and toggle only from the
    // visible switch button.
    MouseArea {
        anchors { left: parent.left; top: parent.top; bottom: parent.bottom }
        width: Math.max(0, control.indicator.x)
    }
}
