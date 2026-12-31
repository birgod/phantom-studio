import QtQuick
import PhantomEditor

// What the shader graph looks like as it is edited: a material of it on a ball,
// which a drag turns, or a layer with it over a picture; and why it does not
// compile when it does not.
Column {
    id: root

    // A PhShaderGraphView.
    property var view: null

    spacing: 4
    visible: view !== null && view.available

    Rectangle {
        anchors.right: parent.right
        visible: root.view !== null && root.view.problem !== ""
        width: Math.min(problemText.implicitWidth, 320) + 16
        height: problemText.height + 10
        radius: 4
        color: theme.color.graph.crumbBackground
        border.color: theme.color.error
        border.width: 1
        Text {
            id: problemText
            anchors.centerIn: parent
            width: Math.min(implicitWidth, 320)
            wrapMode: Text.Wrap
            text: root.view ? root.view.problem : ""
            textFormat: Text.PlainText
            color: theme.color.text
            font.pixelSize: theme.font.size.medium
        }
    }

    Rectangle {
        anchors.right: parent.right
        visible: root.view !== null && root.view.source !== ""
        width: root.view && root.view.turns ? 160 : 240
        height: root.view ? width / root.view.aspect : width
        radius: 4
        color: theme.color.graph.crumbBackground
        border.color: theme.color.graph.nodeBorder
        border.width: 1
        Image {
            anchors.fill: parent
            anchors.margins: 1
            source: root.view ? root.view.source : ""
            cache: false
            smooth: true
            fillMode: Image.PreserveAspectFit
        }
        MouseArea {
            anchors.fill: parent
            property real lastX: 0
            property real lastY: 0
            // Over a layer too: a press there is not one on the canvas behind.
            cursorShape: root.view && root.view.turns ? Qt.SizeAllCursor
                                                      : Qt.ArrowCursor
            onPressed: m => { lastX = m.x; lastY = m.y }
            onPositionChanged: m => {
                root.view.rotate(m.x - lastX, m.y - lastY)
                lastX = m.x; lastY = m.y
            }
            // The canvas behind zooms by it.
            onWheel: w => { w.accepted = true }
        }
    }

    // What is seen, in numbers.
    Rectangle {
        anchors.right: parent.right
        visible: root.view !== null && root.view.summary !== ""
        width: summaryText.implicitWidth + 12
        height: summaryText.height + 6
        radius: 4
        color: theme.color.graph.crumbBackground
        Text {
            id: summaryText
            anchors.centerIn: parent
            text: root.view ? root.view.summary : ""
            textFormat: Text.PlainText
            color: theme.color.textMuted
            font.pixelSize: theme.font.size.small
        }
    }
}
