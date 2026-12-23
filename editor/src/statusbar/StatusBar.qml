import QtQuick
import PhantomEditor

// The bar along the window's foot: the log's problems and what goes on in the
// background on the left, how things run on the right. Each item leads to the
// panel that says more; a right click chooses what is shown.
Rectangle {
    id: root
    color: theme.color.background

    readonly property var shown: statusBarModel.shown
    readonly property int gap: theme.metric.spacingHuge
    // Room for the problems and the work, which give way first; past that the
    // items on the right go, the least needed one before the others.
    readonly property int leftRoom: 260

    function levelColor(level) {
        return level === 2 ? theme.color.error
             : level === 1 ? theme.color.warning : theme.color.textMuted
    }

    Rectangle {
        width: parent.width
        height: 1
        color: theme.color.borderSubtle
    }

    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.RightButton
        onClicked: statusBarModel.showContextMenu()
    }

    component Icon: Image {
        property string name
        property color tint: theme.color.icon
        width: 14; height: 14
        sourceSize: Qt.size(14, 14)
        source: "image://phicon/" + name + "?color=" + encodeURIComponent(tint)
    }
    component Label: Text {
        color: theme.color.textMuted
        font.pixelSize: theme.font.size.normal
        textFormat: Text.PlainText
    }

    // An item to click, with its tip beside the bar: a QML one would be
    // squeezed into the bar's height.
    component Entry: Item {
        id: entry
        default property alias content: row.data
        property string tip
        property bool leadsSomewhere: true
        signal clicked()
        implicitWidth: row.implicitWidth + 2 * theme.metric.spacing
        implicitHeight: root.height
        clip: true

        Rectangle {
            anchors.fill: parent
            anchors.topMargin: 2
            anchors.bottomMargin: 1
            radius: theme.metric.radius
            color: entry.leadsSomewhere && mouse.containsMouse
                   ? theme.color.tabHover : "transparent"
        }
        Row {
            id: row
            anchors.verticalCenter: parent.verticalCenter
            x: theme.metric.spacing
            spacing: theme.metric.spacingSmall
        }
        MouseArea {
            id: mouse
            anchors.fill: parent
            hoverEnabled: true
            onClicked: if (entry.leadsSomewhere) entry.clicked()
            onContainsMouseChanged: editor.showToolTip(entry, containsMouse ? entry.tip : "")
        }
    }

    // ── Left ─────────────────────────────────────────────────────────────────
    Entry {
        id: problems
        objectName: "problems"
        readonly property var said: statusBarModel.problems
        visible: root.shown.problems === true
        width: visible ? Math.min(implicitWidth, work.x) : 0
        tip: said.message ? said.message : qsTr("Warnings and errors in the log")
        onClicked: statusBarModel.openPanel("log")

        Icon {
            anchors.verticalCenter: parent.verticalCenter
            name: "alert-triangle"
            tint: problems.said.warnings > 0 ? theme.color.warning : theme.color.iconMuted
        }
        Label { text: problems.said.warnings ?? 0 }
        Item { width: theme.metric.spacingSmall; height: 1 }
        Icon {
            anchors.verticalCenter: parent.verticalCenter
            name: "circle-x"
            tint: problems.said.errors > 0 ? theme.color.error : theme.color.iconMuted
        }
        Label { text: problems.said.errors ?? 0 }
        Item { width: theme.metric.spacingSmall; height: 1; visible: message.visible }
        Label {
            id: message
            visible: text !== ""
            // The first line of it: a log entry may have many.
            text: (problems.said.message ?? "").split("\n")[0]
            width: Math.min(implicitWidth, Math.max(0, root.width * 0.35))
            elide: Text.ElideRight
            color: problems.said.isError ? theme.color.error : theme.color.warning
        }
    }

    Entry {
        id: work
        objectName: "work"
        readonly property var all: statusBarModel.work
        readonly property var first: all.length > 0 ? all[0] : null
        // All but the name: the icon, how far it is and how many more there are.
        readonly property real rest: 2 * theme.metric.spacing + 14 + theme.metric.spacingSmall
            + (percent.visible ? percent.implicitWidth + theme.metric.spacingSmall : 0)
            + (more.visible ? more.implicitWidth + theme.metric.spacingSmall : 0)
        visible: root.shown.work === true && first !== null
        width: visible ? implicitWidth : 0
        // After the problems, and never into what is on the right. The problems
        // end here, whether there is any work or not.
        x: Math.max(0, Math.min(problems.visible ? problems.implicitWidth : 0,
                                right.x - root.gap - width))
        tip: qsTr("What goes on in the background")
        onClicked: statusBarModel.showWorkMenu()

        Icon {
            anchors.verticalCenter: parent.verticalCenter
            name: "loader-2"
            tint: theme.color.info
        }
        Label {
            // What the rest of it leaves of the room before the right.
            width: Math.max(0, Math.min(implicitWidth, 240, right.x - root.gap - work.rest))
            elide: Text.ElideRight
            text: work.first ? work.first.title : ""
        }
        Label {
            id: percent
            visible: work.first !== null && work.first.percent >= 0
            text: work.first ? work.first.percent + "%" : ""
        }
        Label {
            id: more
            visible: work.all.length > 1
            color: theme.color.textFaint
            text: "+" + (work.all.length - 1)
        }
    }

    // ── Right ────────────────────────────────────────────────────────────────
    Row {
        id: right
        anchors.right: parent.right
        anchors.rightMargin: theme.metric.spacing
        height: parent.height

        readonly property real room: root.width - root.leftRoom
        readonly property real sceneWidth: scene.wanted ? scene.implicitWidth : 0
        readonly property real lateWidth: late.wanted ? late.implicitWidth : 0
        readonly property real outputsWidth: outputs.wanted ? outputs.implicitWidth : 0

        Entry {
            id: late
            objectName: "late"
            readonly property var all: statusBarModel.lateScenes
            readonly property bool wanted: root.shown.scene === true && all.length > 0
            visible: wanted && right.sceneWidth + implicitWidth <= right.room
            tip: qsTr("Plays, and does not keep up")
            onClicked: statusBarModel.openPanel("performance")
            Icon {
                anchors.verticalCenter: parent.verticalCenter
                name: "alert-triangle"
                tint: theme.color.error
            }
            Label {
                color: theme.color.error
                text: late.all.length > 0 ? late.all[0].name + " " + late.all[0].rate : ""
            }
            Label {
                visible: late.all.length > 1
                color: theme.color.error
                text: "+" + (late.all.length - 1)
            }
        }

        Entry {
            id: scene
            objectName: "scene"
            readonly property var said: statusBarModel.scene
            readonly property bool wanted: root.shown.scene === true && said.name !== undefined
            visible: wanted
            tip: said.tip ?? ""
            onClicked: statusBarModel.openPanel("performance")
            Icon {
                anchors.verticalCenter: parent.verticalCenter
                name: scene.said.playing ? "player-play" : "player-stop"
                tint: scene.said.playing ? theme.color.iconActive : theme.color.iconMuted
            }
            Label { text: scene.said.name ?? "" }
            Label {
                color: root.levelColor(scene.said.level ?? 0)
                text: scene.said.rate ?? ""
            }
            Label {
                color: root.levelColor(scene.said.level ?? 0)
                text: scene.said.step ?? ""
            }
        }

        Entry {
            id: outputs
            objectName: "outputs"
            readonly property var said: statusBarModel.outputs
            readonly property bool wanted: root.shown.outputs === true && said.count > 0
            visible: wanted && right.sceneWidth + right.lateWidth + implicitWidth <= right.room
            tip: said.tip ?? ""
            onClicked: statusBarModel.openPanel("sceneFlow")
            Icon {
                anchors.verticalCenter: parent.verticalCenter
                name: "device-tv"
                tint: outputs.said.dropped > 0 ? theme.color.warning : theme.color.icon
            }
            Label {
                color: outputs.said.dropped > 0 ? theme.color.warning : theme.color.textMuted
                text: qsTr("%1 dropped").arg(outputs.said.dropped ?? 0)
            }
        }

        Entry {
            id: memory
            objectName: "memory"
            readonly property var said: statusBarModel.memory
            visible: root.shown.memory === true && said.program !== undefined
                     && right.sceneWidth + right.lateWidth + right.outputsWidth
                        + implicitWidth <= right.room
            tip: qsTr("RAM: what the editor takes\nGPU: how busy the engine keeps it, an estimate, and "
                      + "its textures and buffers, at least; not what the editor's own window, the "
                      + "driver or other programs take")
            onClicked: statusBarModel.openPanel("performance")
            Label { text: "RAM " + (memory.said.program ?? "") }
            Item { width: theme.metric.spacingSmall; height: 1 }
            Label {
                text: "GPU " + (memory.said.load ? memory.said.load + " · " : "")
                      + (memory.said.gpu ?? "")
            }
        }
    }
}
