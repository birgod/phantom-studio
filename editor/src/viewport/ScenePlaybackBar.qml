import QtQuick
import PhantomEditor

// Play / pause, stop and step for the scene a panel shows, at its foot. The
// state is the engine's (editorState.sceneStates), so a scene a script or a
// remote tool plays shows as playing here too.
ViewportButtonGroup {
    id: bar

    property string sceneId: ""
    // Not `state`: Item has one of its own.
    readonly property string playState: editorState.sceneStates[sceneId] ?? "Stopped"
    readonly property bool running: playState === "Running"
    readonly property bool paused: playState === "Paused"

    // A Graph's model is never played.
    visible: sceneId !== "" && playState !== "Model"

    function request(action) {
        editorState.requestScenePlayback(bar.sceneId, action)
    }

    ViewportToolButton {
        icon: bar.running ? "player-pause" : "player-play"
        label: bar.running ? qsTr("Pause") : bar.paused ? qsTr("Resume") : qsTr("Play")
        // Lit while the scene is out of its stopped state, paused included.
        checked: bar.running || bar.paused
        onTapped: bar.request(bar.running ? "pause" : "play")
    }
    ViewportToolButton {
        icon: "player-stop"
        label: qsTr("Stop")
        active: bar.running || bar.paused
        onTapped: bar.request("stop")
    }
    ViewportToolButton {
        icon: "player-skip-forward"
        // A running scene advances every frame already.
        label: bar.paused ? qsTr("Step one frame") : qsTr("Step one frame (while paused)")
        active: bar.paused
        onTapped: bar.request("step")
    }
}
