import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// What reaches each output, and how evenly (PhSceneFlowModel::outputRows).
ListView {
    id: root

    property var outputs: []

    function ms(value) { return value.toFixed(1) + " ms" }

    implicitHeight: contentHeight
    model: outputs
    clip: true
    spacing: 1
    ScrollBar.vertical: PhScrollBar {}

    delegate: Rectangle {
        required property var modelData
        required property int index
        width: root.width
        height: 44
        radius: 2
        color: index % 2 === 0 ? theme.color.surface : theme.color.rowStripe

        ColumnLayout {
            anchors.fill: parent
            anchors.leftMargin: 8
            anchors.rightMargin: 8
            spacing: 2
            Text {
                text: modelData.label
                      + (modelData.origin.length > 0 ? "   from " + modelData.origin : "")
                      + "   " + modelData.framesShown + " frames"
                textFormat: Text.PlainText
                color: theme.color.text
                font.pixelSize: theme.font.size.normal
                elide: Text.ElideRight
                Layout.fillWidth: true
            }
            Text {
                // Repeats and skips are the stutter; the warning colour only
                // when there are any.
                text: "latency " + root.ms(modelData.latencyAvg) + " (max " + root.ms(modelData.latencyMax) + ")"
                      + " · handover " + root.ms(modelData.handoverAvg)
                      + " · repeated " + modelData.repeated + " · skipped " + modelData.skipped
                      + " · interval " + root.ms(modelData.intervalAvg) + " ±" + modelData.jitter.toFixed(1)
                      + " (max " + root.ms(modelData.intervalMax) + ")"
                      + (modelData.retried > 0 ? " · retried " + modelData.retried : "")
                color: (modelData.repeated + modelData.skipped) > 0 ? theme.color.log.warn
                                                                    : theme.color.textMuted
                font.pixelSize: theme.font.size.small
                font.family: theme.font.mono
                elide: Text.ElideRight
                Layout.fillWidth: true
            }
        }
    }
}
