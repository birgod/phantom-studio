import QtQuick
import QtQuick.Controls.impl
import QtQuick.Templates as T
import Phantom

T.Button {
    id: control

    implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset,
                            implicitContentWidth + leftPadding + rightPadding)
    implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset,
                             implicitContentHeight + topPadding + bottomPadding)
    padding: Theme.metric.spacingSmall + 1
    horizontalPadding: Theme.metric.spacingLarge
    spacing: Theme.metric.spacingSmall
    font.pixelSize: Theme.font.size.normal

    icon.width: 16
    icon.height: 16
    icon.color: control.enabled ? Theme.color.control.text
                                : Theme.color.control.textDisabled

    contentItem: IconLabel {
        spacing: control.spacing
        mirrored: control.mirrored
        display: control.display
        icon: control.icon
        text: control.text
        font: control.font
        color: control.enabled ? Theme.color.control.text
                               : Theme.color.control.textDisabled
    }

    background: Rectangle {
        implicitWidth: 60
        implicitHeight: Theme.metric.controlHeight
        radius: Theme.metric.radiusSmall
        visible: !control.flat || control.down || control.checked
                 || control.highlighted || control.visualFocus || control.hovered
        color: !control.enabled ? Theme.color.control.pressed
             : control.down || control.checked ? Theme.color.control.pressed
             : control.highlighted ? Theme.color.control.primary
             : control.hovered ? Theme.color.control.hover
             : Theme.color.control.background
        border.width: control.flat ? 0 : 1
        border.color: control.visualFocus ? Theme.color.focusRing
                                          : Theme.color.control.border
    }
}
