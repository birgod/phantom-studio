import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Editor dropdown building block: QML field + native QMenu list (QML combo
// popups clip and misposition inside QQuickWidget). `model` is a list of
// display strings, or of objects when `textRole` names the display key.
RowLayout {
    id: root
    property string label: ""
    // The panel's label column, when the panel has one: its width, and an
    // edge to drag it by.
    property PhLabelColumn labelColumn: null
    property real labelWidth: labelColumn ? labelColumn.width : 60
    property var model: []
    property string textRole: ""
    property int currentIndex: -1
    property bool _menuOpen: false
    property bool _editing: false
    signal activated(int index)
    signal editBegin()
    signal editEnd()
    // Emitted when the dropdown is about to open, before the (blocking) native
    // menu shows — an interaction-begin hook (cf. PhFloatField.editBegin).
    signal opened()

    readonly property int count: model ? model.length : 0
    readonly property string currentText: textAt(currentIndex)

    function textAt(i) {
        if (i < 0 || i >= count) return ""
        var item = model[i]
        return textRole.length > 0 ? (item[textRole] ?? "") : String(item)
    }
    function beginEditing() {
        if (_editing) return
        _editing = true
        editBegin()
    }
    function endEditing() {
        if (!_editing) return
        _editing = false
        editEnd()
    }
    function open() {
        root.opened()
        // Opening is the start of an edit even when the field already had
        // focus, which is the case for every pick after the first.
        root.beginEditing()
        root._menuOpen = true
        var options = []
        for (var i = 0; i < count; ++i) options.push(textAt(i))
        // Non-blocking: the result arrives via callback on a later event-loop
        // turn, so no nested loop runs inside this click handler (which is what
        // let the field be destroyed mid-handler and crash).
        editor.showChoiceMenu(options, currentIndex, function(idx) {
            root._menuOpen = false
            if (idx >= 0) {
                fieldRect.forceActiveFocus()
                // The host answers with a new currentIndex: writing it here
                // would end the host's binding, and the field would miss the
                // next undo.
                root.activated(idx)
                // A pick is a finished edit, not the middle of one. The field
                // keeps focus so it can be used again, so waiting for focus to
                // leave (as a text field does) leaves the gesture open -- and
                // an open gesture suppresses the panel refresh that rebuilds
                // the rows, so the panel stays on the pre-edit state until the
                // user clicks somewhere else. Deferred because the consumer's
                // commit is itself deferred (PropertyField.doCommit), and the
                // gesture has to outlast the value it brackets.
                Qt.callLater(root.endEditing)
            } else if (!fieldRect.activeFocus) root.endEditing()
        }, fieldRect)
    }

    Layout.fillWidth: true; spacing: 2
    Text { visible: label.length > 0; text: label; color: theme.color.textMuted
           font.pixelSize: theme.font.size.normal; Layout.preferredWidth: root.labelWidth
           PhLabelColumnHandle { column: root.labelColumn } }
    Rectangle {
        id: fieldRect
        Layout.fillWidth: true; implicitHeight: 24; radius: 2
        color: clickArea.containsMouse ? theme.color.control.hover
                                       : theme.color.control.background
        border.color: activeFocus || root._menuOpen
                      ? theme.color.focusRing : "transparent"
        border.width: 1
        activeFocusOnTab: true
        property bool clearFocusOnOutsidePress: true
        Keys.onSpacePressed: root.open()
        Keys.onDownPressed: root.open()
        onActiveFocusChanged: {
            if (activeFocus) root.beginEditing()
            else if (!root._menuOpen) root.endEditing()
        }
        Text {
            anchors { left: parent.left; right: chevron.left
                      verticalCenter: parent.verticalCenter; leftMargin: 4; rightMargin: 2 }
            text: root.currentText
            color: root.currentIndex >= 0 ? theme.color.control.text
                                          : theme.color.control.textDisabled
            font.pixelSize: theme.font.size.small; elide: Text.ElideMiddle
        }
        PhIcon {
            id: chevron
            anchors { right: parent.right; verticalCenter: parent.verticalCenter; rightMargin: 5 }
            name: "chevron-down"
            color: theme.color.textMuted
            size: 10
        }
        MouseArea {
            id: clickArea
            anchors.fill: parent; hoverEnabled: true
            onPressed: fieldRect.forceActiveFocus()
            onClicked: root.open()
        }
    }
}
