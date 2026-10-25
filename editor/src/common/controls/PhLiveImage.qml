import QtQuick

// Flicker-free display for live image-provider frames. Qt Quick always loads
// image-provider URLs asynchronously (regardless of Image.asynchronous), so a
// plain Image blanks for a frame on every source change. Double-buffer
// instead: the new frame loads into the hidden Image and the two swap once it
// is ready, so the previous frame stays visible the whole time.
Item {
    id: root
    property url source
    property int fillMode: Image.PreserveAspectFit
    // Size the provider shrinks each frame to before handing it over (unset:
    // the frame's own). A small view of a large frame should set it.
    property size sourceSize: Qt.size(-1, -1)

    property bool showFirst: true

    onSourceChanged: {
        if (source == "")
            return
        if (showFirst)
            second.source = source
        else
            first.source = source
    }

    Image {
        id: first
        anchors.fill: parent
        fillMode: root.fillMode
        sourceSize: root.sourceSize
        cache: false
        smooth: true
        visible: root.showFirst && root.source != ""
        onStatusChanged: {
            if (status === Image.Ready && !root.showFirst)
                root.showFirst = true
        }
    }

    Image {
        id: second
        anchors.fill: parent
        fillMode: root.fillMode
        sourceSize: root.sourceSize
        cache: false
        smooth: true
        visible: !root.showFirst && root.source != ""
        onStatusChanged: {
            if (status === Image.Ready && root.showFirst)
                root.showFirst = false
        }
    }
}
