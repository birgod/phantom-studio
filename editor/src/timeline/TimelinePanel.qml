import QtQuick
import QtQuick.Controls
import PhantomEditor

// The Timeline panel: a Timeline component's tracks of clips, arranged in
// time. Reads read-only snapshots from timelineModel (context property) and
// routes every edit (scrub, transport, clip, track and key edits) back
// through it; the model marshals them onto the scene runtime. Of a node
// with an Animation component, and of what is under it, it shows the clip the
// Animation is at: a track for each object the clip moves, with nothing to
// arrange. A clip is chosen, or made, at the left of the toolbar.
//
// Clips are placed by dropping a player (or, on an Activation track, a node)
// from the outliner onto a lane, or from the lane's right-click menu; a
// selected clip is edited by dragging it, by dragging its right edge, or in
// the bar along the bottom. Ctrl+wheel zooms around the cursor, the wheel
// scrolls, and a dragged edge catches on the other clips' edges, the playhead
// and the timeline's ends (hold Alt to place it freely).
//
// Given a tempo ("Beats"), it is ruled in bars and beats instead of seconds,
// and what is dragged, the playhead too, catches on the finest lines shown.
//
// An Animation track is one object's animation, as a layer in After Effects:
// dropping an object on it makes it the target, its arrow opens a row per keyed
// property with its keys as diamonds (the diamond keys the target's current
// value at the playhead, the arrows beside it step between keys), and Graph
// shows the curves of the selected track or property in place of the lanes.
Rectangle {
    id: root
    color: theme.color.timeline.background
    focus: true

    readonly property int headerW: 200
    readonly property int rulerH: 22
    readonly property int laneH: 30
    // A property row under an opened Animation track.
    readonly property int propH: 22
    readonly property int toolbarH: toolbar.height
    // Of a field in the bar of the selected clip.
    readonly property int fieldH: 24
    // How close, in pixels, a dragged edge has to come to catch on another.
    readonly property real snapPx: 8
    readonly property string outlinerDragKey: "application/x-phantom-outliner-node"

    // Clip colour by track kind (Animation/Audio/Media/Activation/Marker/Music/
    // Timeline/Scene/Animation Clips).
    readonly property var kindColors: theme.color.timeline.kinds
    // Curve colour by channel index (x/r, y/g, z/b, w/a).
    readonly property var channelColors: theme.color.timeline.channels
    readonly property int kindAnimation: 0
    readonly property int kindMarker: 4
    readonly property int kindTimeline: 6
    readonly property int kindScene: 7
    readonly property int kindAnimationClips: 8

    property var trackData: []
    property var candidates: ({})
    // Of the model's, those that these are.
    property int trackRevision: -1
    property int candidateRevision: -1

    // Pixels per second of timeline. Fitted to the panel when a timeline is
    // first shown; Ctrl+wheel and the zoom buttons change it after.
    property real pxPerSec: 50
    readonly property real minPxPerSec: 0.01
    readonly property real maxPxPerSec: 4000
    property string fittedFor: ""

    property int selTrack: -1
    property int selClip: -1
    // A clip a menu action or a drop has just made: selected once the
    // snapshot that has it arrives.
    property var pendingSelection: null
    property int renamingTrack: -1
    // Where a dragged edge has caught on, or -1.
    property real snapTime: -1
    // Where a drop would place a clip, or -1.
    property real dropTime: -1

    // Animation tracks opened to their property rows, by track index.
    property var expanded: ({})
    // The property row the graph shows, {track, path}, or null.
    property var selProp: null
    // The keys selected, {track, clip, path, local} each.
    property var selKeys: []
    readonly property var selKeyIds: {
        var ids = {};
        for (var i = 0; i < selKeys.length; ++i) ids[keyId(selKeys[i])] = true;
        return ids;
    }
    // How far the selected keys are being dragged, in seconds; after they are let
    // go too, until the snapshot with them moved.
    property real keysBy: 0
    // And their values, in the graph: {track, path, channel, by}, or null.
    property var keysUp: null
    // And stretched: how many times as far from `keysAbout` they are.
    property real keysScale: 1
    property real keysAbout: 0
    // Handed to be moved, until they are (onKeysPlaced): where they are said to
    // be is not where they are then.
    property bool keysPlacing: false
    // Seconds the keys of each track begin after those of the one before.
    property real staggerStep: 0.1
    property bool staggerUpwards: false
    function staggerKeys(step) {
        if (!(step >= 0) || keysPlacing || !editable) return;
        staggerStep = step;
        keysPlacing = true;
        timelineModel.staggerKeys(selKeys, step, staggerUpwards);
    }
    // From the first of the selected keys to the last; null when they are at one
    // time, or cannot be moved.
    readonly property var keysSpan: {
        if (!editable || selKeys.length < 2) return null;
        var first = Infinity, last = -Infinity;
        for (var i = 0; i < selKeys.length; ++i) {
            var t = keyTime(selKeys[i]);
            first = Math.min(first, t);
            last = Math.max(last, t);
        }
        return last - first > 1e-6 ? { first: first, last: last } : null;
    }
    // A rubber band over keys, in what it is drawn on: {x0, y0, x1, y1, before},
    // `before` the keys selected as it began; null when there is none.
    property var band: null
    // The lanes show curves instead of clips and keys.
    property bool graphMode: false
    // Keys and clips can be changed: not those of a clip that came with a model.
    readonly property bool editable: timelineModel.hasTarget && !timelineModel.readOnly
    // There are clips and tracks to arrange: an animation clip has none.
    readonly property bool arrangeable: editable && !timelineModel.showsClip
    readonly property bool canRecord: arrangeable && trackData.some(function (t) { return t.record; })

    readonly property real viewWidth: Math.max(lanesView.width, 1)
    // What the lanes span: the timeline, its clips and the playhead.
    readonly property real spanDur: Math.max(timelineModel.duration, timelineModel.clipsEnd,
                                             timelineModel.playhead, 1)
    readonly property real contentW: Math.max(viewWidth, spanDur * pxPerSec + 80)

    // The music it is arranged to: a beat in seconds, and how many of them
    // the labelled lines are apart -- a part of one, one, or whole bars.
    readonly property bool inBeats: timelineModel.tempo > 0
    readonly property real beatLen: inBeats ? 240 / (timelineModel.tempo * timelineModel.beatUnit) : 1
    readonly property int barBeats: timelineModel.beatsPerBar
    readonly property real beatStep: {
        for (var part = 0.25; part <= 1; part *= 2)
            if (part * beatLen * pxPerSec >= 80)
                return part;
        var beats = barBeats;
        while (beats * beatLen * pxPerSec < 80)
            beats *= 2;
        return beats;
    }

    // Ruler ticks: a major step of at least 80px, labelled; minor ones between.
    readonly property var tickSteps: [0.01, 0.02, 0.05, 0.1, 0.2, 0.5, 1, 2, 5, 10, 15, 30,
                                      60, 120, 300, 600, 900, 1800, 3600]
    readonly property real tickStep: {
        if (inBeats)
            return beatStep * beatLen;
        for (var i = 0; i < tickSteps.length; ++i)
            if (tickSteps[i] * pxPerSec >= 80)
                return tickSteps[i];
        return tickSteps[tickSteps.length - 1];
    }
    readonly property real tickPx: tickStep * pxPerSec
    // Where they are counted from.
    readonly property real tickOrigin: inBeats ? timelineModel.firstBar : 0
    readonly property int firstTick: Math.floor((lanesView.contentX - xOf(tickOrigin)) / tickPx)
    readonly property int tickCount: Math.ceil(viewWidth / tickPx) + 2
    // How many minor ones a step is of; 1 when they would be too close.
    readonly property int tickParts: {
        if (!inBeats)
            return tickPx >= 40 ? 5 : 1;
        var parts = beatStep === 0.5 ? 2 : beatStep <= 1 ? 4
                  : beatStep === barBeats ? barBeats : beatStep === 2 * barBeats ? 2 : 4;
        return tickPx / parts >= 8 ? parts : 1;
    }

    readonly property var selectedTrackData: selTrack >= 0 && selTrack < trackData.length
                                             ? trackData[selTrack] : null
    readonly property var selectedClipData: selectedTrackData && selClip >= 0
                                            && selClip < selectedTrackData.clips.length
                                            ? selectedTrackData.clips[selClip] : null

    // One with something on or off that the model may refuse, or change from
    // elsewhere.
    component Toggle: PhToolButton {
        id: toggle
        property bool on: false
        signal flipped(bool on)
        checkable: true
        checked: on
        onClicked: {
            flipped(!on);
            checked = Qt.binding(function () { return toggle.on; });
        }
    }

    // What makes keys, red and filled while it does.
    component KeyMaker: PhToolButton {
        property string shape
        property bool on: false
        iconName: on ? shape + ".filled" : shape
        icon.color: on ? theme.color.timeline.recording
                  : enabled ? theme.color.control.flatText : theme.color.control.textDisabled
    }

    // Those of a toolbar that belong together.
    component ButtonGroup: Row {
        spacing: 2
    }
    component Divider: Item {
        width: 1; height: root.fieldH
        Rectangle {
            anchors.verticalCenter: parent.verticalCenter
            width: 1; height: 18
            color: theme.color.timeline.grid
        }
    }

    // Where what is changed is keyed, the playhead says so.
    readonly property color playheadColor: timelineModel.autoKey && editable
                                           ? theme.color.timeline.recording : theme.color.timeline.playhead

    function xOf(time) { return time * pxPerSec; }
    function timeOfX(px) { return Math.max(0, px / pxPerSec); }
    function tickTime(n) { return tickOrigin + n * tickStep; }
    // How strongly the line at labelled tick `n` shows through the lanes: a
    // bar's more than a beat's.
    function tickOpacity(n) {
        if (!inBeats) return 0.35;
        return beatStep >= barBeats || (n * beatStep) % barBeats === 0 ? 0.7 : 0.35;
    }
    // The line of the music's nearest `time`, near enough to catch on; null
    // without a tempo, or with Alt.
    function nearestBeat(time, modifiers) {
        if (!inBeats || (modifiers & Qt.AltModifier)) return null;
        var step = tickStep / tickParts;
        var at = tickOrigin + Math.round((time - tickOrigin) / step) * step;
        return at >= 0 && Math.abs(at - time) <= snapPx / pxPerSec ? at : null;
    }
    // The time at `px`, on the beat it is near: where the playhead is put.
    function placeOfX(px, modifiers) {
        var time = timeOfX(px), beat = nearestBeat(time, modifiers);
        return beat === null ? time : beat;
    }
    // Where `time` is in the music: the bar, the beat and, with `parts`, the
    // quarter of the beat, each from 1. Bars before the first count down from 0.
    function beatText(time, parts) {
        // A hair before a beat is that beat.
        var beats = (time - tickOrigin) / beatLen + 1e-4;
        var bar = Math.floor(beats / barBeats);
        var inBar = beats - bar * barBeats, beat = Math.floor(inBar);
        var text = (bar + 1) + "." + (beat + 1);
        return parts ? text + "." + (Math.floor((inBar - beat) * 4) + 1) : text;
    }

    // What a clip of the track can play.
    function candidateList(track) {
        if (!track) return [];
        var kind = track.kind;
        // Those of its target.
        if (kind === kindAnimationClips) return track.candidates || [];
        if (kind === 1) return candidates.audio || [];
        if (kind === 2) return candidates.media || [];
        if (kind === 3) return candidates.nodes || [];
        if (kind === kindTimeline) return candidates.timelines || [];
        if (kind === kindScene) return candidates.scenes || [];
        return [];
    }
    // What the track can have for its target.
    function targetList(track) {
        return track.kind === kindAnimation ? (candidates.objects || [])
             : track.kind === kindAnimationClips ? (candidates.animations || []) : [];
    }
    // What its lane takes from a drop: a clip's player, or a target.
    function dropIds(track) {
        return targetList(track).concat(candidateList(track)).map(function (c) { return c.id; });
    }
    function canDropOn(track) {
        return targetList(track).length > 0 || candidateList(track).length > 0;
    }
    function isTarget(track, id) {
        return targetList(track).some(function (c) { return c.id === id; });
    }
    // The object a drag stands for on the lane of the track, or "".
    function choiceForDrag(event, track) {
        var ids = dropIds(track);
        if (!ids.length) return "";
        var raw = event.getDataAsString(outlinerDragKey);
        if (!raw) raw = event.getDataAsString(editor.dragKey);
        return raw ? editor.objectChoiceForDrop(raw, ids) : "";
    }

    // The markers there are but the one called `other`, in the order of time.
    function markerNames(other) {
        var found = [];
        for (var i = 0; i < trackData.length; ++i)
            if (trackData[i].kind === kindMarker)
                found = found.concat(trackData[i].clips);
        found.sort(function (a, b) { return a.start - b.start; });
        var names = [];
        for (var k = 0; k < found.length; ++k) {
            var name = found[k].reference;
            if (name !== "" && name !== other && names.indexOf(name) < 0)
                names.push(name);
        }
        return names;
    }

    function isExpanded(track) {
        return expanded[track] === true;
    }
    function toggleExpanded(track) {
        var e = Object.assign({}, expanded);
        e[track] = !e[track];
        expanded = e;
    }
    function setAllExpanded(open) {
        var e = {};
        for (var i = 0; i < trackData.length; ++i)
            e[i] = open;
        expanded = e;
    }
    // The Animation tracks that show no properties, {track, y}, and so their keys
    // together at the foot of the lane, which begins at `y`.
    readonly property var closedLanes: {
        var out = [];
        for (var i = 0; i < trackData.length; ++i)
            if (trackData[i].kind === kindAnimation && !isExpanded(i))
                out.push({ track: i, y: rowTops[i] });
        return out;
    }
    readonly property int closedKeyY: laneH - 8
    // A closed track's keys, those of its properties at one time as one: {clip,
    // time, interp, keys}, `interp` -1 when they differ. Put together when they
    // are first shown: there may be very many.
    property var closedMade: ({})
    onTrackDataChanged: closedMade = {}
    function closedKeys(track) {
        if (closedMade[track]) return closedMade[track];
        var out = [], at = {}, props = trackData[track].properties || [];
        for (var p = 0; p < props.length; ++p)
            for (var k = 0; k < props[p].keys.length; ++k) {
                var key = props[p].keys[k], id = key.clip + "/" + key.local.toFixed(6);
                var mark = at[id];
                if (!mark) {
                    mark = at[id] = { clip: key.clip, time: key.time, interp: key.interp, keys: [] };
                    out.push(mark);
                } else if (mark.interp !== key.interp) {
                    mark.interp = -1;
                }
                mark.keys.push({ track: track, clip: key.clip, path: props[p].path, local: key.local });
            }
        closedMade[track] = out;
        return out;
    }
    // The one drawn at a place of the lanes, or null.
    function closedKeyAt(x, y) {
        for (var i = 0; i < closedLanes.length; ++i) {
            var lane = closedLanes[i];
            if (Math.abs(y - lane.y - closedKeyY) > 7) continue;
            var marks = closedKeys(lane.track), best = null, least = 6;
            for (var k = 0; k < marks.length; ++k) {
                var dx = Math.abs(xOf(marks[k].time) - x);
                if (dx <= least) { best = marks[k]; least = dx; }
            }
            return best;
        }
        return null;
    }
    // A clip as it is dragged along, {track, clip, by}, or null: its keys go too.
    property var liveClip: null
    // A property row is shown under an opened Animation track.
    function shownProperties(t) {
        return t.kind === kindAnimation && isExpanded(t.index) ? (t.properties || []) : [];
    }
    // Where the row of each track begins, and after them where the last ends.
    readonly property var rowTops: {
        var tops = [0];
        for (var i = 0; i < trackData.length; ++i)
            tops.push(tops[i] + laneH + shownProperties(trackData[i]).length * propH);
        return tops;
    }
    onRowTopsChanged: placeRows()
    onSelTrackChanged: placeRows()
    onRenamingTrackChanged: placeRows()
    onBandChanged: if (!band) placeRows()
    onDropTimeChanged: if (dropTime < 0) placeRows()
    // The track whose row is at `y`.
    function rowAt(y) {
        var low = 0, high = trackData.length - 1;
        while (low < high) {
            var middle = Math.ceil((low + high) / 2);
            if (rowTops[middle] <= y) low = middle;
            else high = middle - 1;
        }
        return low;
    }
    // The tracks that have a header and a lane made, in their order: those in
    // sight, as there may be hundreds. And the one that is dragged or named, for
    // that to go on wherever it is scrolled to: it is the one selected.
    ListModel { id: rows }
    function placeRows() {
        var last = trackData.length - 1;
        var from = rowAt(lanesView.contentY);
        var to = Math.min(last, rowAt(lanesView.contentY + lanesView.height));
        var held = band !== null || dropTime >= 0; // over any of them
        var made = {}, wanted = [];
        for (var i = rows.count - 1; i >= 0; --i) {
            var track = rows.get(i).trackIndex;
            if (track <= last && (held || (track >= from && track <= to)
                                  || track === selTrack || track === renamingTrack))
                made[track] = true;
            else
                rows.remove(i);
        }
        for (var t = from; t <= to; ++t) wanted.push(t);
        if (selTrack >= 0 && selTrack <= last) wanted.push(selTrack);
        if (renamingTrack >= 0 && renamingTrack <= last) wanted.push(renamingTrack);
        for (var w = 0; w < wanted.length; ++w) {
            if (made[wanted[w]]) continue;
            made[wanted[w]] = true;
            var at = 0;
            while (at < rows.count && rows.get(at).trackIndex < wanted[w]) ++at;
            rows.insert(at, { trackIndex: wanted[w] });
        }
    }
    function keyId(k) { return k.track + "/" + k.clip + "/" + k.local + "/" + k.path; }
    function isSelectedKey(track, clip, path, local) {
        return selKeyIds[keyId({ track: track, clip: clip, path: path, local: local })] === true;
    }
    // A key pressed on: it alone, or with Shift or Ctrl in or out of the ones
    // selected. One of several keeps them, to be dragged along. It is the last
    // of them then; answers whether it is selected.
    function pickKey(key, mouse) { return pickKeys([key], mouse); }
    // Several of one track, drawn as one.
    function pickKeys(keys, mouse) {
        var ids = {}, had = allSelected(keys);
        for (var i = 0; i < keys.length; ++i) ids[keyId(keys[i])] = true;
        var others = selKeys.filter(function (k) { return !ids[keyId(k)]; });
        var toggled = mouse.button === Qt.LeftButton && extendsSelection(mouse);
        selTrack = keys[0].track;
        selClip = -1;
        pendingSelection = null;
        selKeys = toggled && had ? others : toggled || had ? others.concat(keys) : keys;
        return !(toggled && had);
    }
    function allSelected(keys) {
        for (var i = 0; i < keys.length; ++i)
            if (!selKeyIds[keyId(keys[i])]) return false;
        return true;
    }
    // Keys pressed in the lanes, and dragged with the others selected.
    property var keyDrag: null
    function pressKeys(keys, time, x, mouse) {
        forceActiveFocus();
        var picked = pickKeys(keys, mouse);
        keyDrag = null;
        if (mouse.button === Qt.RightButton) {
            timelineModel.showKeyMenu(selKeys);
            return;
        }
        keysBy = 0;
        keyDrag = { keys: keys, time: time, x: x, edges: snapEdges(-1, -1), moved: false,
                    room: picked && editable ? keysRoom() : -1, alone: !extendsSelection(mouse) };
    }
    function dragKeys(x, modifiers) {
        if (!keyDrag || keyDrag.room < 0) return;
        var dx = x - keyDrag.x;
        if (!keyDrag.moved) {
            if (Math.abs(dx) < 3) return;
            keyDrag = Object.assign({}, keyDrag, { moved: true });
        }
        // The first of them stays inside its clip's start.
        keysBy = Math.max(-keyDrag.room,
                          snapped(keyDrag.time + dx / pxPerSec, keyDrag.edges, modifiers) - keyDrag.time);
    }
    function releaseKeys() {
        var d = keyDrag;
        keyDrag = null;
        snapTime = -1;
        if (d && d.moved) moveSelectedKeys();
        else if (d && d.alone) selKeys = d.keys; // of several, clicked on
    }
    function cancelKeys() { keyDrag = null; settleKeys(); snapTime = -1; }
    function extendsSelection(mouse) {
        return (mouse.modifiers & (Qt.ShiftModifier | Qt.ControlModifier)) !== 0;
    }
    function keyClip(k) {
        var t = trackData[k.track];
        return t && t.clips[k.clip] || { start: 0, timeScale: 1 };
    }
    function keyTime(k) { return keyClip(k).start + k.local / keyClip(k).timeScale; }
    // Where a key is drawn: a selected one goes along with a drag.
    function shownTime(time, selected) {
        return selected ? keysAbout + (time - keysAbout) * keysScale + keysBy : time;
    }
    function settleKeys() { keysBy = 0; keysUp = null; keysScale = 1; }
    // How far they can be stretched about a time: the first stays inside its
    // clip's start.
    function keysReach(about) {
        var reach = Infinity;
        for (var i = 0; i < selKeys.length; ++i) {
            var before = about - keyTime(selKeys[i]);
            if (before > 1e-6)
                reach = Math.min(reach, (about - keyClip(selKeys[i]).start) / before);
        }
        return reach;
    }
    // The first of the selected keys, from where its clip begins: how far back
    // they can go.
    function keysRoom() {
        var room = Infinity;
        for (var i = 0; i < selKeys.length; ++i)
            room = Math.min(room, selKeys[i].local / keyClip(selKeys[i]).timeScale);
        return room;
    }
    function moveSelectedKeys() {
        if (keysBy !== 0 || keysUp) timelineModel.moveKeys(selKeys, keysBy, keysUp || {});
    }
    // The keys in the lanes, those in a part of them when one is given.
    function laneKeys(area) {
        var out = [];
        for (var c = 0; c < closedLanes.length; ++c) {
            var marks = closedKeys(closedLanes[c].track);
            for (var m = 0; m < marks.length; ++m)
                if (!area || inArea(area, xOf(marks[m].time), closedLanes[c].y + closedKeyY))
                    out.push(...marks[m].keys);
        }
        for (var t = 0; t < trackData.length; ++t) {
            var y = rowTops[t] + laneH;
            var props = shownProperties(trackData[t]);
            for (var p = 0; p < props.length; ++p, y += propH)
                for (var k = 0; k < props[p].keys.length; ++k) {
                    var key = props[p].keys[k];
                    if (!area || inArea(area, xOf(key.time), y + propH / 2))
                        out.push({ track: t, clip: key.clip, path: props[p].path, local: key.local });
                }
        }
        return out;
    }
    // Whether a key drawn there is touched.
    function inArea(area, x, y) {
        return x + 5 >= Math.min(area.x0, area.x1) && x - 5 <= Math.max(area.x0, area.x1)
               && y + 5 >= Math.min(area.y0, area.y1) && y - 5 <= Math.max(area.y0, area.y1);
    }
    function inLanes(item, mouse) { return item.mapToItem(lanesView.contentItem, mouse.x, mouse.y); }
    // Empty space is pressed: with Shift or Ctrl a band begins.
    function beginBand(mouse, x, y) {
        if (mouse.button !== Qt.LeftButton || !extendsSelection(mouse)) return false;
        band = { x0: x, y0: y, x1: x, y1: y, before: selKeys };
        return true;
    }
    function dragBand(x, y) {
        band = Object.assign({}, band, { x1: x, y1: y });
        var had = {}, all = band.before.slice();
        for (var i = 0; i < all.length; ++i) had[keyId(all[i])] = true;
        var found = graphMode ? graphView.graphKeys(band) : laneKeys(band);
        for (var j = 0; j < found.length; ++j)
            if (!had[keyId(found[j])]) all.push(found[j]);
        selKeys = all;
    }
    function endBand() {
        if (!band) return;
        band = null;
        showSelectedKeys();
    }
    // Selected without a press on one of them: their track is the one selected,
    // and so the one the graph shows, the first of theirs when it was another.
    function showSelectedKeys() {
        if (graphMode || !selKeys.length) return;
        var at = selProp ? selProp.track : selTrack, first = Infinity, onIt = false;
        for (var i = 0; i < selKeys.length; ++i) {
            var k = selKeys[i];
            if (k.track === at && (!selProp || k.path === selProp.path)) return;
            onIt = onIt || k.track === at;
            first = Math.min(first, k.track);
        }
        selProp = null; // it has none of them
        if (onIt) return;
        selTrack = first;
        selClip = -1;
        pendingSelection = null;
    }
    function revealTrack(track) {
        if (track < 0 || track >= trackData.length) return;
        var above = lanesView.contentY - rowTops[track];
        var below = rowTops[track] + laneH - lanesView.contentY - lanesView.height;
        if (above > 0) scrollBy(0, -above);
        else if (below > 0) scrollBy(0, below);
    }
    // Those of them there are, as they are there.
    function presentKeys(keys) {
        var out = [], there = {}, tracks = {};
        for (var s = 0; s < keys.length; ++s) tracks[keys[s].track] = true;
        for (var at in tracks) {
            var all = trackData[at] && trackData[at].properties || [];
            for (var p = 0; p < all.length; ++p)
                for (var q = 0; q < all[p].keys.length; ++q)
                    there[keyId({ track: at, clip: all[p].keys[q].clip, path: all[p].path,
                                  local: all[p].keys[q].local })] = true;
        }
        for (var n = 0; n < keys.length; ++n) {
            var k = keys[n], t = trackData[k.track];
            if (there[keyId(k)]) {
                out.push(k);
                continue;
            }
            // Rounded on its way, perhaps.
            var props = t && t.properties || [];
            for (var i = 0; i < props.length; ++i) {
                if (props[i].path !== k.path) continue;
                for (var j = 0; j < props[i].keys.length; ++j) {
                    var key = props[i].keys[j];
                    if (key.clip === k.clip && Math.abs(key.local - k.local) < 1e-6)
                        out.push({ track: k.track, clip: k.clip, path: k.path, local: key.local });
                }
            }
        }
        return out;
    }
    // The key time before / after the playhead on a row, or -1.
    function stepKey(keys, forward) {
        var now = timelineModel.playhead, best = -1;
        for (var i = 0; i < keys.length; ++i) {
            var t = keys[i].time;
            if (forward ? t > now + 1e-6 && (best < 0 || t < best)
                        : t < now - 1e-6 && (best < 0 || t > best))
                best = t;
        }
        return best;
    }
    function hasKeyAt(keys, time) {
        for (var i = 0; i < keys.length; ++i)
            if (Math.abs(keys[i].time - time) < 1e-4) return true;
        return false;
    }

    function rebuild() {
        // Making the clips again mid-drag would drop the drag; a snapshot that
        // changes nothing leaves them.
        if (timelineModel.tracksRevision !== trackRevision) {
            trackRevision = timelineModel.tracksRevision;
            var tracks = timelineModel.tracks;
            // Before what they show is gone.
            for (var r = rows.count - 1; r >= 0; --r)
                if (rows.get(r).trackIndex >= tracks.length) rows.remove(r);
            trackData = tracks;
            settleKeys();
            liveClip = null;
            if (selKeys.length) selKeys = presentKeys(selKeys);
        }
        if (timelineModel.candidatesRevision !== candidateRevision) {
            candidateRevision = timelineModel.candidatesRevision;
            candidates = timelineModel.candidates;
        }

        if (pendingSelection && pendingSelection.track < trackData.length
                && pendingSelection.clip < trackData[pendingSelection.track].clips.length) {
            selTrack = pendingSelection.track;
            selClip = pendingSelection.clip;
            pendingSelection = null;
        }
        if (!pendingSelection) {
            if (selTrack >= trackData.length) { selTrack = -1; selClip = -1; }
            else if (selTrack >= 0 && selClip >= trackData[selTrack].clips.length) selClip = -1;
        }
        if (renamingTrack >= trackData.length)
            renamingTrack = -1;
        if (selProp && (selProp.track >= trackData.length
                        || !(trackData[selProp.track].properties || []).some(function (p) {
                               return p.path === selProp.path; })))
            selProp = null;

        var target = timelineModel.hasTarget ? timelineModel.targetName + "/" + timelineModel.clipId : "";
        if (target !== fittedFor) {
            fittedFor = target;
            selTrack = -1; selClip = -1; pendingSelection = null; renamingTrack = -1;
            selProp = null; selKeys = [];
            // An animation clip opens to its properties, being nothing else,
            // unless it moves a whole skeleton.
            var opened = {};
            if (timelineModel.showsClip && trackData.length <= 6)
                for (var i = 0; i < trackData.length; ++i)
                    opened[i] = true;
            expanded = opened;
            needsFit = true;
            Qt.callLater(fitView);
        }
        if (graphMode) graph.requestPaint();
    }
    // A timeline shown before the panel has a width is fitted once it has one.
    property bool needsFit: false
    onViewWidthChanged: if (needsFit) fitView()

    function select(track, clip) {
        selTrack = track;
        selClip = clip;
        selKeys = [];
        if (selProp && selProp.track !== track) selProp = null;
        pendingSelection = null;
    }
    function selectWhenMade(track, clip) {
        pendingSelection = { track: track, clip: clip };
    }

    function clampContentX(x) {
        return Math.max(0, Math.min(x, contentW - viewWidth));
    }
    function fitView() {
        if (viewWidth < 50) return;
        needsFit = false;
        pxPerSec = Math.max(minPxPerSec, Math.min(maxPxPerSec, (viewWidth - 40) / spanDur));
        lanesView.contentX = 0;
    }
    // Zoom by `factor`, keeping the time under `viewX` (a lane-view x) where it is.
    function zoomAt(factor, viewX) {
        var t = (lanesView.contentX + viewX) / pxPerSec;
        pxPerSec = Math.max(minPxPerSec, Math.min(maxPxPerSec, pxPerSec * factor));
        lanesView.contentX = clampContentX(t * pxPerSec - viewX);
    }
    function scrollBy(dx, dy) {
        lanesView.contentX = clampContentX(lanesView.contentX + dx);
        lanesView.contentY = Math.max(0, Math.min(lanesView.contentY + dy,
                                                  lanesView.contentHeight - lanesView.height));
    }

    // Times a dragged edge catches on: both ends of every other clip, the
    // playhead and the timeline's ends.
    function snapEdges(exceptTrack, exceptClip) {
        var edges = [0, timelineModel.playhead];
        if (timelineModel.duration > 0) edges.push(timelineModel.duration);
        for (var t = 0; t < trackData.length; ++t) {
            var clips = trackData[t].clips;
            for (var c = 0; c < clips.length; ++c) {
                if (t === exceptTrack && c === exceptClip) continue;
                edges.push(clips[c].start);
                edges.push(clips[c].start + clips[c].duration);
            }
        }
        return edges;
    }
    // The edge `time` catches on, or null; Alt places freely.
    function nearestEdge(time, edges, modifiers) {
        if (modifiers & Qt.AltModifier) return null;
        var best = null, bestDist = snapPx / pxPerSec;
        for (var i = 0; i < edges.length; ++i) {
            var d = Math.abs(edges[i] - time);
            if (d <= bestDist) { best = edges[i]; bestDist = d; }
        }
        return best;
    }
    // That, or the beat when it is nearer.
    function nearestPlace(time, edges, modifiers) {
        var edge = nearestEdge(time, edges, modifiers), beat = nearestBeat(time, modifiers);
        if (edge === null || beat === null) return edge === null ? beat : edge;
        return Math.abs(beat - time) < Math.abs(edge - time) ? beat : edge;
    }
    function snapped(time, edges, modifiers) {
        var e = nearestPlace(time, edges, modifiers);
        snapTime = e === null ? -1 : e;
        return e === null ? time : e;
    }

    function indexOfId(list, id) {
        for (var i = 0; i < list.length; ++i)
            if (list[i].id === id) return i;
        return -1;
    }
    function pad2(n) { return (n < 10 ? "0" : "") + n; }
    // The ruler and the playhead read as timecode labels; on by itself while
    // the timeline chases a timecode, until toggled.
    property bool showTimecode: timelineModel.chasing
    function timeText(t) {
        return showTimecode ? timelineModel.timecodeAt(t) : t.toFixed(3) + "s";
    }
    function tickLabel(t) {
        if (showTimecode) return timelineModel.timecodeAt(t);
        if (inBeats) {
            // As short as says it: "3" for the bar, "3.2" for its second beat.
            var text = beatText(t, true);
            while (text.indexOf(".") > 0 && text.endsWith(".1"))
                text = text.slice(0, -2);
            return text;
        }
        var decimals = tickStep < 0.1 ? 2 : tickStep < 1 ? 1 : 0;
        if (spanDur < 60) return t.toFixed(decimals) + "s";
        var m = Math.floor(t / 60), s = t - m * 60;
        var sec = s.toFixed(decimals);
        if (s < 10) sec = "0" + sec;
        if (m < 60) return m + ":" + sec;
        return Math.floor(m / 60) + ":" + pad2(m % 60) + ":" + sec;
    }

    // Delete: the selected keys when there are any, else the selected clip.
    function deleteSelected() {
        if (!editable) return;
        if (selKeys.length) {
            timelineModel.deleteKeys(selKeys);
            selKeys = [];
            return;
        }
        if (!selectedClipData || !arrangeable) return;
        timelineModel.deleteClip(selTrack, selClip);
        select(-1, -1);
    }

    Connections {
        target: timelineModel
        function onChanged() { root.rebuild(); }
        function onClipSelectionRequested(track, clip) {
            if (track < 0) root.select(-1, -1);
            else root.selectWhenMade(track, clip);
        }
        // They are drawn where they are now, by the snapshot this comes after.
        function onKeysPlaced(keys) {
            root.settleKeys();
            root.keysPlacing = false;
            root.selKeys = root.presentKeys(keys);
            root.showSelectedKeys();
        }
        // What is done next is meant for that, not for the track that was.
        function onObjectSelected(tracks) {
            if (tracks.indexOf(root.selTrack) < 0)
                root.select(tracks.length ? tracks[0] : -1, -1);
            root.revealTrack(root.selTrack);
        }
        function onStaggerRequested() {
            root.keysPlacing = false;
            staggerPopup.open();
        }
        function onTrackRenameRequested(track) { root.renamingTrack = track; }
        function onTrackExpandRequested(track) {
            if (!root.isExpanded(track)) root.toggleExpanded(track);
        }
        function onPlayheadChanged() {
            if (root.graphMode) graph.requestPaint();
            // Keep a playing playhead in view.
            if (!timelineModel.playing) return;
            var x = root.xOf(timelineModel.playhead);
            if (x > lanesView.contentX + root.viewWidth - 20 || x < lanesView.contentX)
                lanesView.contentX = root.clampContentX(x - 40);
        }
    }
    Component.onCompleted: rebuild()

    // Out of sight it would go on showing what the scene is not.
    onVisibleChanged: if (!visible) timelineModel.previewing = false

    // While it plays, the playhead is read back from the timeline; until then it
    // is asked whether something else has started it.
    Timer {
        interval: timelineModel.playing ? 66 : 250
        repeat: true
        running: timelineModel.hasTarget && root.visible
        onTriggered: timelineModel.follow()
    }

    Keys.onPressed: function (event) {
        if (!timelineModel.hasTarget) return;
        var ctrl = (event.modifiers & Qt.ControlModifier) !== 0;
        if (event.key === Qt.Key_Delete) {
            root.deleteSelected();
            event.accepted = true;
        } else if (event.key === Qt.Key_A && ctrl) {
            root.selKeys = root.graphMode ? graphView.graphKeys(null) : root.laneKeys(null);
            root.showSelectedKeys();
            event.accepted = true;
        } else if (event.key === Qt.Key_Escape && root.selKeys.length) {
            root.selKeys = [];
            event.accepted = true;
        } else if (event.key === Qt.Key_C && ctrl && root.selKeys.length) {
            timelineModel.copyKeys(root.selKeys);
            event.accepted = true;
        } else if (event.key === Qt.Key_X && ctrl && root.selKeys.length && root.editable) {
            timelineModel.copyKeys(root.selKeys);
            root.deleteSelected();
            event.accepted = true;
        } else if (event.key === Qt.Key_V && ctrl) {
            event.accepted = timelineModel.pasteKeys(root.selTrack, root.selProp ? root.selProp.path : "");
        } else if (event.key === Qt.Key_Space) {
            timelineModel.playing ? timelineModel.pause() : timelineModel.play();
            event.accepted = true;
        } else if (event.key === Qt.Key_Home) {
            timelineModel.playhead = 0;
            event.accepted = true;
        } else if (event.key === Qt.Key_End) {
            timelineModel.playhead = timelineModel.duration;
            event.accepted = true;
        } else if (event.key === Qt.Key_D && ctrl
                   && root.selectedClipData && root.arrangeable) {
            timelineModel.duplicateClip(root.selTrack, root.selClip);
            root.selectWhenMade(root.selTrack, root.selectedTrackData.clips.length);
            event.accepted = true;
        } else if (event.key === Qt.Key_F && event.modifiers === Qt.NoModifier) {
            root.fitView();
            event.accepted = true;
        } else if (event.key === Qt.Key_G && event.modifiers === Qt.NoModifier) {
            root.graphMode = !root.graphMode;
            event.accepted = true;
        }
    }

    // A time typed as seconds or m:ss, committed on Enter or leaving the field.
    // (An inline component sees none of the file's ids: `finished` hands the
    // focus question back to whoever placed it.)
    component TimeField: PhTextField {
        id: timeField
        property real value: 0
        // Shown empty, and committed as 0 when emptied: "not set".
        property bool zeroIsEmpty: false
        // Shown with no more decimals than it has.
        property bool plain: false
        signal commit(real v)
        signal finished()
        width: 84
        height: 24
        font.pixelSize: theme.font.size.small
        function shown() {
            if (zeroIsEmpty && value === 0) return "";
            return plain ? String(Number(value.toFixed(3))) : value.toFixed(3);
        }
        function sync() { if (!activeFocus) text = shown(); }
        // Seconds, or m:ss / h:mm:ss; NaN when it is neither.
        function parsed() {
            var s = String(text).trim();
            if (s.length === 0) return zeroIsEmpty ? 0 : NaN;
            if (s.indexOf(":") < 0) return Number(s);
            var parts = s.split(":"), total = 0;
            for (var i = 0; i < parts.length; ++i) {
                var n = Number(parts[i]);
                if (parts[i].trim().length === 0 || !isFinite(n)) return NaN;
                total = total * 60 + n;
            }
            return total;
        }
        onValueChanged: sync()
        onActiveFocusChanged: sync()
        Component.onCompleted: sync()
        onEditingFinished: {
            var v = parsed();
            if (isFinite(v) && v >= 0 && Math.abs(v - value) > 1e-9) timeField.commit(v);
            else text = shown();
            timeField.finished();
        }
        Keys.onEscapePressed: { text = shown(); timeField.finished(); }
    }

    // One with its name before it, which stay together.
    component NamedTimeField: Row {
        id: named
        property alias name: nameLabel.text
        property alias value: namedField.value
        signal commit(real v)
        signal finished()
        spacing: 6
        PhLabel {
            id: nameLabel
            anchors.verticalCenter: parent.verticalCenter
            color: theme.color.timeline.label
        }
        TimeField {
            id: namedField
            height: root.fieldH
            onCommit: function (v) { named.commit(v); }
            onFinished: named.finished()
        }
    }

    // What is empty of the lanes: scrubs, or draws a band over keys. (An inline
    // component sees none of the file's ids.)
    component LaneArea: MouseArea {
        id: laneArea
        required property var panel
        signal picked()
        signal menuRequested(real time)
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        onPressed: function (mouse) {
            panel.forceActiveFocus();
            var at = panel.inLanes(laneArea, mouse);
            if (panel.beginBand(mouse, at.x, at.y)) return;
            laneArea.picked();
            if (mouse.button === Qt.RightButton)
                laneArea.menuRequested(panel.placeOfX(at.x, mouse.modifiers));
            else
                timelineModel.playhead = panel.placeOfX(at.x, mouse.modifiers);
        }
        onPositionChanged: function (mouse) {
            if (!pressed || !(pressedButtons & Qt.LeftButton)) return;
            var at = panel.inLanes(laneArea, mouse);
            if (panel.band) panel.dragBand(at.x, at.y);
            else timelineModel.playhead = panel.placeOfX(at.x, mouse.modifiers);
        }
        onReleased: panel.endBand()
        onCanceled: panel.endBand()
    }
    component Band: Rectangle {
        property var area: null
        visible: area !== null
        x: area ? Math.min(area.x0, area.x1) : 0
        y: area ? Math.min(area.y0, area.y1) : 0
        width: area ? Math.abs(area.x1 - area.x0) : 0
        height: area ? Math.abs(area.y1 - area.y0) : 0
        color: Qt.alpha(theme.color.timeline.clipSelected, 0.15)
        border.color: theme.color.timeline.clipSelected
    }

    // ── Toolbar ──────────────────────────────────────────────────────────────
    // What does not fit beside the rest goes below it.
    Flow {
        id: toolbar
        objectName: "toolbar"
        z: 3
        spacing: 6
        padding: 3
        leftPadding: 8
        rightPadding: 8
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top

        ButtonGroup {
            PhToolButton {
                objectName: "play"
                iconName: timelineModel.playing ? "player-pause.filled" : "player-play.filled"
                enabled: timelineModel.hasTarget
                toolTip: "Play / Pause (Space)"
                onClicked: timelineModel.playing ? timelineModel.pause() : timelineModel.play()
            }
            PhToolButton {
                iconName: "player-stop.filled"
                enabled: timelineModel.hasTarget
                toolTip: "Stop"
                onClicked: timelineModel.stop()
            }
            Toggle {
                objectName: "preview"
                visible: timelineModel.targetable
                iconName: "eye"
                on: timelineModel.previewing
                toolTip: timelineModel.previewing
                         ? "Preview: it is shown at the playhead. Leave, and the scene is as it was."
                         : "Preview: show it at the playhead, without changing the scene"
                onFlipped: function (on) { timelineModel.previewing = on; }
            }
        }

        Divider {}

        PhComboBox {
            id: clipBox
            objectName: "clipBox"
            visible: timelineModel.clips.length > 0
            width: 130
            height: root.fieldH
            readonly property var clips: timelineModel.clips
            readonly property int shownIndex: root.indexOfId(clips, timelineModel.clipId)
            model: clips.map(function (c) { return c.name; }).concat(["New Clip..."])
            currentIndex: shownIndex
            displayText: shownIndex >= 0 ? clips[shownIndex].name : ""
            onActivated: function (i) {
                if (i < clips.length) timelineModel.chooseClip(clips[i].id);
                else timelineModel.newClip();
                currentIndex = Qt.binding(function () { return clipBox.shownIndex; });
            }
            PhToolTip { text: "The clip shown, of those the Animation plays"; hovered: clipBox.hovered && !clipBox.popup.visible }
        }
        PhButton {
            objectName: "editCopy"
            height: root.fieldH
            visible: timelineModel.readOnly
            text: "Edit a Copy..."
            toolTip: "This clip comes with a model, and is made again from its file. "
                     + "Copy it into a clip of the project, which plays in its place."
            onClicked: timelineModel.editCopy()
        }
        ButtonGroup {
            KeyMaker {
                objectName: "autoKey"
                shape: "keyframe"
                on: timelineModel.autoKey
                enabled: timelineModel.autoKey || root.editable
                toolTip: timelineModel.autoKey ? "Stop making keys of what is changed"
                                               : "Auto key: what is changed on what is animated here "
                                                 + "becomes a key at the playhead"
                onClicked: timelineModel.autoKey = !timelineModel.autoKey
            }
            KeyMaker {
                objectName: "record"
                shape: "player-record"
                on: timelineModel.recording
                visible: !timelineModel.showsClip
                enabled: timelineModel.recording || root.canRecord
                toolTip: timelineModel.recording ? "Stop recording"
                       : enabled ? "Record: what is changed while it plays becomes keys, on the ● tracks"
                                 : "Mark an Animation track with ● to record on it"
                onClicked: timelineModel.setRecording(!timelineModel.recording)
            }
            PhToolButton {
                objectName: "addProperty"
                visible: timelineModel.showsClip && timelineModel.targetable && !timelineModel.readOnly
                iconName: "keyframe+plus"
                toolTip: "Add Property: key something of this object, or of one under it, at the playhead"
                onClicked: timelineModel.showAddPropertyMenu()
            }
            PhToolButton {
                objectName: "addTrack"
                visible: !timelineModel.showsClip
                iconName: "row-insert-bottom"
                enabled: root.arrangeable
                toolTip: "Add Track"
                onClicked: timelineModel.showAddTrackMenu()
            }
            PhToolButton {
                objectName: "addClip"
                visible: !timelineModel.showsClip
                iconName: "rectangle+plus"
                enabled: root.arrangeable && root.selectedTrackData !== null
                toolTip: "Add Clip, to the selected track at the playhead"
                onClicked: timelineModel.showLaneMenu(root.selTrack, timelineModel.playhead)
            }
            PhToolButton {
                objectName: "motion"
                visible: timelineModel.targetable
                enabled: root.editable
                iconName: "sparkles"
                text: "Motion"
                toolTip: "Have what is selected fade in, slide out, shake...: puts ordinary keys at the "
                         + "playhead, to be changed as any"
                onClicked: timelineModel.showMotionMenu(root.selProp ? root.selProp.track : root.selTrack)
            }
        }

        Divider {}

        Row {
            spacing: 6
            PhLabel {
                anchors.verticalCenter: parent.verticalCenter
                color: theme.color.timeline.label
                text: "Length"
            }
            TimeField {
                enabled: root.editable
                value: timelineModel.timelineDuration
                zeroIsEmpty: true
                placeholderText: "auto"
                onCommit: function (v) { timelineModel.setTimelineDuration(v); }
                onFinished: root.forceActiveFocus()
                PhToolTip {
                    text: timelineModel.showsClip ? "Seconds or m:ss. 0 ends at the last key."
                                                  : "Seconds or m:ss. 0 follows the clips."
                    hovered: parent.hovered
                }
            }
        }
        ButtonGroup {
            PhToolButton {
                iconName: "arrow-bar-to-right"
                enabled: root.editable && timelineModel.clipsEnd > 0
                toolTip: timelineModel.showsClip ? "Set the length to where the last key is"
                                                 : "Set the length to where the last clip ends"
                onClicked: timelineModel.fitDurationToClips()
            }
            Toggle {
                objectName: "loop"
                iconName: "repeat"
                enabled: root.editable
                on: timelineModel.loop
                toolTip: "Loop"
                onFlipped: function (on) { timelineModel.setLoop(on); }
            }
            PhToolButton {
                objectName: "beats"
                visible: !timelineModel.showsClip
                iconName: "metronome"
                text: root.inBeats ? Number(timelineModel.tempo.toFixed(2)) + "  " + beatsPopup.signature : ""
                enabled: root.arrangeable
                toolTip: root.inBeats ? "The tempo and bars it is ruled in"
                                      : "Beats: rule it in the bars and beats of a tempo, and place things on them"
                onClicked: beatsPopup.visible ? beatsPopup.close() : beatsPopup.open()

                Popup {
                    id: beatsPopup
                    objectName: "beatsPopup"
                    readonly property string signature: timelineModel.beatsPerBar + "/" + timelineModel.beatUnit
                    function commit(tempo, beats, unit, firstBar) {
                        timelineModel.setBeats(tempo, beats, unit, firstBar);
                    }
                    y: parent.height + 4
                    margins: 4
                    padding: 10
                    // Pressing the button again closes it, rather than closing
                    // and opening it.
                    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutsideParent
                    onClosed: root.forceActiveFocus()
                    background: Rectangle {
                        color: theme.color.overlay
                        border.color: theme.color.border
                        radius: theme.metric.radius
                    }
                    contentItem: Grid {
                        columns: 3
                        spacing: 6
                        verticalItemAlignment: Grid.AlignVCenter

                        PhLabel { color: theme.color.timeline.label; text: "Tempo" }
                        TimeField {
                            objectName: "tempo"
                            value: timelineModel.tempo
                            zeroIsEmpty: true
                            plain: true
                            placeholderText: "none"
                            Keys.onEscapePressed: beatsPopup.close()
                            onCommit: function (v) {
                                beatsPopup.commit(v, timelineModel.beatsPerBar, timelineModel.beatUnit,
                                                  timelineModel.firstBar);
                            }
                            PhToolTip {
                                text: "Quarter notes a minute. Empty rules it in seconds."
                                hovered: parent.hovered
                            }
                        }
                        PhButton {
                            text: "From Clock"
                            toolTip: "Take the tempo and time signature the musical clock has now"
                            onClicked: timelineModel.takeBeatsFromClock()
                        }

                        PhLabel { color: theme.color.timeline.label; text: "Beats" }
                        PhTextField {
                            id: signatureField
                            objectName: "signature"
                            width: 84
                            height: 24
                            font.pixelSize: theme.font.size.small
                            readonly property string shown: beatsPopup.signature
                            onShownChanged: if (!activeFocus) text = shown
                            onActiveFocusChanged: if (!activeFocus) text = shown
                            Component.onCompleted: text = shown
                            onEditingFinished: {
                                var typed = /^\s*(\d{1,2})\s*\/\s*(1|2|4|8|16|32)\s*$/.exec(text);
                                if (typed && Number(typed[1]) >= 1 && Number(typed[1]) <= 64)
                                    beatsPopup.commit(timelineModel.tempo, Number(typed[1]), Number(typed[2]),
                                                      timelineModel.firstBar);
                                else
                                    text = shown;
                            }
                            PhToolTip {
                                text: "The time signature, such as 4/4 or 6/8"
                                hovered: parent.hovered
                            }
                        }
                        Item { width: 1; height: 1 }

                        PhLabel { color: theme.color.timeline.label; text: "First Bar" }
                        TimeField {
                            objectName: "firstBar"
                            value: timelineModel.firstBar
                            Keys.onEscapePressed: beatsPopup.close()
                            onCommit: function (v) {
                                beatsPopup.commit(timelineModel.tempo, timelineModel.beatsPerBar,
                                                  timelineModel.beatUnit, v);
                            }
                            PhToolTip {
                                text: "Where the first bar begins: seconds or m:ss"
                                hovered: parent.hovered
                            }
                        }
                        PhButton {
                            objectName: "firstBarHere"
                            text: "At Playhead"
                            toolTip: "The first bar begins where the playhead is"
                            onClicked: beatsPopup.commit(timelineModel.tempo, timelineModel.beatsPerBar,
                                                         timelineModel.beatUnit, timelineModel.playhead)
                        }
                    }
                }
            }
        }

        Divider {}

        ButtonGroup {
            PhToolButton {
                iconName: "zoom-out"
                toolTip: "Zoom out (Ctrl+Wheel)"
                onClicked: root.zoomAt(1 / 1.5, root.viewWidth / 2)
            }
            PhToolButton {
                iconName: "zoom-in"
                toolTip: "Zoom in (Ctrl+Wheel)"
                onClicked: root.zoomAt(1.5, root.viewWidth / 2)
            }
            PhToolButton {
                iconName: "arrow-autofit-width"
                toolTip: "Fit the whole timeline (F)"
                onClicked: root.fitView()
            }
            Toggle {
                objectName: "graph"
                iconName: "ease-in-out-control-points"
                on: root.graphMode
                toolTip: "Curves of the selected Animation track or property (G)"
                onFlipped: function (on) { root.graphMode = on; }
            }
            Toggle {
                text: "TC"
                on: root.showTimecode
                toolTip: "Show times as timecode, from the timecode the timeline chases"
                onFlipped: function (on) { root.showTimecode = on; }
            }
        }

        Divider {}

        // Whose it is and where it is at. The name is cut short before the time
        // goes below.
        Row {
            id: status
            objectName: "status"
            height: root.fieldH
            spacing: 10
            readonly property real room: {
                let used = toolbar.leftPadding + toolbar.rightPadding;
                for (const each of toolbar.children)
                    if (each !== status && each.visible) used += each.width + toolbar.spacing;
                return toolbar.width - used - statusTime.implicitWidth;
            }
            PhLabel {
                anchors.verticalCenter: parent.verticalCenter
                readonly property real most: status.room - status.spacing
                visible: text !== "" && (status.room < 0 || most >= 24)
                width: status.room < 0 ? Math.min(implicitWidth, 200) : Math.min(implicitWidth, most)
                elide: Text.ElideRight
                color: theme.color.timeline.label
                text: timelineModel.hasTarget && !timelineModel.showsClip ? timelineModel.targetName : ""
            }
            PhLabel {
                id: statusTime
                objectName: "statusTime"
                anchors.verticalCenter: parent.verticalCenter
                color: theme.color.timeline.label
                text: timelineModel.hasTarget
                      ? ((root.inBeats ? root.beatText(timelineModel.playhead, true) + "   " : "")
                         + root.timeText(timelineModel.playhead)
                         + " / " + root.timeText(timelineModel.duration)
                         + (timelineModel.readOnly ? "   (comes with a model: read-only)" : "")
                         + (timelineModel.chasing ? "   " + timelineModel.chaseStatus : ""))
                      : ""
            }
        }
    }

    // ── Ruler, track headers, lanes ──────────────────────────────────────────
    Item {
        id: body
        anchors.top: toolbar.bottom
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: inspector.visible ? inspector.top : parent.bottom
        visible: timelineModel.hasTarget

        // Wheel: Ctrl zooms around the cursor, Shift (or a sideways swipe)
        // scrolls in time, the plain wheel scrolls the tracks when they
        // overflow and through time when they do not.
        WheelHandler {
            target: null
            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
            onWheel: function (wheel) {
                var dy = wheel.angleDelta.y !== 0 ? wheel.angleDelta.y : wheel.pixelDelta.y;
                var dx = wheel.angleDelta.x !== 0 ? wheel.angleDelta.x : wheel.pixelDelta.x;
                if (wheel.modifiers & Qt.ControlModifier) {
                    if (dy !== 0)
                        root.zoomAt(Math.pow(1.0015, dy), wheel.x - root.headerW);
                } else if ((wheel.modifiers & Qt.ShiftModifier) || dx !== 0) {
                    root.scrollBy(-(dx !== 0 ? dx : dy), 0);
                } else if (lanesView.contentHeight > lanesView.height) {
                    root.scrollBy(0, -dy);
                } else {
                    root.scrollBy(-dy, 0);
                }
                wheel.accepted = true;
            }
        }

        // Corner above the track headers.
        Rectangle {
            width: root.headerW
            height: root.rulerH
            color: theme.color.timeline.rulerBackground
            border.color: theme.color.timeline.trackHeaderBorder

            // Above those of the tracks.
            PhToolButton {
                objectName: "expandAll"
                x: 4
                anchors.verticalCenter: parent.verticalCenter
                width: 16; height: 20
                padding: 0
                readonly property bool open: root.closedLanes.length === 0
                visible: root.trackData.some(function (t) { return t.kind === root.kindAnimation; })
                iconName: open ? "chevron-down" : "chevron-right"
                icon.width: 12; icon.height: 12
                toolTip: open ? "Hide the properties of all tracks" : "Show the properties of all tracks"
                onClicked: root.setAllExpanded(!open)
            }
        }

        // Ruler: ticks, time labels; press or drag to scrub.
        Rectangle {
            id: ruler
            x: root.headerW
            width: body.width - root.headerW
            height: root.rulerH
            color: theme.color.timeline.rulerBackground
            clip: true

            Item {
                x: -lanesView.contentX
                width: root.contentW
                height: parent.height

                // Minor ticks, when they are far enough apart.
                Repeater {
                    model: root.tickParts > 1 ? root.tickCount * root.tickParts : 0
                    Rectangle {
                        x: Math.round(root.xOf(root.tickTime(root.firstTick + index / root.tickParts)))
                        y: parent.height - 4
                        width: 1; height: 4
                        color: theme.color.timeline.grid
                    }
                }
                Repeater {
                    model: root.tickCount
                    Item {
                        readonly property real t: root.tickTime(root.firstTick + index)
                        x: Math.round(t * root.pxPerSec)
                        height: parent.height
                        Rectangle {
                            y: parent.height - 8
                            width: 1; height: 8
                            color: theme.color.timeline.gridStrong
                        }
                        PhLabel {
                            x: 3; y: 2
                            color: theme.color.timeline.trackMeta
                            font.pixelSize: theme.font.size.tiny
                            text: root.tickLabel(parent.t)
                        }
                    }
                }
                // The playhead's handle.
                Rectangle {
                    visible: timelineModel.hasTarget
                    x: root.xOf(timelineModel.playhead) - 5
                    y: parent.height - 10
                    width: 11; height: 10; radius: 2
                    color: root.playheadColor
                }
            }
            MouseArea {
                anchors.fill: parent
                onPressed: function (mouse) {
                    root.forceActiveFocus();
                    timelineModel.playhead = root.placeOfX(mouse.x + lanesView.contentX, mouse.modifiers);
                }
                onPositionChanged: function (mouse) {
                    if (pressed)
                        timelineModel.playhead = root.placeOfX(mouse.x + lanesView.contentX, mouse.modifiers);
                }
            }

            // How far the selected keys reach: either end is dragged to have them
            // closer together or farther apart, the other staying where it is.
            Item {
                id: keysSpan
                visible: root.keysSpan !== null
                readonly property var span: root.keysSpan || ({ first: 0, last: 0 })
                readonly property real from: root.xOf(root.shownTime(span.first, true)) - lanesView.contentX
                readonly property real to: root.xOf(root.shownTime(span.last, true)) - lanesView.contentX
                Rectangle {
                    x: keysSpan.from
                    width: keysSpan.to - keysSpan.from
                    height: 3
                    color: theme.color.timeline.clipSelected
                    opacity: 0.6
                }
                Repeater {
                    model: 2
                    Item {
                        id: spanEnd
                        objectName: index ? "keysLast" : "keysFirst"
                        x: (index ? keysSpan.to : keysSpan.from) - width / 2
                        width: 12
                        height: 12
                        Rectangle {
                            anchors.horizontalCenter: parent.horizontalCenter
                            width: 5; height: parent.height; radius: 1
                            color: theme.color.timeline.clipSelected
                        }
                        MouseArea {
                            id: spanArea
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.SizeHorCursor
                            property real pressX: 0
                            property real end: 0
                            property real reach: 1
                            property bool dragging: false
                            property var edges: []
                            onPressed: function (mouse) {
                                root.forceActiveFocus();
                                root.settleKeys();
                                end = index ? keysSpan.span.last : keysSpan.span.first;
                                root.keysAbout = index ? keysSpan.span.first : keysSpan.span.last;
                                reach = root.keysReach(root.keysAbout);
                                pressX = mapToItem(ruler, mouse.x, 0).x;
                                edges = root.snapEdges(-1, -1);
                                dragging = false;
                            }
                            onPositionChanged: function (mouse) {
                                if (!pressed) return;
                                var dx = mapToItem(ruler, mouse.x, 0).x - pressX;
                                if (!dragging && Math.abs(dx) < 3) return;
                                dragging = true;
                                var t = root.snapped(end + dx / root.pxPerSec, edges, mouse.modifiers);
                                // Not onto one another, nor past the end that stays.
                                root.keysScale = Math.min(reach, Math.max(0.01,
                                    (t - root.keysAbout) / (end - root.keysAbout)));
                            }
                            onReleased: {
                                root.snapTime = -1;
                                if (root.keysScale !== 1)
                                    timelineModel.stretchKeys(root.selKeys, root.keysAbout, root.keysScale);
                            }
                            onCanceled: { root.settleKeys(); root.snapTime = -1; }
                        }
                        PhToolTip {
                            text: "Drag to stretch the selected keys"
                            hovered: spanArea.containsMouse && !spanArea.pressed
                        }
                    }
                }
            }
        }

        // Over the headers, so that the keys are seen as they are put in turn.
        Popup {
            id: staggerPopup
            objectName: "staggerPopup"
            x: 8
            y: root.rulerH
            margins: 4
            padding: 10
            onOpened: staggerField.forceActiveFocus()
            onClosed: root.forceActiveFocus()
            background: Rectangle {
                color: theme.color.overlay
                border.color: theme.color.border
                radius: theme.metric.radius
            }
            contentItem: Column {
                spacing: 6
                Row {
                    spacing: 6
                    PhLabel {
                        anchors.verticalCenter: parent.verticalCenter
                        color: theme.color.timeline.label
                        text: "Each later by"
                    }
                    TimeField {
                        id: staggerField
                        objectName: "staggerStep"
                        value: root.staggerStep
                        onCommit: function (v) { root.staggerStep = v; }
                        onAccepted: root.staggerKeys(parsed())
                        Keys.onEscapePressed: staggerPopup.close()
                        PhToolTip {
                            text: "Seconds from the first key of one track to that of the next; 0 has them begin together"
                            hovered: parent.hovered
                        }
                    }
                }
                PhCheckBox {
                    objectName: "staggerUpwards"
                    text: "From the bottom"
                    checked: root.staggerUpwards
                    onToggled: root.staggerUpwards = checked
                }
                PhButton {
                    objectName: "stagger"
                    text: "Stagger"
                    onClicked: root.staggerKeys(staggerField.parsed())
                }
            }
        }

        // Track headers, scrolled with the lanes.
        Item {
            id: headerView
            y: root.rulerH
            width: root.headerW
            height: lanesView.height
            clip: true

            Item {
                y: -lanesView.contentY
                Repeater {
                    model: rows
                    Column {
                        id: headerGroup
                        required property int trackIndex
                        readonly property var trackModel: root.trackData[trackIndex]
                        readonly property bool animation: trackModel.kind === root.kindAnimation
                        readonly property string title: trackModel.name.length ? trackModel.name : trackModel.kindName
                        y: root.rowTops[trackIndex] ?? 0

                        Rectangle {
                            id: header
                            readonly property bool selected: root.selTrack === headerGroup.trackIndex
                            width: root.headerW
                            height: root.laneH
                            color: selected ? theme.color.timeline.trackHeaderSelected
                                 : headerGroup.trackIndex % 2 ? theme.color.timeline.trackHeaderAlt
                                             : theme.color.timeline.trackHeader
                            border.color: theme.color.timeline.trackHeaderBorder

                            MouseArea {
                                anchors.fill: parent
                                acceptedButtons: Qt.LeftButton | Qt.RightButton
                                onPressed: function (mouse) {
                                    root.forceActiveFocus();
                                    root.select(headerGroup.trackIndex, -1);
                                    if (mouse.button === Qt.RightButton)
                                        timelineModel.showTrackMenu(headerGroup.trackIndex);
                                }
                                onDoubleClicked: if (root.arrangeable) root.renamingTrack = headerGroup.trackIndex
                            }

                            Row {
                                anchors.fill: parent
                                anchors.leftMargin: 4
                                anchors.rightMargin: 6
                                spacing: 4

                                // Opens an Animation track to its properties.
                                // (Kept, unseen, on other tracks, so every
                                // header lines up.)
                                PhToolButton {
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 16; height: 20
                                    padding: 0
                                    opacity: headerGroup.animation ? 1 : 0
                                    enabled: headerGroup.animation
                                    iconName: root.isExpanded(headerGroup.trackIndex) ? "chevron-down" : "chevron-right"
                                    icon.width: 12; icon.height: 12
                                    toolTip: headerGroup.animation ? "Show the properties this track keys" : ""
                                    onClicked: root.toggleExpanded(headerGroup.trackIndex)
                                }
                                Rectangle {
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 8; height: 8; radius: 2
                                    color: root.kindColors[headerGroup.trackModel.kind % root.kindColors.length]
                                }
                                Item {
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: parent.width - (trackRecord.visible ? 92 : 64)
                                    height: root.laneH - 4

                                    Column {
                                        anchors.verticalCenter: parent.verticalCenter
                                        width: parent.width
                                        visible: root.renamingTrack !== headerGroup.trackIndex
                                        PhLabel {
                                            width: parent.width; elide: Text.ElideRight
                                            color: theme.color.timeline.trackName; font.pixelSize: theme.font.size.medium
                                            text: headerGroup.title
                                        }
                                        // One with a target says which.
                                        PhLabel {
                                            width: parent.width; elide: Text.ElideRight
                                            font.pixelSize: theme.font.size.tiny
                                            visible: text !== ""
                                            color: headerGroup.trackModel.noteWarns ? theme.color.timeline.clipMissing
                                                                       : theme.color.timeline.trackMeta
                                            text: headerGroup.trackModel.note !== undefined ? headerGroup.trackModel.note : headerGroup.trackModel.kindName
                                        }
                                    }
                                    PhTextField {
                                        id: renameField
                                        anchors.verticalCenter: parent.verticalCenter
                                        width: parent.width
                                        height: 22
                                        font.pixelSize: theme.font.size.small
                                        visible: root.renamingTrack === headerGroup.trackIndex
                                        onVisibleChanged: {
                                            if (!visible) return;
                                            text = headerGroup.title;
                                            beginEditing();
                                        }
                                        onAccepted: {
                                            timelineModel.renameTrack(headerGroup.trackIndex, text);
                                            root.renamingTrack = -1;
                                            root.forceActiveFocus();
                                        }
                                        onActiveFocusChanged: if (!activeFocus && visible) root.renamingTrack = -1
                                        Keys.onEscapePressed: { root.renamingTrack = -1; root.forceActiveFocus(); }
                                    }
                                }
                                KeyMaker {
                                    id: trackRecord
                                    objectName: "trackRecord" + headerGroup.trackIndex
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 24; height: 20
                                    padding: 0
                                    shape: "player-record"
                                    on: headerGroup.trackModel.record === true
                                    icon.width: 14; icon.height: 14
                                    visible: headerGroup.animation && root.arrangeable
                                    toolTip: headerGroup.trackModel.record ? "Recorded on" : "Record what its keyed properties do"
                                    onClicked: timelineModel.setTrackRecord(headerGroup.trackModel.index, !headerGroup.trackModel.record)
                                }
                                PhToolButton {
                                    objectName: "trackMute" + headerGroup.trackIndex
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 24; height: 20
                                    padding: 0
                                    // An animation clip's tracks are not muted.
                                    opacity: root.arrangeable ? 1 : 0
                                    enabled: root.arrangeable
                                    iconName: headerGroup.trackModel.muted ? "volume-off" : "volume"
                                    icon.width: 14; icon.height: 14
                                    toolTip: headerGroup.trackModel.muted ? "Muted" : "Audible"
                                    onClicked: timelineModel.setTrackMuted(headerGroup.trackModel.index, !headerGroup.trackModel.muted)
                                }
                            }
                        }

                        // One row per keyed property: its name, and the key
                        // navigator (previous key, key the current value at the
                        // playhead, next key).
                        Repeater {
                            model: root.shownProperties(headerGroup.trackModel)
                            Rectangle {
                                id: propHeader
                                readonly property var prop: modelData
                                readonly property bool selected: root.selProp !== null
                                                                 && root.selProp.track === headerGroup.trackIndex
                                                                 && root.selProp.path === prop.path
                                readonly property bool keyedHere: root.hasKeyAt(prop.keys, timelineModel.playhead)
                                width: root.headerW
                                height: root.propH
                                color: selected ? theme.color.timeline.trackHeaderSelected
                                                : theme.color.timeline.lane
                                border.color: theme.color.timeline.trackHeaderBorder

                                MouseArea {
                                    anchors.fill: parent
                                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                                    onPressed: function (mouse) {
                                        root.forceActiveFocus();
                                        root.select(headerGroup.trackIndex, -1);
                                        root.selProp = { track: headerGroup.trackIndex, path: propHeader.prop.path };
                                        if (mouse.button === Qt.RightButton)
                                            timelineModel.showPropertyMenu(headerGroup.trackIndex,
                                                                            propHeader.prop.path);
                                    }
                                }
                                PhLabel {
                                    x: 30
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: parent.width - x - 64
                                    elide: Text.ElideRight
                                    color: theme.color.timeline.trackName
                                    font.pixelSize: theme.font.size.small
                                    text: propHeader.prop.label
                                }
                                Row {
                                    anchors.right: parent.right
                                    anchors.rightMargin: 4
                                    anchors.verticalCenter: parent.verticalCenter
                                    PhToolButton {
                                        width: 18; height: 18; padding: 0
                                        iconName: "chevron-left"
                                        icon.width: 12; icon.height: 12
                                        toolTip: "Previous key"
                                        onClicked: {
                                            var t = root.stepKey(propHeader.prop.keys, false);
                                            if (t >= 0) timelineModel.playhead = t;
                                        }
                                    }
                                    PhToolButton {
                                        width: 22; height: 18; padding: 0
                                        iconName: propHeader.keyedHere ? "keyframe.filled" : "keyframe"
                                        icon.width: 14; icon.height: 14
                                        enabled: root.editable && !!headerGroup.trackModel.target
                                                 && !headerGroup.trackModel.targetMissing
                                        toolTip: "Key the target's current value at the playhead"
                                        onClicked: timelineModel.addKey(headerGroup.trackIndex,
                                                                         propHeader.prop.path)
                                    }
                                    PhToolButton {
                                        width: 18; height: 18; padding: 0
                                        iconName: "chevron-right"
                                        icon.width: 12; icon.height: 12
                                        toolTip: "Next key"
                                        onClicked: {
                                            var t = root.stepKey(propHeader.prop.keys, true);
                                            if (t >= 0) timelineModel.playhead = t;
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }

        Flickable {
            id: lanesView
            x: root.headerW
            y: root.rulerH
            width: body.width - root.headerW
            height: body.height - root.rulerH
            contentWidth: root.contentW
            // Below the last there is room to let go of what is to have another.
            contentHeight: Math.max(height, root.rowTops[root.rowTops.length - 1]
                                            + (root.arrangeable ? root.laneH : 0))
            onContentYChanged: root.placeRows()
            onHeightChanged: root.placeRows()
            interactive: false
            boundsBehavior: Flickable.StopAtBounds
            clip: true
            // Zoomed out or shortened, the view comes back over what is left.
            onContentWidthChanged: contentX = root.clampContentX(contentX)
            ScrollBar.horizontal: PhScrollBar { policy: ScrollBar.AsNeeded }
            ScrollBar.vertical: PhScrollBar { policy: ScrollBar.AsNeeded }

            // Grid: a line at each labelled tick, and in the bars and beats of
            // a tempo a faint one at each minor one too.
            Repeater {
                model: root.inBeats && root.tickParts > 1 ? root.tickCount * root.tickParts : 0
                Rectangle {
                    visible: index % root.tickParts !== 0
                    x: Math.round(root.xOf(root.tickTime(root.firstTick + index / root.tickParts)))
                    width: 1
                    height: lanesView.contentHeight
                    color: theme.color.timeline.grid
                    opacity: 0.15
                }
            }
            Repeater {
                model: root.tickCount
                Rectangle {
                    x: Math.round(root.xOf(root.tickTime(root.firstTick + index)))
                    width: 1
                    height: lanesView.contentHeight
                    color: theme.color.timeline.grid
                    opacity: root.tickOpacity(root.firstTick + index)
                }
            }

            // Below the tracks: scrub, and a click clears the selection.
            LaneArea {
                panel: root
                width: root.contentW
                height: lanesView.contentHeight
                acceptedButtons: Qt.LeftButton
                onPicked: root.select(-1, -1)
            }

            // An object let go below the tracks is given one of its own.
            PhDropZone {
                objectName: "newTrackDrop"
                readonly property var nodeIds: (root.candidates.nodes || []).map(function (c) { return c.id; })
                function nodeOf(event) {
                    var raw = event.getDataAsString(root.outlinerDragKey)
                              || event.getDataAsString(editor.dragKey);
                    return raw ? editor.objectChoiceForDrop(raw, nodeIds) : "";
                }
                y: root.rowTops[root.rowTops.length - 1]
                width: root.contentW
                height: lanesView.contentHeight - y
                enabled: root.arrangeable
                keys: [editor.dragKey, root.outlinerDragKey]
                showAvailable: false
                acceptText: "Animate on a new track"
                accepts: function (descriptor, event) {
                    return event ? nodeOf(event) !== "" : false;
                }
                onItemDropped: function (descriptor, drop) {
                    root.forceActiveFocus();
                    timelineModel.addTracksFor([nodeOf(drop)]);
                }
            }
            PhLabel {
                objectName: "noTracks"
                visible: root.arrangeable && root.trackData.length === 0
                x: lanesView.contentX + (lanesView.width - width) / 2
                y: (lanesView.height - height) / 2
                horizontalAlignment: Text.AlignHCenter
                color: theme.color.textMuted
                text: "Nothing on this timeline yet.\nTo animate something, drag it here from the outliner,\nor select it and choose Add to Timeline."
            }

            Item {
                Repeater {
                    model: rows
                    Rectangle {
                        id: lane
                        objectName: "lane" + trackIndex
                        required property int trackIndex
                        readonly property var trackModel: root.trackData[trackIndex]
                        y: root.rowTops[trackIndex] ?? 0
                        // An object onto an Animation track (that can take a
                        // target), a player onto an arrangeable one.
                        readonly property bool takesDrops: root.canDropOn(trackModel)
                            && (trackModel.kind === root.kindAnimation
                                ? root.editable && timelineModel.targetable
                                : root.arrangeable)
                        // An opened Animation track's property rows sit
                        // under its clips, inside the lane.
                        readonly property var props: root.shownProperties(trackModel)
                        width: root.contentW
                        height: root.laneH + props.length * root.propH
                        color: trackIndex % 2 ? theme.color.timeline.laneAlt
                                         : theme.color.timeline.lane
                        border.color: theme.color.timeline.laneBorder

                        // The lane itself: select the track and scrub; the
                        // right button offers what can be added here.
                        LaneArea {
                            panel: root
                            width: parent.width
                            height: root.laneH
                            onPicked: root.select(lane.trackIndex, -1)
                            onMenuRequested: function (time) {
                                timelineModel.showLaneMenu(lane.trackIndex, time);
                            }
                        }

                        // A player (or a node, on an Activation track)
                        // dragged in from the outliner becomes a clip where
                        // it is let go; an object let go on an Animation
                        // track becomes what it animates.
                        PhDropZone {
                            readonly property bool setsTarget: lane.trackModel.kind === root.kindAnimation
                            width: parent.width
                            height: root.laneH
                            enabled: lane.takesDrops
                            keys: [editor.dragKey, root.outlinerDragKey]
                            showAvailable: false
                            accepts: function (descriptor, event) {
                                if (event)
                                    return root.choiceForDrag(event, lane.trackModel) !== "";
                                var ids = root.dropIds(lane.trackModel);
                                return !!descriptor && ids.length > 0
                                       && editor.objectChoiceForDrop(descriptor, ids) !== "";
                            }
                            onHoverStarted: function (descriptor, x, y) {
                                if (!setsTarget)
                                    root.dropTime = root.snapped(root.timeOfX(x), root.snapEdges(-1, -1), 0);
                            }
                            onHoverMoved: function (x, y) {
                                if (!setsTarget)
                                    root.dropTime = root.snapped(root.timeOfX(x), root.snapEdges(-1, -1), 0);
                            }
                            onHoverEnded: { root.dropTime = -1; root.snapTime = -1; }
                            onItemDropped: function (descriptor, drop) {
                                var id = root.choiceForDrag(drop, lane.trackModel);
                                var t = root.snapped(root.timeOfX(drop.x), root.snapEdges(-1, -1), 0);
                                root.dropTime = -1;
                                root.snapTime = -1;
                                root.forceActiveFocus();
                                if (!id) return;
                                if (root.isTarget(lane.trackModel, id)) {
                                    timelineModel.setTrackTarget(lane.trackIndex, id);
                                    root.select(lane.trackIndex, -1);
                                    return;
                                }
                                timelineModel.addClip(lane.trackIndex, t, 0, id);
                                root.selectWhenMade(lane.trackIndex, lane.trackModel.clips.length);
                            }
                        }

                        Repeater {
                            model: lane.trackModel.clips
                            Rectangle {
                                id: clip
                                readonly property var clipModel: modelData
                                readonly property bool selected: root.selTrack === lane.trackIndex
                                                                 && root.selClip === clipModel.index
                                // A clip with no length is a point (a marker).
                                readonly property bool point: clipModel.duration <= 0
                                property bool dragging: false
                                // Let go, and waiting for the snapshot with
                                // the edit: shown where it was let go, not
                                // back where it was for a frame.
                                property bool settling: false
                                readonly property bool showLive: dragging || settling
                                // Where the drag has it, shown until the edit lands.
                                property real liveStart: clipModel.start
                                property real liveDuration: clipModel.duration
                                height: root.laneH - 6
                                y: 3
                                z: selected ? 2 : 1
                                x: root.xOf(showLive ? liveStart : clipModel.start)
                                width: point ? 2 : Math.max(3, root.xOf(showLive ? liveDuration
                                                                                  : clipModel.duration))
                                // Of an Animation clip, by its body alone.
                                readonly property real movedBy: showLive ? liveStart - clipModel.start : 0
                                onMovedByChanged: root.liveClip = movedBy === 0 ? null
                                    : { track: lane.trackIndex, clip: clipModel.index, by: movedBy }
                                // An edit that changed nothing brings no new
                                // snapshot (and no new delegate) to end it.
                                Timer { interval: 1500; running: clip.settling
                                        onTriggered: clip.settling = false }
                                radius: point ? 0 : 3
                                opacity: lane.trackModel.muted ? 0.4 : 1.0
                                color: root.kindColors[lane.trackModel.kind % root.kindColors.length]
                                border.width: selected || clipModel.missing ? 2 : 1
                                border.color: clipModel.missing ? theme.color.timeline.clipMissing
                                            : selected ? theme.color.timeline.clipSelected
                                            : dragging ? theme.color.timeline.clipDragBorder
                                            : Qt.darker(color, 1.4)

                                PhLabel {
                                    // A point's name sits beside it.
                                    x: 5
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: clip.point ? implicitWidth : Math.max(0, parent.width - 10)
                                    elide: Text.ElideRight
                                    color: clip.point ? theme.color.timeline.trackName
                                                      : theme.color.timeline.clipLabel
                                    font.pixelSize: theme.font.size.small
                                    text: (clip.clipModel.missing ? "⚠ " : "") + clip.clipModel.label
                                }

                                // Move: drag the body. Either end catches on.
                                // With Shift or Ctrl a band over keys begins, as
                                // beside it: it may fill the lane.
                                MouseArea {
                                    id: clipArea
                                    anchors.fill: parent
                                    anchors.leftMargin: clip.point ? -3 : 0
                                    anchors.rightMargin: clip.point ? -3 : Math.min(6, clip.width / 3)
                                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                                    cursorShape: clip.dragging ? Qt.ClosedHandCursor : Qt.OpenHandCursor
                                    property real pressX: 0
                                    property real origStart: 0
                                    property var edges: []
                                    onPressed: function (mouse) {
                                        root.forceActiveFocus();
                                        var at = root.inLanes(clipArea, mouse);
                                        if (root.beginBand(mouse, at.x, at.y)) return;
                                        root.select(lane.trackIndex, clip.clipModel.index);
                                        if (mouse.button === Qt.RightButton) {
                                            timelineModel.showClipMenu(lane.trackIndex, clip.clipModel.index);
                                            return;
                                        }
                                        pressX = mapToItem(lane, mouse.x, 0).x;
                                        origStart = clip.clipModel.start;
                                        edges = root.snapEdges(lane.trackIndex, clip.clipModel.index);
                                    }
                                    onPositionChanged: function (mouse) {
                                        if (!(pressedButtons & Qt.LeftButton)) return;
                                        if (root.band) {
                                            var at = root.inLanes(clipArea, mouse);
                                            root.dragBand(at.x, at.y);
                                            return;
                                        }
                                        if (!root.arrangeable) return;
                                        var dx = mapToItem(lane, mouse.x, 0).x - pressX;
                                        if (!clip.dragging) {
                                            if (Math.abs(dx) < 3) return;
                                            clip.liveDuration = clip.clipModel.duration;
                                            clip.dragging = true;
                                        }
                                        var start = origStart + dx / root.pxPerSec;
                                        var len = clip.clipModel.duration;
                                        // It is where it begins that is put on a beat.
                                        var atStart = root.nearestPlace(start, edges, mouse.modifiers);
                                        var atEnd = clip.point ? null
                                                  : root.nearestEdge(start + len, edges, mouse.modifiers);
                                        if (atStart !== null && (atEnd === null
                                                || Math.abs(atStart - start) <= Math.abs(atEnd - start - len))) {
                                            start = atStart; root.snapTime = atStart;
                                        } else if (atEnd !== null) {
                                            start = atEnd - len; root.snapTime = atEnd;
                                        } else {
                                            root.snapTime = -1;
                                        }
                                        clip.liveStart = Math.max(0, start);
                                    }
                                    onReleased: {
                                        root.snapTime = -1;
                                        root.endBand();
                                        if (!clip.dragging) return;
                                        clip.settling = true;
                                        clip.dragging = false;
                                        timelineModel.moveClip(lane.trackIndex, clip.clipModel.index,
                                                                clip.liveStart);
                                    }
                                    onCanceled: { clip.dragging = false; root.snapTime = -1; root.endBand(); }
                                    onDoubleClicked: timelineModel.playhead = clip.clipModel.start
                                }

                                // Trim: drag the left edge, and what it plays
                                // stays where it is.
                                MouseArea {
                                    objectName: "clipFront"
                                    visible: !clip.point && root.arrangeable
                                             && clip.clipModel.room !== undefined
                                    anchors.top: parent.top
                                    anchors.bottom: parent.bottom
                                    anchors.left: parent.left
                                    anchors.leftMargin: -2
                                    width: Math.min(8, clip.width / 3 + 2)
                                    cursorShape: Qt.SizeHorCursor
                                    property real pressX: 0
                                    property var edges: []
                                    onPressed: function (mouse) {
                                        root.forceActiveFocus();
                                        root.select(lane.trackIndex, clip.clipModel.index);
                                        pressX = mapToItem(lane, mouse.x, 0).x;
                                        edges = root.snapEdges(lane.trackIndex, clip.clipModel.index);
                                        clip.liveStart = clip.clipModel.start;
                                        clip.liveDuration = clip.clipModel.duration;
                                        clip.dragging = true;
                                    }
                                    onPositionChanged: function (mouse) {
                                        if (!pressed) return;
                                        var model = clip.clipModel;
                                        var dx = mapToItem(lane, mouse.x, 0).x - pressX;
                                        var start = root.snapped(model.start + dx / root.pxPerSec,
                                                                 edges, mouse.modifiers);
                                        start = Math.max(0, model.start - model.room, start);
                                        if (model.duration > 0)
                                            start = Math.min(start, model.start + model.duration - 0.01);
                                        clip.liveStart = start;
                                        clip.liveDuration = model.duration > 0
                                                ? model.duration + model.start - start : 0;
                                    }
                                    onReleased: {
                                        root.snapTime = -1;
                                        clip.settling = Math.abs(clip.liveStart - clip.clipModel.start) >= 1e-9;
                                        clip.dragging = false;
                                        if (clip.settling)
                                            timelineModel.trimClip(lane.trackIndex, clip.clipModel.index,
                                                                   clip.liveStart);
                                    }
                                    onCanceled: { clip.dragging = false; root.snapTime = -1; }
                                }

                                // Trim: drag the right edge to set the length.
                                MouseArea {
                                    visible: !clip.point && root.arrangeable
                                    anchors.top: parent.top
                                    anchors.bottom: parent.bottom
                                    anchors.right: parent.right
                                    anchors.rightMargin: -2
                                    width: Math.min(8, clip.width / 3 + 2)
                                    cursorShape: Qt.SizeHorCursor
                                    property real pressX: 0
                                    property real origDuration: 0
                                    property var edges: []
                                    onPressed: function (mouse) {
                                        root.forceActiveFocus();
                                        root.select(lane.trackIndex, clip.clipModel.index);
                                        pressX = mapToItem(lane, mouse.x, 0).x;
                                        origDuration = clip.clipModel.duration;
                                        edges = root.snapEdges(lane.trackIndex, clip.clipModel.index);
                                        clip.liveStart = clip.clipModel.start;
                                        clip.liveDuration = origDuration;
                                        clip.dragging = true;
                                    }
                                    onPositionChanged: function (mouse) {
                                        if (!pressed) return;
                                        var dx = mapToItem(lane, mouse.x, 0).x - pressX;
                                        var end = root.snapped(clip.clipModel.start + origDuration
                                                               + dx / root.pxPerSec, edges, mouse.modifiers);
                                        clip.liveDuration = Math.max(0.01, end - clip.clipModel.start);
                                    }
                                    onReleased: {
                                        root.snapTime = -1;
                                        clip.settling = Math.abs(clip.liveDuration - origDuration) >= 1e-9;
                                        clip.dragging = false;
                                        if (!clip.settling) return;
                                        timelineModel.setClip(lane.trackIndex, clip.clipModel.index,
                                                               clip.clipModel.start, clip.liveDuration,
                                                               clip.clipModel.reference);
                                    }
                                    onCanceled: { clip.dragging = false; root.snapTime = -1; }
                                }
                            }
                        }

                        // Property rows: each key of the property a diamond
                        // at its time (a square holds, a circle eases), moved
                        // by dragging; the clips' extents behind them.
                        Column {
                            y: root.laneH
                            Repeater {
                                model: lane.props
                                Rectangle {
                                    id: propLane
                                    readonly property var prop: modelData
                                    width: root.contentW
                                    height: root.propH
                                    color: theme.color.timeline.laneAlt
                                    border.color: theme.color.timeline.laneBorder

                                    Repeater {
                                        model: lane.trackModel.clips
                                        Rectangle {
                                            x: root.xOf(modelData.start)
                                            y: 2
                                            width: Math.max(1, root.xOf(modelData.duration))
                                            height: parent.height - 4
                                            radius: 2
                                            color: root.kindColors[root.kindAnimation]
                                            opacity: 0.12
                                        }
                                    }
                                    LaneArea {
                                        panel: root
                                        anchors.fill: parent
                                        onPicked: {
                                            root.select(lane.trackIndex, -1);
                                            root.selProp = { track: lane.trackIndex, path: propLane.prop.path };
                                        }
                                        onMenuRequested: timelineModel.showPropertyMenu(lane.trackIndex,
                                                                                        propLane.prop.path)
                                    }

                                    Repeater {
                                        model: propLane.prop.keys
                                        Item {
                                            id: keyItem
                                            readonly property var keyModel: modelData
                                            readonly property bool selected: root.isSelectedKey(
                                                lane.trackIndex, keyModel.clip, propLane.prop.path, keyModel.local)
                                            width: 14; height: 14
                                            x: root.xOf(root.shownTime(keyModel.time, selected)) - width / 2
                                            y: (root.propH - height) / 2
                                            z: selected ? 2 : 1

                                            Rectangle {
                                                anchors.centerIn: parent
                                                // Hold: a square; Linear: a diamond; eased: a circle.
                                                readonly property int interp: keyItem.keyModel.interp
                                                width: interp === 0 ? 8 : 9
                                                height: width
                                                rotation: interp === 1 ? 45 : 0
                                                radius: interp >= 2 ? width / 2 : 0
                                                color: keyItem.selected ? theme.color.timeline.clipSelected
                                                                        : root.kindColors[root.kindAnimation]
                                                border.color: Qt.darker(root.kindColors[root.kindAnimation], 1.6)
                                            }
                                            MouseArea {
                                                anchors.fill: parent
                                                acceptedButtons: Qt.LeftButton | Qt.RightButton
                                                cursorShape: root.keyDrag && root.keyDrag.moved ? Qt.ClosedHandCursor
                                                                                                : Qt.SizeHorCursor
                                                readonly property var key: ({
                                                    track: lane.trackIndex, clip: keyItem.keyModel.clip,
                                                    path: propLane.prop.path, local: keyItem.keyModel.local })
                                                onPressed: function (mouse) {
                                                    root.selProp = { track: key.track, path: key.path };
                                                    root.pressKeys([key], keyItem.keyModel.time,
                                                                   mapToItem(propLane, mouse.x, 0).x, mouse);
                                                }
                                                onPositionChanged: function (mouse) {
                                                    root.dragKeys(mapToItem(propLane, mouse.x, 0).x, mouse.modifiers);
                                                }
                                                onReleased: root.releaseKeys()
                                                onCanceled: root.cancelKeys()
                                                onDoubleClicked: timelineModel.playhead = keyItem.keyModel.time
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }

            // The keys of closed tracks, over their clips. Drawn, and only where
            // they are seen: a skeleton's are tens of thousands.
            Canvas {
                id: closedView
                objectName: "closedKeys"
                x: lanesView.contentX
                y: lanesView.contentY
                width: lanesView.width
                height: lanesView.height
                onXChanged: requestPaint()
                onYChanged: requestPaint()
                onWidthChanged: requestPaint()
                onHeightChanged: requestPaint()
                Connections {
                    target: root
                    function onClosedLanesChanged() { closedView.requestPaint(); }
                    function onPxPerSecChanged() { closedView.requestPaint(); }
                    function onSelKeysChanged() { closedView.requestPaint(); }
                    function onKeysByChanged() { closedView.requestPaint(); }
                    function onKeysScaleChanged() { closedView.requestPaint(); }
                    function onLiveClipChanged() { closedView.requestPaint(); }
                }
                onPaint: {
                    var ctx = getContext("2d");
                    ctx.reset();
                    var plain = root.kindColors[root.kindAnimation];
                    ctx.strokeStyle = Qt.lighter(plain, 1.5);
                    ctx.lineWidth = 1;
                    var live = root.liveClip;
                    for (var i = 0; i < root.closedLanes.length; ++i) {
                        var lane = root.closedLanes[i], cy = lane.y + root.closedKeyY - y;
                        if (cy < -8 || cy > height + 8) continue;
                        ctx.globalAlpha = root.trackData[lane.track].muted ? 0.4 : 1;
                        var marks = root.closedKeys(lane.track);
                        for (var k = 0; k < marks.length; ++k) {
                            var mark = marks[k];
                            var along = live && live.track === lane.track && live.clip === mark.clip ? live.by : 0;
                            var plainX = root.xOf(mark.time + along) - x;
                            var moves = root.keysBy !== 0 || root.keysScale !== 1;
                            if (!moves && (plainX < -8 || plainX > width + 8)) continue;
                            var selected = root.allSelected(mark.keys);
                            var cx = root.xOf(root.shownTime(mark.time, selected) + along) - x;
                            ctx.fillStyle = selected ? theme.color.timeline.clipSelected : Qt.darker(plain, 2.4);
                            // As on the rows: a square holds, a circle eases.
                            ctx.beginPath();
                            if (mark.interp === 0) {
                                ctx.rect(cx - 3.5, cy - 3.5, 7, 7);
                            } else if (mark.interp >= 2) {
                                ctx.arc(cx, cy, 4, 0, 2 * Math.PI);
                            } else {
                                ctx.moveTo(cx, cy - 5); ctx.lineTo(cx + 5, cy);
                                ctx.lineTo(cx, cy + 5); ctx.lineTo(cx - 5, cy);
                                ctx.closePath();
                            }
                            ctx.fill();
                            ctx.stroke();
                        }
                    }
                }
                MouseArea {
                    id: closedArea
                    anchors.fill: parent
                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                    cursorShape: root.keyDrag && root.keyDrag.moved ? Qt.ClosedHandCursor : Qt.SizeHorCursor
                    // Between them it is the clips' and the lanes'.
                    containmentMask: QtObject {
                        function contains(point: point): bool {
                            return root.closedKeyAt(point.x + closedView.x, point.y + closedView.y) !== null;
                        }
                    }
                    onPressed: function (mouse) {
                        var mark = root.closedKeyAt(mouse.x + closedView.x, mouse.y + closedView.y);
                        if (!mark) return;
                        root.selProp = null;
                        root.pressKeys(mark.keys, mark.time, mouse.x + closedView.x, mouse);
                    }
                    onPositionChanged: function (mouse) {
                        root.dragKeys(mouse.x + closedView.x, mouse.modifiers);
                    }
                    onReleased: root.releaseKeys()
                    onCanceled: root.cancelKeys()
                    onDoubleClicked: function (mouse) {
                        var mark = root.closedKeyAt(mouse.x + closedView.x, mouse.y + closedView.y);
                        if (mark) timelineModel.playhead = mark.time;
                    }
                }
            }

            // Past the end: what the timeline never reaches (or loops before).
            Rectangle {
                visible: timelineModel.duration > 0
                x: root.xOf(timelineModel.duration)
                width: Math.max(0, root.contentW - x)
                height: lanesView.contentHeight
                color: "black"
                opacity: 0.25
            }
            Rectangle {
                visible: timelineModel.duration > 0
                x: root.xOf(timelineModel.duration)
                width: 1
                height: lanesView.contentHeight
                color: theme.color.timeline.end
            }
            // Where a drop would land.
            Rectangle {
                visible: root.dropTime >= 0
                x: root.xOf(root.dropTime) - 1
                width: 3
                height: lanesView.contentHeight
                color: theme.color.drop.accept
            }
            Band { area: root.graphMode ? null : root.band }
            // Where a dragged edge has caught on.
            Rectangle {
                visible: root.snapTime >= 0
                x: root.xOf(root.snapTime)
                width: 1
                height: lanesView.contentHeight
                color: theme.color.timeline.snap
            }
            // Playhead.
            Rectangle {
                width: 1
                color: root.playheadColor
                height: lanesView.contentHeight
                x: root.xOf(timelineModel.playhead)
            }
        }

        // ── Graph: the curves of the selected property, or of every property
        // of the selected Animation track, over the lanes. Time runs as in
        // the lanes (same zoom, same scroll); values fit the view. A key is
        // dragged in time and value, with Shift in one of them alone, and takes
        // along the others selected; empty space scrubs.
        Rectangle {
            id: graphView
            objectName: "graphView"
            x: lanesView.x
            y: lanesView.y
            width: lanesView.width
            height: lanesView.height
            visible: root.graphMode
            color: theme.color.timeline.background
            clip: true

            readonly property int graphTrack: root.selProp ? root.selProp.track : root.selTrack
            readonly property var trackModel: graphTrack >= 0 && graphTrack < root.trackData.length
                                              ? root.trackData[graphTrack] : null
            readonly property var curves: {
                var out = [];
                if (!root.graphMode || !trackModel || trackModel.kind !== root.kindAnimation) return out;
                var props = trackModel.properties || [];
                for (var p = 0; p < props.length; ++p) {
                    if (root.selProp && props[p].path !== root.selProp.path) continue;
                    for (var c = 0; c < props[p].channels.length; ++c) {
                        var ch = props[p].channels[c];
                        out.push({ path: props[p].path, channel: ch.index, whole: ch.whole,
                                   label: props[p].label + (props[p].channels.length > 1 ? "." + ch.name : ""),
                                   color: root.channelColors[ch.index % root.channelColors.length],
                                   keys: ch.keys,
                                   segments: timelineModel.curvesOf(graphTrack, props[p].path, ch.index) });
                    }
                }
                return out;
            }
            // The value range shown; held still while a key is dragged, so
            // the curve does not slide out from under the cursor.
            property real valueMin: -1
            property real valueMax: 1
            property var drag: null
            readonly property int pad: 14

            // A drag let go is shown until the curves that have its edit
            // arrive (or, for an edit that changed nothing, a moment).
            onCurvesChanged: {
                if (drag && drag.settling) drag = null;
                if (!drag) fitValues();
                graph.requestPaint();
            }
            Timer {
                interval: 1500
                running: graphView.drag !== null && graphView.drag.settling === true
                onTriggered: { graphView.drag = null; graph.requestPaint(); }
            }
            onWidthChanged: graph.requestPaint()
            onHeightChanged: graph.requestPaint()

            function fitValues() {
                var lo = Infinity, hi = -Infinity;
                for (var i = 0; i < curves.length; ++i) {
                    var segs = curves[i].segments;
                    for (var s = 0; s < segs.length; ++s)
                        for (var k = 0; k < segs[s].length; ++k) {
                            lo = Math.min(lo, segs[s][k].value);
                            hi = Math.max(hi, segs[s][k].value);
                        }
                    for (var j = 0; j < curves[i].keys.length; ++j) {
                        lo = Math.min(lo, curves[i].keys[j].value);
                        hi = Math.max(hi, curves[i].keys[j].value);
                    }
                }
                if (!isFinite(lo)) { lo = -1; hi = 1; }
                if (hi - lo < 1e-6) { lo -= 1; hi += 1; }
                var m = (hi - lo) * 0.1;
                valueMin = lo - m;
                valueMax = hi + m;
            }
            // How far the selected keys of a curve are being dragged up.
            function raised(curve) {
                var up = root.keysUp;
                return up && up.track === graphTrack && up.path === curve.path
                       && up.channel === curve.channel ? up.by : 0;
            }
            function xAt(time) { return root.xOf(time) - lanesView.contentX; }
            function yAt(value) {
                return pad + (1 - (value - valueMin) / (valueMax - valueMin)) * (height - 2 * pad);
            }
            function valueAt(y) {
                return valueMin + (1 - (y - pad) / (height - 2 * pad)) * (valueMax - valueMin);
            }
            // A value step giving lines about 40px apart.
            function valueStep() {
                var raw = (valueMax - valueMin) * 40 / Math.max(height, 1);
                var p = Math.pow(10, Math.floor(Math.log(raw) / Math.LN10));
                var n = raw / p;
                return (n < 1.5 ? 1 : n < 3.5 ? 2 : n < 7.5 ? 5 : 10) * p;
            }
            function keyAt(px, py) {
                for (var i = curves.length - 1; i >= 0; --i)
                    for (var j = 0; j < curves[i].keys.length; ++j) {
                        var k = curves[i].keys[j];
                        var dx = xAt(k.time) - px, dy = yAt(k.value) - py;
                        if (dx * dx + dy * dy <= 49)
                            return { curve: curves[i], key: k };
                    }
                return null;
            }

            // The keys of the curves shown, those in a part of the view when one
            // is given.
            function graphKeys(area) {
                var out = [], had = {};
                for (var i = 0; i < curves.length; ++i)
                    for (var j = 0; j < curves[i].keys.length; ++j) {
                        var k = curves[i].keys[j];
                        var key = { track: graphTrack, clip: k.clip, path: curves[i].path, local: k.local };
                        if (had[root.keyId(key)] || (area && !root.inArea(area, xAt(k.time), yAt(k.value))))
                            continue;
                        had[root.keyId(key)] = true;
                        out.push(key);
                    }
                return out;
            }

            // The two handles of a selected key, on every curve where it leads
            // into the next one by them: where each is, and what it is of.
            readonly property int handlesInterp: 5
            function handles() {
                var out = [];
                for (var i = 0; i < curves.length; ++i) {
                    var keys = curves[i].keys;
                    for (var j = 0; j + 1 < keys.length; ++j) {
                        var from = keys[j], to = keys[j + 1];
                        if (from.interp !== handlesInterp || from.clip !== to.clip
                            || !root.isSelectedKey(graphTrack, from.clip, curves[i].path, from.local))
                            continue;
                        var ends = [from.leave, from.arrive];
                        for (var h = 0; h < 2; ++h) {
                            var live = drag && drag.moved && drag.handle === h && drag.path === curves[i].path
                                       && drag.channel === curves[i].channel;
                            out.push({ curve: curves[i], from: from, to: to, handle: h,
                                       at: live ? drag.at : ends[h] });
                        }
                    }
                }
                return out;
            }
            function handleX(h) { return xAt(h.from.time + h.at.x * (h.to.time - h.from.time)); }
            function handleY(h) { return yAt(h.from.value + h.at.y * (h.to.value - h.from.value)); }
            function handleAt(px, py) {
                var all = handles(), best = null, least = 49;
                for (var i = 0; i < all.length; ++i) {
                    var dx = handleX(all[i]) - px, dy = handleY(all[i]) - py;
                    if (dx * dx + dy * dy > least) continue;
                    least = dx * dx + dy * dy;
                    best = all[i];
                }
                return best;
            }

            Connections {
                target: lanesView
                function onContentXChanged() { if (root.graphMode) graph.requestPaint(); }
            }
            Connections {
                target: root
                function onPxPerSecChanged() { if (root.graphMode) graph.requestPaint(); }
                function onTickOriginChanged() { if (root.graphMode) graph.requestPaint(); }
                function onTickStepChanged() { if (root.graphMode) graph.requestPaint(); }
                function onTickPartsChanged() { if (root.graphMode) graph.requestPaint(); }
                function onGraphModeChanged() { if (root.graphMode) { graphView.fitValues(); graph.requestPaint(); } }
                function onSelKeysChanged() { if (root.graphMode) graph.requestPaint(); }
                function onKeysByChanged() { if (root.graphMode) graph.requestPaint(); }
                function onKeysUpChanged() { if (root.graphMode) graph.requestPaint(); }
                function onKeysScaleChanged() { if (root.graphMode) graph.requestPaint(); }
            }

            Canvas {
                id: graph
                anchors.fill: parent
                onPaint: {
                    var ctx = getContext("2d");
                    ctx.reset();
                    var w = width, h = height;
                    var gv = graphView;

                    // Time grid, as the ruler's.
                    ctx.strokeStyle = theme.color.timeline.grid;
                    ctx.lineWidth = 1;
                    var parts = root.inBeats ? root.tickParts : 1;
                    for (var i = 0; i < root.tickCount * parts; ++i) {
                        var tick = root.firstTick + i / parts;
                        ctx.globalAlpha = i % parts ? 0.15 : root.tickOpacity(tick);
                        var gx = Math.round(gv.xAt(root.tickTime(tick))) + 0.5;
                        ctx.beginPath(); ctx.moveTo(gx, 0); ctx.lineTo(gx, h); ctx.stroke();
                    }
                    // Value grid, labelled at the left.
                    var step = gv.valueStep();
                    ctx.font = "10px sans-serif";
                    for (var v = Math.ceil(gv.valueMin / step) * step; v <= gv.valueMax; v += step) {
                        var gy = Math.round(gv.yAt(v)) + 0.5;
                        ctx.globalAlpha = Math.abs(v) < step * 1e-6 ? 0.8 : 0.35;
                        ctx.strokeStyle = theme.color.timeline.gridStrong;
                        ctx.beginPath(); ctx.moveTo(0, gy); ctx.lineTo(w, gy); ctx.stroke();
                        ctx.globalAlpha = 1;
                        ctx.fillStyle = theme.color.timeline.trackMeta;
                        ctx.fillText(Number(v.toPrecision(6)).toString(), 4, gy - 2);
                    }
                    ctx.globalAlpha = 1;

                    // Curves, then their keys. A curve with keys that are being
                    // dragged is faded, and its keys in their clips are joined
                    // straight through where they are now: a preview, until
                    // the drag lands as one edit.
                    var curves = gv.curves;
                    var d = gv.drag;
                    for (var c = 0; c < curves.length; ++c) {
                        var changed = d && d.moved && !d.together && curves[c].path === d.path
                                      && curves[c].channel === d.channel;
                        var dragged = changed && d.handle === undefined;
                        var keys = curves[c].keys, up = gv.raised(curves[c]);
                        var places = [], clips = {};
                        for (var j = 0; j < keys.length; ++j) {
                            var held = dragged && keys[j].clip === d.clip
                                       && Math.abs(keys[j].local - d.local) < 1e-6;
                            var selected = held || root.isSelectedKey(gv.graphTrack, keys[j].clip,
                                                                      curves[c].path, keys[j].local);
                            var place = { clip: keys[j].clip, selected: selected,
                                          time: held ? d.liveTime : root.shownTime(keys[j].time, selected),
                                          value: held ? d.liveValue : keys[j].value + (selected ? up : 0) };
                            if (held || place.time !== keys[j].time || place.value !== keys[j].value)
                                changed = clips[place.clip] = true;
                            places.push(place);
                        }
                        ctx.strokeStyle = curves[c].color;
                        ctx.lineWidth = 1.5;
                        ctx.globalAlpha = changed ? 0.25 : 1;
                        var segs = curves[c].segments;
                        for (var s = 0; s < segs.length; ++s) {
                            ctx.beginPath();
                            for (var k = 0; k < segs[s].length; ++k) {
                                var px = gv.xAt(segs[s][k].time), py = gv.yAt(segs[s][k].value);
                                if (k === 0) ctx.moveTo(px, py); else ctx.lineTo(px, py);
                            }
                            ctx.stroke();
                        }
                        ctx.globalAlpha = 1;
                        for (var of in clips) {
                            var path = places.filter(function (p) { return p.clip === Number(of); });
                            path.sort(function (a, b) { return a.time - b.time; });
                            ctx.beginPath();
                            for (var r = 0; r < path.length; ++r) {
                                if (r === 0) ctx.moveTo(gv.xAt(path[r].time), gv.yAt(path[r].value));
                                else ctx.lineTo(gv.xAt(path[r].time), gv.yAt(path[r].value));
                            }
                            ctx.stroke();
                        }
                        for (var q = 0; q < places.length; ++q) {
                            ctx.fillStyle = places[q].selected ? theme.color.timeline.clipSelected
                                                               : curves[c].color;
                            ctx.beginPath();
                            ctx.arc(gv.xAt(places[q].time), gv.yAt(places[q].value),
                                    places[q].selected ? 5 : 4, 0, 2 * Math.PI);
                            ctx.fill();
                        }
                    }

                    // The handles, and the curve a dragged one bends to.
                    var handles = gv.handles();
                    for (var o = 0; o + 1 < handles.length; o += 2) {
                        var leave = handles[o], arrive = handles[o + 1];
                        var x0 = gv.xAt(leave.from.time), y0 = gv.yAt(leave.from.value);
                        var x3 = gv.xAt(leave.to.time), y3 = gv.yAt(leave.to.value);
                        var x1 = gv.handleX(leave), y1 = gv.handleY(leave);
                        var x2 = gv.handleX(arrive), y2 = gv.handleY(arrive);
                        ctx.strokeStyle = leave.curve.color;
                        if (d && d.moved && d.handle !== undefined && d.channel === leave.curve.channel) {
                            ctx.lineWidth = 1.5;
                            ctx.beginPath(); ctx.moveTo(x0, y0);
                            ctx.bezierCurveTo(x1, y1, x2, y2, x3, y3); ctx.stroke();
                        }
                        ctx.lineWidth = 1;
                        ctx.globalAlpha = 0.7;
                        ctx.beginPath(); ctx.moveTo(x0, y0); ctx.lineTo(x1, y1);
                        ctx.moveTo(x3, y3); ctx.lineTo(x2, y2); ctx.stroke();
                        ctx.globalAlpha = 1;
                        ctx.fillStyle = theme.color.timeline.clipSelected;
                        ctx.fillRect(x1 - 3, y1 - 3, 6, 6);
                        ctx.fillRect(x2 - 3, y2 - 3, 6, 6);
                    }

                    // Which curve is which.
                    for (var l = 0; l < curves.length; ++l) {
                        ctx.fillStyle = curves[l].color;
                        ctx.fillText(curves[l].label, w - 140, 14 + l * 13);
                    }

                    // Playhead.
                    var phx = Math.round(gv.xAt(timelineModel.playhead)) + 0.5;
                    ctx.strokeStyle = root.playheadColor;
                    ctx.lineWidth = 1;
                    ctx.beginPath(); ctx.moveTo(phx, 0); ctx.lineTo(phx, h); ctx.stroke();
                }
            }

            MouseArea {
                anchors.fill: parent
                acceptedButtons: Qt.LeftButton | Qt.RightButton
                property var edges: []
                property bool onKey: false
                property var clicked: null // let go where it was pressed, it alone is selected
                onPressed: function (mouse) {
                    root.forceActiveFocus();
                    clicked = null;
                    onKey = false;
                    var held = root.editable && mouse.button === Qt.LeftButton
                               ? graphView.handleAt(mouse.x, mouse.y) : null;
                    if (held) {
                        graphView.drag = { track: graphView.graphTrack, clip: held.from.clip,
                                           path: held.curve.path, channel: held.curve.channel,
                                           local: held.from.local, handle: held.handle, at: held.at,
                                           from: held.from, to: held.to,
                                           pressX: mouse.x, pressY: mouse.y, moved: false };
                        return;
                    }
                    var hit = graphView.keyAt(mouse.x, mouse.y);
                    if (!hit) {
                        if (!root.beginBand(mouse, mouse.x, mouse.y) && mouse.button === Qt.LeftButton)
                            timelineModel.playhead = root.placeOfX(mouse.x + lanesView.contentX, mouse.modifiers);
                        return;
                    }
                    var track = graphView.graphTrack;
                    var clip = graphView.trackModel.clips[hit.key.clip];
                    var key = { track: track, clip: hit.key.clip, path: hit.curve.path, local: hit.key.local };
                    var picked = root.pickKey(key, mouse);
                    onKey = true;
                    if (mouse.button === Qt.RightButton) {
                        timelineModel.showKeyMenu(root.selKeys);
                        return;
                    }
                    if (!root.extendsSelection(mouse)) clicked = key;
                    if (!root.editable || !picked) return;
                    edges = root.snapEdges(-1, -1);
                    // Several go together: all in time, and in value those on
                    // the curve of this one, the others being of something else.
                    if (root.selKeys.length > 1) {
                        root.settleKeys();
                        graphView.drag = { together: true, time: hit.key.time, room: root.keysRoom(),
                                           track: track, path: hit.curve.path, channel: hit.curve.channel,
                                           whole: hit.curve.whole,
                                           pressX: mouse.x, pressY: mouse.y, moved: false };
                        return;
                    }
                    // Nothing reaches the scene until the drag ends: each
                    // edit would rebuild the panel and the inspector under
                    // the cursor. The drag is shown here, and lands as one.
                    graphView.drag = { track: track, clip: hit.key.clip, path: hit.curve.path,
                                       channel: hit.curve.channel, whole: hit.curve.whole,
                                       local: hit.key.local, time: hit.key.time, value: hit.key.value,
                                       start: clip.start, scale: clip.timeScale,
                                       pressX: mouse.x, pressY: mouse.y, moved: false,
                                       liveTime: hit.key.time, liveValue: hit.key.value };
                }
                onPositionChanged: function (mouse) {
                    var d = graphView.drag;
                    if (root.band) { root.dragBand(mouse.x, mouse.y); return; }
                    if (!d && onKey) return;
                    if (!d || d.settling) {
                        if (pressed && (pressedButtons & Qt.LeftButton))
                            timelineModel.playhead = root.placeOfX(mouse.x + lanesView.contentX, mouse.modifiers);
                        return;
                    }
                    if (!d.moved && Math.abs(mouse.x - d.pressX) < 3 && Math.abs(mouse.y - d.pressY) < 3)
                        return;
                    d.moved = true;
                    if (d.handle !== undefined) {
                        // Across between the two keys; up as far as it goes. Between keys of one
                        // value there is no up, and it stays what it was.
                        var length = graphView.xAt(d.to.time) - graphView.xAt(d.from.time);
                        var rise = d.to.value - d.from.value;
                        d.at = Qt.point(Math.max(0, Math.min(1, (mouse.x - graphView.xAt(d.from.time)) / length)),
                                        Math.abs(rise) > 1e-9
                                        ? (graphView.valueAt(mouse.y) - d.from.value) / rise : d.at.y);
                        graph.requestPaint();
                        return;
                    }
                    // Straight up it stays at its time, and straight along at its
                    // value; with Shift it goes the one way it has gone farther.
                    var dx = mouse.x - d.pressX, dy = mouse.y - d.pressY;
                    var along = Math.abs(dx) >= Math.abs(dy), one = mouse.modifiers & Qt.ShiftModifier;
                    if (Math.abs(dx) < 3 || (one && !along)) dx = 0;
                    if (Math.abs(dy) < 3 || (one && along)) dy = 0;
                    var t = d.time;
                    if (dx !== 0) t = root.snapped(d.time + dx / root.pxPerSec, edges, mouse.modifiers);
                    else root.snapTime = -1;
                    // A path has a time and no value.
                    var up = dy === 0 || d.whole ? 0 : graphView.valueAt(mouse.y) - graphView.valueAt(d.pressY);
                    if (d.together) {
                        root.keysBy = Math.max(-d.room, t - d.time);
                        root.keysUp = up === 0 ? null : { track: d.track, path: d.path, channel: d.channel, by: up };
                        return;
                    }
                    d.liveTime = Math.max(d.start, t);
                    d.liveValue = d.value + up;
                    graph.requestPaint();
                }
                onReleased: {
                    root.snapTime = -1;
                    root.band = null;
                    var d = graphView.drag;
                    if (d && d.settling) return;
                    if (!d || !d.moved) {
                        graphView.drag = null;
                        if (clicked) root.selKeys = [clicked];
                        graph.requestPaint();
                        return;
                    }
                    if (d.together) {
                        graphView.drag = null;
                        root.moveSelectedKeys();
                        return;
                    }
                    if (d.handle !== undefined) {
                        timelineModel.setKeyHandles(d.track, d.clip, d.path, d.channel, d.local,
                                                    d.handle === 0 ? d.at : d.from.leave,
                                                    d.handle === 1 ? d.at : d.from.arrive);
                        graphView.drag = Object.assign({}, d, { settling: true });
                        return;
                    }
                    var local = Math.max(0, (d.liveTime - d.start) * d.scale);
                    timelineModel.moveChannelKey(d.track, d.clip, d.path, d.channel, d.local, local,
                                                  d.liveValue);
                    // Reassigned, so the settle timer sees the change.
                    graphView.drag = Object.assign({}, d, { settling: true });
                    root.selKeys = [{ track: d.track, clip: d.clip, path: d.path, local: local }];
                }
                onCanceled: {
                    root.snapTime = -1;
                    root.band = null;
                    root.settleKeys();
                    if (graphView.drag && !graphView.drag.settling) graphView.drag = null;
                    graph.requestPaint();
                }
            }

            Band { area: root.graphMode ? root.band : null }

            PhLabel {
                anchors.centerIn: parent
                visible: graphView.curves.length === 0
                color: theme.color.timeline.trackMeta
                text: graphView.trackModel && graphView.trackModel.kind === root.kindAnimation
                      ? "No keys yet: open the track (▶) and key a property (◆)"
                      : "Select an Animation track, or one of its properties"
            }
        }
    }

    // ── Selected clip ────────────────────────────────────────────────────────
    Rectangle {
        id: inspector
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: inspectorFlow.height + 8
        // A clip owner's one clip has nothing here to set.
        visible: root.arrangeable && root.selectedClipData !== null
        color: theme.color.timeline.rulerBackground
        border.color: theme.color.timeline.trackHeaderBorder

        readonly property var clipData: root.selectedClipData || ({ start: 0, duration: 0,
                                                                     reference: "", label: "" })
        readonly property int kind: root.selectedTrackData ? root.selectedTrackData.kind : 0
        readonly property var choices: root.candidateList(root.selectedTrackData)
        readonly property bool fades: kind === root.kindScene || kind === root.kindAnimationClips

        function commit(start, duration, reference) {
            timelineModel.setClip(root.selTrack, root.selClip, start, duration, reference);
        }

        // What does not fit beside the rest goes below it.
        Flow {
            id: inspectorFlow
            objectName: "clipBar"
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            leftPadding: 8
            rightPadding: 8
            spacing: 6

            Item {
                width: 8; height: root.fieldH
                Rectangle {
                    anchors.verticalCenter: parent.verticalCenter
                    width: 8; height: 8; radius: 2
                    color: root.kindColors[inspector.kind % root.kindColors.length]
                }
            }
            NamedTimeField {
                name: "Start"
                value: inspector.clipData.start
                onCommit: function (v) {
                    inspector.commit(v, inspector.clipData.duration, inspector.clipData.reference);
                }
                onFinished: root.forceActiveFocus()
            }
            NamedTimeField {
                name: "Length"
                value: inspector.clipData.duration
                onCommit: function (v) {
                    inspector.commit(inspector.clipData.start, v, inspector.clipData.reference);
                }
                onFinished: root.forceActiveFocus()
            }
            NamedTimeField {
                name: "End"
                value: inspector.clipData.start + inspector.clipData.duration
                onCommit: function (v) {
                    inspector.commit(inspector.clipData.start,
                                     Math.max(0, v - inspector.clipData.start),
                                     inspector.clipData.reference);
                }
                onFinished: root.forceActiveFocus()
            }

            // How much is cut off the front of what it plays.
            NamedTimeField {
                id: clipFrom
                objectName: "clipFrom"
                name: "From"
                visible: inspector.clipData.from !== undefined
                value: inspector.clipData.from ?? 0
                onCommit: function (v) { timelineModel.setClipFrom(root.selTrack, root.selClip, v); }
                onFinished: root.forceActiveFocus()
            }

            // What the clip plays: one of the scene's players (or nodes).
            PhComboBox {
                id: referenceBox
                visible: inspector.kind !== root.kindMarker
                         && (inspector.choices.length > 0 || inspector.clipData.missing === true)
                width: 200
                height: root.fieldH
                model: inspector.choices
                textRole: "name"
                valueRole: "id"
                readonly property int selectedIndex: root.indexOfId(inspector.choices,
                                                                    inspector.clipData.reference)
                currentIndex: selectedIndex
                displayText: selectedIndex >= 0 ? inspector.choices[selectedIndex].name
                           : inspector.clipData.missing ? "⚠ missing: " + inspector.clipData.label
                           : inspector.clipData.label
                onActivated: function (i) {
                    var id = inspector.choices[i].id;
                    if (id !== inspector.clipData.reference)
                        inspector.commit(inspector.clipData.start, inspector.clipData.duration, id);
                    // Picking set the index itself; follow the clip again.
                    currentIndex = Qt.binding(function () { return referenceBox.selectedIndex; });
                    root.forceActiveFocus();
                }
            }
            // How fast another timeline or an animation clip is played, and
            // the way into the timeline.
            NamedTimeField {
                id: clipSpeed
                objectName: "clipSpeed"
                name: "Speed"
                visible: inspector.kind === root.kindTimeline
                         || inspector.kind === root.kindAnimationClips
                value: inspector.clipData.timeScale ?? 1
                onCommit: function (v) { timelineModel.setClipSpeed(root.selTrack, root.selClip, v); }
                onFinished: root.forceActiveFocus()
            }
            // How the sound of a scene, or an animation clip, comes in and goes out.
            NamedTimeField {
                id: clipFadeIn
                objectName: "clipFadeIn"
                name: "Fade In"
                visible: inspector.fades
                value: inspector.clipData.fadeIn ?? 0
                onCommit: function (v) {
                    timelineModel.setClipFades(root.selTrack, root.selClip, v,
                                               inspector.clipData.fadeOut);
                }
                onFinished: root.forceActiveFocus()
            }
            NamedTimeField {
                id: clipFadeOut
                objectName: "clipFadeOut"
                name: "Fade Out"
                visible: inspector.fades
                value: inspector.clipData.fadeOut ?? 0
                onCommit: function (v) {
                    timelineModel.setClipFades(root.selTrack, root.selClip,
                                               inspector.clipData.fadeIn, v);
                }
                onFinished: root.forceActiveFocus()
            }
            PhToolButton {
                objectName: "openTimeline"
                height: root.fieldH
                visible: inspector.kind === root.kindTimeline && !!inspector.clipData.node
                iconName: "external-link"
                toolTip: "Open the timeline it plays"
                onClicked: timelineModel.openTimelineOf(root.selTrack, root.selClip)
            }
            // A marker's name.
            PhTextField {
                id: markerName
                visible: inspector.kind === root.kindMarker
                width: 110
                height: root.fieldH
                font.pixelSize: theme.font.size.small
                readonly property string value: inspector.clipData.reference
                onValueChanged: if (!activeFocus) text = value
                onActiveFocusChanged: if (!activeFocus) text = value
                Component.onCompleted: text = value
                onEditingFinished: {
                    if (text !== value)
                        inspector.commit(inspector.clipData.start, inspector.clipData.duration, text);
                    root.forceActiveFocus();
                }
            }

            // What the timeline does as it plays up to it.
            PhComboBox {
                id: markerAction
                objectName: "markerAction"
                visible: inspector.kind === root.kindMarker
                width: 100
                height: root.fieldH
                model: ["Only Fires", "Pauses", "Jumps to"]
                readonly property int value: inspector.clipData.action ?? 0
                currentIndex: value
                onActivated: function (i) {
                    // One that jumps nowhere would do nothing.
                    var to = inspector.clipData.jumpTo || root.markerNames(inspector.clipData.reference)[0] || "";
                    timelineModel.setMarkerAction(root.selTrack, root.selClip, i, to);
                    currentIndex = Qt.binding(function () { return markerAction.value; });
                    root.forceActiveFocus();
                }
            }
            PhComboBox {
                id: markerTarget
                objectName: "markerTarget"
                visible: markerAction.visible && markerAction.value === 2
                width: 110
                height: root.fieldH
                model: visible ? root.markerNames(inspector.clipData.reference) : []
                readonly property string value: inspector.clipData.jumpTo ?? ""
                readonly property int selectedIndex: model.indexOf(value)
                currentIndex: selectedIndex
                displayText: selectedIndex >= 0 ? value
                           : value !== "" ? "⚠ missing: " + value : "Choose a marker"
                onActivated: function (i) {
                    timelineModel.setMarkerAction(root.selTrack, root.selClip, 2, model[i]);
                    currentIndex = Qt.binding(function () { return markerTarget.selectedIndex; });
                    root.forceActiveFocus();
                }
            }

            PhToolButton {
                height: root.fieldH
                iconName: "copy"
                toolTip: "Duplicate: a copy right after this clip (Ctrl+D)"
                onClicked: {
                    var made = root.selectedTrackData.clips.length;
                    timelineModel.duplicateClip(root.selTrack, root.selClip);
                    root.selectWhenMade(root.selTrack, made);
                }
            }
            PhToolButton {
                height: root.fieldH
                // These bars are long enough: the clip's menu has this too.
                visible: inspector.kind !== root.kindMarker && inspector.kind !== root.kindTimeline
                         && !inspector.fades
                iconName: "arrow-bar-to-left"
                toolTip: "Close Gap: move it to where the clip before it ends"
                onClicked: timelineModel.packClip(root.selTrack, root.selClip)
            }
            PhToolButton {
                height: root.fieldH
                iconName: "trash"
                toolTip: "Delete the clip (Del)"
                onClicked: root.deleteSelected()
            }
        }
    }

    Column {
        anchors.centerIn: parent
        visible: !timelineModel.hasTarget
        spacing: 10
        PhLabel {
            anchors.horizontalCenter: parent.horizontalCenter
            horizontalAlignment: Text.AlignHCenter
            color: theme.color.textMuted
            text: timelineModel.emptyText
        }
        Row {
            anchors.horizontalCenter: parent.horizontalCenter
            spacing: 8
            PhButton {
                objectName: "animateOn"
                readonly property var timelines: timelineModel.timelines
                visible: timelines.length > 0
                text: timelines.length === 1 ? "Add to “" + timelines[0].name + "”" : "Add to Timeline..."
                toolTip: "Give it a track on a Timeline of this scene, along with what else is animated there"
                onClicked: {
                    if (timelines.length === 1)
                        timelineModel.animateOn(timelines[0].id);
                    else
                        timelineModel.showTimelinesMenu();
                }
            }
            PhButton {
                objectName: "animate"
                visible: timelineModel.canAnimate
                text: timelineModel.timelines.length > 0 ? "New Clip..." : "Animate..."
                toolTip: "Make an animation clip for it, and an Animation component that plays the clip"
                onClicked: timelineModel.newClip()
            }
        }
    }
}
