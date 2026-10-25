import QtQuick
import QtQuick.Shapes
import "../common/controls"

// The live preview strip under a graph node: what one of its pins carries,
// drawn by kind (PhGraphModel::nodePreviews) -- a picture, the waveform of
// the last seconds of a sound, a plot of a number, or the value as text. No clip: a
// clipping delegate is a scene graph batch of its own, so everything here
// stays inside the strip by construction.
Rectangle {
    id: root
    property string nodeId: ""
    // {kind, port, info, ...} or undefined before anything has arrived.
    property var preview
    property color tint: theme.color.graph.portLabel
    // How many pins the preview could show; more than one makes the pin
    // label a menu.
    property int portCount: 0
    // The canvas zoom, so a picture is asked for at the size it is seen.
    property real viewScale: 1

    readonly property string kind: preview ? (preview.kind || "") : ""

    color: theme.color.graph.canvas
    radius: 3

    PhLiveImage {
        anchors.fill: parent
        anchors.margins: 2
        visible: root.kind === "image"
        source: root.kind === "image" ? root.preview.source : ""
        // Frames come shrunk to the strip's size on screen, in steps, so a
        // zoom does not ask for a new size on every frame.
        sourceSize: {
            var s = Math.max(0.25, root.viewScale) * Screen.devicePixelRatio
            return Qt.size(Math.ceil(width * s / 32) * 32,
                           Math.ceil(height * s / 32) * 32)
        }
    }

    // Waveform: the min/max of each column, as one filled band around the
    // centre line (top edge out, bottom edge back).
    Rectangle {
        visible: root.kind === "audio"
        x: 4; width: parent.width - 8
        y: parent.height / 2; height: 1
        color: theme.color.graph.gridDash
    }
    Shape {
        id: wave
        anchors.fill: parent
        anchors.margins: 4
        visible: root.kind === "audio"
        preferredRendererType: Shape.GeometryRenderer
        ShapePath {
            strokeColor: root.tint
            strokeWidth: 1
            fillColor: Qt.rgba(root.tint.r, root.tint.g, root.tint.b, 0.45)
            PathPolyline { path: root.wavePoints(wave.width, wave.height) }
        }
    }

    // Plot of the recent values, scaled to their own range.
    Shape {
        id: plot
        anchors.fill: parent
        anchors.margins: 6
        anchors.topMargin: 20
        visible: root.kind === "number"
        preferredRendererType: Shape.GeometryRenderer
        ShapePath {
            strokeColor: root.tint
            strokeWidth: 1.5
            fillColor: "transparent"
            PathPolyline { path: root.plotPoints(plot.width, plot.height) }
        }
    }

    Text {
        anchors.fill: parent
        anchors.margins: 6
        anchors.topMargin: 20
        visible: root.kind === "text"
        text: root.kind === "text" ? root.preview.text : ""
        wrapMode: Text.Wrap
        maximumLineCount: 4
        elide: Text.ElideRight
        color: theme.color.graph.portLabel
        font.pixelSize: theme.font.size.small
    }

    Text {
        anchors.centerIn: parent
        visible: root.kind === ""
        text: qsTr("No data")
        color: theme.color.textDisabled
        font.pixelSize: theme.font.size.small
    }

    // The pin shown (a menu when there is a choice) and what it holds.
    Rectangle {
        id: portTag
        x: 3; y: 3
        visible: (root.preview && root.preview.port) ? true : false
        width: portText.implicitWidth + 8 + (root.portCount > 1 ? 12 : 0)
        height: 15
        radius: 2
        color: Qt.rgba(0, 0, 0, portArea.containsMouse ? 0.7 : 0.5)
        Text {
            id: portText
            x: 4
            anchors.verticalCenter: parent.verticalCenter
            text: root.preview ? (root.preview.port || "") : ""
            color: theme.color.graph.portLabel
            font.pixelSize: theme.font.size.small
        }
        Image {
            visible: root.portCount > 1
            anchors.right: parent.right; anchors.rightMargin: 2
            anchors.verticalCenter: parent.verticalCenter
            width: 10; height: 10; smooth: true
            sourceSize: Qt.size(10, 10)
            source: "image://phicon/chevron-down?color=%23aaaaaa"
        }
        MouseArea {
            id: portArea
            anchors.fill: parent
            enabled: root.portCount > 1
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: graphModel.showPreviewPortMenu(root.nodeId)
        }
    }
    Rectangle {
        anchors.right: parent.right; anchors.rightMargin: 3
        y: 3
        visible: infoText.text !== ""
                 && portTag.width + infoText.implicitWidth + 20 < root.width
        width: infoText.implicitWidth + 8
        height: 15
        radius: 2
        color: Qt.rgba(0, 0, 0, 0.5)
        Text {
            id: infoText
            anchors.centerIn: parent
            text: root.preview ? (root.preview.info || "") : ""
            color: theme.color.textFaint
            font.pixelSize: theme.font.size.small
        }
    }

    function wavePoints(w, h) {
        if (kind !== "audio" || !preview.peaks)
            return []
        var peaks = preview.peaks
        var n = Math.floor(peaks.length / 2)
        if (n < 2)
            return []
        // The strip is the whole window, now at the right edge: until the
        // window has filled, the sound so far sits at the right.
        var columns = Math.max(n, preview.columns || n)
        var mid = h / 2
        var top = []
        var bottom = []
        for (var i = 0; i < n; ++i) {
            var x = (columns - n + i) / (columns - 1) * w
            var lo = peaks[2 * i], hi = peaks[2 * i + 1]
            // Silence still shows as a hairline.
            top.push(Qt.point(x, Math.min(mid - 0.5, mid - hi * mid)))
            bottom.push(Qt.point(x, Math.max(mid + 0.5, mid - lo * mid)))
        }
        bottom.reverse()
        var path = top.concat(bottom)
        path.push(top[0])
        return path
    }

    function plotPoints(w, h) {
        if (kind !== "number" || !preview.values)
            return []
        var values = preview.values
        var n = values.length
        if (n < 2)
            return []
        var lo = preview.min, hi = preview.max
        var range = hi - lo
        var path = []
        for (var i = 0; i < n; ++i) {
            var y = range > 0 ? h - (values[i] - lo) / range * h : h / 2
            path.push(Qt.point(i / (n - 1) * w, y))
        }
        return path
    }
}
