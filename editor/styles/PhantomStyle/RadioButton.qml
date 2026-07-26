import QtQuick
import QtQuick.Templates as T
import Phantom

T.RadioButton {
    id: control

    implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset,
                            implicitContentWidth + leftPadding + rightPadding)
    implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset,
                             implicitContentHeight + topPadding + bottomPadding,
                             implicitIndicatorHeight + topPadding + bottomPadding)
    padding: 0
    spacing: Theme.metric.spacingSmall + 1
    font.pixelSize: Theme.font.size.normal

    indicator: Rectangle {
        implicitWidth: 14
        implicitHeight: 14
        radius: width / 2
        x: control.text ? (control.mirrored ? control.width - width - control.rightPadding
                                            : control.leftPadding)
                        : control.leftPadding + (control.availableWidth - width) / 2
        y: control.topPadding + (control.availableHeight - height) / 2
        color: Theme.color.control.background
        border.color: control.visualFocus ? Theme.color.focusRing
                                          : Theme.color.control.border

        Rectangle {
            anchors.centerIn: parent
            width: 6
            height: 6
            radius: width / 2
            color: Theme.color.accent
            visible: control.checked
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
