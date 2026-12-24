import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// The tempo something was recorded at. Whoever does not know it can say how
// many beats there are in it instead (`length`, in seconds), and it is worked
// out from that.
RowLayout {
    id: root
    property alias value: field.value
    property alias decimals: field.decimals
    property alias step: field.step
    property alias min: field.min
    property alias max: field.max
    property alias mixed: field.mixed
    property alias syncKey: field.syncKey
    property alias forceSyncKey: field.forceSyncKey
    property real length: 0
    signal commit(real v)
    signal commitRelative(var edit)
    signal editBegin()
    signal editEnd()

    spacing: 3

    // Whole bars of four at a speed music is usually at.
    function likelyBeats() {
        if (value > 0)
            return Math.max(1, Math.round(length * value / 60))
        var beats = 4
        while (beats * 60 / length < 80)
            beats *= 2
        return beats
    }
    function commitBeats(beats) {
        if (!(length > 0) || !(beats > 0))
            return
        root.editBegin()
        root.commit(beats * 60 / length)
        root.editEnd()
    }

    PhFloatField {
        id: field
        Layout.fillWidth: true
        onCommit: v => root.commit(v)
        onCommitRelative: e => root.commitRelative(e)
        onEditBegin: root.editBegin()
        onEditEnd: root.editEnd()
    }
    PhButton {
        id: button
        objectName: "tempoFromBeats"
        text: qsTr("Beats…")
        enabled: root.length > 0
        toolTip: qsTr("Work it out from how many beats there are in what is played")
        onClicked: {
            beats.text = root.likelyBeats()
            popup.open()
            beats.forceActiveFocus()
            beats.selectAll()
        }

        Popup {
            id: popup
            x: button.width - width
            y: button.height + 2
            margins: 4
            padding: 6
            background: Rectangle {
                color: theme.color.field.backgroundFlat
                border.color: theme.color.textFaint
                radius: theme.metric.radiusSmall
            }
            contentItem: RowLayout {
                spacing: 6
                PhLabel { text: qsTr("Beats in %1 s").arg(root.length.toFixed(2)) }
                PhTextField {
                    id: beats
                    objectName: "tempoBeats"
                    Layout.preferredWidth: 50
                    font.pixelSize: theme.font.size.small
                    validator: DoubleValidator { bottom: 0 }
                    onAccepted: {
                        root.commitBeats(parseFloat(text))
                        popup.close()
                    }
                }
            }
        }
    }
}
