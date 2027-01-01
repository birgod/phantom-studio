import QtQuick
import QtQuick.Layouts
import PhantomEditor

// The settings of a movie to render, and once it is asked for how it goes.
Rectangle {
    id: root

    readonly property var job: render.job
    readonly property real labelWidth: 84

    color: theme.color.background

    // ── What to render ──────────────────────────────────────────────────────
    ColumnLayout {
        visible: !root.job.active
        anchors.fill: parent
        anchors.margins: 16
        spacing: 12

        PhScrollView {
            id: scroll
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            contentWidth: availableWidth

            ColumnLayout {
                width: scroll.availableWidth
                spacing: 6

                Heading { text: qsTr("Picture") }
                PhComboField {
                    label: qsTr("Scene"); labelWidth: root.labelWidth
                    model: render.scenes
                    currentIndex: render.scene
                    onActivated: index => render.setScene(index)
                }
                PhComboField {
                    label: qsTr("View"); labelWidth: root.labelWidth
                    visible: render.views.length > 0
                    model: render.views
                    currentIndex: render.view
                    onActivated: index => render.setView(index)
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 6
                    PhIntField {
                        label: qsTr("Size"); labelWidth: root.labelWidth
                        min: 1; max: 16384
                        value: render.width
                        onCommit: v => render.setWidth(v)
                    }
                    PhLabel { text: "\u00d7"; color: theme.color.textMuted }
                    PhIntField {
                        // As wide as the box beside it, whose label counts in.
                        Layout.fillWidth: false
                        Layout.preferredWidth: (scroll.availableWidth - root.labelWidth) / 2 - 12
                        min: 1; max: 16384
                        value: render.height
                        onCommit: v => render.setHeight(v)
                    }
                }
                PhComboField {
                    label: qsTr("Frame Rate"); labelWidth: root.labelWidth
                    model: render.rates
                    currentIndex: render.rate
                    onActivated: index => render.setRate(index)
                }

                Heading { text: qsTr("Time") }
                PhFloatField {
                    label: qsTr("Start (s)"); labelWidth: root.labelWidth
                    min: 0
                    value: render.start
                    onCommit: v => render.setStart(v)
                }
                PhFloatField {
                    label: qsTr("Duration (s)"); labelWidth: root.labelWidth
                    min: 0
                    value: render.duration
                    onCommit: v => render.setDuration(v)
                }

                // More than one: smooth edges, and what moves blurred, for as
                // many times as long.
                Heading { text: qsTr("Quality") }
                PhComboField {
                    label: qsTr("Renderer"); labelWidth: root.labelWidth
                    visible: render.renderers.length > 1
                    model: render.renderers
                    currentIndex: render.renderer
                    onActivated: index => render.setRenderer(index)
                }
                PhIntField {
                    visible: render.renderer > 0
                    label: qsTr("Rays"); labelWidth: root.labelWidth
                    min: 1; max: 65536
                    value: render.rays
                    onCommit: v => render.setRays(v)
                }
                PhCheckBox {
                    Layout.leftMargin: root.labelWidth
                    visible: render.renderer > 0
                    text: qsTr("Smooth away what noise is left")
                    checked: render.denoise
                    onToggled: render.setDenoise(checked)
                }
                PhIntField {
                    label: qsTr("Samples"); labelWidth: root.labelWidth
                    min: 1; max: 256
                    value: render.samples
                    onCommit: v => render.setSamples(v)
                }
                PhFloatField {
                    visible: render.samples > 1
                    label: qsTr("Shutter (\u00b0)"); labelWidth: root.labelWidth
                    min: 0; max: 360
                    value: render.shutterAngle
                    onCommit: v => render.setShutterAngle(v)
                }

                Heading { text: qsTr("File") }
                PhComboField {
                    label: qsTr("Format"); labelWidth: root.labelWidth
                    model: render.formats
                    currentIndex: render.format
                    onActivated: index => render.setFormat(index)
                }
                PhLabel {
                    Layout.leftMargin: root.labelWidth
                    Layout.fillWidth: true
                    visible: render.formatNote !== ""
                    wrapMode: Text.WordWrap
                    color: theme.color.textMuted
                    font.pixelSize: theme.font.size.small
                    text: render.formatNote
                }
                PhPathField {
                    label: qsTr("Save As"); labelWidth: root.labelWidth
                    mode: "save"
                    title: qsTr("Render To")
                    value: render.file
                    onCommit: path => render.setFile(path)
                }
                PhComboField {
                    label: qsTr("Color"); labelWidth: root.labelWidth
                    model: render.colors
                    currentIndex: Math.min(render.color, render.colors.length - 1)
                    onActivated: index => render.setColor(index)
                }
                PhCheckBox {
                    Layout.leftMargin: root.labelWidth
                    visible: render.takesAlpha
                    text: qsTr("Keep the background see-through")
                    checked: render.alpha
                    onToggled: render.setAlpha(checked)
                }
                PhCheckBox {
                    Layout.leftMargin: root.labelWidth
                    visible: render.takesPasses
                    text: render.hasDepth
                          ? qsTr("Depth, normals, motion and masks as well")
                          : qsTr("Masks of the layers as well")
                    checked: render.passes
                    onToggled: render.setPasses(checked)
                }

                PhCheckBox {
                    Layout.leftMargin: root.labelWidth
                    text: qsTr("A list of where each thing is, to train with (COCO)")
                    checked: render.boxes
                    onToggled: render.setBoxes(checked)
                }

                // The same again with other values: a movie for each.
                Heading { text: qsTr("Variations") }
                PhTextAreaField {
                    Layout.fillWidth: true
                    text: render.variations
                    placeholderText: "Lamp.intensity = 1, 3, 10\nBall.position.y = 0..2 x 5"
                    onCommit: text => render.setVariations(text)
                }
                PhLabel {
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    color: theme.color.textMuted
                    font.pixelSize: theme.font.size.small
                    text: render.movies > 0
                          ? qsTr("%1 movies, a table and a picture of all go to %2").arg(render.movies).arg(render.moviesFolder)
                          : qsTr("A line for each value that changes. Copy Reference in the menu of a property has its name.")
                }
                PhComboField {
                    label: qsTr("Together"); labelWidth: root.labelWidth
                    visible: render.variations !== ""
                    model: [qsTr("Each with all others"), qsTr("Side by side"), qsTr("By chance")]
                    currentIndex: render.variationMix
                    onActivated: index => render.setVariationMix(index)
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 6
                    visible: render.variations !== "" && render.variationMix === 2
                    PhIntField {
                        label: qsTr("Movies"); labelWidth: root.labelWidth
                        min: 1; max: 1000
                        value: render.variationCount
                        onCommit: v => render.setVariationCount(v)
                    }
                    PhIntField {
                        label: qsTr("Seed"); labelWidth: 40
                        min: 0
                        value: render.variationSeed
                        onCommit: v => render.setVariationSeed(v)
                    }
                }
                PhIntField {
                    label: qsTr("At Once"); labelWidth: root.labelWidth
                    visible: render.variations !== ""
                    min: 1; max: 8
                    value: render.atOnce
                    onCommit: v => render.setAtOnce(v)
                }

                Heading {
                    visible: render.others.length > 0
                    text: qsTr("Scenes That Run Along")
                }
                Repeater {
                    model: render.others
                    delegate: PhCheckBox {
                        required property var modelData
                        text: modelData.name
                        checked: modelData.runs
                        onToggled: render.setRuns(modelData.asset, checked)
                    }
                }
            }
        }

        PhLabel {
            Layout.fillWidth: true
            visible: text !== ""
            text: render.problem
            color: theme.color.error
            wrapMode: Text.Wrap
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Item { Layout.fillWidth: true }
            PhButton { text: qsTr("Cancel"); onClicked: render.close() }
            PhButton {
                text: qsTr("Render")
                enabled: render.problem === ""
                onClicked: {
                    // What is still being typed counts.
                    forceActiveFocus()
                    render.requestStart()
                }
            }
        }
    }

    // ── How it goes ─────────────────────────────────────────────────────────
    ColumnLayout {
        visible: root.job.active
        anchors.fill: parent
        anchors.margins: 16
        spacing: 12

        PhLabel {
            Layout.fillWidth: true
            text: root.job.file
            color: theme.color.textBright
            font.pixelSize: theme.font.size.medium
            font.bold: true
            elide: Text.ElideMiddle
        }

        Rectangle {
            Layout.fillWidth: true
            visible: !root.job.over
            implicitHeight: 6
            radius: 3
            color: theme.color.control.background
            Rectangle {
                width: parent.width * Math.max(0, root.job.part)
                height: parent.height
                radius: parent.radius
                color: theme.color.accent
            }
        }
        PhLabel {
            Layout.fillWidth: true
            text: root.job.over ? root.job.message
                : root.job.waiting ? qsTr("Waiting for the one before it…")
                : root.job.part < 0 ? qsTr("Opening the scenes…")
                : root.job.movies > 1
                  ? qsTr("%1 of %2 movies are done (frame %3 of %4)")
                    .arg(root.job.movie).arg(root.job.movies)
                    .arg(root.job.frame).arg(root.job.frames)
                : qsTr("Frame %1 of %2").arg(root.job.frame).arg(root.job.frames)
            color: root.job.failed ? theme.color.error
                 : root.job.over && root.job.warning ? theme.color.warning
                 : theme.color.text
            wrapMode: Text.Wrap
        }
        PhLabel {
            Layout.fillWidth: true
            visible: !root.job.over
            text: qsTr("It goes on when this window is closed. What is changed in the project from here on is not in it.")
            color: theme.color.textMuted
            font.pixelSize: theme.font.size.small
            wrapMode: Text.Wrap
        }

        Item { Layout.fillHeight: true }

        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            PhButton {
                visible: root.job.over
                text: qsTr("Back to Settings")
                onClicked: render.dismiss()
            }
            Item { Layout.fillWidth: true }
            PhButton {
                visible: !root.job.over
                text: qsTr("Stop")
                onClicked: render.stop()
            }
            PhButton {
                visible: root.job.over && !root.job.failed
                text: qsTr("Show in Folder")
                onClicked: render.showFile()
            }
            PhButton { text: qsTr("Close"); onClicked: render.close() }
        }
    }

    component Heading: PhLabel {
        Layout.topMargin: 8
        color: theme.color.textStrong
        font.bold: true
    }
}
