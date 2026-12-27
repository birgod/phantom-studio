import QtQuick.Controls

// PhButton: the editor's name for Button. Panels use the Ph* palette
// throughout so there is one naming convention at every call site; the look
// itself comes from PhantomStyle/Button.qml, not from here.
Button {
    id: control
    // Hover help, as QWidget::toolTip. Empty shows none.
    property string toolTip: ""
    // A bundled icon (see PhIcon), in the color of the style. One without a text
    // says what it does in its toolTip.
    property string iconName: ""
    icon.source: iconName === "" ? "" : "image://phicon/" + iconName
    PhToolTip { text: control.toolTip; hovered: control.hovered }
}
