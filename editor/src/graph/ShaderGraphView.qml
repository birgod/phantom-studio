import QtQuick
import PhantomEditor

// What the shader graph looks like as it is edited: a material of it on a ball,
// which a drag turns, and why it does not compile when it does not.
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
        width: 160; height: 160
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
            cursorShape: Qt.SizeAllCursor
            onPressed: m => { lastX = m.x; lastY = m.y }
            onPositionChanged: m => {
                root.view.rotate(m.x - lastX, m.y - lastY)
                lastX = m.x; lastY = m.y
            }
            // The canvas behind zooms by it.
            onWheel: w => { w.accepted = true }
        }
    }
}
