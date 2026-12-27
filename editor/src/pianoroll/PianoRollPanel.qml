import QtQuick
import QtQuick.Controls
import PhantomEditor

// The Piano Roll: the notes of the MIDI File asset that was last picked, across
// by time and up by pitch. Reads them from pianoRollModel (context property),
// which makes every edit one undo step.
//
// A double click writes a note, and going on dragging makes it longer; with
// Draw (B) on, a press does. A note is moved by dragging it and made longer or
// shorter by its right edge, all the chosen ones with it; a drag over nothing
// chooses what it goes over. The bars below are how loud each is, how likely it
// is played, or how much its loudness varies. Places catch on the grid, freely
// with Alt. The wheel scrolls, Shift across, and Ctrl zooms.
//
// Only one track is written in at a time; the others show behind it.
Rectangle {
    id: root
    color: theme.color.timeline.background
    focus: true

    readonly property int toolbarH: 30
    readonly property int rulerH: 20
    readonly property int keysW: 46
    readonly property int velocityH: 56
    // How near its right edge a note is taken by it.
    readonly property real edgePx: 6

    readonly property var steps: [
        { text: "1/1", value: 4 }, { text: "1/2", value: 2 }, { text: "1/4", value: 1 },
        { text: "1/8", value: 0.5 }, { text: "1/8T", value: 1 / 3 },
        { text: "1/16", value: 0.25 }, { text: "1/16T", value: 1 / 6 },
        { text: "1/32", value: 0.125 }, { text: "1/64", value: 0.0625 }]
    readonly property real step: steps[stepBox.currentIndex].value

    property var notes: []
    property var chosen: ({}) // by place in `notes`
    property int track: 0
    property bool drawing: false
    // How long the next note is: as the last that was written, or 0 for a step.
    property real nextLength: 0
    property real nextVelocity: 0.8

    // What the bars below say: "velocity", "chance" or "range".
    property string lane: "velocity"
    // A note is heard as it is written, taken or moved to another key.
    property bool hearing: false
    // Of the notes there are, those that are shown: by place in
    // pianoRollModel.scales(), 0 being all.
    property int scale: 0
    property int scaleRoot: 0
    readonly property int musicScale: pianoRollModel.scales().length - 1
    property int keys: 0xfff
    // From the top down, and the row each number is in: one that has none is
    // in that of the next below.
    property var rows: allRows()
    property var rowOf: placesOf(rows)

    property real pxPerQuarter: 60
    property real rowH: 12
    // One shown before the panel has a size is fitted once it has one.
    property bool needsFit: false

    readonly property real barLength: 4 * pianoRollModel.beatsPerBar / pianoRollModel.beatUnit
    readonly property real beatLength: 4 / pianoRollModel.beatUnit
    // There is always room after the end to write on in.
    readonly property real span: pianoRollModel.length + 4 * barLength

    // What the mouse is doing: null, or {mode, ...}; what is shown follows it,
    // and the model is told when it ends.
    property var drag: null

    function isBlack(number) { return [1, 3, 6, 8, 10].indexOf(number % 12) >= 0; }
    function noteName(number) {
        return ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"][number % 12]
               + (Math.floor(number / 12) - 1);
    }
    function xOf(quarter) { return quarter * pxPerQuarter; }
    function yOf(number) { return rowOf[Math.max(0, Math.min(127, number))] * rowH; }
    function numberAt(y) { return rows[Math.max(0, Math.min(rows.length - 1, Math.floor(y / rowH)))]; }
    function inScale(number) { return (keys >> (number % 12) & 1) === 1; }
    function allRows() {
        var all = [];
        for (var number = 127; number >= 0; --number) all.push(number);
        return all;
    }
    function placesOf(rows) {
        var places = [], row = 0;
        for (var number = 127; number >= 0; --number) {
            while (row < rows.length - 1 && rows[row] > number) ++row;
            places[number] = row;
        }
        return places;
    }
    // Those of the scale, and any that a note is on: none is out of sight.
    function reroll() {
        keys = scale === 0 ? 0xfff : pianoRollModel.keysOf(scale, scaleRoot);
        var used = {}, next = [];
        for (var i = 0; i < notes.length; ++i) used[notes[i].number] = true;
        for (var number = 127; number >= 0; --number)
            if (inScale(number) || used[number]) next.push(number);
        if (next.length === rows.length && next.every(function (n, at) { return n === rows[at]; })) return;
        // What is in the middle stays there.
        var middle = numberAt(view.contentY + view.height / 2);
        rows = next;
        rowOf = placesOf(next);
        view.contentY = clampY(yOf(middle) + rowH / 2 - view.height / 2);
        repaint();
    }
    onScaleChanged: reroll()
    onScaleRootChanged: reroll()
    onLaneChanged: repaint()
    function hear(number, velocity) { if (hearing) pianoRollModel.hear(number, velocity); }
    function paste() {
        // Where the mouse is, or else at the bar that comes first in sight.
        var quarter = mouse.containsMouse ? Math.floor(mouse.mouseX / pxPerQuarter / step) * step
                                          : Math.ceil(view.contentX / pxPerQuarter / barLength - 1e-6) * barLength;
        pianoRollModel.pasteNotes(track, quarter);
    }
    function snap(quarter, modifiers) {
        return modifiers & Qt.AltModifier ? quarter : Math.round(quarter / step) * step;
    }
    function trackColor(t) {
        var kinds = theme.color.timeline.kinds;
        return kinds[t % kinds.length];
    }

    // The note as it is shown, while it is dragged where it would go.
    function shown(i) {
        var n = notes[i];
        if (!drag || !chosen[i]) return n;
        var next = Object.assign({}, n);
        if (drag.mode === "move") {
            next.quarter = n.quarter + drag.quarters;
            next.number = n.number + drag.semitones;
        } else if (drag.mode === "stretch")
            next.length = Math.max(Math.min(n.length, 1 / 64), n.length + drag.quarters);
        else if (drag.mode === "velocity")
            next.velocity = Math.max(0.01, Math.min(1, n.velocity + drag.by));
        else if (drag.mode === "chance")
            next.chance = Math.max(0, Math.min(1, n.chance + drag.by));
        else if (drag.mode === "range")
            next.range = Math.max(-1, Math.min(1, n.range + drag.by));
        return next;
    }
    // The topmost note of the track there, or -1.
    function noteAt(x, y) {
        for (var i = notes.length - 1; i >= 0; --i) {
            var n = notes[i];
            if (n.track === track && y >= yOf(n.number) && y < yOf(n.number) + rowH
                    && x >= xOf(n.quarter) && x < xOf(n.quarter) + Math.max(4, xOf(n.length)))
                return i;
        }
        return -1;
    }
    // Near its end, of one long enough to be taken elsewhere too.
    function isEdge(i, x) {
        var width = xOf(notes[i].length);
        return xOf(notes[i].quarter) + width - x < Math.min(edgePx, width / 3);
    }
    function choose(list) { pianoRollModel.selection = list; }
    function chooseAll() {
        var all = [];
        for (var i = 0; i < notes.length; ++i)
            if (notes[i].track === track) all.push(i);
        choose(all);
    }
    // Pressed on a note: it alone, unless it is one of those chosen already;
    // with Shift or Ctrl it comes to them, or goes.
    function pickNote(i, modifiers) {
        if (modifiers & (Qt.ShiftModifier | Qt.ControlModifier)) {
            var list = Array.from(pianoRollModel.selection), at = list.indexOf(i);
            if (at < 0) list.push(i); else list.splice(at, 1);
            choose(list);
        } else if (!chosen[i]) {
            choose([i]);
        }
    }

    function reread() {
        // The places of the notes a drag began with are not these ones'.
        drag = null;
        notes = pianoRollModel.notes;
        reroll();
        rechoose();
        track = Math.min(track, pianoRollModel.tracks.length - 1);
        repaint();
    }
    // Another asset: from its first track, all of it in sight.
    function begin() {
        reread();
        track = notes.length > 0 ? notes[0].track : 0;
        nextLength = 0;
        needsFit = true;
        Qt.callLater(fit);
    }
    function rechoose() {
        var next = {}, list = pianoRollModel.selection;
        for (var i = 0; i < list.length; ++i) next[list[i]] = true;
        chosen = next;
        repaint();
    }
    function repaint() {
        grid.requestPaint();
        ruler.requestPaint();
        velocities.requestPaint();
    }
    onDragChanged: repaint()
    onTrackChanged: { choose([]); repaint(); }
    onPxPerQuarterChanged: repaint()

    function clampX(x) { return Math.max(0, Math.min(x, view.contentWidth - view.width)); }
    function clampY(y) { return Math.max(0, Math.min(y, view.contentHeight - view.height)); }
    // All of its length across, and what is played in the middle.
    function fit() {
        if (view.width < 50 || view.height < 20) return;
        needsFit = false;
        pxPerQuarter = Math.max(4, Math.min(400, (view.width - 20)
                                            / Math.max(pianoRollModel.length, 2 * barLength)));
        view.contentX = 0;
        var low = 127, high = 0;
        for (var i = 0; i < notes.length; ++i) {
            low = Math.min(low, notes[i].number);
            high = Math.max(high, notes[i].number);
        }
        if (low > high) low = high = 60;
        view.contentY = clampY((yOf(low) + yOf(high) + rowH - view.height) / 2);
    }
    function zoomAt(factor, viewX) {
        var at = (view.contentX + viewX) / pxPerQuarter;
        pxPerQuarter = Math.max(4, Math.min(400, pxPerQuarter * factor));
        view.contentX = clampX(at * pxPerQuarter - viewX);
    }

    Connections {
        target: pianoRollModel
        function onChanged() { root.reread(); }
        function onClipShown() { root.begin(); }
        function onSelectionChanged() { root.rechoose(); }
    }
    Connections {
        target: theme
        ignoreUnknownSignals: true
        function onChanged() { root.repaint(); }
    }
    Component.onCompleted: begin()

    Keys.onPressed: function (event) {
        if (!pianoRollModel.hasClip) return;
        var ctrl = event.modifiers & Qt.ControlModifier, shift = event.modifiers & Qt.ShiftModifier;
        event.accepted = true;
        if (event.key === Qt.Key_Delete || event.key === Qt.Key_Backspace) pianoRollModel.removeNotes();
        else if (event.key === Qt.Key_A && ctrl) chooseAll();
        else if (event.key === Qt.Key_D && ctrl) pianoRollModel.duplicateNotes(step);
        else if (event.key === Qt.Key_C && ctrl) pianoRollModel.copyNotes(step);
        else if (event.key === Qt.Key_X && ctrl) { pianoRollModel.copyNotes(step); pianoRollModel.removeNotes(); }
        else if (event.key === Qt.Key_V && ctrl) paste();
        else if (event.key === Qt.Key_Escape && drag) drag = null;
        else if (event.key === Qt.Key_Escape) choose([]);
        else if (event.key === Qt.Key_Up) pianoRollModel.moveNotes(0, shift ? 12 : 1);
        else if (event.key === Qt.Key_Down) pianoRollModel.moveNotes(0, shift ? -12 : -1);
        else if (event.key === Qt.Key_Left) pianoRollModel.moveNotes(-step, 0);
        else if (event.key === Qt.Key_Right) pianoRollModel.moveNotes(step, 0);
        else if (event.key === Qt.Key_Q && !ctrl) pianoRollModel.quantizeNotes(step);
        else if (event.key === Qt.Key_B && !ctrl) drawing = !drawing;
        else if (event.key === Qt.Key_F && !ctrl) fit();
        else event.accepted = false;
    }

    // Typed, and committed on Enter or on leaving the field. (An inline
    // component sees none of the file's ids.)
    component EntryField: PhTextField {
        id: entry
        property string shown: ""
        property string hint: ""
        signal commit(string typed)
        signal finished()
        width: 48
        height: 24
        font.pixelSize: theme.font.size.small
        onShownChanged: if (!activeFocus) text = shown
        onActiveFocusChanged: if (!activeFocus) text = shown
        Component.onCompleted: text = shown
        onEditingFinished: {
            if (text !== shown) commit(text);
            text = shown; // as it was taken, or as it was
            finished();
        }
        Keys.onEscapePressed: { text = shown; finished(); }
        PhToolTip { text: entry.hint; hovered: entry.hovered }
    }

    // ── Toolbar ──────────────────────────────────────────────────────────────
    Row {
        id: toolbar
        height: root.toolbarH
        spacing: 6
        leftPadding: 8
        visible: pianoRollModel.hasClip

        PhComboBox {
            objectName: "track"
            anchors.verticalCenter: parent.verticalCenter
            width: 130; height: 24
            model: pianoRollModel.tracks
            currentIndex: root.track
            onActivated: function (index) {
                root.track = index;
                currentIndex = Qt.binding(function () { return root.track; });
                root.forceActiveFocus();
            }
        }
        PhToolButton {
            objectName: "addTrack"
            anchors.verticalCenter: parent.verticalCenter
            iconName: "row-insert-bottom"
            toolTip: "Add Track"
            onClicked: {
                pianoRollModel.addTrack();
                root.track = pianoRollModel.tracks.length - 1;
            }
        }
        PhToolButton {
            objectName: "draw"
            anchors.verticalCenter: parent.verticalCenter
            text: "Draw"
            checkable: true
            checked: root.drawing
            toolTip: "A press writes a note (B). Without it, a double click does."
            onToggled: {
                root.drawing = checked;
                checked = Qt.binding(function () { return root.drawing; });
            }
        }
        PhLabel {
            anchors.verticalCenter: parent.verticalCenter
            color: theme.color.timeline.label
            text: "Grid"
        }
        PhComboBox {
            id: stepBox
            objectName: "grid"
            anchors.verticalCenter: parent.verticalCenter
            width: 76; height: 24
            textRole: "text"
            model: root.steps
            currentIndex: 5
            onCurrentIndexChanged: { root.nextLength = 0; root.repaint(); }
            onActivated: root.forceActiveFocus()
        }
        PhButton {
            objectName: "quantize"
            anchors.verticalCenter: parent.verticalCenter
            text: "Quantize"
            enabled: pianoRollModel.selection.length > 0
            toolTip: "The chosen notes begin on the grid (Q)"
            onClicked: pianoRollModel.quantizeNotes(root.step)
        }
        PhButton {
            objectName: "change"
            anchors.verticalCenter: parent.verticalCenter
            text: "Change"
            enabled: pianoRollModel.selection.length > 0
            toolTip: "What else can be done with the chosen notes"
            onClicked: changeMenu.open()
            PhMenu {
                id: changeMenu
                PhMenuItem { text: "Humanize"; onTriggered: pianoRollModel.humanizeNotes(root.step / 10, 0.08) }
                PhMenuItem { text: "Strum Up"; onTriggered: pianoRollModel.strumNotes(1 / 16) }
                PhMenuItem { text: "Strum Down"; onTriggered: pianoRollModel.strumNotes(-1 / 16) }
                PhMenuItem { text: "Legato"; onTriggered: pianoRollModel.legatoNotes() }
                PhMenuItem { text: "Upside Down"; onTriggered: pianoRollModel.invertNotes() }
                PhMenuItem { text: "Backwards"; onTriggered: pianoRollModel.reverseNotes() }
            }
        }
        PhComboBox {
            objectName: "scale"
            anchors.verticalCenter: parent.verticalCenter
            width: 120; height: 24
            model: pianoRollModel.scales()
            currentIndex: root.scale
            onActivated: function (index) {
                root.scale = index;
                currentIndex = Qt.binding(function () { return root.scale; });
                root.forceActiveFocus();
            }
        }
        PhComboBox {
            objectName: "scaleRoot"
            anchors.verticalCenter: parent.verticalCenter
            visible: root.scale > 0 && root.scale !== root.musicScale
            width: 54; height: 24
            model: ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"]
            currentIndex: root.scaleRoot
            onActivated: function (index) {
                root.scaleRoot = index;
                currentIndex = Qt.binding(function () { return root.scaleRoot; });
                root.forceActiveFocus();
            }
        }
        PhToolButton {
            objectName: "hear"
            anchors.verticalCenter: parent.verticalCenter
            text: "Hear"
            checkable: true
            checked: root.hearing
            toolTip: "A plain tone for each note that is written, taken or moved to another key"
            onToggled: {
                root.hearing = checked;
                checked = Qt.binding(function () { return root.hearing; });
            }
        }

        Rectangle { width: 1; height: 18; anchors.verticalCenter: parent.verticalCenter
                    color: theme.color.timeline.grid }

        PhLabel { anchors.verticalCenter: parent.verticalCenter; color: theme.color.timeline.label; text: "Bars" }
        EntryField {
            objectName: "bars"
            anchors.verticalCenter: parent.verticalCenter
            shown: String(Math.round(pianoRollModel.length / root.barLength))
            hint: "How long it is when it goes round"
            onCommit: function (typed) {
                if (/^\s*\d+\s*$/.test(typed) && Number(typed) > 0) pianoRollModel.setBars(Number(typed));
            }
            onFinished: root.forceActiveFocus()
        }
        PhLabel { anchors.verticalCenter: parent.verticalCenter; color: theme.color.timeline.label; text: "Beats" }
        EntryField {
            objectName: "signature"
            anchors.verticalCenter: parent.verticalCenter
            shown: pianoRollModel.beatsPerBar + "/" + pianoRollModel.beatUnit
            hint: "The time signature, such as 4/4 or 6/8"
            onCommit: function (typed) {
                var said = /^\s*(\d{1,2})\s*\/\s*(1|2|4|8|16|32)\s*$/.exec(typed);
                if (said) pianoRollModel.setTimeSignature(Number(said[1]), Number(said[2]));
            }
            onFinished: root.forceActiveFocus()
        }
        PhLabel { anchors.verticalCenter: parent.verticalCenter; color: theme.color.timeline.label; text: "Tempo" }
        EntryField {
            objectName: "tempo"
            anchors.verticalCenter: parent.verticalCenter
            shown: String(Number(pianoRollModel.tempo.toFixed(2)))
            hint: "Quarter notes a minute, for a player that leads the tempo"
            onCommit: function (typed) {
                if (Number(typed) > 0) pianoRollModel.setTempo(Number(typed));
            }
            onFinished: root.forceActiveFocus()
        }

        Rectangle { width: 1; height: 18; anchors.verticalCenter: parent.verticalCenter
                    color: theme.color.timeline.grid }

        PhToolButton {
            anchors.verticalCenter: parent.verticalCenter
            iconName: "zoom-out"; toolTip: "Zoom out (Ctrl+Wheel)"
            onClicked: root.zoomAt(1 / 1.5, view.width / 2)
        }
        PhToolButton {
            anchors.verticalCenter: parent.verticalCenter
            iconName: "zoom-in"; toolTip: "Zoom in (Ctrl+Wheel)"
            onClicked: root.zoomAt(1.5, view.width / 2)
        }
        PhToolButton {
            anchors.verticalCenter: parent.verticalCenter
            iconName: "arrow-autofit-width"; toolTip: "Show all of it (F)"
            onClicked: root.fit()
        }
        PhButton {
            anchors.verticalCenter: parent.verticalCenter
            text: "Export…"
            toolTip: "Save it as a MIDI file"
            onClicked: pianoRollModel.exportFile()
        }
        PhButton {
            objectName: "useFile"
            anchors.verticalCenter: parent.verticalCenter
            visible: pianoRollModel.standsInForFile
            text: "Use File"
            toolTip: "Take away what was written here, and play the notes of the file again"
            onClicked: pianoRollModel.useFile()
        }
        PhLabel {
            anchors.verticalCenter: parent.verticalCenter
            color: theme.color.timeline.trackMeta
            text: pianoRollModel.name
        }
    }

    PhLabel {
        anchors.centerIn: parent
        visible: !pianoRollModel.hasClip
        color: theme.color.timeline.label
        text: "Select a MIDI File in Assets to see its notes, or make a new one there."
    }

    // ── Bars and beats ───────────────────────────────────────────────────────
    Canvas {
        id: ruler
        visible: pianoRollModel.hasClip
        anchors { left: view.left; right: view.right; top: toolbar.bottom }
        height: root.rulerH
        onPaint: {
            var ctx = getContext("2d"), c = theme.color.timeline;
            ctx.fillStyle = c.rulerBackground;
            ctx.fillRect(0, 0, width, height);
            ctx.fillStyle = c.label;
            ctx.font = theme.font.size.small + "px sans-serif";
            var barPx = root.xOf(root.barLength), every = Math.max(1, Math.ceil(40 / barPx));
            for (var bar = Math.floor(view.contentX / barPx / every) * every;
                 bar * barPx < view.contentX + width; bar += every)
                ctx.fillText(String(bar + 1), bar * barPx - view.contentX + 4, height - 6);
        }
    }

    // ── Keys ─────────────────────────────────────────────────────────────────
    Item {
        visible: pianoRollModel.hasClip
        anchors { left: parent.left; top: view.top; bottom: view.bottom }
        width: root.keysW
        clip: true
        Column {
            y: -view.contentY
            Repeater {
                model: root.rows
                Rectangle {
                    required property int modelData
                    readonly property int number: modelData
                    width: root.keysW
                    height: root.rowH
                    color: root.isBlack(number) ? theme.color.timeline.laneBorder
                                                : theme.color.timeline.trackHeader
                    PhLabel {
                        anchors { right: parent.right; rightMargin: 4; verticalCenter: parent.verticalCenter }
                        // With some left out there is no counting from C.
                        visible: number % 12 === 0 || root.rows.length < 128 && root.rowH >= 10
                        color: theme.color.timeline.trackName
                        font.pixelSize: Math.min(theme.font.size.small, root.rowH)
                        text: root.noteName(number)
                    }
                }
            }
        }
        MouseArea {
            objectName: "keyMouse"
            anchors.fill: parent
            property int heard: -1
            function hearAt(y) {
                var number = root.numberAt(y + view.contentY);
                if (number === heard) return;
                heard = number;
                pianoRollModel.hear(number, root.nextVelocity);
            }
            onPressed: function (event) { root.forceActiveFocus(); heard = -1; hearAt(event.y); }
            onPositionChanged: function (event) { hearAt(event.y); }
        }
    }

    // ── Notes ────────────────────────────────────────────────────────────────
    Flickable {
        id: view
        objectName: "view"
        visible: pianoRollModel.hasClip
        anchors { left: parent.left; leftMargin: root.keysW; right: parent.right
                  top: toolbar.bottom; topMargin: root.rulerH
                  bottom: velocities.top }
        clip: true
        interactive: false
        contentWidth: Math.max(width, root.xOf(root.span))
        contentHeight: root.rows.length * root.rowH
        onWidthChanged: if (root.needsFit) Qt.callLater(root.fit)
        onHeightChanged: if (root.needsFit) Qt.callLater(root.fit)
        onContentXChanged: root.repaint()
        onContentYChanged: root.repaint()
        ScrollBar.vertical: PhScrollBar {}
        ScrollBar.horizontal: PhScrollBar {}

        // What is in sight of it, drawn anew as it scrolls: a long piece has
        // more notes than there should be items.
        Canvas {
            id: grid
            x: view.contentX
            y: view.contentY
            width: view.width
            height: view.height
            onPaint: {
                var ctx = getContext("2d"), c = theme.color.timeline;
                var left = view.contentX, top = view.contentY;
                ctx.fillStyle = c.lane;
                ctx.fillRect(0, 0, width, height);
                for (var row = Math.max(0, Math.floor(top / root.rowH));
                     row < root.rows.length && row * root.rowH < top + height; ++row) {
                    var number = root.rows[row], y = row * root.rowH - top;
                    if (root.isBlack(number)) {
                        ctx.fillStyle = c.laneAlt;
                        ctx.fillRect(0, y, width, root.rowH);
                    }
                    ctx.fillStyle = number % 12 === 0 ? c.grid : c.laneBorder;
                    ctx.fillRect(0, y + root.rowH - 1, width, 1);
                }
                // The finest lines that are not too close, each as strong as
                // what it is: a step, a beat or a bar.
                function lines(apart, style, opacity) {
                    var px = root.xOf(apart);
                    if (px < 6) return;
                    ctx.fillStyle = style;
                    ctx.globalAlpha = opacity;
                    for (var n = Math.floor(left / px); n * px < left + width; ++n)
                        ctx.fillRect(Math.round(n * px - left), 0, 1, height);
                    ctx.globalAlpha = 1;
                }
                lines(root.step, c.grid, 0.35);
                lines(root.beatLength, c.grid, 0.8);
                lines(root.barLength, c.gridStrong, 1);
                // Past its end.
                var end = root.xOf(pianoRollModel.length) - left;
                if (end < width) {
                    ctx.fillStyle = c.background;
                    ctx.globalAlpha = 0.55;
                    ctx.fillRect(Math.max(0, end), 0, width, height);
                    ctx.globalAlpha = 1;
                    ctx.fillStyle = c.end;
                    ctx.fillRect(end, 0, 1, height);
                }
                function note(n, isChosen, isBehind) {
                    var x = root.xOf(n.quarter) - left, w = Math.max(3, root.xOf(n.length));
                    var y = root.yOf(n.number) - top;
                    if (x + w < 0 || x > width || y + root.rowH < 0 || y > height) return;
                    // Loud ones strongly, soft ones faintly.
                    ctx.globalAlpha = isBehind ? 0.2 : 0.45 + 0.55 * n.velocity;
                    ctx.fillStyle = root.trackColor(n.track);
                    ctx.fillRect(x, y, w - 1, root.rowH - 1);
                    ctx.globalAlpha = 1;
                    if (isChosen) {
                        ctx.strokeStyle = c.clipSelected;
                        ctx.lineWidth = 1;
                        ctx.strokeRect(x + 0.5, y + 0.5, w - 2, root.rowH - 2);
                    }
                }
                var i;
                for (i = 0; i < root.notes.length; ++i)
                    if (root.notes[i].track !== root.track) note(root.notes[i], false, true);
                for (i = 0; i < root.notes.length; ++i)
                    if (root.notes[i].track === root.track) note(root.shown(i), root.chosen[i] === true, false);
                var drag = root.drag;
                if (drag && drag.mode === "draw")
                    note({ quarter: drag.quarter, length: drag.length, number: drag.number,
                           velocity: root.nextVelocity, track: root.track }, true, false);
                if (drag && drag.mode === "marquee") {
                    ctx.strokeStyle = c.clipSelected;
                    ctx.lineWidth = 1;
                    ctx.strokeRect(Math.min(drag.x, drag.toX) - left + 0.5, Math.min(drag.y, drag.toY) - top + 0.5,
                                   Math.abs(drag.toX - drag.x), Math.abs(drag.toY - drag.y));
                }
            }
        }

        MouseArea {
            id: mouse
            objectName: "notes"
            width: view.contentWidth
            height: view.contentHeight
            hoverEnabled: true
            preventStealing: true
            property bool onEdge: false
            cursorShape: root.drag && root.drag.mode === "stretch" || onEdge ? Qt.SizeHorCursor
                       : root.drawing ? Qt.CrossCursor : Qt.ArrowCursor

            function beginDraw(x, y, modifiers) {
                var quarter = x / root.pxPerQuarter;
                // It begins at the line before it, not at the nearest.
                if (!(modifiers & Qt.AltModifier))
                    quarter = Math.floor(quarter / root.step + 1e-6) * root.step;
                root.drag = { mode: "draw", quarter: quarter, number: root.numberAt(y), x: x,
                              length: root.nextLength > 0 ? root.nextLength : root.step };
                root.hear(root.drag.number, root.nextVelocity);
            }
            onPressed: function (event) {
                root.forceActiveFocus();
                var at = root.noteAt(event.x, event.y);
                if (at >= 0) {
                    root.pickNote(at, event.modifiers);
                    if (!root.chosen[at]) return; // it was let go
                    root.drag = { mode: root.isEdge(at, event.x) ? "stretch" : "move", note: root.notes[at],
                                  x: event.x, row: root.numberAt(event.y), quarters: 0, semitones: 0 };
                    root.hear(root.notes[at].number, root.notes[at].velocity);
                } else if (root.drawing) {
                    beginDraw(event.x, event.y, event.modifiers);
                } else {
                    root.drag = { mode: "marquee", x: event.x, y: event.y, toX: event.x, toY: event.y,
                                  before: event.modifiers & (Qt.ShiftModifier | Qt.ControlModifier)
                                          ? Array.from(pianoRollModel.selection) : [] };
                }
            }
            onDoubleClicked: function (event) {
                if (root.noteAt(event.x, event.y) < 0)
                    beginDraw(event.x, event.y, event.modifiers);
            }
            onPositionChanged: function (event) {
                var drag = root.drag;
                if (!drag) {
                    var at = root.noteAt(event.x, event.y);
                    onEdge = at >= 0 && root.isEdge(at, event.x);
                    return;
                }
                var next = Object.assign({}, drag), by = (event.x - drag.x) / root.pxPerQuarter;
                if (drag.mode === "move") {
                    // The note taken comes to lie on the grid, the others as
                    // far on; until it is moved a little it stays where it is.
                    next.quarters = Math.abs(event.x - drag.x) < 3 && drag.quarters === 0 ? 0
                        : root.snap(drag.note.quarter + by, event.modifiers) - drag.note.quarter;
                    next.semitones = root.numberAt(event.y) - drag.row;
                    if (next.semitones !== drag.semitones)
                        root.hear(drag.note.number + next.semitones, drag.note.velocity);
                } else if (drag.mode === "stretch") {
                    var end = drag.note.quarter + drag.note.length;
                    next.quarters = Math.abs(event.x - drag.x) < 3 && drag.quarters === 0 ? 0
                        : Math.max(root.snap(end + by, event.modifiers), drag.note.quarter + 1 / 64) - end;
                } else if (drag.mode === "draw") {
                    if (Math.abs(event.x - drag.x) >= 3)
                        next.length = Math.max(event.modifiers & Qt.AltModifier ? 1 / 64 : root.step,
                            root.snap(event.x / root.pxPerQuarter, event.modifiers) - drag.quarter);
                } else {
                    next.toX = event.x;
                    next.toY = event.y;
                    var left = Math.min(drag.x, event.x), right = Math.max(drag.x, event.x);
                    var top = Math.min(drag.y, event.y), bottom = Math.max(drag.y, event.y);
                    var list = drag.before.slice();
                    for (var i = 0; i < root.notes.length; ++i) {
                        var n = root.notes[i], y = root.yOf(n.number);
                        if (n.track === root.track && y < bottom && y + root.rowH > top
                                && root.xOf(n.quarter) < right && root.xOf(n.quarter + n.length) > left)
                            list.push(i);
                    }
                    root.choose(list);
                }
                root.drag = next;
            }
            onReleased: {
                var drag = root.drag;
                root.drag = null;
                if (!drag) return;
                if (drag.mode === "move") {
                    if (drag.quarters !== 0 || drag.semitones !== 0)
                        pianoRollModel.moveNotes(drag.quarters, drag.semitones);
                } else if (drag.mode === "stretch") {
                    if (drag.quarters !== 0) {
                        root.nextLength = drag.note.length + drag.quarters;
                        pianoRollModel.stretchNotes(drag.quarters);
                    }
                } else if (drag.mode === "draw") {
                    root.nextLength = drag.length;
                    pianoRollModel.addNote(root.track, drag.quarter, drag.length, drag.number, root.nextVelocity);
                } else if (drag.x === drag.toX && drag.y === drag.toY && drag.before.length === 0) {
                    root.choose([]);
                }
            }
            onCanceled: root.drag = null
            onWheel: function (wheel) {
                var dx = wheel.angleDelta.x, dy = wheel.angleDelta.y;
                if (wheel.modifiers & Qt.ControlModifier) {
                    root.zoomAt(Math.pow(1.0015, dy), wheel.x - view.contentX);
                    return;
                }
                if (wheel.modifiers & Qt.ShiftModifier && dx === 0) { dx = dy; dy = 0; }
                view.contentX = root.clampX(view.contentX - dx);
                view.contentY = root.clampY(view.contentY - dy);
            }
        }

        // Where the musical clock is.
        Rectangle {
            id: playhead
            visible: false
            width: 1
            height: view.contentHeight
            color: theme.color.timeline.playhead
        }
        Timer {
            interval: 33
            repeat: true
            running: root.visible && pianoRollModel.hasClip
            onTriggered: {
                playhead.visible = pianoRollModel.isPlaying();
                if (playhead.visible) playhead.x = root.xOf(pianoRollModel.playhead());
                // The music may go to another key.
                if (root.scale === root.musicScale && !root.drag
                        && root.keys !== pianoRollModel.keysOf(root.scale, 0)) root.reroll();
            }
        }
    }

    // ── How loud they are, and how likely ────────────────────────────────────
    Column {
        visible: pianoRollModel.hasClip
        anchors { left: parent.left; verticalCenter: velocities.verticalCenter }
        Repeater {
            model: [{ lane: "velocity", text: "Vel", hint: "How loud each is" },
                    { lane: "chance", text: "Chance", hint: "How likely it is played, each time round" },
                    { lane: "range", text: "Range", hint: "How much louder it may be each time, or softer" }]
            Item {
                required property var modelData
                objectName: "lane-" + modelData.lane
                width: root.keysW
                height: root.velocityH / 3
                PhLabel {
                    anchors { left: parent.left; leftMargin: 4; verticalCenter: parent.verticalCenter }
                    color: root.lane === modelData.lane ? theme.color.timeline.clipSelected
                                                        : theme.color.timeline.label
                    font.pixelSize: theme.font.size.small
                    text: modelData.text
                }
                MouseArea {
                    id: laneMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    onClicked: { root.lane = modelData.lane; root.forceActiveFocus(); }
                }
                PhToolTip { text: modelData.hint; hovered: laneMouse.containsMouse }
            }
        }
    }
    Canvas {
        id: velocities
        objectName: "velocities"
        visible: pianoRollModel.hasClip
        anchors { left: parent.left; leftMargin: root.keysW; right: parent.right; bottom: parent.bottom }
        height: root.velocityH
        onPaint: {
            var ctx = getContext("2d"), c = theme.color.timeline;
            ctx.fillStyle = c.laneAlt;
            ctx.fillRect(0, 0, width, height);
            ctx.fillStyle = c.gridStrong;
            ctx.fillRect(0, 0, width, 1);
            // Those that are chosen last, to be seen among a chord's.
            for (var pass = 0; pass < 2; ++pass)
                for (var i = 0; i < root.notes.length; ++i) {
                    var isChosen = root.chosen[i] === true;
                    if (root.notes[i].track !== root.track || isChosen !== (pass === 1)) continue;
                    var n = root.shown(i), x = root.xOf(n.quarter) - view.contentX;
                    if (x < -4 || x > width) continue;
                    var h = (root.lane === "chance" ? n.chance : n.velocity) * (height - 6);
                    ctx.fillStyle = isChosen ? c.clipSelected : root.trackColor(n.track);
                    if (root.lane !== "range") {
                        ctx.fillRect(x, height - h, 3, h);
                        continue;
                    }
                    // How loud it is faintly, and from there as far as it goes.
                    ctx.globalAlpha = 0.35;
                    ctx.fillRect(x, height - h, 3, h);
                    ctx.globalAlpha = 1;
                    var to = Math.max(0, Math.min(1, n.velocity + n.range)) * (height - 6);
                    ctx.fillRect(x, height - Math.max(h, to) - 1, 3, Math.abs(to - h) + 2);
                }
        }
        MouseArea {
            objectName: "velocityMouse"
            anchors.fill: parent
            preventStealing: true
            // The nearest bar's note; of a chord one that is chosen.
            function noteNear(x) {
                var best = -1, distance = 8;
                for (var i = 0; i < root.notes.length; ++i) {
                    if (root.notes[i].track !== root.track) continue;
                    var d = Math.abs(root.xOf(root.notes[i].quarter) - view.contentX + 1.5 - x);
                    if (d < distance || (d === distance && root.chosen[i])) { best = i; distance = d; }
                }
                return best;
            }
            onPressed: function (event) {
                root.forceActiveFocus();
                var at = noteNear(event.x);
                if (at < 0) return;
                root.pickNote(at, event.modifiers);
                if (root.chosen[at])
                    root.drag = { mode: root.lane, y: event.y, by: 0, note: root.notes[at] };
            }
            onPositionChanged: function (event) {
                if (!root.drag) return;
                var next = Object.assign({}, root.drag);
                next.by = (next.y - event.y) / (height - 6);
                root.drag = next;
            }
            onReleased: {
                var drag = root.drag;
                root.drag = null;
                if (!drag || drag.by === 0) return;
                if (drag.mode === "chance") { pianoRollModel.changeChance(drag.by); return; }
                if (drag.mode === "range") { pianoRollModel.changeVelocityRange(drag.by); return; }
                root.nextVelocity = Math.max(0.01, Math.min(1, drag.note.velocity + drag.by));
                pianoRollModel.changeVelocity(drag.by);
            }
            onCanceled: root.drag = null
        }
    }
}
