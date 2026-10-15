import QtQuick

// Drag a numeric field sideways to change its value, the way Blender's number
// fields work, the sideways arrow showing only while it does. Covers the field
// while it is not being edited: a press that
// moves scrubs, a press that does not is a click that starts editing with the
// text selected, ready to be typed over. Once the field has focus this steps
// aside, so the mouse places the cursor and selects text as usual.
//
// Shift scrubs finer (x0.1), Ctrl coarser (x10). The wheel's Shift is x10;
// here it follows Blender, where a drag is more often refined than hurried.
MouseArea {
    id: area

    // The field this lies over; a plain click focuses it.
    required property PhTextField field
    // Value change per pixelsPerStep pixels, before modifiers.
    property real step: 0.01
    property real pixelsPerStep: 1

    readonly property bool scrubbing: _scrubbing

    // The total change since the scrub began, each movement scaled by the
    // modifiers held while making it.
    signal scrubStarted()
    signal scrubbed(real total)
    signal scrubFinished()

    property bool _scrubbing: false
    property real _pressX: 0
    property real _lastX: 0
    property real _total: 0

    // Past this, a press is a drag rather than a click that wobbled.
    readonly property real _threshold: 3

    anchors.fill: parent
    enabled: !field.activeFocus
    acceptedButtons: Qt.LeftButton
    hoverEnabled: true
    // A text cursor until the drag begins: the sideways arrow is wide enough
    // to cover the value being read.
    cursorShape: _scrubbing ? Qt.SizeHorCursor : Qt.IBeamCursor
    // The panel's scroll view must not take a sideways drag for its own.
    preventStealing: true

    function finish() {
        if (!_scrubbing) return
        _scrubbing = false
        scrubFinished()
    }

    onPressed: mouse => { _pressX = mouse.x; _lastX = mouse.x; _total = 0 }
    onPositionChanged: mouse => {
        if (!pressed) return
        if (!_scrubbing) {
            if (Math.abs(mouse.x - _pressX) < _threshold) return
            _scrubbing = true
            scrubStarted()
        }
        var factor = (mouse.modifiers & Qt.ShiftModifier) ? 0.1
                   : (mouse.modifiers & Qt.ControlModifier) ? 10 : 1
        _total += (mouse.x - _lastX) / pixelsPerStep * step * factor
        _lastX = mouse.x
        scrubbed(_total)
    }
    onReleased: {
        if (_scrubbing) {
            finish()
            return
        }
        // The same focusing click as any PhTextField's.
        field.beginEditing()
    }
    onCanceled: finish()
}
