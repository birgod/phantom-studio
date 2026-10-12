import QtQuick

// The label column a panel's rows share: as wide as the longest label, within
// [minimumWidth, availableWidth * maximumRatio]. Rows report their labels and
// all take the same width, so the values line up; what still does not fit is
// elided and reads in full from the label's tooltip.
//
// A fixed width cut a third of the engine's labels; a pure ratio wastes the
// panel when every label is short and still cuts when it is narrow.
//
// A resizable column can be dragged by the edge of any label
// (PhLabelColumnHandle). The width chosen is kept as a fraction of the panel,
// so it follows the panel when that is resized; double-clicking the edge
// returns to fitting the labels. The column does not store the choice itself:
// it asks for it (ratioChosen) and the owner, which persists it, sets
// chosenRatio back.
//
//   readonly property PhLabelColumn labels: PhLabelColumn {
//       availableWidth: content.width
//       resizable: true
//       chosenRatio: model.labelRatio
//       onRatioChosen: ratio => model.labelRatio = ratio
//   }
//   PropertyField { labelColumn: root.labels }
QtObject {
    id: column

    property real availableWidth: 0
    property real minimumWidth: 60
    property real maximumRatio: 0.4

    property bool resizable: false
    // The width dragged to, as a fraction of availableWidth. Negative: fit the
    // labels.
    property real chosenRatio: -1
    // How far a drag may take it: never past this share of the panel, and
    // never so far that the values have less than minimumValueWidth -- room
    // for a four-channel vector, whose channels have no width of their own.
    property real maximumChosenRatio: 0.8
    property real minimumValueWidth: 200
    signal ratioChosen(real ratio)

    // The longest label a row reported.
    readonly property real widest: _widest
    readonly property real width: Math.round(Math.max(minimumWidth,
        chosenRatio >= 0 ? Math.min(chosenRatio * availableWidth, _dragLimit)
                         : Math.min(_widest, availableWidth * maximumRatio)))
    readonly property real _dragLimit: Math.min(availableWidth * maximumChosenRatio,
                                                availableWidth - minimumValueWidth)

    // Drag the edge to this many pixels.
    function resizeTo(pixels) {
        if (!resizable || availableWidth <= 0)
            return
        var clamped = Math.max(minimumWidth, Math.min(pixels, _dragLimit))
        ratioChosen(clamped / availableWidth)
    }
    function fitLabels() {
        if (resizable)
            ratioChosen(-1)
    }

    // A row reports its label's natural width, 0 while it is hidden.
    function report(row, labelWidth) {
        _reports.set(row, labelWidth)
        _update()
    }
    function forget(row) {
        if (_reports.delete(row))
            _update()
    }

    property real _widest: 0
    property var _reports: new Map()
    function _update() {
        var most = 0
        _reports.forEach(value => { if (value > most) most = value })
        _widest = most
    }
}
