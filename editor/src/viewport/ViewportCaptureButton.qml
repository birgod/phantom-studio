import QtQuick

// Hands the keyboard and mouse to the scene shown (PhSceneView.inputCaptured):
// what a Keyboard or Mouse node set to View hears. Shift+Esc, or clicking
// another panel, gives them back to the editor.
ViewportToolButton {
    property var view

    icon: "keyboard"
    label: view && view.inputCaptured
           ? qsTr("The scene has the keyboard and mouse — Shift+Esc gives them back")
           : qsTr("Give the keyboard and mouse to the scene")
    checked: view ? view.inputCaptured : false
    onTapped: if (view) view.inputCaptured = !view.inputCaptured
}
