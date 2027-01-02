import QtQuick
import QtQuick.Controls
import PhantomEditor

// Over a Scene Flow: the state that is on, and where it goes; what reaches the
// outputs; and inside a state, the pictures its scenes take from each other
// without a wire, to be made into wires.
Column {
    id: root

    // A PhSceneFlowView.
    property var view: null
    readonly property var now: view ? view.now : ({})
    readonly property bool playing: now.playing === true
    readonly property var found: view ? view.found : []
    readonly property var outputs: view ? view.outputs : []
    readonly property int dropped: outputs.reduce((sum, each) => sum + each.dropped, 0)
    property bool choosing: false
    property bool showsOutputs: false

    spacing: 4
    visible: view !== null && view.available
    onPlayingChanged: choosing = false

    function clock(seconds) {
        var minutes = Math.floor(seconds / 60)
        return minutes + ":" + String(seconds % 60).padStart(2, "0")
    }

    component Plate: Rectangle {
        radius: 4
        color: theme.color.graph.crumbBackground
        border.color: theme.color.graph.nodeBorder
        border.width: 1
        // A press on it is not one on the canvas behind.
        MouseArea { anchors.fill: parent; acceptedButtons: Qt.AllButtons
                    onWheel: w => { w.accepted = true } }
    }
    component Label: Text {
        anchors.verticalCenter: parent ? parent.verticalCenter : undefined
        color: theme.color.text
        font.pixelSize: theme.font.size.medium
        textFormat: Text.PlainText
    }
    component Link: Label {
        id: link
        readonly property bool isHovered: linkArea.containsMouse
        signal tapped()
        color: theme.color.graph.crumbLink
        font.underline: linkArea.containsMouse
        MouseArea {
            id: linkArea
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: link.tapped()
        }
    }

    // ── The state that is on ─────────────────────────────────────────────────
    Plate {
        objectName: "flowNow"
        visible: root.playing
        height: 24
        width: nowRow.width + 16
        border.color: nowArea.containsMouse || root.choosing ? theme.color.accent
                                                             : theme.color.graph.nodeBorder
        Row {
            id: nowRow
            x: 8
            height: parent.height
            spacing: 6
            PhIcon {
                anchors.verticalCenter: parent.verticalCenter
                name: "player-play"
                color: theme.color.accent
                size: 13
            }
            Label { text: root.now.state ? root.now.state : qsTr("No state yet"); font.bold: true }
            Label {
                visible: !!root.now.state
                text: root.clock(root.now.seconds || 0)
                color: theme.color.textMuted
            }
            Label {
                visible: !!root.now.next || !!root.now.phase
                text: (root.now.next ? "→ " + root.now.next + "  " : "") + (root.now.phase || "")
                color: theme.color.textMuted
            }
            PhIcon {
                anchors.verticalCenter: parent.verticalCenter
                name: "chevron-down"
                rotation: root.choosing ? 180 : 0
                color: theme.color.text
                size: 12
            }
        }
        MouseArea {
            id: nowArea
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: root.choosing = !root.choosing
            PhToolTip { hovered: nowArea.containsMouse; text: qsTr("Go to a state") }
        }
    }
    // One that was made ready waits for somebody to say so.
    Plate {
        objectName: "flowHeld"
        visible: root.playing && root.now.held === true
        height: 24
        width: heldRow.width + 16
        Row {
            id: heldRow
            x: 8
            height: parent.height
            spacing: 12
            Link {
                objectName: "takeHeld"
                text: qsTr("Take %1").arg(root.now.next || "")
                font.bold: true
                onTapped: root.view.take()
            }
            Link {
                objectName: "letGoHeld"
                text: qsTr("Let Go")
                onTapped: root.view.letGo()
            }
        }
    }
    Plate {
        visible: root.playing && root.choosing && root.view.states.length > 0
        width: 200
        height: Math.min(stateList.contentHeight, 240) + 8
        ListView {
            id: stateList
            anchors.fill: parent
            anchors.margins: 4
            clip: true
            model: root.view ? root.view.states : []
            ScrollBar.vertical: PhScrollBar {}
            delegate: Rectangle {
                required property var modelData
                readonly property bool isOn: modelData.id === root.now.stateId
                width: stateList.width
                height: 22
                radius: 2
                color: stateArea.containsMouse ? theme.color.rowHover : "transparent"
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    x: 6
                    width: parent.width - 12 - (readyLink.visible ? readyLink.width + 8 : tally.width + 8)
                    elide: Text.ElideRight
                    text: modelData.name
                    textFormat: Text.PlainText
                    color: parent.isOn ? theme.color.accent : theme.color.text
                    font.pixelSize: theme.font.size.normal
                }
                MouseArea {
                    id: stateArea
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        root.choosing = false
                        root.view.goTo(modelData.id)
                    }
                }
                Label {
                    id: tally
                    anchors.right: parent.right
                    anchors.rightMargin: 8
                    visible: !readyLink.visible
                    text: (root.now.tallies || {})[modelData.id] || ""
                    color: theme.color.textFaint
                }
                // Over the row, which goes there.
                Link {
                    id: readyLink
                    objectName: "makeReady"
                    anchors.right: parent.right
                    anchors.rightMargin: 8
                    visible: (stateArea.containsMouse || isHovered) && !parent.isOn
                             && modelData.id !== root.now.nextId
                    text: qsTr("Make Ready")
                    onTapped: {
                        root.choosing = false
                        root.view.prepare(modelData.id)
                    }
                }
            }
        }
    }
    Plate {
        visible: root.playing && !!root.now.problem
        border.color: theme.color.error
        width: problemText.width + 16
        height: problemText.height + 10
        Text {
            id: problemText
            anchors.centerIn: parent
            width: Math.min(implicitWidth, 320)
            wrapMode: Text.Wrap
            text: root.now.problem || ""
            textFormat: Text.PlainText
            color: theme.color.text
            font.pixelSize: theme.font.size.medium
        }
    }

    // ── What goes out ────────────────────────────────────────────────────────
    Plate {
        objectName: "flowOutputs"
        visible: root.playing && root.outputs.length > 0
        height: root.showsOutputs ? 32 + stats.height : 24
        width: root.showsOutputs ? 620 : outputRow.width + 16
        Row {
            id: outputRow
            x: 8
            height: 24
            spacing: 6
            PhIcon {
                anchors.verticalCenter: parent.verticalCenter
                name: "device-tv"
                color: root.dropped > 0 ? theme.color.warning : theme.color.icon
                size: 13
            }
            Link {
                text: qsTr("%n output(s)", "", root.outputs.length)
                      + " · " + qsTr("%1 dropped").arg(root.dropped)
                onTapped: root.showsOutputs = !root.showsOutputs
            }
            Link {
                visible: root.showsOutputs
                text: qsTr("Reset")
                onTapped: root.view.resetStats()
            }
        }
        PhOutputStats {
            id: stats
            visible: root.showsOutputs
            x: 4; y: 26
            width: parent.width - 8
            height: Math.min(contentHeight, 180)
            outputs: root.showsOutputs ? root.outputs : []
        }
    }

    // ── Pictures no wire gives ───────────────────────────────────────────────
    Plate {
        objectName: "flowFound"
        visible: root.found.length > 0
        width: foundColumn.width + 16
        height: foundColumn.height + 12
        Column {
            id: foundColumn
            x: 8; y: 6
            spacing: 4
            Row {
                spacing: 12
                height: 18
                Label {
                    text: qsTr("Shown without a wire")
                    color: theme.color.textMuted
                }
                Link {
                    objectName: "turnAll"
                    visible: root.found.filter((each) => each.canTurn).length > 1
                    text: qsTr("Turn All Into Wires")
                    onTapped: root.view.turnIntoWires()
                }
            }
            Repeater {
                model: root.found
                Row {
                    required property var modelData
                    spacing: 12
                    height: 18
                    Label { text: modelData.text }
                    Link {
                        objectName: "turnOne"
                        visible: modelData.canTurn
                        text: qsTr("Turn Into Wire")
                        onTapped: root.view.turnIntoWires([modelData.key])
                    }
                    Label {
                        visible: !modelData.canTurn
                        text: modelData.why
                        color: theme.color.textFaint
                    }
                }
            }
        }
    }
}
