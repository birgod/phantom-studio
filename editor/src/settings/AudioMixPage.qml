import QtQuick
import QtQuick.Layouts
import PhantomEditor

// The Mix block of the Audio settings.
//
// Named by PhAudioMixSettings through PhMeta::SettingsPage. One row per bus the
// project has besides the master mix: what it is called -- which is what a
// source or an output device names -- how wide it is, how loud, and whether it
// is heard at the desk or only feeds an output.
//
// Which sound card the master mix comes out of is not here. That is true of one
// machine and lives in the Devices block above this one.
ColumnLayout {
    id: root

    spacing: 8

    readonly property var buses: audioMixModel.buses
    readonly property var routes: audioMixModel.routes
    readonly property var outputs: audioMixModel.outputs
    readonly property var inputs: audioMixModel.inputs
    // Peak of each input, by its asset's id.
    property var inputLevels: ({})
    property int inputTick: 0
    // Peak per channel of each output, by the output's name, refreshed while
    // the page is showing.
    property var levels: ({})
    // Column widths shared by the header and every row.
    readonly property int channelsWidth: 90
    readonly property int gainWidth: 110
    readonly property int heardWidth: 70
    readonly property int removeWidth: 28

    // ── The master mix ──────────────────────────────────────────────────────
    RowLayout {
        Layout.fillWidth: true
        spacing: 8

        PhLabel {
            text: qsTr("Master")
            color: theme.color.textStrong
            font.bold: true
        }
        PhLabel {
            text: audioMixModel.masterChannels > 0
                  ? qsTr("%1 ch — as wide as the output device").arg(audioMixModel.masterChannels)
                  : ""
            color: theme.color.textFaint
            font.pixelSize: theme.font.size.small
        }
        Item { Layout.fillWidth: true }
        PhLabel { text: qsTr("Gain"); color: theme.color.textMuted }
        PhFloatField {
            Layout.preferredWidth: root.gainWidth
            Layout.fillWidth: false
            value: audioMixModel.masterGain
            min: 0; max: 4; step: 0.01; decimals: 2
            onCommit: v => audioMixModel.masterGain = v
        }
    }

    Rectangle {
        Layout.fillWidth: true
        visible: !audioMixModel.projectOpen
        implicitHeight: closedText.implicitHeight + 12
        radius: theme.metric.radiusSmall
        color: theme.color.hover

        PhLabel {
            id: closedText
            anchors.fill: parent
            anchors.margins: 6
            wrapMode: Text.WordWrap
            color: theme.color.textMuted
            text: qsTr("Open a project to define its buses. They are saved with "
                     + "the project, because what goes on which mix is part of "
                     + "the show.")
        }
    }

    // ── Column headings ─────────────────────────────────────────────────────
    RowLayout {
        Layout.fillWidth: true
        Layout.leftMargin: 6
        Layout.rightMargin: 6
        visible: root.buses.length > 0
        spacing: 8

        PhLabel { Layout.fillWidth: true; text: qsTr("Bus"); color: theme.color.textMuted
                  font.pixelSize: theme.font.size.small }
        PhLabel { Layout.preferredWidth: root.channelsWidth; text: qsTr("Channels")
                  color: theme.color.textMuted; font.pixelSize: theme.font.size.small }
        PhLabel { Layout.preferredWidth: root.gainWidth; text: qsTr("Gain")
                  color: theme.color.textMuted; font.pixelSize: theme.font.size.small }
        PhLabel { Layout.preferredWidth: root.heardWidth; text: qsTr("To master")
                  color: theme.color.textMuted; font.pixelSize: theme.font.size.small }
        Item { Layout.preferredWidth: root.removeWidth }
    }

    // ── One row per bus ─────────────────────────────────────────────────────
    Repeater {
        model: root.buses

        delegate: Rectangle {
            id: row

            required property var modelData
            required property int index

            Layout.fillWidth: true
            implicitHeight: rowLayout.implicitHeight + 8
            radius: theme.metric.radiusSmall
            color: rowHover.containsMouse ? theme.color.hover : "transparent"

            MouseArea {
                id: rowHover
                anchors.fill: parent
                hoverEnabled: true
                acceptedButtons: Qt.NoButton
            }

            RowLayout {
                id: rowLayout
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                anchors.leftMargin: 6
                anchors.rightMargin: 6
                spacing: 8

                // The name is committed when the field is left, not as it is
                // typed: every source that names this bus stops naming it the
                // moment the name changes, and half a word names nothing.
                PhTextField {
                    Layout.fillWidth: true
                    text: row.modelData.name
                    onEditingFinished: {
                        var i = row.index, name = text
                        Qt.callLater(function() { audioMixModel.renameBus(i, name) })
                    }
                }
                PhIntField {
                    Layout.preferredWidth: root.channelsWidth
                    Layout.fillWidth: false
                    value: row.modelData.channels
                    min: 0; max: 64
                    onCommit: v => audioMixModel.setChannels(row.index, v)
                }
                PhFloatField {
                    Layout.preferredWidth: root.gainWidth
                    Layout.fillWidth: false
                    value: row.modelData.gain
                    min: 0; max: 4; step: 0.01; decimals: 2
                    onCommit: v => audioMixModel.setGain(row.index, v)
                }
                Item {
                    Layout.preferredWidth: root.heardWidth
                    implicitHeight: heard.implicitHeight
                    PhBoolField {
                        id: heard
                        anchors.left: parent.left
                        anchors.verticalCenter: parent.verticalCenter
                        checked: row.modelData.toMaster
                        onToggled: audioMixModel.setToMaster(row.index, checked)
                    }
                }
                // Deferred: removing the bus rebuilds the rows, and this one
                // must not be destroyed inside its own click handler.
                PhToolButton {
                    Layout.preferredWidth: root.removeWidth
                    iconName: "x"; icon.width: 12; icon.height: 12; padding: 0
                    toolTip: qsTr("Remove this bus")
                    implicitWidth: 18; implicitHeight: 18
                    onClicked: {
                        var i = row.index
                        Qt.callLater(function() { audioMixModel.removeBus(i) })
                    }
                }
            }
        }
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: 8

        PhButton {
            enabled: audioMixModel.projectOpen
            text: qsTr("Add Bus")
            onClicked: audioMixModel.addBus()
        }
        Item { Layout.fillWidth: true }
    }

    PhLabel {
        Layout.fillWidth: true
        wrapMode: Text.WordWrap
        color: theme.color.textMuted
        font.pixelSize: theme.font.size.small
        text: qsTr("0 channels follows the master mix. A bus with “To master” off "
                 + "is not heard at the desk and only reaches the outputs that "
                 + "name it. A source or an output that names a bus not listed "
                 + "here goes to the master mix.")
    }

    // ── The patch: which bus goes to which channels of which output ─────────
    //
    // The project's, like the buses: "the sub bus is on output 3 of the
    // monitors" is true of the show. Which device an output is belongs to this
    // machine, and is chosen in the section below.
    Item { Layout.preferredHeight: 6 }

    PhLabel {
        text: qsTr("Routing")
        color: theme.color.textStrong
        font.bold: true
    }

    Repeater {
        model: root.routes

        delegate: Rectangle {
            id: route

            required property var modelData
            required property int index

            Layout.fillWidth: true
            implicitHeight: routeLayout.implicitHeight + 8
            radius: theme.metric.radiusSmall
            color: routeHover.containsMouse ? theme.color.hover : "transparent"

            MouseArea {
                id: routeHover
                anchors.fill: parent
                hoverEnabled: true
                acceptedButtons: Qt.NoButton
            }

            RowLayout {
                id: routeLayout
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                anchors.leftMargin: 6
                anchors.rightMargin: 6
                spacing: 8

                // Deferred: choosing a bus rebuilds the rows, and the menu's
                // callback must not run inside a row that is being destroyed.
                PhComboField {
                    Layout.fillWidth: true
                    model: audioMixModel.routeBuses
                    currentIndex: route.modelData.bus === ""
                                  ? 0 : audioMixModel.routeBuses.indexOf(route.modelData.bus)
                    onActivated: i => {
                        var row = route.index
                        Qt.callLater(function() { audioMixModel.setRouteBus(row, i) })
                    }
                }
                PhLabel { text: qsTr("to"); color: theme.color.textMuted }
                PhComboField {
                    Layout.fillWidth: true
                    model: audioMixModel.routeOutputs
                    currentIndex: route.modelData.output === ""
                                  ? 0 : audioMixModel.routeOutputs.indexOf(route.modelData.output)
                    onActivated: i => {
                        var row = route.index
                        Qt.callLater(function() { audioMixModel.setRouteOutput(row, i) })
                    }
                }
                PhLabel { text: qsTr("from channel"); color: theme.color.textMuted }
                PhIntField {
                    Layout.preferredWidth: root.channelsWidth
                    Layout.fillWidth: false
                    value: route.modelData.channel
                    min: 1; max: 256
                    onCommit: v => audioMixModel.setRouteChannel(route.index, v)
                }
                // Where it ends, and what is wrong if it does not get there.
                // Read again whenever the patch or the devices change.
                PhLabel {
                    readonly property var landing: {
                        root.outputs
                        return audioMixModel.routeState(route.index)
                    }
                    Layout.preferredWidth: 150
                    elide: Text.ElideRight
                    text: landing.note
                    color: landing.ok ? theme.color.textFaint : theme.color.warning
                    font.pixelSize: theme.font.size.small
                }
                PhFloatField {
                    Layout.preferredWidth: root.gainWidth
                    Layout.fillWidth: false
                    value: route.modelData.gain
                    min: 0; max: 4; step: 0.01; decimals: 2
                    onCommit: v => audioMixModel.setRouteGain(route.index, v)
                }
                PhLabel { text: qsTr("late by"); color: theme.color.textMuted }
                PhFloatField {
                    objectName: "routeDelay"
                    Layout.preferredWidth: root.channelsWidth
                    Layout.fillWidth: false
                    value: route.modelData.delay
                    min: 0; max: 2000; step: 1; decimals: 1
                    onCommit: v => audioMixModel.setRouteDelay(route.index, v)
                }
                PhLabel { text: qsTr("ms"); color: theme.color.textMuted }
                PhToolButton {
                    Layout.preferredWidth: root.removeWidth
                    iconName: "x"; icon.width: 12; icon.height: 12; padding: 0
                    toolTip: qsTr("Remove this route")
                    implicitWidth: 18; implicitHeight: 18
                    onClicked: {
                        var row = route.index
                        Qt.callLater(function() { audioMixModel.removeRoute(row) })
                    }
                }
            }
        }
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: 8

        PhButton {
            enabled: audioMixModel.projectOpen
            text: qsTr("Add Route")
            onClicked: audioMixModel.addRoute()
        }
        Item { Layout.fillWidth: true }
    }

    PhLabel {
        Layout.fillWidth: true
        wrapMode: Text.WordWrap
        color: theme.color.textMuted
        font.pixelSize: theme.font.size.small
        text: qsTr("A route puts a bus's channels on an output's channels, in "
                 + "order, starting at the one it names. The master mix is on "
                 + "the main output's first channels unless a route moves it. "
                 + "A bus that is routed and also sent to the master is heard "
                 + "twice. A route may be late: until a slow screen shows the "
                 + "picture, or for speakers further from the stage, by 3 ms "
                 + "for each metre.")
    }

    // ── The outputs, and what each is on this machine ───────────────────────
    //
    // An output is the project's: the show has a "Monitors" output or it does
    // not. Which sound card that is is this machine's, and is the one thing on
    // this page that is saved with the machine instead of the project. Under
    // each is the patch read back the way the mixer reads it, a channel at a
    // time, with a level beside it -- whether sound is actually leaving on
    // channel 5 is the question a person standing at the rack is asking.
    Item { Layout.preferredHeight: 6 }

    PhLabel {
        text: qsTr("Outputs")
        color: theme.color.textStrong
        font.bold: true
    }

    Timer {
        interval: 60
        repeat: true
        running: root.visible && root.outputs.length > 0
        onTriggered: {
            var read = ({})
            for (var i = 0; i < root.outputs.length; ++i)
                read[root.outputs[i].name] = audioMixModel.outputLevels(root.outputs[i].name)
            root.levels = read
        }
    }

    Repeater {
        model: root.outputs

        delegate: ColumnLayout {
            id: device

            required property var modelData
            required property int index
            readonly property bool isMain: device.modelData.name === ""

            Layout.fillWidth: true
            spacing: 4

            RowLayout {
                Layout.fillWidth: true
                Layout.topMargin: 4
                spacing: 8

                PhLabel {
                    visible: device.isMain
                    Layout.preferredWidth: 120
                    text: device.modelData.label
                    color: theme.color.textStrong
                }
                // An output's name is what routes hold, so it is committed
                // when the field is left, not as it is typed.
                PhTextField {
                    visible: !device.isMain
                    Layout.preferredWidth: 120
                    text: device.modelData.name
                    onEditingFinished: {
                        var from = device.modelData.name, to = text
                        Qt.callLater(function() { audioMixModel.renameOutput(from, to) })
                    }
                }
                PhAudioDeviceField {
                    Layout.fillWidth: true
                    value: device.modelData.wanted
                    onCommit: id => {
                        var name = device.modelData.name
                        Qt.callLater(function() { audioMixModel.setOutputDevice(name, id) })
                    }
                }
                PhToolButton {
                    visible: !device.isMain
                    Layout.preferredWidth: root.removeWidth
                    iconName: "x"; icon.width: 12; icon.height: 12; padding: 0
                    toolTip: qsTr("Remove this output")
                    implicitWidth: 18; implicitHeight: 18
                    onClicked: {
                        var name = device.modelData.name
                        Qt.callLater(function() { audioMixModel.removeOutput(name) })
                    }
                }
                Item { visible: device.isMain; Layout.preferredWidth: root.removeWidth }
            }

            // What it actually is right now, which is not always what was
            // chosen: a device that is not attached leaves the main output on
            // the default and any other output closed.
            PhLabel {
                Layout.fillWidth: true
                Layout.leftMargin: 6
                wrapMode: Text.WordWrap
                font.pixelSize: theme.font.size.small
                color: device.modelData.open ? theme.color.textFaint : theme.color.warning
                // "8 out, 4 in" is a device open both ways: an input patched
                // to it arrives on this output's own stream.
                text: device.modelData.open
                      ? device.modelData.inputChannels > 0
                        ? qsTr("%1 — %2 out, %3 in").arg(device.modelData.device).arg(device.modelData.channels).arg(device.modelData.inputChannels)
                        : qsTr("%1 — %2 channels").arg(device.modelData.device).arg(device.modelData.channels)
                      : device.modelData.wanted === "" && !device.isMain
                        ? qsTr("No device chosen on this machine, so nothing is sent to it here.")
                        : qsTr("Not open: the device is not attached.")
            }

            Repeater {
                model: device.modelData.strips

                delegate: RowLayout {
                    id: strip

                    required property var modelData
                    required property int index
                    // 60 dB of range: quieter than that reads as nothing.
                    readonly property real level: {
                        var perChannel = root.levels[device.modelData.name]
                        var linear = perChannel ? (perChannel[strip.index] ?? 0) : 0
                        return linear <= 0.001 ? 0 : Math.min(1, 1 + Math.log(linear) / Math.LN10 / 3)
                    }

                    Layout.fillWidth: true
                    Layout.leftMargin: 6
                    Layout.rightMargin: 6
                    spacing: 8

                    PhLabel {
                        Layout.preferredWidth: 22
                        horizontalAlignment: Text.AlignRight
                        text: strip.modelData.channel
                        color: theme.color.textMuted
                    }
                    Rectangle {
                        Layout.preferredWidth: 120
                        implicitHeight: 6
                        radius: 3
                        color: theme.color.control.background
                        Rectangle {
                            width: parent.width * strip.level
                            height: parent.height
                            radius: parent.radius
                            color: theme.color.accent
                        }
                    }
                    PhLabel {
                        Layout.fillWidth: true
                        elide: Text.ElideRight
                        text: strip.modelData.carries !== "" ? strip.modelData.carries : qsTr("—")
                        color: strip.modelData.carries !== "" ? theme.color.text : theme.color.textFaint
                    }
                    // A second of quiet tone on this channel alone, past the
                    // mix: the way to find out which speaker it is.
                    PhButton {
                        text: qsTr("Tone")
                        onClicked: audioMixModel.playTestTone(device.modelData.name,
                                                              strip.modelData.channel)
                    }
                }
            }
        }
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: 8

        PhButton {
            enabled: audioMixModel.projectOpen
            text: qsTr("Add Output")
            onClicked: audioMixModel.addOutput()
        }
        Item { Layout.fillWidth: true }
    }

    PhLabel {
        Layout.fillWidth: true
        wrapMode: Text.WordWrap
        color: theme.color.textMuted
        font.pixelSize: theme.font.size.small
        text: qsTr("Every output besides the main one is a device on its own "
                 + "clock, so it runs a few hundredths of a second behind. "
                 + "Channels that must stay in step belong on one device. What "
                 + "a route sends past a device's last channel is not sent — "
                 + "the project was patched for an interface this machine does "
                 + "not have.")
    }

    // ── The inputs, and what each is on this machine ────────────────────────
    //
    // An input is a microphone asset: it says which channels of its device it
    // is, and that is edited on the asset. Which device is this machine's, and
    // is chosen here -- one row per input the project has, including the ones
    // nothing has been said about, which are on the default recording device.
    Item { Layout.preferredHeight: 6 }

    PhLabel {
        visible: root.inputs.length > 0
        text: qsTr("Inputs")
        color: theme.color.textStrong
        font.bold: true
    }

    Timer {
        interval: 60
        repeat: true
        running: root.visible && root.inputs.length > 0
        onTriggered: {
            var read = ({})
            for (var i = 0; i < root.inputs.length; ++i)
                read[root.inputs[i].id] = audioMixModel.inputLevel(root.inputs[i].id)
            root.inputLevels = read
        }
    }
    // Whether an input's device is open changes when a scene starts using it,
    // which nothing here is told about; so it is asked again now and then.
    Timer {
        interval: 1000
        repeat: true
        running: root.visible && root.inputs.length > 0
        onTriggered: root.inputTick += 1
    }

    Repeater {
        model: root.inputs

        delegate: ColumnLayout {
            id: input

            required property var modelData
            required property int index
            readonly property real level: {
                var linear = root.inputLevels[input.modelData.id] ?? 0
                return linear <= 0.001 ? 0 : Math.min(1, 1 + Math.log(linear) / Math.LN10 / 3)
            }

            Layout.fillWidth: true
            spacing: 4

            RowLayout {
                Layout.fillWidth: true
                Layout.topMargin: 4
                spacing: 8

                PhLabel {
                    Layout.preferredWidth: 120
                    elide: Text.ElideRight
                    text: input.modelData.name
                    color: theme.color.textStrong
                }
                PhAudioDeviceField {
                    Layout.fillWidth: true
                    capture: true
                    value: input.modelData.wanted
                    onCommit: id => {
                        var which = input.modelData.id
                        Qt.callLater(function() { audioMixModel.setInputDevice(which, id) })
                    }
                }
                Rectangle {
                    Layout.preferredWidth: 120
                    implicitHeight: 6
                    radius: 3
                    color: theme.color.control.background
                    Rectangle {
                        width: parent.width * input.level
                        height: parent.height
                        radius: parent.radius
                        color: theme.color.accent
                    }
                }
            }

            // Which channels it is, and whether that is real here: an input on
            // channels the device does not have is silent, and so is one
            // whose device is not attached.
            PhLabel {
                readonly property var now: {
                    root.inputTick
                    return audioMixModel.inputState(input.modelData.id)
                }
                readonly property int last: input.modelData.channel + input.modelData.channels - 1
                readonly property bool fits: last <= now.deviceChannels
                Layout.fillWidth: true
                Layout.leftMargin: 6
                wrapMode: Text.WordWrap
                font.pixelSize: theme.font.size.small
                color: now.open && !fits ? theme.color.warning : theme.color.textFaint
                text: {
                    var which = input.modelData.channels > 1
                        ? qsTr("channels %1–%2").arg(input.modelData.channel).arg(last)
                        : qsTr("channel %1").arg(input.modelData.channel)
                    if (!now.open)
                        return qsTr("%1 — not in use, or its device is not attached").arg(which)
                    if (!fits)
                        return qsTr("%1 of %2, which has %3")
                            .arg(which).arg(now.device).arg(now.deviceChannels)
                    if (now.duplex)
                        return qsTr("%1 of %2, on that output's own clock")
                            .arg(which).arg(now.device)
                    return qsTr("%1 of %2").arg(which).arg(now.device)
                }
            }
        }
    }
}
