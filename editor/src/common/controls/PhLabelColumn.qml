import QtQuick

// The label column a panel's rows share: as wide as the longest label, within
// [minimumWidth, availableWidth * maximumRatio]. Rows report their labels and
// all take the same width, so the values line up; what still does not fit is
// elided and reads in full from the label's tooltip.
//
// A fixed width cut a third of the engine's labels; a pure ratio wastes the
// panel when every label is short and still cuts when it is narrow.
//
//   readonly property PhLabelColumn labels: PhLabelColumn {
//       availableWidth: content.width
//   }
//   PropertyField { labelColumn: root.labels }
QtObject {
    id: column

    property real availableWidth: 0
    property real minimumWidth: 60
    property real maximumRatio: 0.4

    // The longest label a row reported.
    readonly property real widest: _widest
    readonly property real width: Math.round(
        Math.max(minimumWidth, Math.min(_widest, availableWidth * maximumRatio)))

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
