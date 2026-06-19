import QtQuick

// Reusable scene playback controls (Play/Pause · Stop · Step) as icon buttons.
// Built from plain Image + MouseArea cells (the same pattern as the outliner
// eye toggle / type badge) so it renders identically wherever it is embedded.
Row {
    id: root

    property bool running: false
    property bool paused: false
    property int iconSize: 14

    spacing: 2

    signal playPauseClicked()
    signal stopClicked()
    signal stepClicked()

    // Play (stopped) / Pause (running) / Resume (paused).
    Item {
        width: root.iconSize + 6
        height: root.iconSize + 6
        Rectangle {
            anchors.fill: parent; radius: 3
            color: playMouse.containsMouse ? "#3a3a3a" : "transparent"
        }
        Image {
            anchors.centerIn: parent
            width: root.iconSize; height: root.iconSize
            sourceSize.width: root.iconSize; sourceSize.height: root.iconSize
            smooth: true
            source: "image://phicon/"
                    + (root.running ? "player-pause" : "player-play")
                    + "?color=" + encodeURIComponent(
                        root.running ? "#6a9955" : root.paused ? "#d7ba7d" : "#cccccc")
        }
        MouseArea {
            id: playMouse
            anchors.fill: parent
            hoverEnabled: true
            onClicked: root.playPauseClicked()
        }
    }

    Item {
        width: root.iconSize + 6
        height: root.iconSize + 6
        readonly property bool active: root.running || root.paused
        Rectangle {
            anchors.fill: parent; radius: 3
            color: stopMouse.containsMouse && parent.active ? "#3a3a3a" : "transparent"
        }
        Image {
            anchors.centerIn: parent
            width: root.iconSize; height: root.iconSize
            sourceSize.width: root.iconSize; sourceSize.height: root.iconSize
            smooth: true
            source: "image://phicon/player-stop?color="
                    + encodeURIComponent(parent.active ? "#cccccc" : "#555555")
        }
        MouseArea {
            id: stopMouse
            anchors.fill: parent
            hoverEnabled: true
            enabled: parent.active
            onClicked: root.stopClicked()
        }
    }

    // Stepping only makes sense while paused (running already advances each frame).
    Item {
        width: root.iconSize + 6
        height: root.iconSize + 6
        Rectangle {
            anchors.fill: parent; radius: 3
            color: stepMouse.containsMouse && root.paused ? "#3a3a3a" : "transparent"
        }
        Image {
            anchors.centerIn: parent
            width: root.iconSize; height: root.iconSize
            sourceSize.width: root.iconSize; sourceSize.height: root.iconSize
            smooth: true
            source: "image://phicon/player-skip-forward?color="
                    + encodeURIComponent(root.paused ? "#cccccc" : "#555555")
        }
        MouseArea {
            id: stepMouse
            anchors.fill: parent
            hoverEnabled: true
            enabled: root.paused
            onClicked: root.stepClicked()
        }
    }
}
