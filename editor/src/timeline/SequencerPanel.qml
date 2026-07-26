import QtQuick
import QtQuick.Controls
import "../common/controls"

// Multi-track sequencer. Reads read-only snapshots from sequencerModel (context
// property) and routes every edit (scrub, transport, clip move/add/delete) back
// through it; the model marshals them onto the scene runtime. This is the
// arrangement view (tracks of clips); the curve editor lives in TimelinePanel.
Rectangle {
    id: root
    color: theme.color.sequencer.background
    focus: true

    readonly property int headerW: 148
    readonly property int rulerH: 20
    readonly property int laneH: 30
    readonly property int toolbarH: 30

    // Clip colour by track kind (Animation/Audio/Media/Activation/Marker).
    readonly property var kindColors: theme.color.sequencer.kinds

    property var trackData: []
    property real durSafe: 1

    function rebuild() {
        trackData = sequencerModel.tracks;
        durSafe = Math.max(sequencerModel.duration, 0.001);
    }

    function laneWidth() { return Math.max(lanes.width, 1); }
    function xOf(time) { return time / durSafe * laneWidth(); }
    function timeOfX(px) { return Math.max(0, px / laneWidth() * durSafe); }

    Connections {
        target: sequencerModel
        function onChanged() { root.rebuild(); }
    }
    Component.onCompleted: rebuild()

    // ── Toolbar ──────────────────────────────────────────────────────────────
    Row {
        id: toolbar
        z: 3
        height: root.toolbarH
        spacing: 6
        leftPadding: 8
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top

        PhButton {
            text: sequencerModel.playing ? "❚❚" : "▶"
            width: 34
            onClicked: sequencerModel.playing ? sequencerModel.pause() : sequencerModel.play()
        }
        PhButton {
            text: "■"
            width: 34
            onClicked: sequencerModel.stop()
        }
        PhButton {
            text: "+ Track"
            enabled: sequencerModel.hasTarget
            onClicked: addMenu.open()
            PhMenu {
                id: addMenu
                PhMenuItem { text: "Animation"; onTriggered: sequencerModel.addTrack(0, "Animation") }
                PhMenuItem { text: "Audio";      onTriggered: sequencerModel.addTrack(1, "Audio") }
                PhMenuItem { text: "Media";      onTriggered: sequencerModel.addTrack(2, "Media") }
                PhMenuItem { text: "Activation"; onTriggered: sequencerModel.addTrack(3, "Activation") }
                PhMenuItem { text: "Marker";     onTriggered: sequencerModel.addTrack(4, "Marker") }
            }
        }
        PhLabel {
            anchors.verticalCenter: parent.verticalCenter
            color: theme.color.sequencer.label
            text: sequencerModel.hasTarget
                  ? (sequencerModel.targetName + "   t=" + sequencerModel.playhead.toFixed(3)
                     + " / " + sequencerModel.duration.toFixed(3) + "s")
                  : "No timeline selected"
        }
    }

    // ── Track headers + lanes ────────────────────────────────────────────────
    Item {
        anchors.top: toolbar.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom

        // Track header column.
        Column {
            id: headers
            width: root.headerW
            anchors.top: parent.top
            anchors.topMargin: root.rulerH
            anchors.left: parent.left

            Repeater {
                model: root.trackData
                Rectangle {
                    width: root.headerW
                    height: root.laneH
                    color: index % 2 ? theme.color.sequencer.trackHeaderAlt
                                          : theme.color.sequencer.trackHeader
                    border.color: theme.color.sequencer.trackHeaderBorder

                    Row {
                        anchors.fill: parent
                        anchors.leftMargin: 6
                        anchors.rightMargin: 6
                        spacing: 6

                        Rectangle {
                            anchors.verticalCenter: parent.verticalCenter
                            width: 8; height: 8; radius: 2
                            color: root.kindColors[modelData.kind % root.kindColors.length]
                        }
                        Column {
                            anchors.verticalCenter: parent.verticalCenter
                            width: parent.width - 60
                            PhLabel {
                                width: parent.width; elide: Text.ElideRight
                                color: theme.color.sequencer.trackName; font.pixelSize: theme.font.size.medium
                                text: modelData.name.length ? modelData.name : modelData.kindName
                            }
                            PhLabel {
                                color: theme.color.sequencer.trackMeta; font.pixelSize: theme.font.size.tiny
                                text: modelData.kindName
                            }
                        }
                        PhButton {
                            anchors.verticalCenter: parent.verticalCenter
                            width: 24; height: 20
                            text: modelData.muted ? "M" : "•"
                            ToolTip.text: modelData.muted ? "Muted" : "Audible"
                            onClicked: sequencerModel.setTrackMuted(modelData.index, !modelData.muted)
                        }
                    }
                }
            }
        }

        // Lanes area (ruler + clip lanes + playhead).
        Item {
            id: lanes
            anchors.top: parent.top
            anchors.left: headers.right
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            clip: true

            // Ruler.
            Rectangle {
                id: ruler
                height: root.rulerH
                anchors.top: parent.top
                anchors.left: parent.left
                anchors.right: parent.right
                color: theme.color.sequencer.rulerBackground
                PhLabel {
                    anchors.right: parent.right; anchors.rightMargin: 4
                    anchors.verticalCenter: parent.verticalCenter
                    color: theme.color.sequencer.trackMeta; font.pixelSize: theme.font.size.tiny
                    text: sequencerModel.duration.toFixed(2) + "s"
                }
            }

            // Scrub anywhere in the lanes background.
            MouseArea {
                anchors.fill: parent
                anchors.topMargin: root.rulerH
                onPressed: function (mouse) { sequencerModel.playhead = root.timeOfX(mouse.x); }
                onPositionChanged: function (mouse) {
                    if (pressed) sequencerModel.playhead = root.timeOfX(mouse.x);
                }
            }

            // Clip lanes.
            Column {
                anchors.top: parent.top
                anchors.topMargin: root.rulerH
                anchors.left: parent.left
                anchors.right: parent.right

                Repeater {
                    model: root.trackData
                    Rectangle {
                        id: lane
                        property var trackModel: modelData
                        width: lanes.width
                        height: root.laneH
                        color: index % 2 ? theme.color.sequencer.laneAlt
                                              : theme.color.sequencer.lane
                        border.color: theme.color.sequencer.laneBorder

                        Repeater {
                            model: lane.trackModel.clips
                            Rectangle {
                                id: clip
                                property var clipModel: modelData
                                property bool dragging: false
                                height: root.laneH - 6
                                y: 3
                                x: root.xOf(clipModel.start)
                                width: Math.max(3, root.xOf(clipModel.duration))
                                radius: 3
                                opacity: lane.trackModel.muted ? 0.4 : 1.0
                                color: root.kindColors[lane.trackModel.kind % root.kindColors.length]
                                border.color: clip.dragging ? theme.color.sequencer.clipDragBorder
                                                              : Qt.darker(color, 1.4)

                                PhLabel {
                                    anchors.left: parent.left; anchors.leftMargin: 5
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: parent.width - 10; elide: Text.ElideRight
                                    color: theme.color.sequencer.clipLabel; font.pixelSize: theme.font.size.small
                                    text: clip.clipModel.label
                                }

                                MouseArea {
                                    anchors.fill: parent
                                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                                    property real pressX: 0
                                    property real origX: 0
                                    onPressed: function (mouse) {
                                        if (mouse.button === Qt.RightButton) {
                                            sequencerModel.deleteClip(lane.trackModel.index,
                                                                      clip.clipModel.index);
                                            return;
                                        }
                                        clip.dragging = true;
                                        pressX = mouse.x;
                                        origX = clip.x;
                                    }
                                    onPositionChanged: function (mouse) {
                                        if (clip.dragging)
                                            clip.x = Math.max(0, origX + (mouse.x - pressX));
                                    }
                                    onReleased: function (mouse) {
                                        if (!clip.dragging) return;
                                        clip.dragging = false;
                                        sequencerModel.moveClip(lane.trackModel.index,
                                                                clip.clipModel.index,
                                                                root.timeOfX(clip.x));
                                    }
                                }
                            }
                        }
                    }
                }
            }

            // Playhead.
            Rectangle {
                width: 1
                color: theme.color.sequencer.playhead
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                x: root.xOf(sequencerModel.playhead)
                visible: sequencerModel.hasTarget
            }
        }
    }

    PhLabel {
        anchors.centerIn: parent
        visible: !sequencerModel.hasTarget
        color: "#666"
        text: "Select an object with a Timeline component"
    }
}
