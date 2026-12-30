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
//     leading digits, not "…000" with them scrolled away;
//   - one click behaviour on every platform: the click that starts editing
//     selects the whole value, ready to be typed over, and clicks after it
//     place the cursor where they land. Tab does as that first click.
TextField {
    id: control

    // The click that focuses the field selects all of it. Off for a field
    // whose text is added to rather than replaced.
    property bool selectAllOnFocusClick: true

    // Start editing with the whole value selected; what a focusing click does
    // (PhScrubArea too, for a click that did not become a drag).
    function beginEditing() {
        forceActiveFocus(Qt.MouseFocusReason)
        selectAll()
    }

    function showStart() {
        if (!activeFocus)
            ensureVisible(0)
    }
    onTextChanged: showStart()
    onWidthChanged: showStart()
    onActiveFocusChanged: {
        showStart()
        // After what the field itself does with the focus, which may be to
        // write its text anew.
        if (activeFocus && selectAllOnFocusClick && !readOnly
            && (focusReason === Qt.TabFocusReason || focusReason === Qt.BacktabFocusReason))
            Qt.callLater(control.selectAll)
    }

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

    // The focusing click. Taken here rather than left to TextInput, which
    // would place the cursor (or start a drag selection) the way each
    // platform's style does. Once the field has focus this steps aside, so
    // later clicks place the cursor and drags select as usual.
    MouseArea {
        id: focusClick
        anchors.fill: parent
        // Held through its own release: disabled mid-press, it would hand the
        // rest of the click to TextInput, which never saw it start.
        enabled: control.selectAllOnFocusClick && !control.readOnly
                 && (!control.activeFocus || focusClick.pressed)
        acceptedButtons: Qt.LeftButton
        cursorShape: Qt.IBeamCursor
        onPressed: control.beginEditing()
    }

    // Right-click → native edit menu. Only RightButton is grabbed so left
    // clicks still reach the field for cursor placement / selection.
    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.RightButton
        onClicked: editor.showEditMenu(control)
    }
}
