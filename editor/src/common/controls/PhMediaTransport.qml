import QtQuick

// Media transport for the preview footer: play/pause, stop, a seek bar, and a
// time readout. The seek bar is interactive only when `seekable` (video);
// audio is fire-and-forget so its bar is a read-only playhead.
Rectangle {
    id: root

    property bool playing: false
    property real position: 0   // seconds
    property real duration: 0   // seconds
    property bool seekable: true

    signal playPause()
    signal stop()
    signal seek(real seconds)   // only emitted when seekable

    height: 24
    color: theme.color.transportBar
    radius: 4

    function fmt(t) {
        if (!(t > 0))
            t = 0
        var m = Math.floor(t / 60)
        var s = Math.floor(t % 60)
        return m + ":" + (s < 10 ? "0" : "") + s
    }

    // Play / pause
    Item {
        id: playBtn
        anchors.left: parent.left; anchors.leftMargin: 6
        anchors.verticalCenter: parent.verticalCenter
        width: 18; height: 18
        Image {
            anchors.centerIn: parent
            sourceSize: Qt.size(14, 14)
            source: "image://phicon/"
                    + (root.playing ? "player-pause" : "player-play")
                    + "?color=%23dcdcdc"
        }
        MouseArea { anchors.fill: parent; onClicked: root.playPause() }
    }

    // Stop
    Item {
        id: stopBtn
        anchors.left: playBtn.right; anchors.leftMargin: 2
        anchors.verticalCenter: parent.verticalCenter
        width: 18; height: 18
        Image {
            anchors.centerIn: parent
            sourceSize: Qt.size(13, 13)
            source: "image://phicon/player-stop?color=%23dcdcdc"
        }
        MouseArea { anchors.fill: parent; onClicked: root.stop() }
    }

    Text {
        id: posText
        anchors.left: stopBtn.right; anchors.leftMargin: 6
        anchors.verticalCenter: parent.verticalCenter
        text: root.fmt(root.position)
        color: theme.color.text; font.pixelSize: theme.font.size.small
    }

    Text {
        id: durText
        anchors.right: parent.right; anchors.rightMargin: 8
        anchors.verticalCenter: parent.verticalCenter
        text: root.fmt(root.duration)
        color: theme.color.textSubtle; font.pixelSize: theme.font.size.small
    }

    // Seek bar fills the space between the time readouts.
    Item {
        id: bar
        anchors.left: posText.right; anchors.leftMargin: 8
        anchors.right: durText.left; anchors.rightMargin: 8
        anchors.verticalCenter: parent.verticalCenter
        height: parent.height
        readonly property real frac: root.duration > 0
                ? Math.max(0, Math.min(1, root.position / root.duration)) : 0

        Rectangle { // track
            anchors.verticalCenter: parent.verticalCenter
            width: parent.width; height: 3; radius: 1.5
            color: theme.color.slider.groove
        }
        Rectangle { // fill
            anchors.verticalCenter: parent.verticalCenter
            width: parent.width * bar.frac; height: 3; radius: 1.5
            color: theme.color.success
        }
        Rectangle { // handle
            visible: root.seekable
            x: parent.width * bar.frac - 4
            anchors.verticalCenter: parent.verticalCenter
            width: 8; height: 8; radius: 4
            color: theme.color.textStrong
        }
        MouseArea {
            anchors.fill: parent
            enabled: root.seekable && root.duration > 0
            function seekTo(mx) {
                var f = Math.max(0, Math.min(1, mx / bar.width))
                root.seek(f * root.duration)
            }
            onPressed: (m) => seekTo(m.x)
            onPositionChanged: (m) => { if (pressed) seekTo(m.x) }
        }
    }
}
