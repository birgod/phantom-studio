import QtQuick
import "../common/controls"

// Small toggle/momentary button of the viewport overlays (the 2D toolbar, the
// graph's home). Shows `icon` when set (a bundled Tabler name,
// tools/icon/add.py), else `label`.
Rectangle {
    id: btn
    property string label: ""
    property string icon: ""
    property bool checked: false
    // Shown dimmed and ignoring taps, rather than Item.enabled: false --
    // a disabled item gets no hover, and the tooltip is where an icon
    // button says why it is unavailable.
    property bool active: true
    signal tapped()
    // The icon tints with the same tokens as the label, so checked and
    // disabled states stay in step with the text buttons.
    readonly property color contentColor: btn.checked
            ? theme.color.viewport.textChecked
            : theme.color.viewport.text
    // The 3D viewport's buttons are this size; the two panels sit side by
    // side, so their controls read as one set.
    implicitWidth: btn.icon !== "" ? 26 : Math.max(26, btnText.implicitWidth + 16)
    implicitHeight: 26
    radius: 3
    opacity: btn.active ? 1.0 : 0.4
    color: checked ? theme.color.viewport.buttonChecked
                    : (btnArea.containsMouse ? theme.color.viewport.buttonHover
                                             : theme.color.viewport.button)
    border.color: checked ? theme.color.viewport.borderChecked
                           : theme.color.viewport.border
    border.width: 1
    // An icon button keeps its label as the tooltip, so the mode and its
    // shortcut stay discoverable without widening the toolbar.
    PhToolTip {
        hovered: btnArea.containsMouse
        text: btn.icon !== "" ? btn.label : ""
    }
    Text {
        id: btnText
        visible: btn.icon === ""
        anchors.centerIn: parent
        text: btn.label
        color: btn.contentColor
        font.pixelSize: theme.font.size.normal
    }
    Image {
        visible: btn.icon !== ""
        anchors.centerIn: parent
        sourceSize: Qt.size(16, 16)
        smooth: true
        source: btn.icon === "" ? "" : "image://phicon/" + btn.icon
                + "?color=" + encodeURIComponent(btn.contentColor)
    }
    MouseArea {
        id: btnArea
        anchors.fill: parent
        hoverEnabled: true
        onClicked: if (btn.active) btn.tapped()
    }
}
