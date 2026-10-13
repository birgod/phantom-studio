import QtQuick

// The edit shortcuts every scene view shares, acting on the selection:
// Delete / Backspace, Ctrl+D duplicate, Ctrl+C / Ctrl+X / Ctrl+V, Ctrl+A.
// The same keys the outliner answers to, so an edit does not depend on which
// panel was clicked last.
QtObject {
    required property var view

    // True when the key was one of these (and is then accepted).
    function handle(event) {
        const ctrl = (event.modifiers & Qt.ControlModifier) !== 0
        const others = (event.modifiers & (Qt.ShiftModifier | Qt.AltModifier)) !== 0
        if (others)
            return false
        if (!ctrl && (event.key === Qt.Key_Delete || event.key === Qt.Key_Backspace))
            view.deleteSelection()
        else if (ctrl && event.key === Qt.Key_D)
            view.duplicateSelection()
        else if (ctrl && event.key === Qt.Key_C)
            view.copySelection()
        else if (ctrl && event.key === Qt.Key_X)
            view.cutSelection()
        else if (ctrl && event.key === Qt.Key_V)
            view.pasteBesideSelection()
        else if (ctrl && event.key === Qt.Key_A)
            view.selectAll()
        else
            return false
        event.accepted = true
        return true
    }
}
