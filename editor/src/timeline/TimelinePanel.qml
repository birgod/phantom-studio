import QtQuick
import QtQuick.Controls
import "../common/controls"

// Curve editor. Reads read-only snapshots from timelineModel (context property)
// and routes every edit (scrub, transport, key move/delete) back through it;
// the model marshals them onto the scene runtime.
Rectangle {
    id: root
    color: theme.color.sequencer.background
    focus: true

    // Plot margins.
    readonly property int padLeft: 48
    readonly property int padRight: 16
    readonly property int padTop: 32
    readonly property int padBottom: 24

    // Channel colours by index (x/r, y/g, z/b, w/a).
    readonly property var channelColors: theme.color.sequencer.channels

    property var trackData: []
    property real timeStart: 0
    property real timeEnd: 1
    property real valueMin: -1
    property real valueMax: 1

    function rebuild() {
        trackData = timelineModel.tracks;
        var end = timelineModel.duration;
        var vmin = Infinity, vmax = -Infinity;
        for (var t = 0; t < trackData.length; ++t) {
            var chs = trackData[t].channels;
            for (var c = 0; c < chs.length; ++c) {
                var ks = chs[c].keys;
                for (var k = 0; k < ks.length; ++k) {
                    end = Math.max(end, ks[k].time);
                    vmin = Math.min(vmin, ks[k].value);
                    vmax = Math.max(vmax, ks[k].value);
                }
            }
        }
        if (!isFinite(vmin)) { vmin = -1; vmax = 1; }
        if (vmax - vmin < 1e-6) { vmin -= 1; vmax += 1; }
        var pad = (vmax - vmin) * 0.1;
        timeStart = 0;
        timeEnd = Math.max(end, 0.001);
        valueMin = vmin - pad;
        valueMax = vmax + pad;
        curve.requestPaint();
    }

    function plotW() { return width - padLeft - padRight; }
    function plotH() { return height - padTop - padBottom; }
    function xOf(time) { return padLeft + (time - timeStart) / (timeEnd - timeStart) * plotW(); }
    function yOf(val) { return padTop + (1 - (val - valueMin) / (valueMax - valueMin)) * plotH(); }
    function timeOfX(px) { return timeStart + (px - padLeft) / plotW() * (timeEnd - timeStart); }
    function valueOfY(py) { return valueMin + (1 - (py - padTop) / plotH()) * (valueMax - valueMin); }

    Connections {
        target: timelineModel
        function onChanged() { root.rebuild(); }
        function onPlayheadChanged() { curve.requestPaint(); }
    }
    Component.onCompleted: rebuild()

    // ── Toolbar ──────────────────────────────────────────────────────────────
    Row {
        id: toolbar
        z: 2
        height: root.padTop
        spacing: 8
        leftPadding: 8
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top

        PhButton {
            text: timelineModel.playing ? "❚❚" : "▶"
            width: 34
            onClicked: timelineModel.playing ? timelineModel.stop() : timelineModel.play()
        }
        PhButton {
            text: "■"
            width: 34
            onClicked: timelineModel.stop()
        }
        PhLabel {
            anchors.verticalCenter: parent.verticalCenter
            color: theme.color.sequencer.label
            text: timelineModel.hasTarget
                  ? (timelineModel.targetName + "   t=" + timelineModel.playhead.toFixed(3)
                     + " / " + timelineModel.duration.toFixed(3) + "s")
                  : "No animation selected"
        }
    }

    // ── Curve canvas ─────────────────────────────────────────────────────────
    Canvas {
        id: curve
        anchors.fill: parent
        onPaint: {
            var ctx = getContext("2d");
            ctx.reset();
            ctx.clearRect(0, 0, width, height);

            // Axes frame.
            ctx.strokeStyle = theme.color.sequencer.grid;
            ctx.lineWidth = 1;
            ctx.strokeRect(root.padLeft, root.padTop, root.plotW(), root.plotH());

            // Zero value line.
            if (root.valueMin < 0 && root.valueMax > 0) {
                var yz = root.yOf(0);
                ctx.strokeStyle = theme.color.sequencer.gridStrong;
                ctx.beginPath();
                ctx.moveTo(root.padLeft, yz);
                ctx.lineTo(root.width - root.padRight, yz);
                ctx.stroke();
            }

            // Curves + keys per channel.
            for (var t = 0; t < root.trackData.length; ++t) {
                var chs = root.trackData[t].channels;
                for (var c = 0; c < chs.length; ++c) {
                    var color = root.channelColors[chs[c].index % root.channelColors.length];
                    var samples = chs[c].samples;
                    ctx.strokeStyle = color;
                    ctx.lineWidth = 1.5;
                    ctx.beginPath();
                    for (var s = 0; s < samples.length; ++s) {
                        var px = root.xOf(samples[s].time);
                        var py = root.yOf(samples[s].value);
                        if (s === 0) ctx.moveTo(px, py); else ctx.lineTo(px, py);
                    }
                    ctx.stroke();

                    var ks = chs[c].keys;
                    ctx.fillStyle = color;
                    for (var k = 0; k < ks.length; ++k) {
                        var kx = root.xOf(ks[k].time);
                        var ky = root.yOf(ks[k].value);
                        ctx.beginPath();
                        ctx.arc(kx, ky, 4, 0, 2 * Math.PI);
                        ctx.fill();
                    }
                }
            }

            // Playhead.
            var phx = root.xOf(timelineModel.playhead);
            ctx.strokeStyle = theme.color.sequencer.playhead;
            ctx.lineWidth = 1;
            ctx.beginPath();
            ctx.moveTo(phx, root.padTop);
            ctx.lineTo(phx, root.height - root.padBottom);
            ctx.stroke();
        }
    }

    // ── Interaction ──────────────────────────────────────────────────────────
    // Hit radius for grabbing a key (pixels).
    readonly property int hitRadius: 8

    // Drag state for the currently grabbed key.
    property int dragTrack: -1
    property string dragPath: ""
    property int dragChannel: -1
    property real dragOrigTime: 0

    function keyAt(px, py) {
        for (var t = 0; t < trackData.length; ++t) {
            var chs = trackData[t].channels;
            for (var c = 0; c < chs.length; ++c) {
                var ks = chs[c].keys;
                for (var k = 0; k < ks.length; ++k) {
                    var dx = xOf(ks[k].time) - px;
                    var dy = yOf(ks[k].value) - py;
                    if (dx * dx + dy * dy <= hitRadius * hitRadius)
                        return { path: trackData[t].path, channel: chs[c].index,
                                 time: ks[k].time, value: ks[k].value };
                }
            }
        }
        return null;
    }

    MouseArea {
        anchors.fill: parent
        anchors.topMargin: root.padTop
        acceptedButtons: Qt.LeftButton | Qt.RightButton

        onPressed: function (mouse) {
            var hit = root.keyAt(mouse.x, mouse.y);
            if (mouse.button === Qt.RightButton) {
                if (hit) timelineModel.deleteKey(hit.path, hit.channel, hit.time);
                return;
            }
            if (hit) {
                root.dragPath = hit.path;
                root.dragChannel = hit.channel;
                root.dragOrigTime = hit.time;
                timelineModel.beginKeyEdit(); // coalesce the drag into one undo
            } else {
                // Empty space: scrub the playhead.
                root.dragPath = "";
                timelineModel.playhead = Math.max(0, root.timeOfX(mouse.x));
            }
        }
        onPositionChanged: function (mouse) {
            if (root.dragPath !== "") {
                var nt = Math.max(0, root.timeOfX(mouse.x));
                var nv = root.valueOfY(mouse.y);
                timelineModel.moveKey(root.dragPath, root.dragChannel,
                                      root.dragOrigTime, nt, nv);
                root.dragOrigTime = nt;
            } else if (pressed) {
                timelineModel.playhead = Math.max(0, root.timeOfX(mouse.x));
            }
        }
        onReleased: {
            if (root.dragPath !== "")
                timelineModel.endKeyEdit();
            root.dragPath = "";
        }
    }

    PhLabel {
        anchors.centerIn: parent
        visible: !timelineModel.hasTarget
        color: "#666"
        text: "Select an object with an Animation component"
    }
}
