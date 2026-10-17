import QtQuick

// A target for the editor's drag descriptor (editor.dragKey): the one way a
// panel takes something dragged in, so every target asks the same question at
// the same moments and shows the answer the same way.
//
//   available  an editor drag is under way that this zone would take: a faint
//              outline, before the cursor ever gets here
//   accept     hovered, and it would: tinted, `acceptText` saying what the
//              drop does
//   reject     hovered, and it would not: tinted red, `rejectText` saying so,
//              and the OS shows its no-drop cursor
//
// `accepts(descriptor, drag)` is the zone's whole policy. Answer it from the
// model (outlinerModel.canDropItem, sceneView.canDropItem, ...), which asks
// the engine's PhDropServer -- never from the descriptor's fields in QML, or a
// drag and a picker would disagree. `drag` is the event on enter and drop, and
// null when asked for `available`; only a zone reading more than the
// descriptor (another MIME key) needs it. Null `accepts` takes anything the
// keys let in.
//
// A zone laid over other targets (a whole panel over its fields) sets
// `passThrough`: what it would not take then goes on to the targets under it
// instead of being refused here.
DropArea {
    id: zone
    keys: [editor.dragKey]

    property var accepts: null
    property bool passThrough: false
    property string acceptText: ""
    property string acceptIcon: "plus"
    property string rejectText: qsTr("Can't drop this here")
    // Draw the frame and the label. Off for a zone that shows its state in its
    // own chrome (a field tinting its box) by reading `dropState`.
    property bool showOverlay: true
    // The `available` outline. Off where many zones sit side by side (tree
    // rows), which say it some other way.
    property bool showAvailable: true
    property real radius: 0
    property real borderWidth: 2
    // Tint the zone while it would take the drag. Off where the zone shows the
    // thing itself in place (a view's drop preview), which a tint would veil.
    property bool fillOnAccept: true

    // Hovered and taken on release. Handlers may accept with an action of
    // their own; the drop is accepted (the proposed action) before this runs.
    signal itemDropped(string descriptor, var drop)
    // While a drag it would take is over it: where it came in and each move
    // after, in the zone's coordinates, until it leaves or is let go of
    // somewhere it is not taken. A drop is itemDropped alone -- no end before
    // it -- so what was shown can become the real thing.
    signal hoverStarted(string descriptor, real x, real y)
    signal hoverMoved(real x, real y)
    signal hoverEnded()

    readonly property bool acceptable: containsDrag && _verdict
    readonly property bool rejecting: containsDrag && !_verdict
    readonly property bool available: enabled && !containsDrag
                                      && editor.activeDrag !== ""
                                      && keys.indexOf(editor.dragKey) >= 0
                                      && _takes(editor.activeDrag, null)
    // "", "available", "accept" or "reject".
    readonly property string dropState: acceptable ? "accept"
                                      : rejecting ? "reject"
                                      : available ? "available" : ""

    property bool _verdict: false

    function _takes(descriptor, drag) {
        return accepts === null || accepts(descriptor, drag) === true
    }

    onEntered: (drag) => {
        var descriptor = drag.getDataAsString(editor.dragKey)
        _verdict = _takes(descriptor, drag)
        if (_verdict)
            zone.hoverStarted(descriptor, drag.x, drag.y)
        else if (passThrough)
            drag.accepted = false
    }
    // Claimed to say no: every move is refused, which is what turns the cursor
    // into the no-drop one (and keeps the drop from being delivered at all).
    onPositionChanged: (drag) => {
        if (!_verdict)
            drag.accepted = false
        else
            zone.hoverMoved(drag.x, drag.y)
    }
    onExited: {
        if (_verdict)
            zone.hoverEnded()
        _verdict = false
    }
    onDropped: (drop) => {
        var descriptor = drop.getDataAsString(editor.dragKey)
        var hovering = _verdict
        var take = _verdict && _takes(descriptor, drop)
        _verdict = false
        if (!take) {
            if (hovering)
                zone.hoverEnded()
            return
        }
        drop.accept()
        zone.itemDropped(descriptor, drop)
    }

    Rectangle {
        anchors.fill: parent
        visible: zone.showOverlay
                 && (zone.containsDrag || (zone.showAvailable && zone.available))
        radius: zone.radius
        color: zone.acceptable ? (zone.fillOnAccept ? theme.color.drop.acceptFill : "transparent")
             : zone.rejecting ? theme.color.drop.rejectFill : "transparent"
        border.width: zone.containsDrag ? zone.borderWidth : 1
        border.color: zone.acceptable ? theme.color.drop.accept
                    : zone.rejecting ? theme.color.drop.reject
                    : theme.color.drop.available
    }

    // What the drop would do, or why it will not. Only where it fits: a tree
    // row says it with its tint alone.
    Rectangle {
        id: pill
        readonly property string text: zone.acceptable ? zone.acceptText : zone.rejectText
        readonly property color edge: zone.acceptable ? theme.color.drop.accept
                                                      : theme.color.drop.reject
        anchors.centerIn: parent
        visible: zone.showOverlay && zone.containsDrag && text.length > 0
                 && zone.width >= width + 16 && zone.height >= height + 16
        width: pillRow.implicitWidth + 24
        height: pillRow.implicitHeight + 12
        radius: height / 2
        color: theme.color.drop.label
        border.color: edge
        border.width: 1

        Row {
            id: pillRow
            anchors.centerIn: parent
            spacing: 6
            Image {
                anchors.verticalCenter: parent.verticalCenter
                width: 14; height: 14
                sourceSize.width: 14; sourceSize.height: 14
                smooth: true
                source: "image://phicon/" + (zone.acceptable ? zone.acceptIcon : "circle-x")
                        + "?color=" + encodeURIComponent(pill.edge.toString())
            }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: pill.text
                color: theme.color.drop.labelText
                font.pixelSize: theme.font.size.medium
                font.bold: true
            }
        }
    }
}
