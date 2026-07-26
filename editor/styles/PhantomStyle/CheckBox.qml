import QtQuick
import QtQuick.Templates as T
import Phantom

T.CheckBox {
    id: control

    implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset,
                            implicitContentWidth + leftPadding + rightPadding)
    implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset,
                             implicitContentHeight + topPadding + bottomPadding)
    padding: 0
    spacing: Theme.metric.spacingSmall + 1
    font.pixelSize: Theme.font.size.normal

    indicator: Rectangle {
        implicitWidth: 14
        implicitHeight: 14
        x: control.text ? (control.mirrored ? control.width - width - control.rightPadding
                                            : control.leftPadding)
                        : control.leftPadding + (control.availableWidth - width) / 2
        y: control.topPadding + (control.availableHeight - height) / 2
        radius: Theme.metric.radiusSmall
        color: control.checked ? Theme.color.accent
                               : Theme.color.control.background
        border.color: control.visualFocus ? Theme.color.focusRing
                    : control.checked ? Theme.color.accent
                                      : Theme.color.control.border

        // Tick, drawn as two strokes so it needs no glyph or image.
        Item {
            anchors.centerIn: parent
            width: 10; height: 10
            visible: control.checkState === Qt.Checked
            Rectangle {
                x: 1; y: 5; width: 4; height: 1.5; radius: 0.75
                color: Theme.color.textOnAccent
                transformOrigin: Item.Left; rotation: 45
            }
            Rectangle {
                x: 3; y: 7; width: 7; height: 1.5; radius: 0.75
                color: Theme.color.textOnAccent
                transformOrigin: Item.Left; rotation: -45
            }
        }
        // Partially-checked marker.
        Rectangle {
            anchors.centerIn: parent
            width: 8; height: 2; radius: 1
            visible: control.checkState === Qt.PartiallyChecked
            color: Theme.color.textOnAccent
        }
    }

    contentItem: Text {
        leftPadding: control.indicator && !control.mirrored
                     ? control.indicator.width + control.spacing : 0
        rightPadding: control.indicator && control.mirrored
                      ? control.indicator.width + control.spacing : 0
        text: control.text
        font: control.font
        color: control.enabled ? Theme.color.control.text
                               : Theme.color.control.textDisabled
        verticalAlignment: Text.AlignVCenter
    }
}
