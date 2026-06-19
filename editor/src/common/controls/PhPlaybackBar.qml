import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Reusable scene playback controls (Play/Pause · Stop · Step) as icon buttons.
// State-driven: callers bind `running`/`paused` and react to the signals.
RowLayout {
    id: root

    property bool running: false
    property bool paused: false
    property int iconSize: 14

    spacing: 1

    signal playPauseClicked()
    signal stopClicked()
    signal stepClicked()

    component IconButton: PhToolButton {
        id: btn
        property string iconName
        property color tint: enabled ? "#cccccc" : "#555555"
        implicitWidth: root.iconSize + 8
        implicitHeight: root.iconSize + 8
        padding: 2
        ToolTip.visible: hovered && ToolTip.text !== ""
        ToolTip.delay: 600
        contentItem: Image {
            anchors.centerIn: parent
            source: "image://phicon/" + btn.iconName
                    + "?color=" + encodeURIComponent(btn.tint)
            sourceSize.width: root.iconSize
            sourceSize.height: root.iconSize
            width: root.iconSize; height: root.iconSize; smooth: true
        }
    }

    // Play (stopped) / Pause (running) / Resume (paused).
    IconButton {
        iconName: root.running ? "player-pause" : "player-play"
        tint: root.running ? "#6a9955" : root.paused ? "#d7ba7d" : "#cccccc"
        ToolTip.text: root.running ? "Pause" : root.paused ? "Resume" : "Play"
        onClicked: root.playPauseClicked()
    }
    IconButton {
        iconName: "player-stop"
        enabled: root.running || root.paused
        ToolTip.text: "Stop"
        onClicked: root.stopClicked()
    }
    // Stepping only makes sense while paused (running already advances each frame).
    IconButton {
        iconName: "player-skip-forward"
        enabled: root.paused
        ToolTip.text: "Step"
        onClicked: root.stepClicked()
    }
}
