import QtQuick
import QtQuick.Layouts
import Phantom 1.0

// A text that may go by its phrases (the "phrases" widget): the field
// it is typed in and, below, how it is parted. A click between two letters
// parts them, and one on the line between two phrases puts them together.
//
// What is corrected is in the text as characters that are not to be seen; the
// field above leaves them out, where the cursor would stop at them.
ColumnLayout {
    id: root

    property string text: ""
    property string placeholderText: ""
    // Something moves its phrases, or it is wrapped at them. They are shown as
    // well while any was corrected, as that is in the text whatever uses it.
    property bool isMoved: false
    signal commit(string text)

    // What it is with what is being typed, which is not in the model yet.
    readonly property string current: edits.retyped(text, area.current)
    readonly property bool isCorrected: edits.isCorrected(current)
    // More than that is no title.
    readonly property int most: 400
    readonly property bool isShown: (isMoved || isCorrected) && area.current.trim() !== ""

    spacing: theme.metric.spacingTiny

    PhPhraseEdits { id: edits }
    FontMetrics { id: metrics; font.pixelSize: theme.font.size.normal }

    PhTextAreaField {
        id: area
        objectName: "phrasesText"
        Layout.fillWidth: true
        text: edits.plain(root.text)
        placeholderText: root.placeholderText
        onCommit: t => root.commit(edits.retyped(root.text, t))
    }

    Loader {
        Layout.fillWidth: true
        active: root.isShown
        visible: active
        sourceComponent: strip
    }

    Component { id: strip
        ColumnLayout {
            spacing: 3

            RowLayout {
                Layout.fillWidth: true
                PhLabel {
                    Layout.fillWidth: true
                    text: qsTr("Phrases")
                    color: theme.color.textFaint
                    font.pixelSize: theme.font.size.small
                    elide: Text.ElideRight
                    PhToolTip {
                        text: qsTr("What moves as one piece. Click between two letters to part them, "
                                   + "and the line between two phrases to put them together.")
                    }
                }
                PhLabel {
                    objectName: "phrasesAutomatic"
                    visible: root.isCorrected
                    text: qsTr("Automatic")
                    color: automatic.containsMouse ? theme.color.accent : theme.color.textMuted
                    font.pixelSize: theme.font.size.small
                    MouseArea {
                        id: automatic
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: root.commit(edits.plain(root.current))
                    }
                    PhToolTip { text: qsTr("Undo what was parted and put together by hand") }
                }
            }

            Repeater {
                model: edits.lines(root.current, root.most)
                delegate: Flow {
                    id: line
                    required property var modelData
                    Layout.fillWidth: true
                    visible: modelData.length > 0
                    spacing: 0
                    Repeater {
                        model: line.modelData
                        delegate: phrase
                    }
                }
            }
            PhLabel {
                visible: Array.from(area.current).length > root.most
                text: qsTr("Only its beginning is shown.")
                color: theme.color.textFaint
                font.pixelSize: theme.font.size.small
            }
        }
    }

    Component { id: phrase
        Row {
            id: chip
            required property var modelData
            readonly property var letters: modelData.letters
            readonly property real widest: Math.max(40, (parent?.width ?? 0) - gap.width)
            function widthOf(letter) { return Math.ceil(metrics.advanceWidth(letter.text)) + 2 }

            bottomPadding: 3

            // What parts it from the one before.
            Item {
                id: gap
                objectName: "phraseGap"
                readonly property string kind: chip.modelData.gap
                readonly property bool isJoinable: kind === "told" || kind === "cut"
                width: kind === "" ? 0 : 11
                height: 22
                Rectangle {
                    visible: gap.isJoinable
                    anchors.centerIn: parent
                    width: gapMouse.containsMouse || gap.kind === "cut" ? 2 : 1
                    height: 16
                    color: gapMouse.containsMouse ? theme.color.accentHover
                         : gap.kind === "cut" ? theme.color.accent : theme.color.textFaint
                }
                MouseArea {
                    id: gapMouse
                    anchors.fill: parent
                    enabled: gap.isJoinable
                    hoverEnabled: enabled
                    cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                    onClicked: root.commit(edits.toggled(root.current, chip.letters[0].at))
                }
                PhToolTip {
                    when: gap.isJoinable
                    text: gap.kind === "cut" ? qsTr("Parted by hand. Click to put together")
                                             : qsTr("Click to put together")
                }
            }

            Rectangle {
                id: body
                objectName: "phrase"
                readonly property string text: chip.letters.map(l => l.text).join("")
                // The letter a click parts from the one before; 0 is none.
                property int parting: 0

                width: Math.min(chip.widest,
                                chip.letters.reduce((sum, l) => sum + chip.widthOf(l), 0) + 8)
                height: cells.height
                radius: theme.metric.radiusSmall
                color: theme.color.field.backgroundFlat

                Flow {
                    id: cells
                    x: 4
                    width: parent.width - 8
                    Repeater {
                        id: each
                        model: chip.letters
                        delegate: Item {
                            id: cell
                            required property int index
                            required property var modelData
                            width: chip.widthOf(modelData)
                            height: 22
                            PhLabel {
                                anchors.centerIn: parent
                                text: cell.modelData.text
                                textFormat: Text.PlainText
                                color: theme.color.text
                                font.pixelSize: theme.font.size.normal
                            }
                            // Put together by hand with the one before.
                            Rectangle {
                                visible: cell.modelData.isJoined
                                x: -4; y: parent.height - 4
                                width: 8; height: 2
                                color: theme.color.accent
                            }
                            Rectangle {
                                visible: body.parting === cell.index && cell.index > 0
                                x: -1; y: 2
                                width: 2; height: parent.height - 4
                                color: theme.color.accentHover
                            }
                        }
                    }
                }
                MouseArea {
                    anchors.fill: parent
                    enabled: chip.letters.length > 1
                    hoverEnabled: enabled
                    cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                    // The nearest place between two letters.
                    function partingAt(x, y) {
                        var nearest = 0, least = Infinity
                        for (var i = 1; i < each.count; ++i) {
                            var item = each.itemAt(i)
                            if (!item || y < item.y || y >= item.y + item.height) continue
                            var away = Math.abs(x - cells.x - item.x)
                            if (away < least) { least = away; nearest = i }
                        }
                        return nearest
                    }
                    onPositionChanged: event => body.parting = partingAt(event.x, event.y)
                    onExited: body.parting = 0
                    onClicked: event => {
                        var i = partingAt(event.x, event.y)
                        if (i > 0) root.commit(edits.toggled(root.current, chip.letters[i].at))
                    }
                }
            }
        }
    }
}
