import QtQuick
import QtQuick.Controls
import PhantomEditor

// The runs of the graph shown: which one the canvas has the values of, and,
// opened, the last ones to pick from. Inside a For Each also which of its
// items. Of a Graph's model also the Graph nodes that are it now, whose values
// it can show as they go.
Column {
    id: root

    // A PhGraphRunView.
    property var view: null
    property bool open: false
    readonly property var shown: view ? view.shown : ({})
    readonly property var items: view ? view.items : []

    spacing: 4
    visible: view !== null && view.available

    function stateIcon(state) {
        return ({ queued: "clock", running: "loader-2", succeeded: "circle-check",
                  failed: "circle-x", stopped: "player-stop",
                  noOutput: "alert-triangle", live: "binary-tree" })[state] || "clock"
    }
    function stateColor(state) {
        return ({ running: theme.color.accent, succeeded: theme.color.success,
                  failed: theme.color.error, noOutput: theme.color.warning,
                  live: theme.color.accent })[state]
                || theme.color.textFaint
    }
    function stateText(state) {
        return ({ queued: qsTr("Waiting"), running: qsTr("Running"),
                  succeeded: qsTr("Succeeded"), failed: qsTr("Failed"),
                  stopped: qsTr("Stopped"), noOutput: qsTr("No output") })[state] || ""
    }

    component StateIcon: Image {
        property string state_: ""
        sourceSize: Qt.size(13, 13)
        width: 13; height: 13
        source: "image://phicon/" + root.stateIcon(state_) + "?color="
                + encodeURIComponent(root.stateColor(state_))
    }
    component Plate: Rectangle {
        radius: 4
        color: theme.color.graph.crumbBackground
        border.color: theme.color.graph.nodeBorder
        border.width: 1
    }
    component Arrow: Item {
        id: arrow
        property string icon: ""
        signal tapped()
        width: 16; height: 22
        opacity: enabled ? 1.0 : 0.35
        Image {
            anchors.centerIn: parent
            sourceSize: Qt.size(12, 12)
            source: "image://phicon/" + arrow.icon + "?color="
                    + encodeURIComponent(arrowArea.containsMouse
                                         ? theme.color.textStrong : theme.color.text)
        }
        MouseArea {
            id: arrowArea
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: arrow.tapped()
        }
    }

    Row {
        spacing: 6

        Plate {
            height: 24
            width: chip.width + 16
            border.color: chipArea.containsMouse || root.open ? theme.color.accent
                                                              : theme.color.graph.nodeBorder
            Row {
                id: chip
                x: 8
                height: parent.height
                spacing: 6
                StateIcon {
                    anchors.verticalCenter: parent.verticalCenter
                    visible: !!root.shown.id
                    state_: root.shown.state || ""
                }
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: !root.shown.id
                          ? qsTr("No runs yet")
                          : root.shown.isInstance
                            ? qsTr("Values of %1").arg(root.shown.name)
                            : (root.view.followsLatest ? qsTr("Last run") : qsTr("Run of"))
                              + " " + root.shown.time
                              + (root.shown.duration ? " · " + root.shown.duration : "")
                    color: theme.color.graph.crumbCurrent
                    font.pixelSize: theme.font.size.medium
                }
                Image {
                    anchors.verticalCenter: parent.verticalCenter
                    sourceSize: Qt.size(12, 12)
                    source: "image://phicon/chevron-down?color="
                            + encodeURIComponent(theme.color.graph.crumbSeparator)
                }
            }
            PhToolTip {
                hovered: chipArea.containsMouse
                when: !root.open
                text: root.shown.error
                      ? (root.shown.nodeName ? root.shown.nodeName + ": " : "")
                        + root.shown.error
                      : root.shown.isInstance
                        ? qsTr("What the nodes of this Graph node hold now. Click for the others.")
                        : qsTr("What the nodes took and gave in this run. Click for the others.")
            }
            MouseArea {
                id: chipArea
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: root.open = !root.open
            }
        }

        // Which item of the For Each looked into.
        Plate {
            visible: root.items.length > 0
            height: 24
            width: itemRow.width + 8
            PhToolTip {
                text: qsTr("Of many items the first are kept, and the first that failed")
            }
            Row {
                id: itemRow
                x: 4
                height: parent.height
                spacing: 4
                Arrow {
                    anchors.verticalCenter: parent.verticalCenter
                    icon: "chevron-left"
                    enabled: root.view !== null && root.view.itemShown > 0
                    onTapped: root.view.showItem(root.view.itemShown - 1)
                }
                StateIcon {
                    readonly property var item: root.view
                            ? root.items[root.view.itemShown] : undefined
                    anchors.verticalCenter: parent.verticalCenter
                    state_: item ? item.state : ""
                }
                Text {
                    readonly property var item: root.view
                            ? root.items[root.view.itemShown] : undefined
                    anchors.verticalCenter: parent.verticalCenter
                    text: item ? qsTr("Item %1").arg(item.item + 1) : ""
                    color: theme.color.graph.crumbCurrent
                    font.pixelSize: theme.font.size.medium
                }
                Arrow {
                    anchors.verticalCenter: parent.verticalCenter
                    icon: "chevron-right"
                    enabled: root.view !== null
                             && root.view.itemShown < root.items.length - 1
                    onTapped: root.view.showItem(root.view.itemShown + 1)
                }
            }
        }
    }

    Plate {
        visible: root.open
        width: 300
        height: Math.min(list.contentHeight, 320) + 8

        // The canvas under it does not pan or select through it.
        MouseArea { anchors.fill: parent; acceptedButtons: Qt.AllButtons }
        WheelHandler {}

        ListView {
            id: list
            anchors.fill: parent
            anchors.margins: 4
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            model: root.view && root.open ? root.view.runs : []
            ScrollBar.vertical: PhScrollBar {}

            delegate: Rectangle {
                id: row
                required property var modelData
                readonly property bool isShown: modelData.id === root.shown.id
                readonly property bool isGoing: modelData.state === "running"
                                                || modelData.state === "queued"
                width: list.width
                height: details.visible ? 40 : 24
                radius: 3
                color: isShown ? theme.color.selectionSoft
                     : rowArea.containsMouse ? theme.color.control.flatHover
                     : "transparent"

                MouseArea {
                    id: rowArea
                    anchors.fill: parent
                    hoverEnabled: true
                    onClicked: root.view.show(row.modelData.id)
                }
                StateIcon {
                    id: rowIcon
                    x: 6; y: 6
                    state_: row.modelData.state
                }
                Text {
                    anchors.left: rowIcon.right
                    anchors.leftMargin: 6
                    anchors.right: took.left
                    y: 5
                    elide: Text.ElideRight
                    text: row.modelData.isInstance
                          ? row.modelData.name
                          : row.modelData.time + "  "
                            + root.stateText(row.modelData.state)
                            + (row.modelData.isCalled ? "  " + qsTr("(called)") : "")
                    color: theme.color.text
                    font.pixelSize: theme.font.size.normal
                }
                Text {
                    id: took
                    anchors.right: stop.visible ? stop.left : parent.right
                    anchors.rightMargin: 8
                    y: 5
                    text: row.modelData.duration
                    color: theme.color.textFaint
                    font.pixelSize: theme.font.size.normal
                }
                Arrow {
                    id: stop
                    anchors.right: parent.right
                    anchors.rightMargin: 4
                    visible: row.isGoing
                    icon: "player-stop"
                    onTapped: root.view.stop(row.modelData.id)
                    PhToolTip { text: qsTr("Stop") }
                }
                Text {
                    id: details
                    visible: text !== ""
                    anchors.left: rowIcon.right
                    anchors.leftMargin: 6
                    anchors.right: parent.right
                    anchors.rightMargin: 8
                    y: 21
                    elide: Text.ElideRight
                    text: row.modelData.error && row.modelData.error !== "stopped"
                          ? (row.modelData.nodeName ? row.modelData.nodeName + ": " : "")
                            + row.modelData.error.replace(/\s*\n\s*/g, " ")
                          : ""
                    color: theme.color.textFaint
                    font.pixelSize: theme.font.size.small
                }
                PhToolTip {
                    hovered: rowArea.containsMouse
                    text: row.modelData.error
                }
            }
        }
    }

    // Back to whichever run is the last.
    Plate {
        visible: root.view !== null && !root.view.followsLatest
        height: 22
        width: followText.width + 16
        Text {
            id: followText
            anchors.centerIn: parent
            text: qsTr("Show the last run")
            color: theme.color.graph.crumbLink
            font.pixelSize: theme.font.size.medium
            font.underline: followArea.containsMouse
        }
        MouseArea {
            id: followArea
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: root.view.followLatest()
        }
    }
}
