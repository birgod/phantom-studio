import QtQuick
import QtQuick.Layouts
import Phantom 1.0

// An equaliser (FilterCurve) edited on the curve it makes: drag a filter,
// double-click to add one, Delete to take one away, and the chosen one's
// numbers below. Up and down is its gain, or how much a low or a high pass
// rises before its corner; with Alt it is how narrow it is.
//
// Every edit commits all the filters. The model holds still during a gesture,
// so what is drawn is the field's own copy until the model answers.
ColumnLayout {
    id: root

    property var bands: []
    property var syncKey: null
    property var forceSyncKey: null
    signal commit(var bands)
    signal editBegin()
    signal editEnd()

    property var shown: []
    property int selected: -1
    // Counts the choices made: what the fields below start over on.
    property int choice: 0
    readonly property var selectedBand: shown[selected] ?? null
    readonly property int most: 12
    readonly property var types: ["LowPass", "HighPass", "BandPass", "Notch",
                                  "AllPass", "Peak", "LowShelf", "HighShelf"]
    readonly property var typeNames: [qsTr("Low Pass"), qsTr("High Pass"),
        qsTr("Band Pass"), qsTr("Notch"), qsTr("All Pass"), qsTr("Peak"),
        qsTr("Low Shelf"), qsTr("High Shelf")]
    readonly property var slopes: [12, 24, 36, 48]
    // How far up and down the plot goes, still while something is dragged.
    property real range: 18
    readonly property real lowest: 20
    readonly property real highest: 20000

    spacing: theme.metric.spacingTiny
    onBandsChanged: sync()
    onSyncKeyChanged: sync()
    onForceSyncKeyChanged: { choose(-1); sync() }
    Component.onCompleted: sync()

    PhFilterResponse { id: response }

    function choose(index) {
        selected = index
        ++choice
    }
    function sync() {
        if (area.grabbed) return
        shown = Array.from(bands ?? [])
        if (selected >= shown.length) selected = shown.length - 1
        fit()
    }
    function fit() {
        var most = 0
        for (var band of shown) most = Math.max(most, Math.abs(levelOf(band)))
        range = most <= 15 ? 18 : most <= 27 ? 30 : 66
    }
    function hasGain(band) {
        return band.type === "Peak" || band.type === "LowShelf" || band.type === "HighShelf"
    }
    function hasCorner(band) { return band.type === "LowPass" || band.type === "HighPass" }
    // Where on the plot a filter is held: at its gain, or at what a pass has
    // at its corner.
    function levelOf(band) {
        return hasGain(band) ? band.gain
             : hasCorner(band) ? 20 * Math.log(band.q) / Math.LN10 : 0
    }

    // One filter changed (or, past the last, added) and all of them sent.
    function put(index, change) {
        var band = Object.assign({ type: "Peak", frequency: 1000, gain: 0, q: 1,
                                   slope: 12, enabled: true }, shown[index] ?? {}, change)
        band.frequency = Math.max(10, Math.min(24000, band.frequency))
        band.gain = Math.max(-60, Math.min(60, band.gain))
        band.q = Math.max(0.05, Math.min(100, band.q))
        var made = shown.slice()
        made[index] = band
        shown = made
        selected = index
        root.commit(shown)
    }
    function setType(type) {
        // Flat up to the corner, to begin with, where there is one; and a
        // shelf with no bump.
        var change = { type: type }
        if (type !== "Peak" && selectedBand.type === "Peak") change.q = 0.707
        if (type === "Peak" && selectedBand.type !== "Peak") change.q = 1
        put(selected, change)
        fit()
    }
    function add() {
        if (shown.length >= most) return
        root.editBegin()
        put(shown.length, { frequency: 1000 })
        root.editEnd()
        ++choice
    }
    function removeSelected() {
        if (!selectedBand) return
        shown = shown.filter(function(band, i) { return i !== selected })
        choose(Math.min(selected, shown.length - 1))
        root.editBegin()
        root.commit(shown)
        root.editEnd()
        fit()
    }

    Rectangle {
        id: plot
        objectName: "filterPlot"
        Layout.fillWidth: true
        implicitHeight: 140
        color: theme.color.field.backgroundFlat
        radius: theme.metric.radiusSmall
        border.width: activeFocus ? 1 : 0
        border.color: theme.color.focusRing
        activeFocusOnTab: true
        property bool clearFocusOnOutsidePress: true

        function xOf(hz) {
            return Math.log(hz / root.lowest) / Math.log(root.highest / root.lowest) * width
        }
        function yOf(decibels) { return (0.5 - decibels / root.range / 2) * height }
        function frequencyAt(x) {
            return root.lowest * Math.pow(root.highest / root.lowest, x / width)
        }
        function levelAt(y) { return (0.5 - y / height) * 2 * root.range }
        // One that is beyond the plot waits at its edge.
        function handleX(band) { return Math.max(4, Math.min(width - 4, xOf(band.frequency))) }
        function handleY(band) {
            return Math.max(4, Math.min(height - 4, yOf(root.levelOf(band))))
        }

        Keys.onShortcutOverride: event => {
            event.accepted = event.key === Qt.Key_Delete || event.key === Qt.Key_Backspace
        }
        Keys.onPressed: event => {
            if (event.key !== Qt.Key_Delete && event.key !== Qt.Key_Backspace) return
            event.accepted = true
            root.removeSelected()
        }

        Canvas {
            anchors.fill: parent
            readonly property var inputs: [root.shown, root.selected, root.range, theme.color.accent]
            onInputsChanged: requestPaint()
            onWidthChanged: requestPaint()
            onPaint: {
                var ctx = getContext("2d")
                ctx.reset()
                ctx.font = "9px sans-serif"
                ctx.lineWidth = 1
                // The lines it is read against: decades, and even decibels.
                ctx.strokeStyle = theme.color.timeline.gridStrong
                ctx.fillStyle = theme.color.textFaint
                for (var decade = 10; decade < root.highest; decade *= 10)
                    for (var digit = 1; digit < 10; ++digit) {
                        var x = Math.round(plot.xOf(decade * digit)) + 0.5
                        if (x < 1 || x > width - 1) continue
                        ctx.globalAlpha = digit === 1 ? 0.8 : 0.25
                        ctx.beginPath(); ctx.moveTo(x, 0); ctx.lineTo(x, height); ctx.stroke()
                        if (digit !== 1) continue
                        ctx.globalAlpha = 1
                        ctx.fillText(decade >= 1000 ? decade / 1000 + "k" : decade, x + 3, height - 3)
                    }
                var spacing = root.range <= 18 ? 6 : root.range <= 30 ? 12 : 24
                for (var level = -Math.floor(root.range / spacing) * spacing;
                     level <= root.range; level += spacing) {
                    var y = Math.round(plot.yOf(level)) + 0.5
                    ctx.globalAlpha = level === 0 ? 1 : 0.4
                    ctx.beginPath(); ctx.moveTo(0, y); ctx.lineTo(width, y); ctx.stroke()
                    ctx.globalAlpha = 1
                    if (y > 12 && y < height - 14)
                        ctx.fillText(level > 0 ? "+" + level : level, 3, y - 2)
                }

                function draw(bands) {
                    var count = Math.max(2, Math.ceil(width) + 1)
                    var levels = response.decibels(bands, root.lowest, root.highest, count)
                    ctx.beginPath()
                    for (var i = 0; i < levels.length; ++i) {
                        // What is far below stays just out of the picture.
                        var at = Math.max(-10, Math.min(height + 10, plot.yOf(levels[i])))
                        var over = i / (count - 1) * width
                        if (i === 0) ctx.moveTo(over, at); else ctx.lineTo(over, at)
                    }
                }
                // The chosen one by itself, behind what all of them make.
                if (root.selectedBand && root.shown.length > 1) {
                    draw([Object.assign({}, root.selectedBand, { enabled: true })])
                    ctx.strokeStyle = theme.color.textMuted
                    ctx.globalAlpha = 0.6
                    ctx.stroke()
                    ctx.globalAlpha = 1
                }
                draw(root.shown)
                ctx.strokeStyle = theme.color.accent
                ctx.lineWidth = 1.5
                ctx.stroke()

                for (var i = 0; i < root.shown.length; ++i) {
                    var band = root.shown[i]
                    var chosen = i === root.selected
                    ctx.beginPath()
                    ctx.arc(plot.handleX(band), plot.handleY(band), chosen ? 5 : 4, 0, 2 * Math.PI)
                    ctx.fillStyle = ctx.strokeStyle = chosen ? theme.color.text : theme.color.accent
                    // Off: an empty one.
                    if (band.enabled) ctx.fill(); else ctx.stroke()
                }
            }
        }
        MouseArea {
            id: area
            objectName: "filterArea"
            anchors.fill: parent
            preventStealing: true
            property bool grabbed: false
            property bool editing: false
            property point start
            property var before: null

            function begin() {
                if (editing) return
                editing = true
                root.editBegin()
            }
            function finish() {
                grabbed = false
                if (!editing) return
                editing = false
                root.editEnd()
                root.fit()
            }
            cursorShape: grabbed ? Qt.ClosedHandCursor : Qt.CrossCursor
            onPressed: mouse => {
                plot.forceActiveFocus()
                var best = -1, distance = 10
                for (var i = 0; i < root.shown.length; ++i) {
                    var away = Math.hypot(plot.handleX(root.shown[i]) - mouse.x,
                                          plot.handleY(root.shown[i]) - mouse.y)
                    // Of two at one place the one that is chosen already.
                    if (away < distance || (away === distance && i === root.selected)) {
                        best = i
                        distance = away
                    }
                }
                start = Qt.point(mouse.x, mouse.y)
                grabbed = best >= 0
                if (!grabbed) return
                root.choose(best)
                before = root.selectedBand
            }
            onDoubleClicked: mouse => {
                if (grabbed || root.shown.length >= root.most) return
                begin()
                ++root.choice
                root.put(root.shown.length, { frequency: plot.frequencyAt(mouse.x),
                                              gain: plot.levelAt(mouse.y) })
                before = root.selectedBand
                start = Qt.point(mouse.x, mouse.y)
                grabbed = true
            }
            onPositionChanged: mouse => {
                if (!grabbed || !root.selectedBand) return
                if (!editing && Math.hypot(mouse.x - start.x, mouse.y - start.y) < 3) return
                begin()
                if (mouse.modifiers & Qt.AltModifier) {
                    root.put(root.selected, { q: before.q * Math.pow(2, (start.y - mouse.y) / 25) })
                    return
                }
                var change = { frequency: before.frequency * plot.frequencyAt(mouse.x)
                                          / plot.frequencyAt(start.x) }
                var level = root.levelOf(before) + plot.levelAt(mouse.y) - plot.levelAt(start.y)
                if (root.hasGain(before)) change.gain = level
                else if (root.hasCorner(before)) change.q = Math.pow(10, level / 20)
                root.put(root.selected, change)
            }
            onReleased: finish()
            onCanceled: finish()
        }
        PhToolTip {
            visible: hover.hovered && !area.pressed
            text: qsTr("Drag a filter to move it, with Alt to make it narrower or wider. "
                       + "Double-click to add one, Delete to remove the chosen one.")
        }
        HoverHandler { id: hover }
    }
    RowLayout {
        Layout.fillWidth: true
        spacing: theme.metric.spacingSmall
        PhComboField {
            objectName: "filterType"
            Layout.fillWidth: true
            Layout.minimumWidth: 80
            enabled: root.selectedBand !== null
            opacity: enabled ? 1 : 0.4
            labelWidth: 0
            model: root.typeNames
            currentIndex: root.types.indexOf(root.selectedBand?.type ?? "")
            onActivated: i => root.setType(root.types[i])
            onEditBegin: root.editBegin()
            onEditEnd: root.editEnd()
        }
        PhComboField {
            objectName: "filterSlope"
            visible: root.selectedBand !== null && root.hasCorner(root.selectedBand)
            Layout.fillWidth: false
            Layout.preferredWidth: 92
            labelWidth: 0
            model: root.slopes.map(function(slope) { return qsTr("%1 dB/oct").arg(slope) })
            currentIndex: root.slopes.indexOf(root.selectedBand?.slope ?? 12)
            onActivated: i => root.put(root.selected, { slope: root.slopes[i] })
            onEditBegin: root.editBegin()
            onEditEnd: root.editEnd()
        }
        PhBoolField {
            objectName: "filterEnabled"
            enabled: root.selectedBand !== null
            opacity: enabled ? 1 : 0.4
            checked: root.selectedBand?.enabled ?? false
            onToggled: {
                var on = checked
                root.editBegin()
                root.put(root.selected, { enabled: on })
                root.editEnd()
                checked = Qt.binding(function() { return root.selectedBand?.enabled ?? false })
            }
            PhToolTip { text: qsTr("Whether the chosen filter is heard") }
        }
        PhToolButton { iconName: "plus"; toolTip: qsTr("Add a filter")
                       enabled: root.shown.length < root.most; onClicked: root.add() }
        PhToolButton { iconName: "minus"; toolTip: qsTr("Remove the chosen filter (Delete)")
                       enabled: root.selectedBand !== null; onClicked: root.removeSelected() }
    }
    RowLayout {
        Layout.fillWidth: true
        spacing: theme.metric.spacingSmall
        // Always there: appearing with a choice would move the plot from under
        // the cursor that made it.
        enabled: root.selectedBand !== null
        opacity: enabled ? 1 : 0.4
        PhFloatField {
            label: qsTr("Hz"); labelWidth: 16
            Layout.preferredWidth: 1
            decimals: 0; step: Math.max(1, (root.selectedBand?.frequency ?? 1000) / 100)
            min: 10; max: 24000
            mixed: root.selectedBand === null
            value: root.selectedBand?.frequency ?? 0
            forceSyncKey: root.choice
            onCommit: v => root.put(root.selected, { frequency: v })
            onEditBegin: root.editBegin()
            onEditEnd: root.editEnd()
        }
        PhFloatField {
            label: qsTr("dB"); labelWidth: 16
            Layout.preferredWidth: 1
            decimals: 1; step: 0.1
            min: -60; max: 60
            enabled: root.selectedBand !== null && root.hasGain(root.selectedBand)
            opacity: enabled ? 1 : 0.4
            mixed: root.selectedBand === null
            value: root.selectedBand?.gain ?? 0
            forceSyncKey: root.choice
            onCommit: v => root.put(root.selected, { gain: v })
            onEditBegin: root.editBegin()
            onEditEnd: { root.editEnd(); root.fit() }
        }
        PhFloatField {
            label: qsTr("Q"); labelWidth: 10
            Layout.preferredWidth: 1
            decimals: 2; step: 0.01
            min: 0.05; max: 100
            mixed: root.selectedBand === null
            value: root.selectedBand?.q ?? 0
            forceSyncKey: root.choice
            onCommit: v => root.put(root.selected, { q: v })
            onEditBegin: root.editBegin()
            onEditEnd: { root.editEnd(); root.fit() }
        }
    }
}
