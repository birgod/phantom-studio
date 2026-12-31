import QtQuick
import QtQuick.Controls

// Hover help for the item it is declared in -- the one way a panel shows a
// tooltip. The look and the delay before it appears are the style's ToolTip;
// what this adds is the hover, through a handler that never takes the press
// or the hover away from the item underneath.
//
//   PhToolButton { iconName: "plus"; PhToolTip { text: qsTr("New asset...") } }
//
// An item that already tracks the pointer (a MouseArea that drags) passes its
// own answer as `hovered`, so the tip follows the drag rather than the item.
Item {
    id: root

    property string text: ""
    // Text.PlainText for a value, which is shown as it is whatever is in it.
    property int textFormat: Text.AutoText
    property bool hovered: hover.hovered
    // Further condition for showing, e.g. not while a drag is in progress.
    property bool when: true

    anchors.fill: parent

    // Watches without taking the hover from anything else under the pointer.
    HoverHandler { id: hover; blocking: false }

    ToolTip {
        parent: root.parent
        text: root.text
        visible: root.when && root.hovered && root.text !== ""
        Component.onCompleted: contentItem.textFormat = Qt.binding(() => root.textFormat)
    }
}
