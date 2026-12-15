import QtQuick
import PhantomEditor

// Small toggle/momentary button of the viewport overlays (the 2D toolbar, the
// graph's home). Shows `icon` when set (a bundled Tabler name,
// tools/icon/add.py), else `label`. Flat: it sits on a ViewportButtonGroup,
// which draws the base, and lights only when hovered or checked.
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
    // Round, to sit in the group's rounded ends.
    radius: height / 2
    opacity: btn.active ? 1.0 : 0.4
    color: checked ? theme.color.viewport.buttonChecked
                    : (btnArea.containsMouse && btn.active
                       ? theme.color.viewport.buttonHover : "transparent")
    border.color: theme.color.viewport.borderChecked
    border.width: checked ? 1 : 0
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
