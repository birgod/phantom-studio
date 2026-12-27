import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Phantom
import PhantomEditor

// A text with holes (PhMeta::TextTemplate): "Hello {{order.name}}". Typing
// "{{", or the + button, lists the values there are before the node with what
// they had last; choosing one writes the hole and wires it. Below: what each
// hole takes and the text as it would go out.
ColumnLayout {
    id: root

    // The value as the model has it.
    property string text: ""
    property string name: ""
    property var holes: null // PhPropertyModel
    property bool isMultiline: false
    property var revisionKey: 0

    signal commit(string text)

    // The text last shown or sent. One that still says this has nothing of
    // the person's in it, so it follows the model even while it has the focus
    // (an undo, an agent).
    property string known: ""
    property var told: ({})
    property real toldAt: -1
    property var candidates: []
    property int pickStart: -1
    property bool isByButton: false // not by "{{"
    property string query: ""
    property int currentIndex: 0

    readonly property var toldHoles: told.holes ?? []
    readonly property bool isPicking: pickStart >= 0
    readonly property var matches: {
        if (!isPicking)
            return []
        const words = query.toLowerCase().split(/[\s.]+/).filter(w => w !== "")
        const found = candidates.filter(c => {
            const all = (c.label + " " + c.hole).toLowerCase()
            return words.every(w => all.includes(w))
        })
        // The one nearest to what was typed, not one deep inside another.
        if (words.length > 0)
            found.sort((a, b) => a.path.length - b.path.length)
        return found.slice(0, 100).map(c => ({
            display: c.label, detail: c.value, port: c.port, path: c.path
        }))
    }

    spacing: 3

    function finish() {
        if (area.text === known)
            return
        known = area.text
        commit(area.text)
    }

    function describe() {
        if (!holes || !area.text.includes("{{")) {
            told = ({})
            return
        }
        toldAt = holes.runsRevision()
        holes.describeHoles(name, area.text)
    }

    function startPicking(start) {
        candidates = holes ? holes.holeCandidates(area.text) : []
        currentIndex = 0
        pickStart = start
    }

    function stopPicking() {
        pickStart = -1
        query = ""
    }

    // Follows the cursor: the hole being written, from its "{{".
    function followCursor() {
        if (!area.activeFocus)
            return
        const before = area.text.slice(0, area.cursorPosition)
        const open = before.lastIndexOf("{{")
        const isOpen = open >= 0 && !/[}\n]/.test(before.slice(open))
                // In a finished hole only once it is typed in.
                && !/^[^{}\n]*\}\}/.test(area.text.slice(area.cursorPosition))
        if (isOpen && pickStart !== open) {
            startPicking(open)
            isByButton = false
        } else if (!isOpen && (!isPicking || !isByButton || before.length < pickStart
                               || before.slice(pickStart).includes("\n"))) {
            stopPicking()
            return
        }
        const typed = before.slice(isOpen ? open + 2 : pickStart)
        if (typed !== query) {
            query = typed
            currentIndex = 0
        }
    }

    function choose(item) {
        const end = Math.max(pickStart, area.cursorPosition)
        const now = holes.insertHole(name, area.text, pickStart, end, item.port,
                                     item.path)
        stopPicking()
        if (now.text === undefined)
            return
        known = now.text
        area.text = now.text
        area.forceActiveFocus()
        area.cursorPosition = now.cursor
        describe()
    }

    onTextChanged: {
        if (!area.activeFocus || area.text === known) {
            const cursor = area.cursorPosition
            known = text
            area.text = text
            area.cursorPosition = Math.min(cursor, area.length)
        }
        describe()
    }
    onRevisionKeyChanged: describe()
    Component.onCompleted: { known = text; area.text = text; describe() }

    Connections {
        target: root.holes
        function onHolesDescribed(name, told) {
            if (name === root.name && area.text.includes("{{"))
                root.told = told
        }
    }

    Timer {
        interval: 250
        repeat: true
        running: root.visible && root.toldHoles.length > 0
        onTriggered: if (root.told.isLive || root.holes.runsRevision() !== root.toldAt)
                         root.describe()
    }

    Rectangle {
        id: box
        Layout.fillWidth: true
        implicitHeight: Math.max(root.isMultiline ? 52 : 24,
                                 Math.min(260, area.implicitHeight + 2))
        color: theme.color.field.backgroundFlat
        radius: theme.metric.radiusSmall
        border.width: 1
        border.color: area.activeFocus ? theme.color.focusRing : "transparent"

        Flickable {
            anchors.fill: parent
            anchors.margins: 1
            anchors.rightMargin: 22
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: PhScrollBar {}

            TextArea.flickable: PhTextArea {
                id: area
                selectByMouse: true
                textFormat: TextEdit.PlainText
                wrapMode: TextEdit.Wrap
                color: theme.color.text
                selectionColor: theme.color.selection
                selectedTextColor: theme.color.selectionText
                font.pixelSize: theme.font.size.small
                leftPadding: 3
                rightPadding: 3
                topPadding: 4
                bottomPadding: 4
                background: Item {}

                onTextChanged: { root.followCursor(); if (activeFocus) settled.restart() }
                onCursorPositionChanged: root.followCursor()
                onActiveFocusChanged: if (!activeFocus) {
                    root.stopPicking()
                    root.finish()
                }
                Keys.onPressed: event => {
                    const isEnter = event.key === Qt.Key_Return
                                  || event.key === Qt.Key_Enter
                    if (root.matches.length > 0) {
                        const count = root.matches.length
                        if (event.key === Qt.Key_Down)
                            root.currentIndex = (root.currentIndex + 1) % count
                        else if (event.key === Qt.Key_Up)
                            root.currentIndex = (root.currentIndex + count - 1) % count
                        else if (isEnter || event.key === Qt.Key_Tab)
                            root.choose(root.matches[root.currentIndex])
                        else if (event.key === Qt.Key_Escape)
                            root.stopPicking()
                        else
                            return
                        event.accepted = true
                        return
                    }
                    if (isEnter && (!root.isMultiline
                                    || (event.modifiers & Qt.ControlModifier))) {
                        root.finish()
                        focus = false
                        event.accepted = true
                    } else if (event.key === Qt.Key_Escape) {
                        text = root.known
                        focus = false
                        event.accepted = true
                    }
                }
                onPressed: event => {
                    if (event.button === Qt.RightButton)
                        editor.showEditMenu(area)
                }

                PhHoleHighlighter {
                    textDocument: area.textDocument
                    color: theme.color.syntax.value
                    missingColor: theme.color.error
                    missing: root.toldHoles.filter(h => h.state === "missing"
                                                         || h.state === "unwired")
                                            .map(h => h.hole)
                }
            }
        }

        // The chips wait for a pause in the typing.
        Timer { id: settled; interval: 200; onTriggered: root.describe() }

        PhToolButton {
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: 2
            width: 20
            height: 20
            iconName: "plus"
            icon.width: 12; icon.height: 12; padding: 0
            focusPolicy: Qt.NoFocus
            onClicked: {
                if (root.isPicking) {
                    root.stopPicking()
                    return
                }
                const at = area.activeFocus ? area.cursorPosition : area.length
                area.forceActiveFocus()
                area.cursorPosition = at
                root.startPicking(at)
                root.isByButton = true
            }
            PhToolTip { text: qsTr("Insert a value from a node before this one") }
        }

        Popup {
            id: picker
            // Under the field, or over it near the bottom of the panel.
            y: parent.height + 2
            // As wide as the panel: a value is named by where it comes from.
            x: parent.width - width
            width: Math.max(parent.width, root.Window.width - 16)
            // The list's own height is not known before it is shown.
            height: Math.min(260, root.matches.length * 38 + 8)
            padding: 0
            margins: 4
            focus: false
            closePolicy: Popup.NoAutoClose
            visible: root.isPicking && root.matches.length > 0
            background: Item {}
            contentItem: PhCompletionPopup {
                visible: true
                items: root.matches
                displayElide: Text.ElideMiddle
                currentIndex: root.currentIndex
                applyCompletion: item => root.choose(item)
                moveCurrentIndex: index => root.currentIndex = index
            }
        }
    }

    Text {
        Layout.fillWidth: true
        visible: root.isPicking && root.candidates.length === 0
        text: qsTr("No node here has a value for it yet.")
        color: theme.color.textFaint
        font.pixelSize: theme.font.size.small
        wrapMode: Text.Wrap
    }

    // What each hole takes: where from, and what that had last.
    Flow {
        Layout.fillWidth: true
        visible: root.toldHoles.length > 0
        spacing: 3

        Repeater {
            model: root.toldHoles
            delegate: Rectangle {
                id: chip
                required property var modelData
                readonly property bool isBroken: modelData.state === "missing"
                                               || modelData.state === "unwired"
                readonly property string note:
                    modelData.state === "missing" ? qsTr("not in the last value")
                    : modelData.state === "unwired" ? qsTr("not wired")
                    : modelData.state === "unknown" ? qsTr("has not run")
                    : modelData.value
                width: Math.min(parent.width, line.implicitWidth + 12)
                clip: true
                height: 18
                radius: 3
                color: theme.color.field.backgroundFlat
                border.width: 1
                border.color: isBroken ? theme.color.error : theme.color.borderSubtle

                RowLayout {
                    id: line
                    anchors.fill: parent
                    anchors.leftMargin: 6
                    anchors.rightMargin: 6
                    spacing: 6
                    Text {
                        Layout.maximumWidth: chip.parent.width * 0.62
                        text: chip.modelData.source || chip.modelData.hole
                        color: chip.isBroken ? theme.color.error : theme.color.syntax.value
                        font.pixelSize: theme.font.size.small
                        elide: Text.ElideLeft
                    }
                    Text {
                        Layout.fillWidth: true
                        text: String(chip.note).replace(/\s*\n\s*/g, " ")
                        color: chip.isBroken ? theme.color.error : theme.color.textFaint
                        font.pixelSize: theme.font.size.small
                        maximumLineCount: 1
                        elide: Text.ElideRight
                    }
                }
                PhToolTip {
                    text: "{{" + chip.modelData.hole + "}}"
                          + (chip.modelData.source ? "  " + chip.modelData.source : "")
                          + "\n" + chip.note
                }
            }
        }
    }

    Text {
        Layout.fillWidth: true
        visible: root.toldHoles.some(h => h.state === "ok")
        text: root.told.filled ?? ""
        textFormat: Text.PlainText
        color: theme.color.textFaint
        font.pixelSize: theme.font.size.small
        wrapMode: Text.Wrap
        maximumLineCount: 8
        elide: Text.ElideRight
    }
}
