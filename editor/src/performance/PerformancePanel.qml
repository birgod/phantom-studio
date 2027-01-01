import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Phantom
import PhantomEditor

// Where a scene's frames go: each of the last ones as a bar, what it was spent
// on, the objects that take the most of it, and the frames that took too long.
Rectangle {
    id: root
    color: theme.color.background
    enabled: editorState.projectOpen

    readonly property var model: performanceModel
    readonly property var summary: model.summary
    readonly property bool hasSteps: summary.step !== undefined
    // Four beside each other, two by two, or all of them stacked.
    readonly property int columns: width >= 940 ? 4 : width >= 460 ? 2 : 1
    readonly property bool wide: columns === 4
    readonly property int numberWidth: 54
    readonly property int rowHeight: theme.metric.rowHeight

    function levelColor(level) {
        return level === 2 ? theme.color.error
             : level === 1 ? theme.color.warning : theme.color.text
    }

    component Label: Text {
        color: theme.color.textMuted
        font.pixelSize: theme.font.size.small
        textFormat: Text.PlainText
        elide: Text.ElideRight
        verticalAlignment: Text.AlignVCenter
    }
    component Number: Label {
        width: root.numberWidth
        horizontalAlignment: Text.AlignRight
        color: theme.color.text
    }
    component Card: Rectangle {
        color: theme.color.surface
        radius: theme.metric.radius
        clip: true
    }
    component Empty: Label {
        anchors.centerIn: parent
        width: Math.min(implicitWidth, parent.width - 16)
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.Wrap
        color: theme.color.textDisabled
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: theme.metric.spacingSmall
        spacing: theme.metric.spacingSmall

        // ── What it comes to ─────────────────────────────────────────────────
        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: 24
            spacing: theme.metric.spacing

            PhComboBox {
                objectName: "scene"
                Layout.fillWidth: true
                Layout.minimumWidth: root.columns === 1 ? 44 : 60
                // What else there is comes first where there is little room.
                Layout.preferredWidth: root.wide ? 150 : Layout.minimumWidth
                Layout.maximumWidth: 150
                Layout.preferredHeight: 22
                textRole: "name"
                model: root.model.scenes
                currentIndex: root.model.sceneRow
                displayText: currentIndex >= 0 ? currentText : qsTr("No scene")
                onActivated: function (index) {
                    root.model.chooseScene(index)
                    currentIndex = Qt.binding(function () { return root.model.sceneRow })
                }
            }
            Label {
                objectName: "which"
                visible: root.hasSteps && (root.wide || root.model.pickedStep > 0)
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                Layout.maximumWidth: Math.ceil(implicitWidth) // or it is elided
                text: root.model.pickedStep > 0
                      ? qsTr("Frame %1").arg(root.model.pickedStep)
                      : root.summary.alone ? qsTr("Last frame")
                      : root.summary.held ? qsTr("Last second before the pause")
                                          : qsTr("Last second")
            }
            Label {
                objectName: "step"
                // Where there is little room, that it is fine gives way to what is not.
                visible: root.hasSteps && (root.columns > 1 || !root.summary.speed
                                           || root.summary.level === 2)
                font.pixelSize: theme.font.size.medium
                font.bold: true
                color: root.levelColor(root.summary.level ?? 0)
                text: (root.summary.step ?? "") + " ms"
            }
            Label {
                visible: root.hasSteps && root.columns > 1 && root.summary.frame !== ""
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                Layout.maximumWidth: Math.ceil(implicitWidth) // or it is elided
                text: qsTr("of %1 ms").arg(root.summary.frame ?? "")
            }
            Label {
                visible: root.wide && root.hasSteps && root.model.pickedStep === 0
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                Layout.maximumWidth: Math.ceil(implicitWidth) // or it is elided
                text: qsTr("longest %1 ms").arg(root.summary.longest ?? "")
            }
            Label {
                id: gpuLabel
                visible: root.hasSteps && (root.columns > 1 || !root.summary.speed)
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                Layout.preferredWidth: root.wide ? implicitWidth : 0
                text: qsTr("GPU %1 ms").arg(root.summary.gpu ?? "")
                      + (root.summary.load ? qsTr(" · all scenes %1").arg(root.summary.load) : "")
                HoverHandler { id: gpuHover }
                PhToolTip {
                    hovered: gpuHover.hovered
                    text: qsTr("An estimate: how long the GPU was at what the scene sent it, "
                               + "and the part of the last second it was busy with all of the "
                               + "engine's work. It looks longer than it is while other "
                               + "programs use the GPU, or while it runs at a low clock.")
                }
            }
            Label {
                objectName: "physics"
                // Always where it holds the scene up; else where there is room.
                readonly property string speed: root.summary.speed ?? ""
                readonly property string solve: root.summary.solve ?? ""
                visible: root.hasSteps && (speed !== "" || (root.wide && solve !== ""))
                color: root.summary.solveLevel > 0 ? root.levelColor(root.summary.solveLevel)
                                                   : theme.color.textMuted
                text: speed === "" ? qsTr("physics %1 ms").arg(solve)
                    : root.wide && solve !== ""
                      ? qsTr("physics %1 ms · %2 speed").arg(solve).arg(speed)
                      : qsTr("%1 speed").arg(speed)
                HoverHandler { id: physicsHover }
                PhToolTip {
                    hovered: physicsHover.hovered
                    text: qsTr("What the physics takes to solve a step, beside the frames. When "
                               + "it takes longer than a frame the scene waits for it: everything "
                               + "in it goes in slow motion, though its rate stays as it is.")
                }
            }
            Item { Layout.fillWidth: true; visible: !root.hasSteps }
            PhToolButton {
                objectName: "pause"
                text: root.model.paused ? qsTr("Resume") : qsTr("Pause")
                implicitWidth: 64; implicitHeight: 22
                toolTip: qsTr("Holds still what is shown")
                onClicked: root.model.paused = !root.model.paused
            }
            PhToolButton {
                text: qsTr("Clear")
                visible: root.columns > 1
                implicitWidth: 50; implicitHeight: 22
                onClicked: root.model.clear()
            }
            PhToolButton {
                objectName: "export"
                text: qsTr("Export")
                implicitWidth: 58; implicitHeight: 22
                enabled: root.hasSteps
                onClicked: exportMenu.popup()
                PhMenu {
                    id: exportMenu
                    PhMenuItem {
                        text: qsTr("Frames of the last minute (CSV)...")
                        onTriggered: root.model.exportCsv("steps")
                    }
                    PhMenuItem {
                        text: qsTr("Heaviest objects (CSV)...")
                        onTriggered: root.model.exportCsv("objects")
                    }
                }
            }
        }
        PhErrorBanner {
            id: failure
            Layout.fillWidth: true
            visible: text !== ""
            Connections {
                target: root.model
                function onExportFailed(message) { failure.text = message }
            }
            TapHandler { onTapped: failure.text = "" }
        }

        GridLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            columns: root.columns
            columnSpacing: theme.metric.spacingSmall
            rowSpacing: theme.metric.spacingSmall

            // ── The frames ───────────────────────────────────────────────────
            Card {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumWidth: 160
                Layout.preferredWidth: 340
                Layout.minimumHeight: 90
                Layout.preferredHeight: 150

                PhStepChart {
                    id: chart
                    objectName: "chart"
                    anchors.fill: parent
                    anchors.margins: theme.metric.spacingSmall
                    model: root.model
                    partColors: theme.color.performance.parts
                    lineColor: theme.color.textMuted
                    gpuColor: theme.color.textStrong
                    pickColor: theme.color.textBright

                    MouseArea {
                        id: chartMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        readonly property real under: containsMouse ? chart.stepAt(mouseX) : 0
                        onClicked: root.model.pickStep(
                            under === root.model.pickedStep ? 0 : under)
                    }
                    Rectangle {
                        visible: chartMouse.under > 0
                        x: chart.xOf(chartMouse.under)
                        width: 3; height: parent.height
                        color: theme.color.hover
                    }
                }
                // Over the bars, on a ground of its own to be read by.
                component ChartText: Rectangle {
                    property alias text: chartText.text
                    width: chartText.implicitWidth + 6; height: 14
                    radius: 2
                    color: Qt.alpha(theme.color.surface, 0.8)
                    Label { id: chartText; anchors.centerIn: parent }
                }
                ChartText {
                    x: chart.x
                    y: Math.max(chart.y, chart.y + chart.frameY - height - 1)
                    visible: root.hasSteps && chart.frameMs > 0
                    text: qsTr("a frame: %1 ms").arg(chart.frameMs.toFixed(1))
                }
                ChartText {
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: 4
                    visible: root.hasSteps
                    text: qsTr("line: GPU")
                }
                Empty {
                    visible: !root.hasSteps
                    text: root.model.sceneRow < 0 ? qsTr("Open a scene to see what it takes")
                                                  : qsTr("Nothing measured yet")
                }
                Rectangle {
                    visible: chartMouse.under > 0
                    readonly property real at: chart.x + chart.xOf(chartMouse.under)
                    x: at > parent.width / 2 ? at - width - 6 : at + 10
                    y: Math.max(2, Math.min(chartMouse.mouseY, parent.height - height - 2))
                    width: tip.implicitWidth + 12; height: tip.implicitHeight + 8
                    radius: theme.metric.radius
                    color: theme.color.overlay
                    border.color: theme.color.border
                    Text {
                        id: tip
                        anchors.centerIn: parent
                        color: theme.color.text
                        font.pixelSize: theme.font.size.small
                        textFormat: Text.PlainText
                        text: chartMouse.under > 0 ? root.model.stepText(chartMouse.under) : ""
                    }
                }
            }

            // ── What they are spent on ───────────────────────────────────────
            Card {
                Layout.fillWidth: root.columns === 1
                Layout.fillHeight: true
                Layout.preferredWidth: 210
                Layout.minimumHeight: 90
                Layout.preferredHeight: 150

                ListView {
                    objectName: "parts"
                    anchors.fill: parent
                    anchors.margins: theme.metric.spacingSmall
                    model: root.model.parts
                    boundsBehavior: Flickable.StopAtBounds
                    ScrollBar.vertical: PhScrollBar {}
                    delegate: Item {
                        required property var modelData
                        width: ListView.view.width
                        height: root.rowHeight - 2
                        // Its part of a frame, behind the text.
                        Rectangle {
                            anchors.bottom: parent.bottom
                            width: parent.width * modelData.part
                            height: 2
                            visible: modelData.color >= 0 && width >= 1
                            color: swatch.color
                        }
                        Rectangle {
                            id: swatch
                            anchors.verticalCenter: parent.verticalCenter
                            x: 2
                            width: 8; height: 8; radius: 2
                            color: modelData.color >= 0
                                   ? theme.color.performance.parts[modelData.color]
                                   : "transparent"
                            border.width: modelData.color >= 0 ? 0 : 1
                            border.color: theme.color.textFaint
                        }
                        Label {
                            anchors.left: swatch.right
                            anchors.leftMargin: 6
                            anchors.right: amount.left
                            height: parent.height
                            text: modelData.name
                        }
                        Number {
                            id: amount
                            anchors.right: parent.right
                            anchors.rightMargin: 4
                            height: parent.height
                            text: modelData.ms
                        }
                        HoverHandler { id: partHover }
                        PhToolTip { hovered: partHover.hovered; text: modelData.tip }
                    }
                }
            }

            // ── The objects ──────────────────────────────────────────────────
            Card {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumWidth: 200
                Layout.preferredWidth: 420
                Layout.minimumHeight: 90
                Layout.preferredHeight: 150

                Item {
                    id: header
                    width: parent.width
                    height: root.rowHeight
                    component Head: Label {
                        property string key
                        height: header.height
                        horizontalAlignment: Text.AlignRight
                        width: root.numberWidth
                        color: root.model.sortKey === key ? theme.color.textStrong
                                                          : theme.color.textMuted
                        font.underline: headMouse.containsMouse
                        MouseArea {
                            id: headMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            onClicked: root.model.sortKey = parent.key
                        }
                    }
                    Label {
                        x: 8
                        width: heads.x - x
                        height: parent.height
                        text: qsTr("Heaviest, ms a frame")
                    }
                    Row {
                        id: heads
                        anchors.right: parent.right
                        anchors.rightMargin: 12
                        Head { key: "update"; text: qsTr("Update"); visible: objects.roomy }
                        Head { key: "content"; text: qsTr("Content"); visible: objects.roomy }
                        Head { key: "drawing"; text: qsTr("Drawing"); visible: objects.roomy }
                        Head { key: "total"; text: qsTr("Total") }
                        Head { key: "longest"; text: qsTr("Longest") }
                    }
                }
                ListView {
                    id: objects
                    objectName: "objects"
                    // The split goes when the names would.
                    readonly property bool roomy: width > 5 * root.numberWidth + 120
                    anchors.fill: parent
                    anchors.topMargin: header.height
                    clip: true
                    // The list is another one every time, and stays where it is.
                    model: root.model.costs.length
                    boundsBehavior: Flickable.StopAtBounds
                    ScrollBar.vertical: PhScrollBar {}
                    delegate: Rectangle {
                        id: object
                        required property int index
                        readonly property var said: root.model.costs[index] ?? ({})
                        width: ListView.view.width
                        height: root.rowHeight
                        color: objectMouse.containsMouse ? theme.color.rowHover
                             : index % 2 ? theme.color.rowStripe : "transparent"
                        Rectangle {
                            anchors.bottom: parent.bottom
                            width: parent.width * (object.said.part ?? 0)
                            height: 1
                            visible: width >= 1
                            color: theme.color.accent
                        }
                        MouseArea {
                            id: objectMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            onClicked: root.model.selectObject(object.said.id)
                        }
                        Label {
                            id: objectName
                            x: 8
                            width: Math.min(implicitWidth, numbers.x - x - 8)
                            height: parent.height
                            color: object.said.selectable ? theme.color.text
                                                          : theme.color.textMuted
                            text: object.said.name || object.said.type || ""
                        }
                        Label {
                            anchors.left: objectName.right
                            anchors.leftMargin: 6
                            width: Math.max(0, numbers.x - x - 8)
                            height: parent.height
                            color: theme.color.textFaint
                            text: object.said.name ? object.said.type ?? "" : ""
                        }
                        Row {
                            id: numbers
                            anchors.right: parent.right
                            anchors.rightMargin: 12
                            height: parent.height
                            Number { height: parent.height; visible: objects.roomy
                                     text: object.said.update ?? "" }
                            Number { height: parent.height; visible: objects.roomy
                                     text: object.said.content ?? "" }
                            Number { height: parent.height; visible: objects.roomy
                                     text: object.said.drawing ?? "" }
                            Number { height: parent.height; text: object.said.total ?? "" }
                            Number { height: parent.height; color: theme.color.textMuted
                                     text: object.said.longest ?? "" }
                        }
                    }
                    Empty {
                        visible: objects.count === 0 && root.hasSteps
                        text: root.model.pickedStep > 0
                              ? qsTr("Only of slow frames is it kept what was heaviest in them")
                              : qsTr("Nothing in the scene has anything to do")
                    }
                }
            }

            // ── The slow ones ────────────────────────────────────────────────
            Card {
                Layout.fillHeight: true
                Layout.fillWidth: !root.wide
                Layout.preferredWidth: root.wide ? 250 : 210
                Layout.minimumWidth: 160
                Layout.minimumHeight: 90
                Layout.preferredHeight: 150

                Label {
                    id: slowHeader
                    x: 8
                    width: parent.width - 16
                    height: root.rowHeight
                    text: slow.count > 0
                          ? qsTr("Slow frames: %1 in the last minute").arg(root.summary.slow ?? 0)
                          : qsTr("Slow frames")
                }
                ListView {
                    id: slow
                    objectName: "slow"
                    anchors.fill: parent
                    anchors.topMargin: slowHeader.height
                    clip: true
                    model: root.model.slowSteps.length
                    boundsBehavior: Flickable.StopAtBounds
                    ScrollBar.vertical: PhScrollBar {}
                    delegate: Rectangle {
                        id: slowRow
                        required property int index
                        readonly property var said: root.model.slowSteps[index] ?? ({})
                        width: ListView.view.width
                        height: root.rowHeight
                        color: said.number === root.model.pickedStep ? theme.color.selection
                             : slowMouse.containsMouse ? theme.color.rowHover
                             : index % 2 ? theme.color.rowStripe : "transparent"
                        MouseArea {
                            id: slowMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            onClicked: root.model.pickStep(
                                slowRow.said.number === root.model.pickedStep
                                ? 0 : slowRow.said.number)
                        }
                        Label {
                            id: ago
                            x: 8; width: 44
                            height: parent.height
                            text: qsTr("%1 s ago").arg(slowRow.said.ago ?? 0)
                        }
                        Label {
                            id: took
                            anchors.left: ago.right
                            width: 50
                            height: parent.height
                            horizontalAlignment: Text.AlignRight
                            color: theme.color.text
                            text: (slowRow.said.step ?? "") + " ms"
                        }
                        Label {
                            anchors.left: took.right
                            anchors.leftMargin: 8
                            anchors.right: parent.right
                            anchors.rightMargin: 8
                            height: parent.height
                            text: slowRow.said.cause ?? ""
                        }
                    }
                    Empty {
                        visible: slow.count === 0
                        text: qsTr("None took longer than a frame")
                    }
                }
            }
        }
    }

    Rectangle {
        anchors.fill: parent
        z: 100
        visible: !editorState.projectOpen
        color: theme.color.background
        Label { anchors.centerIn: parent; text: qsTr("No project open")
                color: theme.color.textDisabled; font.pixelSize: theme.font.size.normal }
    }
}
