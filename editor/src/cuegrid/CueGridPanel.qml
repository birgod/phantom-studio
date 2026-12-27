import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import PhantomEditor

// What a show can go to next: tracks across, rows down. The arrow of a cell or
// a row starts it on its line of the music; the rest of it chooses it, for the
// strip at the side to say what it does.
Rectangle {
    id: root
    color: theme.color.timeline.background
    focus: true

    readonly property real toolbarH: 32
    readonly property real headerH: 30
    readonly property real rowH: 34
    readonly property real cellW: 136
    readonly property real namesW: 150
    readonly property real stripW: 250
    readonly property string outlinerDragKey: "application/x-phantom-outliner-node"

    readonly property var tracks: cueGridModel.tracks
    readonly property var rows: cueGridModel.rows
    readonly property var playing: cueGridModel.playing
    // What the open scenes have for a cell to play, by id.
    readonly property var targetNames: {
        var names = {}, targets = cueGridModel.targets;
        for (var i = 0; i < targets.length; ++i) names[targets[i].id] = targets[i].name;
        return names;
    }
    readonly property var playingRow: cueGridModel.playingRow

    // What is chosen: a cell, a row (track -1), a track (row -1), or nothing.
    property int selTrack: -1
    property int selRow: -1
    readonly property var cell: selTrack >= 0 && selRow >= 0 ? cellAt(selTrack, selRow) : null
    readonly property var line: selTrack < 0 && selRow >= 0 && selRow < rows.length ? rows[selRow] : null
    readonly property var column: selRow < 0 && selTrack >= 0 && selTrack < tracks.length ? tracks[selTrack] : null

    // A cell being carried to another place: {track, row, toTrack, toRow}.
    property var carried: null

    // What waits blinks, all of it together.
    property bool isLit: true
    Timer {
        interval: 250; repeat: true
        running: root.visible && root.waits
        onTriggered: root.isLit = !root.isLit
        onRunningChanged: root.isLit = true
    }
    readonly property bool waits: {
        if (playingRow.waiting >= 0) return true;
        for (var i = 0; i < playing.length; ++i)
            if (playing[i].waiting >= 0 || playing[i].isStopping) return true;
        return false;
    }

    function cellAt(track, row) {
        if (row < 0 || row >= rows.length || track < 0 || track >= tracks.length) return null;
        return rows[row].cells[track];
    }
    function trackColor(track) {
        var colors = theme.color.timeline.kinds;
        return colors[track % colors.length];
    }
    function choose(track, row) {
        selTrack = track;
        selRow = row;
        forceActiveFocus();
    }
    // What a dragged player or layer is in the list of targets, or "".
    function targetOf(descriptor, event) {
        var ids = cueGridModel.targetIds();
        if (!ids.length) return "";
        var raw = event ? event.getDataAsString(outlinerDragKey) || event.getDataAsString(editor.dragKey)
                        : descriptor;
        return raw ? editor.objectChoiceForDrop(raw, ids) : "";
    }
    // Options are "value" or "value\tlabel".
    function valuesOf(options) { return options.map(function (o) { return o.split("\t")[0]; }); }
    function labelsOf(options) {
        return options.map(function (o) { var both = o.split("\t"); return both.length > 1 ? both[1] : both[0]; });
    }

    readonly property var afterValues: ["", "1 bar", "2 bars", "4 bars", "8 bars", "16 bars", "10 s", "30 s"]
    readonly property var afterLabels: ["when it is over"].concat(afterValues.slice(1))
    readonly property var thenWords: ["", "next", "previous", "first", "last", "any", "other", "again", "stop"]
    readonly property var thenLabels: ["nothing", "the next one", "the one before", "the first", "the last",
                                       "any of them", "any other", "the same again", "stop"]
    // The rows by their names go after the words.
    readonly property var rowNames: rows.map(function (r) { return r.name; })
                                        .filter(function (n) { return n !== "" && thenWords.indexOf(n) < 0; })

    Connections {
        target: cueGridModel
        function onGridShown() { root.selTrack = -1; root.selRow = -1; root.carried = null; }
        function onChanged() {
            if (root.selTrack >= root.tracks.length) root.selTrack = -1;
            if (root.selRow >= root.rows.length) root.selRow = -1;
        }
    }

    Keys.onPressed: function (event) {
        if (!cueGridModel.hasGrid) return;
        event.accepted = true;
        if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
            if (cell) cueGridModel.launchCell(selTrack, selRow);
            else if (line) cueGridModel.launchRow(selRow);
        } else if (event.key === Qt.Key_Delete || event.key === Qt.Key_Backspace) {
            if (cell) cueGridModel.clearCell(selTrack, selRow);
        } else if (event.key === Qt.Key_Escape) {
            if (carried) carried = null;
            else { selTrack = -1; selRow = -1; }
        } else if (event.key === Qt.Key_Left && selRow >= 0) selTrack = Math.max(-1, selTrack - 1);
        else if (event.key === Qt.Key_Right && selRow >= 0) selTrack = Math.min(tracks.length - 1, selTrack + 1);
        else if (event.key === Qt.Key_Up && selRow > 0) --selRow;
        else if (event.key === Qt.Key_Down && selRow < rows.length - 1) ++selRow;
        else event.accepted = false;
    }

    // Typed, and committed on Enter or on leaving the field. (An inline
    // component sees none of the file's ids.)
    component EntryField: PhTextField {
        id: entry
        property string shown: ""
        signal commit(string typed)
        Layout.fillWidth: true
        implicitHeight: 24
        font.pixelSize: theme.font.size.small
        onShownChanged: if (!activeFocus) text = shown
        onActiveFocusChanged: if (!activeFocus) text = shown
        Component.onCompleted: text = shown
        onEditingFinished: {
            if (text !== shown) commit(text);
            text = shown; // as it was taken, or as it was
        }
        Keys.onEscapePressed: text = shown
    }
    component FieldLabel: PhLabel {
        Layout.preferredWidth: 62
        color: theme.color.textMuted
        elide: Text.ElideRight
    }
    // The arrow that starts something; a square stops it.
    component LaunchButton: Item {
        id: launch
        property bool isStop: false
        property color tint: theme.color.timeline.label
        signal pressed()
        width: 24
        height: parent ? parent.height : 24
        Image {
            anchors.centerIn: parent
            sourceSize: Qt.size(13, 13)
            source: "image://phicon/" + (launch.isStop ? "player-stop" : "player-play")
                    + "?color=" + encodeURIComponent(String(launchArea.containsMouse ? theme.color.textBright : launch.tint))
        }
        MouseArea {
            id: launchArea
            anchors.fill: parent
            hoverEnabled: true
            // On the press: it is played like a key.
            onPressed: launch.pressed()
        }
    }

    // ── Toolbar ──────────────────────────────────────────────────────────────
    Row {
        id: toolbar
        height: root.toolbarH
        spacing: 6
        leftPadding: 8
        visible: cueGridModel.hasGrid

        PhToolButton {
            objectName: "next"
            anchors.verticalCenter: parent.verticalCenter
            text: "Next"
            enabled: cueGridModel.isRunning
            toolTip: "Start the row after the one that plays"
            onClicked: cueGridModel.launchNext()
        }
        PhToolButton {
            objectName: "stopAll"
            anchors.verticalCenter: parent.verticalCenter
            text: "Stop All"
            enabled: cueGridModel.isRunning
            onClicked: cueGridModel.stopAll()
        }
        Rectangle { width: 1; height: 18; anchors.verticalCenter: parent.verticalCenter
                    color: theme.color.timeline.grid }
        PhLabel { anchors.verticalCenter: parent.verticalCenter; color: theme.color.timeline.label; text: "Quantize" }
        PhComboBox {
            objectName: "quantize"
            anchors.verticalCenter: parent.verticalCenter
            width: 96; height: 24
            readonly property var values: root.valuesOf(cueGridModel.quantizeOptions)
            model: root.labelsOf(cueGridModel.quantizeOptions)
            currentIndex: values.indexOf(cueGridModel.quantize)
            onActivated: function (index) {
                cueGridModel.quantize = values[index];
                currentIndex = Qt.binding(function () { return values.indexOf(cueGridModel.quantize); });
                root.forceActiveFocus();
            }
        }
        PhCheckBox {
            objectName: "startsMusic"
            anchors.verticalCenter: parent.verticalCenter
            text: "Starts the music"
            checked: cueGridModel.startsMusic
            onToggled: {
                cueGridModel.startsMusic = checked;
                checked = Qt.binding(function () { return cueGridModel.startsMusic; });
            }
        }
        Rectangle { width: 1; height: 18; anchors.verticalCenter: parent.verticalCenter
                    color: theme.color.timeline.grid }
        PhToolButton {
            objectName: "addTrack"
            anchors.verticalCenter: parent.verticalCenter
            iconName: "column-insert-right"
            toolTip: "Add Track"
            onClicked: root.choose(cueGridModel.addTrack(), -1)
        }
        PhToolButton {
            objectName: "addRow"
            anchors.verticalCenter: parent.verticalCenter
            iconName: "row-insert-bottom"
            toolTip: "Add Row, below the selected one"
            onClicked: root.choose(-1, cueGridModel.addRow(root.selRow >= 0 ? root.selRow + 1 : -1))
        }
        PhLabel {
            anchors.verticalCenter: parent.verticalCenter
            color: theme.color.timeline.trackMeta
            text: cueGridModel.name
        }
        PhLabel {
            objectName: "idle"
            anchors.verticalCenter: parent.verticalCenter
            visible: !cueGridModel.isRunning
            color: theme.color.warning
            text: "Nothing plays it: a Cue Grid node in a playing scene does"
        }
    }

    // ── The tracks ───────────────────────────────────────────────────────────
    Item {
        id: header
        visible: cueGridModel.hasGrid
        anchors { left: view.left; right: view.right; top: toolbar.bottom }
        height: root.headerH
        clip: true
        Repeater {
            model: root.tracks.length
            delegate: Rectangle {
                id: head
                required property int index
                readonly property var track: root.tracks[index]
                readonly property var now: root.playing[index]
                objectName: "track" + index
                x: index * root.cellW - view.contentX
                width: root.cellW - 1; height: root.headerH - 1
                color: root.column && root.selTrack === index ? theme.color.timeline.trackHeaderSelected
                                                              : theme.color.timeline.trackHeader
                Rectangle { width: parent.width; height: 2; color: root.trackColor(head.index) }
                PhLabel {
                    anchors { left: parent.left; leftMargin: 8; right: stop.left; verticalCenter: parent.verticalCenter }
                    elide: Text.ElideRight
                    color: head.now && head.now.error ? theme.color.error : theme.color.timeline.trackName
                    text: head.track ? head.track.name : ""
                }
                MouseArea {
                    id: headArea
                    anchors.fill: parent
                    hoverEnabled: true
                    onPressed: root.choose(head.index, -1)
                    PhToolTip { text: head.now ? head.now.error : ""; hovered: headArea.containsMouse && text !== "" }
                }
                LaunchButton {
                    id: stop
                    objectName: "stop" + head.index
                    anchors.right: parent.right
                    isStop: true
                    visible: cueGridModel.isRunning
                    opacity: head.now && head.now.isStopping && !root.isLit ? 0.2
                           : head.now && (head.now.row >= 0 || head.now.waiting >= 0) ? 1 : 0.4
                    onPressed: cueGridModel.stopTrack(head.index)
                }
            }
        }
    }

    // ── The rows ─────────────────────────────────────────────────────────────
    Item {
        id: names
        visible: cueGridModel.hasGrid
        anchors { left: parent.left; top: header.bottom; bottom: parent.bottom }
        width: root.namesW
        clip: true
        Repeater {
            model: root.rows.length
            delegate: Rectangle {
                id: name
                required property int index
                readonly property var row: root.rows[index]
                readonly property bool plays: root.playingRow.row === index
                readonly property bool waits: root.playingRow.waiting === index
                objectName: "row" + index
                y: index * root.rowH - view.contentY
                width: root.namesW - 1; height: root.rowH - 1
                color: root.line && root.selRow === index ? theme.color.timeline.trackHeaderSelected
                                                          : theme.color.timeline.trackHeader
                MouseArea {
                    anchors.fill: parent
                    onPressed: root.choose(-1, name.index)
                }
                LaunchButton {
                    id: go
                    objectName: "launchRow" + name.index
                    tint: name.plays || name.waits ? theme.color.accent : theme.color.timeline.label
                    opacity: name.waits && !root.isLit ? 0.2 : 1
                    onPressed: { root.choose(-1, name.index); cueGridModel.launchRow(name.index); }
                }
                PhLabel {
                    anchors { left: go.right; right: said.left; rightMargin: 4; verticalCenter: parent.verticalCenter }
                    elide: Text.ElideRight
                    font.bold: name.plays
                    color: theme.color.timeline.trackName
                    text: name.row ? name.row.name || String(name.index + 1) : ""
                }
                PhLabel {
                    id: said
                    anchors { right: parent.right; rightMargin: 6; verticalCenter: parent.verticalCenter }
                    font.pixelSize: theme.font.size.tiny
                    color: theme.color.timeline.trackMeta
                    text: !name.row ? "" : (name.row.tempo > 0 ? Number(name.row.tempo.toFixed(2)) + " " : "")
                                           + (name.row.then !== "" ? "↴" : "")
                }
                Rectangle {
                    anchors { left: parent.left; bottom: parent.bottom }
                    visible: name.plays && root.playingRow.progress >= 0
                    width: parent.width * Math.max(0, root.playingRow.progress || 0); height: 2
                    color: theme.color.accent
                }
            }
        }
    }

    // ── The cells ────────────────────────────────────────────────────────────
    Flickable {
        id: view
        objectName: "view"
        visible: cueGridModel.hasGrid
        anchors { left: names.right; right: strip.left; top: header.bottom; bottom: parent.bottom }
        clip: true
        contentWidth: Math.max(width, root.tracks.length * root.cellW)
        contentHeight: Math.max(height, root.rows.length * root.rowH)
        boundsBehavior: Flickable.StopAtBounds
        interactive: false
        ScrollBar.vertical: PhScrollBar {}
        ScrollBar.horizontal: PhScrollBar {}
        WheelHandler {
            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
            onWheel: function (wheel) {
                var by = wheel.pixelDelta.x || wheel.pixelDelta.y ? wheel.pixelDelta
                                                                 : Qt.point(wheel.angleDelta.x / 2, wheel.angleDelta.y / 2);
                view.contentX = Math.max(0, Math.min(view.contentX - by.x, view.contentWidth - view.width));
                view.contentY = Math.max(0, Math.min(view.contentY - by.y, view.contentHeight - view.height));
            }
        }

        // Past what there is: a track, a row or both are added for it.
        PhDropZone {
            objectName: "beyond"
            anchors.fill: parent
            keys: [editor.dragKey, root.outlinerDragKey]
            showAvailable: false
            acceptText: "Play it from here"
            accepts: function (descriptor, event) { return root.targetOf(descriptor, event) !== ""; }
            onItemDropped: function (descriptor, drop) {
                var id = root.targetOf(descriptor, drop);
                cueGridModel.placeTarget(Math.floor(drop.x / root.cellW), Math.floor(drop.y / root.rowH), id);
            }
        }

        Repeater {
            model: root.rows.length * root.tracks.length
            delegate: Rectangle {
                id: box
                required property int index
                readonly property int track: root.tracks.length > 0 ? index % root.tracks.length : 0
                readonly property int row: root.tracks.length > 0 ? Math.floor(index / root.tracks.length) : 0
                readonly property var cell: root.cellAt(track, row)
                readonly property var now: root.playing[track]
                readonly property string kind: cell ? cell.kind : "leave"
                readonly property bool isEmpty: kind === "leave"
                readonly property bool plays: !isEmpty && !!now && now.row === row
                readonly property bool waits: !isEmpty && !!now && now.waiting === row
                readonly property bool isChosen: root.selTrack === track && root.selRow === row
                // No open scene has it; it may be in one that is not open.
                readonly property bool isMissing: kind === "play" && root.targetNames[cell.target] === undefined
                readonly property bool isAimedAt: !!root.carried && root.carried.toTrack === track
                                                  && root.carried.toRow === row
                objectName: "cell" + track + "_" + row
                x: track * root.cellW; y: row * root.rowH
                width: root.cellW - 1; height: root.rowH - 1
                color: isEmpty ? (row % 2 ? theme.color.timeline.laneAlt : theme.color.timeline.lane)
                     : theme.color.surfaceRaised
                border.width: isChosen || isAimedAt ? 1 : 0
                border.color: isAimedAt ? theme.color.drop.accept : theme.color.accent

                Rectangle {
                    anchors.fill: parent; anchors.margins: box.border.width
                    visible: box.plays || box.waits
                    color: root.trackColor(box.track)
                    opacity: box.plays ? 0.35 : root.isLit ? 0.3 : 0.05
                }
                Rectangle {
                    width: 3; height: parent.height
                    visible: !box.isEmpty
                    color: root.trackColor(box.track)
                }
                PhLabel {
                    anchors { left: arrow.right; right: marks.left; rightMargin: 4; verticalCenter: parent.verticalCenter }
                    elide: Text.ElideRight
                    color: box.isMissing ? theme.color.timeline.clipMissing : theme.color.text
                    font.bold: box.plays
                    text: box.isEmpty ? "" : box.cell.label !== "" ? box.cell.label
                        : box.kind === "stop" ? "Stop" : box.kind === "recall" ? "Recall" : "Nothing yet"
                }
                PhLabel {
                    id: marks
                    anchors { right: parent.right; rightMargin: 5; verticalCenter: parent.verticalCenter }
                    font.pixelSize: theme.font.size.tiny
                    color: box.waits && !box.now.isReady ? theme.color.warning : theme.color.timeline.trackMeta
                    text: box.isEmpty ? "" : (box.waits && !box.now.isReady ? "… " : "")
                                             + (box.cell.then !== "" ? "↴" : "")
                }
                Rectangle {
                    anchors { left: parent.left; bottom: parent.bottom }
                    visible: box.plays && box.now.progress >= 0
                    width: visible ? parent.width * Math.min(1, box.now.progress) : 0; height: 2
                    color: root.trackColor(box.track)
                }
                MouseArea {
                    id: body
                    anchors.fill: parent
                    hoverEnabled: true
                    property point from
                    onPressed: function (event) {
                        root.choose(box.track, box.row);
                        from = Qt.point(event.x, event.y);
                    }
                    onPositionChanged: function (event) {
                        if (!pressed || box.isEmpty) return;
                        if (!root.carried && Math.abs(event.x - from.x) + Math.abs(event.y - from.y) < 8) return;
                        var at = mapToItem(view.contentItem, event.x, event.y);
                        root.carried = { track: box.track, row: box.row,
                                         toTrack: Math.floor(at.x / root.cellW), toRow: Math.floor(at.y / root.rowH) };
                    }
                    onReleased: function (event) {
                        var carried = root.carried;
                        root.carried = null;
                        if (!carried || !root.cellAt(carried.toTrack, carried.toRow)) return;
                        cueGridModel.moveCell(carried.track, carried.row, carried.toTrack, carried.toRow,
                                              (event.modifiers & Qt.AltModifier) !== 0);
                        root.choose(carried.toTrack, carried.toRow);
                    }
                    onCanceled: root.carried = null
                    PhToolTip {
                        text: box.isMissing ? "No open scene has what it plays" : ""
                        hovered: body.containsMouse && text !== ""
                    }
                }
                LaunchButton {
                    id: arrow
                    objectName: "launch" + box.track + "_" + box.row
                    x: 3
                    visible: !box.isEmpty
                    isStop: box.kind === "stop"
                    tint: box.plays || box.waits ? theme.color.textBright : theme.color.timeline.label
                    onPressed: { root.choose(box.track, box.row); cueGridModel.launchCell(box.track, box.row); }
                }
                PhDropZone {
                    objectName: "drop" + box.track + "_" + box.row
                    anchors.fill: parent
                    keys: [editor.dragKey, root.outlinerDragKey]
                    showAvailable: false
                    accepts: function (descriptor, event) { return root.targetOf(descriptor, event) !== ""; }
                    onItemDropped: function (descriptor, drop) {
                        cueGridModel.placeTarget(box.track, box.row, root.targetOf(descriptor, drop));
                        root.choose(box.track, box.row);
                    }
                }
            }
        }
    }

    // ── What the chosen one does ─────────────────────────────────────────────
    Rectangle {
        id: strip
        objectName: "strip"
        anchors { right: parent.right; top: toolbar.bottom; bottom: parent.bottom }
        width: root.stripW
        visible: cueGridModel.hasGrid
        color: theme.color.surface

        PhLabel {
            anchors { fill: parent; margins: 12 }
            visible: !root.cell && !root.line && !root.column
            wrapMode: Text.WordWrap
            color: theme.color.textSubtle
            text: "Choose a cell, a row or a track.\n\nDrop a player, or a layer of a Switcher, from the Outliner onto a cell to have it played."
        }

        Flickable {
            anchors { fill: parent; margins: 8 }
            contentHeight: fields.implicitHeight
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: PhScrollBar {}

            ColumnLayout {
                id: fields
                width: parent.width
                spacing: 5

                // ── A cell
                RowLayout {
                    visible: !!root.cell
                    FieldLabel { text: "Does" }
                    PhComboBox {
                        objectName: "kind"
                        Layout.fillWidth: true; implicitHeight: 24
                        readonly property var values: ["leave", "play", "recall", "stop"]
                        readonly property int shown: root.cell ? values.indexOf(root.cell.kind) : 0
                        model: ["Leave the track as it is", "Play", "Recall a snapshot", "Stop the track"]
                        currentIndex: shown
                        onActivated: function (index) {
                            cueGridModel.setCell(root.selTrack, root.selRow, "kind", values[index]);
                            currentIndex = Qt.binding(function () { return shown; });
                        }
                    }
                }
                RowLayout {
                    visible: !!root.cell && root.cell.kind !== "leave"
                    FieldLabel { text: "Name" }
                    EntryField {
                        objectName: "cellName"
                        shown: root.cell ? root.cell.name : ""
                        onCommit: function (typed) { cueGridModel.setCell(root.selTrack, root.selRow, "name", typed); }
                    }
                }
                PhObjectField {
                    objectName: "target"
                    visible: !!root.cell && root.cell.kind === "play"
                    label: "Plays"
                    labelWidth: 62
                    currentId: root.cell ? root.cell.target : ""
                    valueName: !root.cell || root.cell.target === "" ? "None"
                             : root.targetNames[root.cell.target] || "(not in an open scene)"
                    candidatesProvider: function () { cueGridModel.refreshTargets(); return cueGridModel.targets; }
                    choiceIds: cueGridModel.targets.map(function (t) { return t.id; })
                    onCommitId: function (id) { cueGridModel.setCell(root.selTrack, root.selRow, "target", id); }
                }
                RowLayout {
                    visible: !!root.cell && root.cell.kind === "play"
                    FieldLabel { text: "From" }
                    EntryField {
                        objectName: "from"
                        placeholderText: "seconds, or a marker"
                        enabled: !root.cell || !root.cell.keepsPlace
                        shown: root.cell ? root.cell.from : ""
                        onCommit: function (typed) { cueGridModel.setCell(root.selTrack, root.selRow, "from", typed); }
                    }
                }
                PhBoolField {
                    objectName: "keepsPlace"
                    visible: !!root.cell && root.cell.kind === "play"
                    Layout.fillWidth: true
                    text: "Goes on where the last one was"
                    checked: !!root.cell && root.cell.keepsPlace
                    onToggled: {
                        cueGridModel.setCell(root.selTrack, root.selRow, "keepsPlace", checked);
                        checked = Qt.binding(function () { return !!root.cell && root.cell.keepsPlace; });
                    }
                }
                RowLayout {
                    visible: !!root.cell && root.cell.kind === "recall"
                    FieldLabel { text: "Snapshot" }
                    PhEditableOptionsField {
                        objectName: "snapshot"
                        value: root.cell ? root.cell.snapshot : ""
                        options: cueGridModel.snapshots
                        syncKey: root.cell
                        onCommit: function (value) { cueGridModel.setCell(root.selTrack, root.selRow, "snapshot", value); }
                    }
                }
                PhLabel {
                    Layout.fillWidth: true
                    visible: !!root.cell && root.cell.kind === "recall" && cueGridModel.snapshots.length === 0
                    wrapMode: Text.WordWrap
                    color: theme.color.warning
                    text: "The grid has no snapshots: give it a Snapshots asset in Properties"
                }
                RowLayout {
                    visible: !!root.cell && root.cell.kind === "recall"
                    FieldLabel { text: "Takes (s)" }
                    EntryField {
                        objectName: "duration"
                        shown: root.cell ? String(Number(root.cell.duration.toFixed(3))) : ""
                        onCommit: function (typed) {
                            if (Number(typed) >= 0) cueGridModel.setCell(root.selTrack, root.selRow, "duration", Number(typed));
                        }
                    }
                }

                // ── A row
                RowLayout {
                    visible: !!root.line
                    FieldLabel { text: "Row" }
                    EntryField {
                        objectName: "rowName"
                        shown: root.line ? root.line.name : ""
                        onCommit: function (typed) { cueGridModel.setRow(root.selRow, "name", typed); }
                    }
                }
                RowLayout {
                    visible: !!root.line
                    FieldLabel { text: "Tempo" }
                    EntryField {
                        objectName: "tempo"
                        placeholderText: "as it is"
                        shown: root.line && root.line.tempo > 0 ? String(Number(root.line.tempo.toFixed(2))) : ""
                        onCommit: function (typed) {
                            if (!isNaN(Number(typed))) cueGridModel.setRow(root.selRow, "tempo", Number(typed));
                        }
                    }
                }

                // ── What comes after either of them
                RowLayout {
                    id: afterRow
                    visible: !!root.line || !!root.cell && root.cell.kind !== "leave"
                    readonly property var of: root.cell || root.line
                    function commit(field, value) {
                        if (root.cell) cueGridModel.setCell(root.selTrack, root.selRow, field, value);
                        else cueGridModel.setRow(root.selRow, field, value);
                    }
                    FieldLabel { text: "Then" }
                    PhEditableOptionsField {
                        objectName: "then"
                        value: afterRow.of ? afterRow.of.then : ""
                        options: root.thenWords.concat(root.rowNames)
                        labels: root.thenLabels.concat(root.rowNames)
                        syncKey: afterRow.of
                        onCommit: function (value) { afterRow.commit("then", value); }
                    }
                }
                RowLayout {
                    visible: afterRow.visible && !!afterRow.of && afterRow.of.then !== ""
                    FieldLabel { text: "After" }
                    PhEditableOptionsField {
                        objectName: "after"
                        value: afterRow.of ? afterRow.of.after : ""
                        options: root.afterValues
                        labels: root.afterLabels
                        syncKey: afterRow.of
                        onCommit: function (value) { afterRow.commit("after", value); }
                    }
                }
                PhLabel {
                    Layout.fillWidth: true
                    visible: afterRow.visible
                    wrapMode: Text.WordWrap
                    color: theme.color.textSubtle
                    font.pixelSize: theme.font.size.small
                    text: afterRow.of && afterRow.of.then !== "" && afterRow.of.after === ""
                          ? "Goes on when it is over; what loops never is."
                          : "One of several by chance: next:3, any"
                }

                // ── A track
                RowLayout {
                    visible: !!root.column
                    FieldLabel { text: "Track" }
                    EntryField {
                        objectName: "trackName"
                        shown: root.column ? root.column.name : ""
                        onCommit: function (typed) { cueGridModel.setTrack(root.selTrack, "name", typed); }
                    }
                }
                RowLayout {
                    visible: !!root.column
                    FieldLabel { text: "Quantize" }
                    PhEditableOptionsField {
                        objectName: "trackQuantize"
                        value: root.column ? root.column.quantize : ""
                        options: ["", "none"].concat(root.valuesOf(cueGridModel.quantizeOptions).filter(function (v) { return v !== ""; }))
                        labels: ["as the grid", "at once"].concat(root.valuesOf(cueGridModel.quantizeOptions).filter(function (v) { return v !== ""; }))
                        syncKey: root.column
                        onCommit: function (value) { cueGridModel.setTrack(root.selTrack, "quantize", value); }
                    }
                }

                // ── What is done with it
                Flow {
                    Layout.fillWidth: true
                    Layout.topMargin: 6
                    spacing: 4
                    visible: !!root.line || !!root.column || !!root.cell && root.cell.kind !== "leave"
                    PhButton {
                        objectName: "before"
                        visible: !root.cell
                        text: root.line ? "Up" : "Left"
                        enabled: root.line ? root.selRow > 0 : root.selTrack > 0
                        onClicked: root.shiftChosen(-1)
                    }
                    PhButton {
                        objectName: "behind"
                        visible: !root.cell
                        text: root.line ? "Down" : "Right"
                        enabled: root.line ? root.selRow < root.rows.length - 1 : root.selTrack < root.tracks.length - 1
                        onClicked: root.shiftChosen(1)
                    }
                    PhButton {
                        objectName: "duplicate"
                        visible: !!root.line
                        text: "Duplicate"
                        onClicked: root.choose(-1, cueGridModel.duplicateRow(root.selRow))
                    }
                    PhButton {
                        objectName: "remove"
                        text: root.cell ? "Clear" : "Remove"
                        onClicked: {
                            if (root.cell) cueGridModel.clearCell(root.selTrack, root.selRow);
                            else if (root.line) cueGridModel.removeRow(root.selRow);
                            else cueGridModel.removeTrack(root.selTrack);
                        }
                    }
                }
            }
        }
    }
    function shiftChosen(by) {
        if (line) { cueGridModel.moveRow(selRow, selRow + by); choose(-1, selRow + by); }
        else if (column) { cueGridModel.moveTrack(selTrack, selTrack + by); choose(selTrack + by, -1); }
    }

    PhLabel {
        objectName: "none"
        anchors.centerIn: parent
        visible: !cueGridModel.hasGrid
        color: theme.color.textSubtle
        text: "Choose a Cue Grid in the asset browser, or make one there"
    }
}
