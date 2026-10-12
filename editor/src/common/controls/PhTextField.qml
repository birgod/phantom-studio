import QtQuick
import QtQuick.Controls

// Editor text field building block. The look — colours, padding, background,
// selection — comes from the PhantomStyle TextField; this adds the three
// things a style cannot provide:
//   - a native edit context menu (Cut/Copy/Paste/Select All), replacing Qt
//     Quick Controls' built-in QML popup;
//   - an optional channel/axis accent bar;
//   - a focus ring that survives call sites replacing `background`;
//   - while not being edited, the start of a text too long to fit: a value's
//     leading digits, not "…000" with them scrolled away.
TextField {
    id: control

    function showStart() {
        if (!activeFocus)
            ensureVisible(0)
    }
    onTextChanged: showStart()
    onWidthChanged: showStart()
    onActiveFocusChanged: showStart()

    // Optional left accent bar (e.g. axis/channel tint). When set, leave room
    // for it with `leftPadding: control.accentLeftPadding`.
    property color accentColor: "transparent"
    readonly property real accentLeftPadding: 9

    // Accent bar inside the left edge, shown only when a color is given.
    Rectangle {
        visible: control.accentColor.a > 0
        anchors.left: parent.left
        anchors.leftMargin: 2
        anchors.verticalCenter: parent.verticalCenter
        width: 3
        height: parent.height - 4
        radius: 1
        color: control.accentColor
    }

    // Drawn above the background so the highlight survives even when
    // `background` is overridden per instance (Name/Tag, numeric/color fields…),
    // which would otherwise drop the style's own focus border.
    Rectangle {
        anchors.fill: parent
        color: "transparent"
        radius: control.background ? control.background.radius : theme.metric.radius
        border.color: theme.color.focusRing
        border.width: 1
        visible: control.activeFocus
    }

    // Right-click → native edit menu. Only RightButton is grabbed so left
    // clicks still reach the field for cursor placement / selection.
    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.RightButton
        onClicked: editor.showEditMenu(control)
    }
}
